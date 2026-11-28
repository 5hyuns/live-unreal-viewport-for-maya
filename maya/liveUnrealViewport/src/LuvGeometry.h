// Draw-ready geometry of one mesh shape, taken from the same evaluated result
// that Viewport 2.0 draws.
//
// The vertex layout is fixed (positions, normals, UV0 as float, plus UV1 and
// colors when the mesh has them, see below), so the split
// of vertices at UV seams and hard edges, and their order, stay the same from
// frame to frame as long as the topology does not change. Faces are grouped
// by shading group; each group is one section with its own triangle range.
//
// Usage: construct, check ok(), read the counts, then let the write* calls
// fill memory the caller has sized from those counts (usually space reserved
// inside a request record, so nothing is copied twice).
#pragma once

#include <maya/MDagPath.h>
#include <maya/MFnMesh.h>
#include <maya/MObject.h>
#include <maya/MString.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace MHWRender {
class MGeometryExtractor;
class MGeometryRequirements;
class MIndexBufferDescriptor;
class MVertexBufferDescriptor;
}  // namespace MHWRender

namespace luv {

struct LuvGeometrySection {
    uint64_t materialSlotId = 0;  // 0 = faces with no shading group
    MObject shadingGroup;         // null for slot 0
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
};

// What a read learns from the mesh itself (MFnMesh): the shading groups and
// their faces, the UV and color sets, and the counts the extractor gave for
// them. While only the time changes, the next pose can be extracted with this
// instead of asking the mesh again. Under cached playback that matters: any
// MFnMesh call evaluates the mesh's history again, while the extractor reads
// the cached result Viewport 2.0 draws.
struct LuvGeometryLayout {
    std::vector<LuvGeometrySection> sections;
    std::vector<std::vector<int>> sectionFaces;  // Maya faces of each section, in order
    std::vector<bool> wholeMesh;                 // the section holds every face
    bool hasUvs = false;
    MString uvSet, uv1Set, colorSet;  // empty = not read
    uint64_t shadingHash = 0;
    uint32_t vertexCount = 0;
    std::vector<uint32_t> primitiveCounts;  // triangles per section
};

// Where each extracted vertex comes from in the Maya mesh. While the topology
// stays the same, a new pose can then be read straight from the mesh's own
// point and normal arrays instead of running the extractor again, which is
// most of a request's cost on large meshes.
struct LuvPointMap {
    std::vector<uint32_t> vertexIds;  // Maya vertex of each extracted vertex
    std::vector<uint32_t> normalIds;  // Maya normal of each extracted vertex
    // Per quad: its 4 extracted vertices in face order, then the offset of
    // its 6 indices. The two triangles of a quad follow the pose.
    std::vector<uint32_t> quads;
    // The mesh when the map was built; any difference means the topology
    // (or the UVs) changed and the map no longer holds.
    int vertices = 0, polygons = 0, faceVertices = 0, normals = 0, uvs = 0;
    uint64_t uvHash = 0;
    uint64_t extraHash = 0;  // UV1 and displayed colors (LuvGeometry::hasUv1/hasColors)
    // Maya's normals rebuilt from the faces, which is faster than having Maya
    // compute them on a large mesh: the vertices of each face, and the faces
    // around each Maya normal. Used only when the rule reproduced Maya's
    // normals when the map was built (none of them locked).
    enum class NormalRule : uint8_t { Maya, UnitFaceNormals, AreaWeighted };
    NormalRule normalRule = NormalRule::Maya;
    std::vector<uint32_t> faceStart, faceVertexIds;  // per face, its Maya vertices
    std::vector<uint32_t> normalStart, normalFaces;  // per Maya normal, the faces sharing it
    bool valid() const { return !vertexIds.empty(); }
};

class LuvGeometry {
public:
    explicit LuvGeometry(const MDagPath& shape);
    // Extracts with the layout of an earlier read of the same shape, without
    // asking the mesh for it. Fails (ok() false) when the extractor's counts
    // differ from the layout's, i.e. the topology changed.
    LuvGeometry(const MDagPath& shape, std::shared_ptr<const LuvGeometryLayout> layout);
    ~LuvGeometry();
    LuvGeometry(const LuvGeometry&) = delete;
    LuvGeometry& operator=(const LuvGeometry&) = delete;

    bool ok() const { return ok_; }
    const MString& error() const { return error_; }

    uint32_t vertexCount() const { return vertexCount_; }
    uint32_t indexCount() const { return indexCount_; }
    const std::vector<LuvGeometrySection>& sections() const { return layout_->sections; }
    std::shared_ptr<const LuvGeometryLayout> layout() const { return layout_; }

    // Object-space bounding box of the shape.
    void bounds(float outMin[3], float outMax[3]) const { bounds(shape_, outMin, outMax); }
    static void bounds(const MDagPath& shape, float outMin[3], float outMax[3]);

    // Topology: indexCount() u32 indices (Maya winding, sections back to
    // back) and vertexCount() float[2] UVs. UVs are zero when the mesh has none.
    bool writeIndices(uint32_t* dst) const;
    bool writeUv0(float* dst) const;
    // Optional topology streams. UV1 is the first UV set after the current
    // one in the mesh's list; colors (float[4], Maya's values) come from the
    // current color set, and only while the shape displays its colors, as
    // Maya's own viewport does.
    bool hasUv1() const { return uv1Desc_ != nullptr; }
    bool hasColors() const { return colorDesc_ != nullptr; }
    bool writeUv1(float* dst) const;
    bool writeColors(float* dst) const;

    // Frame stream: vertexCount() float[3] each, object space.
    bool writePositions(float* dst) const;
    bool writeNormals(float* dst) const;

    // Hash of the vertex layout: vertex count, the section table and the UVs.
    // The split of vertices at seams and hard edges follows the mesh's
    // topology, not its pose, so this hash holds while a deformer runs. The
    // triangles do not: a non-planar polygon may be split along the other
    // diagonal when the pose changes, so indices are compared separately
    // (hashBytes over writeIndices) and sent again when they differ.
    // uv1 and colors may be null (not sent).
    static uint64_t topologyHash(uint32_t vertexCount, const std::vector<LuvGeometrySection>& sections,
                                 const float* uv0, const float* uv1 = nullptr, const float* colors = nullptr);

    // Builds `out` from this extraction (indices, positions and normals as
    // written above). Fails, leaving `out` empty, when an extracted vertex
    // cannot be traced to exactly one Maya vertex and normal with the same
    // values (for example when the extractor's points come from the GPU).
    bool buildPointMap(const uint32_t* indices, const float* positions, const float* normals,
                       LuvPointMap& out) const;
    // Hash of which shading group each face uses. Face sets can change
    // without touching the shape itself (with construction history they live
    // upstream), so an edit is checked against this.
    uint64_t shadingHash() const { return layout_->shadingHash; }
    static uint64_t shadingHash(const MDagPath& shape);
    // True when the mesh still has the topology `map` was built from.
    // Counting the normals makes Maya compute them; a map with its own
    // normal rule may skip that while only the pose changes (playback).
    static bool pointMapHolds(const MDagPath& shape, const LuvPointMap& map, bool countNormals = true);
    // The current pose through `map`: positions and normals for every
    // extracted vertex, and each quad's two triangles rewritten in `indices`
    // (which holds the indices of the extraction the map was built from).
    static bool readPose(const MDagPath& shape, const LuvPointMap& map, float* positions, float* normals,
                         uint32_t* indices);

    // Stable id of a shading group for this Maya session and across sessions:
    // a hash of its node UUID and its namespace (copies of one referenced
    // file share UUIDs).
    static uint64_t slotIdOf(const MObject& shadingGroup);

    // The UV set sent as UV1 and the color set sent as colors (empty when
    // none), and a hash of their contents for LuvPointMap::extraHash.
    static MString uv1SetOf(const MFnMesh& mesh);
    static MString displayedColorSetOf(const MFnMesh& mesh);
    static uint64_t extraHashOf(const MFnMesh& mesh);

    // Hash of an array, used to tell whether a pose or the triangles changed.
    static uint64_t hashBytes(const void* data, size_t bytes);

private:
    bool fail(const MString& message);
    // Builds the extractor for layout_ and reads its counts.
    bool extract();

    MDagPath shape_;
    bool ok_ = false;
    MString error_;
    uint32_t vertexCount_ = 0;
    uint32_t indexCount_ = 0;
    std::shared_ptr<const LuvGeometryLayout> layout_;
    std::unique_ptr<MHWRender::MGeometryRequirements> requirements_;
    std::unique_ptr<MHWRender::MVertexBufferDescriptor> positionDesc_, normalDesc_, uvDesc_, uv1Desc_,
        colorDesc_;
    std::vector<std::unique_ptr<MHWRender::MIndexBufferDescriptor>> indexDescs_;  // one per section
    std::vector<uint32_t> primitiveCounts_;                                       // triangles per section
    std::unique_ptr<MHWRender::MGeometryExtractor> extractor_;
};

}  // namespace luv

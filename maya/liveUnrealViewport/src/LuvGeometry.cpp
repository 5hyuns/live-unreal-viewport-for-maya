#include "LuvGeometry.h"

#include <maya/MBoundingBox.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnMesh.h>
#include <maya/MFnSingleIndexedComponent.h>
// MHWGeometry.h pulls in MSharedPtr.h, which has an unused parameter.
#pragma warning(push)
#pragma warning(disable : 4100)
#include <maya/MGeometryExtractor.h>
#include <maya/MHWGeometry.h>
#pragma warning(pop)
#include <maya/MColorArray.h>
#include <maya/MFloatArray.h>
#include <maya/MIntArray.h>
#include <maya/MPlug.h>
#include <maya/MStringArray.h>
#include <maya/MObjectArray.h>
#include <maya/MUuid.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <execution>
#include <numeric>

#define XXH_INLINE_ALL
#include "xxhash.h"

namespace luv {

using namespace MHWRender;

namespace {

uint64_t hashShading(const MObjectArray& shaders, const MIntArray& faceShader) {
    XXH64_state_t state;
    XXH64_reset(&state, 0);
    for (unsigned i = 0; i < shaders.length(); ++i) {
        const uint64_t id = LuvGeometry::slotIdOf(shaders[i]);
        XXH64_update(&state, &id, sizeof(id));
    }
    // The non-const operator[] gives a reference into the array itself.
    if (faceShader.length())
        XXH64_update(&state, &const_cast<MIntArray&>(faceShader)[0], faceShader.length() * sizeof(int));
    return XXH64_digest(&state);
}

}  // namespace

MString LuvGeometry::uv1SetOf(const MFnMesh& mesh) {
    MStringArray sets;
    mesh.getUVSetNames(sets);
    const MString current = mesh.currentUVSetName();
    for (unsigned i = 0; i < sets.length(); ++i)
        if (sets[i] != current && mesh.numUVs(sets[i]) > 0) return sets[i];
    return MString();
}

MString LuvGeometry::displayedColorSetOf(const MFnMesh& mesh) {
    MStatus status;
    MPlug display = mesh.findPlug("displayColors", true, &status);
    if (!status || !display.asBool() || mesh.numColorSets() == 0) return MString();
    const MString set = mesh.currentColorSetName();
    return mesh.numColors(set) > 0 ? set : MString();
}

uint64_t LuvGeometry::extraHashOf(const MFnMesh& mesh) {
    XXH64_state_t state;
    XXH64_reset(&state, 0);
    const MString uv1 = uv1SetOf(mesh);
    if (uv1.length()) {
        MFloatArray u, v;
        mesh.getUVs(u, v, &uv1);
        XXH64_update(&state, uv1.asChar(), uv1.length());
        if (u.length()) XXH64_update(&state, &u[0], u.length() * sizeof(float));
        if (v.length()) XXH64_update(&state, &v[0], v.length() * sizeof(float));
    }
    const MString colorSet = displayedColorSetOf(mesh);
    if (colorSet.length()) {
        // Per face-vertex, so both the color values and which face-vertex
        // uses which color count. getFaceVertexColors is not const.
        MColorArray colors;
        const_cast<MFnMesh&>(mesh).getFaceVertexColors(colors, &colorSet);
        XXH64_update(&state, colorSet.asChar(), colorSet.length());
        if (colors.length()) XXH64_update(&state, &colors[0], colors.length() * sizeof(MColor));
    }
    return XXH64_digest(&state);
}

LuvGeometry::LuvGeometry(const MDagPath& shape) : shape_(shape) {
    MStatus status;
    MFnMesh mesh(shape_, &status);
    if (!status) {
        fail("not a mesh");
        return;
    }
    auto layout = std::make_shared<LuvGeometryLayout>();

    // Faces per shading group, in the order Maya lists the groups; faces
    // with no group form a last section with slot id 0.
    MObjectArray shaders;
    MIntArray faceShader;
    mesh.getConnectedShaders(shape_.instanceNumber(), shaders, faceShader);
    layout->shadingHash = hashShading(shaders, faceShader);
    const int groupCount = static_cast<int>(shaders.length());
    std::vector<MIntArray> facesOf(groupCount + 1);
    for (unsigned f = 0; f < faceShader.length(); ++f) {
        int g = faceShader[f];
        facesOf[(g >= 0 && g < groupCount) ? g : groupCount].append(static_cast<int>(f));
    }
    layout->hasUvs = mesh.numUVs() > 0;
    if (layout->hasUvs) {
        layout->uvSet = mesh.currentUVSetName();
        layout->uv1Set = uv1SetOf(mesh);
    }
    layout->colorSet = displayedColorSetOf(mesh);

    const unsigned faceCount = faceShader.length();
    for (int g = 0; g <= groupCount; ++g) {
        if (facesOf[g].length() == 0) continue;
        LuvGeometrySection section;
        if (g < groupCount) {
            section.shadingGroup = shaders[g];
            section.materialSlotId = slotIdOf(shaders[g]);
        }
        layout->sections.push_back(section);
        layout->sectionFaces.emplace_back(&facesOf[g][0], &facesOf[g][0] + facesOf[g].length());
        layout->wholeMesh.push_back(facesOf[g].length() == faceCount);
    }
    layout_ = layout;
    if (!extract()) return;
    layout->vertexCount = vertexCount_;
    layout->primitiveCounts = primitiveCounts_;
    uint32_t first = 0;
    for (size_t i = 0; i < layout->sections.size(); ++i) {
        layout->sections[i].firstIndex = first;
        layout->sections[i].indexCount = primitiveCounts_[i] * 3;
        first += primitiveCounts_[i] * 3;
    }
    ok_ = true;
}

LuvGeometry::LuvGeometry(const MDagPath& shape, std::shared_ptr<const LuvGeometryLayout> layout)
    : shape_(shape), layout_(std::move(layout)) {
    if (!layout_ || layout_->sections.empty() || layout_->primitiveCounts.size() != layout_->sections.size()) {
        fail("no layout");
        return;
    }
    if (!extract()) return;
    if (vertexCount_ != layout_->vertexCount || primitiveCounts_ != layout_->primitiveCounts) {
        fail("the mesh no longer has this layout");
        return;
    }
    ok_ = true;
}

bool LuvGeometry::extract() {
    const LuvGeometryLayout& layout = *layout_;
    requirements_ = std::make_unique<MGeometryRequirements>();
    positionDesc_ = std::make_unique<MVertexBufferDescriptor>("", MGeometry::kPosition, MGeometry::kFloat, 3);
    normalDesc_ = std::make_unique<MVertexBufferDescriptor>("", MGeometry::kNormal, MGeometry::kFloat, 3);
    requirements_->addVertexRequirement(*positionDesc_);
    requirements_->addVertexRequirement(*normalDesc_);
    if (layout.hasUvs) {
        uvDesc_ = std::make_unique<MVertexBufferDescriptor>(layout.uvSet, MGeometry::kTexture, MGeometry::kFloat, 2);
        requirements_->addVertexRequirement(*uvDesc_);
        if (layout.uv1Set.length()) {
            uv1Desc_ =
                std::make_unique<MVertexBufferDescriptor>(layout.uv1Set, MGeometry::kTexture, MGeometry::kFloat, 2);
            requirements_->addVertexRequirement(*uv1Desc_);
        }
    }
    if (layout.colorSet.length()) {
        colorDesc_ = std::make_unique<MVertexBufferDescriptor>(layout.colorSet, MGeometry::kColor, MGeometry::kFloat, 4);
        requirements_->addVertexRequirement(*colorDesc_);
    }
    for (size_t i = 0; i < layout.sections.size(); ++i) {
        MObject component;  // null = the whole mesh
        if (!layout.wholeMesh[i]) {
            MFnSingleIndexedComponent fnComp;
            component = fnComp.create(MFn::kMeshPolygonComponent);
            const std::vector<int>& faces = layout.sectionFaces[i];
            MIntArray elements(faces.data(), static_cast<unsigned>(faces.size()));
            fnComp.addElements(elements);
        }
        indexDescs_.push_back(std::make_unique<MIndexBufferDescriptor>(MIndexBufferDescriptor::kTriangle, MString(),
                                                                         MGeometry::kTriangles, 0, component));
        requirements_->addIndexingRequirement(*indexDescs_.back());
    }

    MStatus status;
    extractor_ = std::make_unique<MGeometryExtractor>(*requirements_, shape_, kPolyGeom_Normal, &status);
    if (!status) return fail("geometry extraction failed");
    vertexCount_ = extractor_->vertexCount();
    indexCount_ = 0;
    for (size_t i = 0; i < layout.sections.size(); ++i) {
        const uint32_t triangles = extractor_->primitiveCount(*indexDescs_[i]);
        primitiveCounts_.push_back(triangles);
        indexCount_ += triangles * 3;
    }
    return true;
}

LuvGeometry::~LuvGeometry() = default;

bool LuvGeometry::fail(const MString& message) {
    ok_ = false;
    error_ = shape_.partialPathName() + ": " + message;
    return false;
}

void LuvGeometry::bounds(const MDagPath& shape, float outMin[3], float outMax[3]) {
    MFnDagNode node(shape);
    MBoundingBox box = node.boundingBox();
    MPoint lo = box.min(), hi = box.max();
    outMin[0] = float(lo.x), outMin[1] = float(lo.y), outMin[2] = float(lo.z);
    outMax[0] = float(hi.x), outMax[1] = float(hi.y), outMax[2] = float(hi.z);
}

bool LuvGeometry::writeIndices(uint32_t* dst) const {
    if (!ok_) return false;
    for (size_t i = 0; i < layout_->sections.size(); ++i) {
        const uint32_t triangles = primitiveCounts_[i];
        uint32_t* out = dst + layout_->sections[i].firstIndex;
        // The extractor may want a larger buffer than the triangles need.
        const unsigned minimum = MGeometryExtractor::minimumBufferSize(triangles, MGeometry::kTriangles);
        if (minimum <= triangles * 3) {
            if (!extractor_->populateIndexBuffer(out, triangles, *indexDescs_[i])) return false;
        } else {
            std::vector<uint32_t> scratch(minimum);
            if (!extractor_->populateIndexBuffer(scratch.data(), triangles, *indexDescs_[i])) return false;
            std::memcpy(out, scratch.data(), size_t(triangles) * 3 * sizeof(uint32_t));
        }
    }
    return true;
}

bool LuvGeometry::writeUv0(float* dst) const {
    if (!ok_) return false;
    if (!uvDesc_) {
        std::memset(dst, 0, size_t(vertexCount_) * 2 * sizeof(float));
        return true;
    }
    return extractor_->populateVertexBuffer(dst, vertexCount_, *uvDesc_) == MS::kSuccess;
}

bool LuvGeometry::writeUv1(float* dst) const {
    return ok_ && uv1Desc_ && extractor_->populateVertexBuffer(dst, vertexCount_, *uv1Desc_) == MS::kSuccess;
}

bool LuvGeometry::writeColors(float* dst) const {
    return ok_ && colorDesc_ && extractor_->populateVertexBuffer(dst, vertexCount_, *colorDesc_) == MS::kSuccess;
}

bool LuvGeometry::writePositions(float* dst) const {
    return ok_ && extractor_->populateVertexBuffer(dst, vertexCount_, *positionDesc_) == MS::kSuccess;
}

bool LuvGeometry::writeNormals(float* dst) const {
    return ok_ && extractor_->populateVertexBuffer(dst, vertexCount_, *normalDesc_) == MS::kSuccess;
}

uint64_t LuvGeometry::topologyHash(uint32_t vertexCount, const std::vector<LuvGeometrySection>& sections,
                                   const float* uv0, const float* uv1, const float* colors) {
    XXH64_state_t state;
    XXH64_reset(&state, 0);
    XXH64_update(&state, &vertexCount, sizeof(vertexCount));
    for (const LuvGeometrySection& s : sections) {
        XXH64_update(&state, &s.materialSlotId, sizeof(s.materialSlotId));
        XXH64_update(&state, &s.indexCount, sizeof(s.indexCount));
    }
    XXH64_update(&state, uv0, size_t(vertexCount) * 2 * sizeof(float));
    const uint8_t present = uint8_t((uv1 ? 1 : 0) | (colors ? 2 : 0));
    XXH64_update(&state, &present, 1);
    if (uv1) XXH64_update(&state, uv1, size_t(vertexCount) * 2 * sizeof(float));
    if (colors) XXH64_update(&state, colors, size_t(vertexCount) * 4 * sizeof(float));
    return XXH64_digest(&state);
}

uint64_t LuvGeometry::slotIdOf(const MObject& shadingGroup) {
    if (shadingGroup.isNull()) return 0;
    // A file referenced twice gives both copies of a node the same UUID, so
    // the namespace is part of the id: heroA:skin_SG and heroB:skin_SG are
    // two slots and may hold different UE materials.
    MFnDependencyNode fn(shadingGroup);
    unsigned char bytes[16];
    fn.uuid().get(bytes);
    uint64_t id = XXH64(bytes, sizeof(bytes), 0);
    const MString ns = fn.parentNamespace();
    if (ns.length()) {
        const char* text = ns.asUTF8();
        id = XXH64(text, std::strlen(text), id);
    }
    return id ? id : 1;  // 0 is reserved for "no shading group"
}

uint64_t LuvGeometry::hashBytes(const void* data, size_t bytes) { return XXH64(data, bytes, 0); }

// ---------------------------------------------------------------------------
// Point map
// ---------------------------------------------------------------------------

namespace {

constexpr uint32_t kNone = 0xFFFFFFFFu;

uint64_t uvHashOf(const MFnMesh& mesh, int uvs) {
    if (uvs <= 0) return 0;
#if MAYA_API_VERSION >= 20240000
    const float* uv = mesh.getRawUVs(nullptr);
    return uv ? XXH64(uv, size_t(uvs) * 2 * sizeof(float), 0) : 0;
#else
    // Older Maya has no direct view of the UV array: copied out, interleaved
    // like the direct view, so the hash is the same.
    MFloatArray u, v;
    if (mesh.getUVs(u, v) != MS::kSuccess || u.length() != unsigned(uvs) || v.length() != unsigned(uvs)) return 0;
    std::vector<float> uv(size_t(uvs) * 2);
    for (unsigned i = 0; i < unsigned(uvs); ++i) {
        uv[2 * size_t(i)] = u[i];
        uv[2 * size_t(i) + 1] = v[i];
    }
    return XXH64(uv.data(), uv.size() * sizeof(float), 0);
#endif
}

float twiceArea(const float* p, uint32_t a, uint32_t b, uint32_t c) {
    const float* pa = p + 3 * size_t(a);
    const float* pb = p + 3 * size_t(b);
    const float* pc = p + 3 * size_t(c);
    const float u[3] = {pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]};
    const float v[3] = {pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2]};
    const float x = u[1] * v[2] - u[2] * v[1], y = u[2] * v[0] - u[0] * v[2], z = u[0] * v[1] - u[1] * v[0];
    return std::sqrt(x * x + y * y + z * z);
}

// Rewrites the two triangles of quad `c` (corners in face order) for the
// current pose. A flat quad looks the same either way, so the split it has is
// kept; only a quad folded clearly more along the other diagonal is split
// again, along the diagonal that gives the smaller surface (the fold the
// corners actually make). The extractor writes a split along corners 1-3 as
// (0,1,3)(3,1,2) and one along corners 0-2 as (1,2,0)(0,2,3).
void resplitQuad(const float* positions, const uint32_t* c, uint32_t* t) {
    const bool along13 = t[0] == c[0] && t[1] == c[1] && t[2] == c[3];
    const float area02 = twiceArea(positions, c[0], c[1], c[2]) + twiceArea(positions, c[0], c[2], c[3]);
    const float area13 = twiceArea(positions, c[0], c[1], c[3]) + twiceArea(positions, c[1], c[2], c[3]);
    constexpr float kMargin = 1e-4f;  // relative; well above float noise on a flat quad
    if (along13 && area02 < area13 * (1.0f - kMargin)) {
        t[0] = c[1], t[1] = c[2], t[2] = c[0], t[3] = c[0], t[4] = c[2], t[5] = c[3];
    } else if (!along13 && area13 < area02 * (1.0f - kMargin)) {
        t[0] = c[0], t[1] = c[1], t[2] = c[3], t[3] = c[3], t[4] = c[1], t[5] = c[2];
    }
}

void readCounts(const MFnMesh& mesh, LuvPointMap& map, bool countNormals = true) {
    map.vertices = mesh.numVertices();
    map.polygons = mesh.numPolygons();
    map.faceVertices = mesh.numFaceVertices();
    if (countNormals) map.normals = mesh.numNormals();
    map.uvs = mesh.numUVs();
    map.uvHash = uvHashOf(mesh, map.uvs);
    map.extraHash = LuvGeometry::extraHashOf(mesh);
}

// Runs body(begin, end) over [0, count) in chunks on several threads; the
// items must be independent of each other.
template <typename Body>
void forChunks(size_t count, Body&& body) {
    constexpr size_t kChunk = 16384;
    std::vector<size_t> chunks((count + kChunk - 1) / kChunk);
    std::iota(chunks.begin(), chunks.end(), size_t(0));
    std::for_each(std::execution::par, chunks.begin(), chunks.end(),
                  [&](size_t c) { body(c * kChunk, std::min(count, (c + 1) * kChunk)); });
}

// Maya's normals by `rule` from the mesh's points: each face's normal
// (Newell's method, so non-planar faces get their mean plane), summed over the
// faces sharing a normal, unit length. `out` holds map.normals entries.
void computeNormals(const LuvPointMap& map, const float* points, LuvPointMap::NormalRule rule, float* out) {
    const size_t faces = map.faceStart.size() - 1;
    std::unique_ptr<float[]> faceNormals(new float[faces * 3]);
    forChunks(faces, [&](size_t begin, size_t end) {
        for (size_t f = begin; f < end; ++f) {
            double n[3] = {0, 0, 0};
            const uint32_t first = map.faceStart[f], last = map.faceStart[f + 1];
            for (uint32_t i = first; i < last; ++i) {
                const float* a = points + 3 * size_t(map.faceVertexIds[i]);
                const float* b = points + 3 * size_t(map.faceVertexIds[i + 1 < last ? i + 1 : first]);
                n[0] += double(a[1] - b[1]) * double(a[2] + b[2]);
                n[1] += double(a[2] - b[2]) * double(a[0] + b[0]);
                n[2] += double(a[0] - b[0]) * double(a[1] + b[1]);
            }
            if (rule == LuvPointMap::NormalRule::UnitFaceNormals) {
                const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (len > 0.0) n[0] /= len, n[1] /= len, n[2] /= len;
            }
            for (int k = 0; k < 3; ++k) faceNormals[3 * f + k] = float(n[k]);
        }
    });
    const size_t normals = map.normalStart.size() - 1;
    forChunks(normals, [&](size_t begin, size_t end) {
        for (size_t id = begin; id < end; ++id) {
            double n[3] = {0, 0, 0};
            for (uint32_t i = map.normalStart[id]; i < map.normalStart[id + 1]; ++i)
                for (int k = 0; k < 3; ++k) n[k] += faceNormals[3 * size_t(map.normalFaces[i]) + k];
            const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (int k = 0; k < 3; ++k) out[3 * id + k] = len > 0.0 ? float(n[k] / len) : 0.0f;
        }
    });
}

// Fills the face and normal tables of `map` and picks the rule that gives
// Maya's normals for the current pose, if any does.
void chooseNormalRule(const MFnMesh& mesh, const MIntArray& counts, const MIntArray& ids, const MIntArray& normalIds,
                      const std::vector<uint32_t>& first, const float* points, const float* mayaNormals,
                      LuvPointMap& map) {
    const int normalCount = mesh.numNormals();
    if (normalCount <= 0) return;
    for (int id = 0; id < normalCount; ++id)
        if (mesh.isNormalLocked(id)) return;  // set by hand; only Maya knows them
    const unsigned polygons = counts.length();
    map.faceStart = first;
    map.faceVertexIds.resize(ids.length());
    for (unsigned i = 0; i < ids.length(); ++i) map.faceVertexIds[i] = uint32_t(ids[i]);
    // Faces per normal (a face counts once per corner that uses the normal).
    map.normalStart.assign(size_t(normalCount) + 1, 0);
    for (unsigned i = 0; i < normalIds.length(); ++i) {
        if (normalIds[i] < 0 || normalIds[i] >= normalCount) return;
        ++map.normalStart[size_t(normalIds[i]) + 1];
    }
    for (int id = 0; id < normalCount; ++id) map.normalStart[id + 1] += map.normalStart[id];
    map.normalFaces.resize(normalIds.length());
    std::vector<uint32_t> fill(map.normalStart.begin(), map.normalStart.end() - 1);
    for (unsigned f = 0; f < polygons; ++f)
        for (uint32_t i = first[f]; i < first[f + 1]; ++i) map.normalFaces[fill[size_t(normalIds[i])]++] = f;

    std::vector<float> rebuilt(size_t(normalCount) * 3);
    for (LuvPointMap::NormalRule rule : {LuvPointMap::NormalRule::AreaWeighted, LuvPointMap::NormalRule::UnitFaceNormals}) {
        computeNormals(map, points, rule, rebuilt.data());
        float worst = 0.0f;
        for (size_t i = 0; i < rebuilt.size(); ++i) worst = std::max(worst, std::fabs(rebuilt[i] - mayaNormals[i]));
        if (worst <= 1e-4f) {
            map.normalRule = rule;
            return;
        }
    }
    map.faceStart.clear(), map.faceVertexIds.clear(), map.normalStart.clear(), map.normalFaces.clear();
}

}  // namespace

bool LuvGeometry::buildPointMap(const uint32_t* indices, const float* positions, const float* normals,
                                LuvPointMap& out) const {
    out = LuvPointMap{};
    if (!ok_) return false;
    MStatus status;
    MFnMesh mesh(shape_, &status);
    if (!status) return false;
    const float* points = mesh.getRawPoints(&status);
    if (!status || !points) return false;
    const float* mayaNormals = mesh.getRawNormals(&status);
    if (!status || !mayaNormals) return false;
    MIntArray counts, ids, normalCounts, normalIds;
    if (!mesh.getVertices(counts, ids) || !mesh.getNormalIds(normalCounts, normalIds)) return false;
    const unsigned polygons = counts.length();
    std::vector<uint32_t> first(polygons + 1, 0);
    for (unsigned f = 0; f < polygons; ++f) first[f + 1] = first[f] + uint32_t(counts[f]);
    if (normalIds.length() != first[polygons] || ids.length() != first[polygons]) return false;

    LuvPointMap map;
    map.vertexIds.assign(vertexCount_, kNone);
    map.normalIds.assign(vertexCount_, kNone);
    const std::vector<LuvGeometrySection>& sections = layout_->sections;
    for (size_t s = 0; s < sections.size(); ++s) {
        const uint32_t* tri = indices + sections[s].firstIndex;
        const uint32_t* end = tri + sections[s].indexCount;
        // The extractor writes each face's triangles together, faces in order.
        for (int f : layout_->sectionFaces[s]) {
            const int n = counts[unsigned(f)];
            if (n < 3) continue;
            const uint32_t faceIndices = uint32_t(n - 2) * 3;
            if (tri + faceIndices > end) return false;
            uint32_t corner[4] = {kNone, kNone, kNone, kNone};
            for (uint32_t i = 0; i < faceIndices; ++i) {
                const uint32_t e = tri[i];
                if (e >= vertexCount_) return false;
                int found = -1;
                for (int k = 0; k < n; ++k) {
                    const int v = ids[first[f] + k];
                    if (std::memcmp(points + 3 * size_t(v), positions + 3 * size_t(e), 3 * sizeof(float)) != 0)
                        continue;
                    if (found >= 0 && ids[first[f] + found] != v) return false;  // two vertices in one spot
                    found = k;
                }
                if (found < 0) return false;
                const uint32_t v = uint32_t(ids[first[f] + found]), nid = uint32_t(normalIds[first[f] + found]);
                if (map.vertexIds[e] == kNone) {
                    map.vertexIds[e] = v;
                    map.normalIds[e] = nid;
                } else if (map.vertexIds[e] != v || map.normalIds[e] != nid) {
                    return false;
                }
                if (n == 4) corner[found] = e;
            }
            if (n == 4) {
                for (uint32_t c : corner)
                    if (c == kNone) return false;
                // Only a quad written in one of the extractor's two forms is
                // split again later; any other keeps its triangles.
                const uint32_t* c = corner;
                const bool along13 = tri[0] == c[0] && tri[1] == c[1] && tri[2] == c[3] && tri[3] == c[3] &&
                                     tri[4] == c[1] && tri[5] == c[2];
                const bool along02 = tri[0] == c[1] && tri[1] == c[2] && tri[2] == c[0] && tri[3] == c[0] &&
                                     tri[4] == c[2] && tri[5] == c[3];
                if (along13 || along02) {
                    map.quads.insert(map.quads.end(), corner, corner + 4);
                    map.quads.push_back(uint32_t(tri - indices));
                }
            }
            tri += faceIndices;
        }
        if (tri != end) return false;
    }
    float worstNormal = 0.0f;
    for (uint32_t e = 0; e < vertexCount_; ++e) {
        if (map.vertexIds[e] == kNone) return false;
        for (int a = 0; a < 3; ++a) {
            const float d = std::fabs(mayaNormals[3 * size_t(map.normalIds[e]) + a] - normals[3 * size_t(e) + a]);
            if (d > worstNormal) worstNormal = d;
        }
    }
    if (worstNormal > 1e-3f) return false;
    chooseNormalRule(mesh, counts, ids, normalIds, first, points, mayaNormals, map);
    readCounts(mesh, map);
    out = std::move(map);
    return true;
}

uint64_t LuvGeometry::shadingHash(const MDagPath& shape) {
    MStatus status;
    MFnMesh mesh(shape, &status);
    if (!status) return 0;
    MObjectArray shaders;
    MIntArray faceShader;
    mesh.getConnectedShaders(shape.instanceNumber(), shaders, faceShader);
    return hashShading(shaders, faceShader);
}

bool LuvGeometry::pointMapHolds(const MDagPath& shape, const LuvPointMap& map, bool countNormals) {
    if (!map.valid()) return false;
    MStatus status;
    MFnMesh mesh(shape, &status);
    if (!status) return false;
    LuvPointMap now;
    now.normals = map.normals;
    readCounts(mesh, now, countNormals);
    return now.vertices == map.vertices && now.polygons == map.polygons && now.faceVertices == map.faceVertices &&
           now.normals == map.normals && now.uvs == map.uvs && now.uvHash == map.uvHash &&
           now.extraHash == map.extraHash;
}

bool LuvGeometry::readPose(const MDagPath& shape, const LuvPointMap& map, float* positions, float* normals,
                           uint32_t* indices) {
    MStatus status;
    MFnMesh mesh(shape, &status);
    if (!status) return false;
    const float* points = mesh.getRawPoints(&status);
    if (!status || !points) return false;
    std::unique_ptr<float[]> rebuilt;
    const float* mayaNormals = nullptr;
    if (map.normalRule != LuvPointMap::NormalRule::Maya) {
        rebuilt.reset(new float[(map.normalStart.size() - 1) * 3]);
        computeNormals(map, points, map.normalRule, rebuilt.get());
        mayaNormals = rebuilt.get();
    } else {
        mayaNormals = mesh.getRawNormals(&status);
        if (!status || !mayaNormals) return false;
    }
    // Vertices, then quads, are independent of each other (a large mesh has
    // hundreds of thousands), so both passes run on several threads.
    forChunks(map.vertexIds.size(), [&](size_t begin, size_t end) {
        for (size_t e = begin; e < end; ++e) {
            std::memcpy(positions + 3 * e, points + 3 * size_t(map.vertexIds[e]), 3 * sizeof(float));
            std::memcpy(normals + 3 * e, mayaNormals + 3 * size_t(map.normalIds[e]), 3 * sizeof(float));
        }
    });
    forChunks(map.quads.size() / 5, [&](size_t begin, size_t end) {
        for (size_t q = begin * 5; q < end * 5; q += 5) resplitQuad(positions, &map.quads[q], indices + map.quads[q + 4]);
    });
    return true;
}

}  // namespace luv

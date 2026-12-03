// LuvSceneTracker - knows which Maya nodes UE needs to hear about and what
// changed since the last request that reached UE.
//
// Tracked set: every visible, non-intermediate mesh shape without
// luvMayaOnly, every visible directional, point, spot and area light
// without luvSendToUe off, every visible luvEngineActor and every visible
// gpuCache, one node per DAG path (instances are separate nodes), plus the
// ancestor transforms of those paths. Each node gets a u64 id that stays the
// same for the Maya session.
//
// Change sources:
//   - node added/removed, DAG parenting and scene open/new: the tracked set is
//     rebuilt on the next update() and compared with the previous one
//   - dirty-plug and attribute-changed callbacks on every mesh shape and its
//     ancestors (hidden ones too, so showing them again is noticed);
//     visibility, intermediate, luvMayaOnly and luvCollision changes rebuild
//     the set (a luvCollision change resends the mesh's NodeUpsert)
//   - a time-change callback, which marks the time-dependent set dirty
// The time-dependent set holds the nodes whose shape or world placement
// depends on time somewhere upstream (time1, a time-driven anim curve, an
// expression). With the parallel evaluator and Cached Playback, dirty
// callbacks do not reliably arrive during playback, so this set is what keeps
// animated meshes moving.
//
// Pending changes (upserts, removals, dirty transforms and geometry) stay
// until commit() is called, which the caller does only after a request
// carrying them was actually written. A skipped send loses nothing.
//
// Meshes: prepareMeshes() extracts every mesh that needs sending once per
// request; writeRecords() then writes MaterialSlot, MeshTopology and
// MeshFrame records from it (positions and normals go straight into the
// request). MeshTopology goes out when the topology hash differs from the
// last one UE received, on a full sync, and when UE asks for it.
//
// Lights: prepareMeshes() also reads every tracked light (they are few) and
// marks the ones whose values differ from what UE holds, so keyed lights,
// attribute edits and a new lightIntensityScale all reach UE without their
// own change tracking. Engine actors are read the same way (asset path and
// props), and an EngineActor record goes out when they differ. GPU caches
// send only their Alembic file (GpuCache record); UE reads the geometry at
// Maya's time itself.
#pragma once

#include <maya/MCallbackIdArray.h>
#include <maya/MDagMessage.h>
#include <maya/MDagPath.h>
#include <maya/MMessage.h>
#include <maya/MNodeMessage.h>
#include <maya/MObjectHandle.h>
#include <maya/MSelectionList.h>
#include <maya/MString.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "LuvEngineActorNode.h"
#include "LuvLevelActorNode.h"
#include "LuvGeometry.h"
#include "LuvLights.h"
#include "LuvMaterialAttrs.h"
#include "LuvNotSent.h"
#include "LuvProtocol.h"

namespace luv {

class LuvSceneTracker {
public:
    struct Node {
        uint64_t id = 0;
        uint64_t parentId = 0;  // 0 = root
        protocol::NodeKind kind = protocol::NodeKind::Transform;
        MDagPath path;
        int depth = 0;               // DAG path length
        int parentIndex = -1;        // parent's place in order_, -1 = root
        bool delivered = false;      // UE has heard of this node
        bool upsert = true;          // NodeUpsert pending
        bool transformDirty = true;  // own placement changed (descendants follow)
        bool geometryDirty = true;   // meshes only
        bool timeDependent = false;  // meshes: geometry; transforms: world matrix
        bool seen = false;           // scratch flag while rebuilding
        uint32_t flags = 0;          // NodeUpsert flags: luvCollision, luvLightingChannels
        // Meshes: what UE holds (set by commit()).
        bool topologySent = false;
        bool topologyRequested = false;  // UE asked for MeshTopology
        uint64_t sentTopologyHash = 0;
        uint64_t sentIndicesHash = 0;
        std::vector<uint64_t> slotIds;  // shading groups of the last extraction
        // Meshes: the point map of the last full extraction and the indices
        // last prepared through it. While the map holds, a new pose is read
        // through it instead of extracting again (LuvGeometry::readPose).
        LuvPointMap pointMap;
        std::vector<uint32_t> mapIndices;
        uint64_t mapTopologyHash = 0;     // topology hash of the extraction the map came from
        uint64_t mapFailedTopology = 0;   // topology hash whose map could not be built
        uint64_t mapShadingHash = 0;      // LuvGeometry::shadingHash of the extraction the map came from
        bool shadingChanged = false;      // a shading group connection changed
        bool edited = false;              // dirty without a time change since the last request
        // Meshes: the layout of the last full read, used to extract while only
        // the time changes (see prepareMeshes), and whether the last read
        // failed on a mesh with faces (it is tried again only after an edit).
        std::shared_ptr<const LuvGeometryLayout> layout;
        bool readFailed = false;
        // Lights: the values read by prepareMeshes() and what UE holds.
        LuvLightValues light, sentLight;
        bool lightSend = false;
        bool lightSent = false;
        // Engine actors: the values read by prepareMeshes() and what UE holds.
        LuvEngineActorValues actor, sentActor;
        bool actorSend = false;
        bool actorSent = false;
        // Level actors: the GUID and path read by prepareMeshes(), whether
        // the placement is keyed, and what UE holds.
        // They are read again only when the shape changes: a large level
        // lists thousands of these nodes.
        LuvLevelActorValues level, sentLevel;
        bool levelRead = false, levelValid = false;
        uint32_t levelFlags = 0, sentLevelFlags = 0;
        bool levelSend = false;
        bool levelSent = false;
        // GPU caches: the Alembic file and geometry path read by
        // prepareMeshes() and what UE holds.
        std::string cacheFile, cacheGeometry, sentCacheFile, sentCacheGeometry;
        bool cacheSend = false;
        bool cacheSent = false;
    };

    static LuvSceneTracker& get();

    // Registers callbacks and builds the tracked set; the next request is a
    // full sync. Calling start() again rebuilds everything.
    void start();
    void stop();
    bool active() const { return active_; }

    // The next request re-sends every node (connect, reconnect, -fullSync).
    // Also sends the scene's level again (luvSettings levelPath) with it.
    void requestFullSync() {
        fullSync_ = true;
        levelSent_.clear();
    }
    bool fullSyncPending() const { return fullSync_; }

    // Mesh frames delivered since the plugin loaded: read through a point map,
    // or extracted.
    unsigned long long meshFramesMapped() const { return meshFramesMapped_; }
    unsigned long long meshFramesFromLayout() const { return meshFramesFromLayout_; }
    unsigned long long meshFramesExtracted() const { return meshFramesExtracted_; }

    // Brings the tracked set and the dirty flags up to date. Call before
    // writing a request.
    void update();

    // Extracts the meshes the next request carries, reads the base colors
    // of the shading groups in use and reads the lights. Call after update(),
    // once per request.
    void prepareMeshes();

    // Writes the pending NodeUpsert, NodeRemove, Transform, MaterialSlot,
    // MeshTopology, MeshFrame, Light and EngineActor records, in that order. Changes nothing, so
    // a write that ran out of space can simply be repeated.
    void writeRecords(protocol::RecordWriter& w) const;

    // UE asked for the topology of this mesh (TopologyRequest event).
    void requestTopology(uint64_t id);

    // A Command record for the next request (written after the meshes).
    // A LoadLevel command makes the request after it a full sync (UE's
    // replicated scene goes away with the old level).
    void queueCommand(protocol::CommandKind kind, uint64_t targetId, const std::string& argument = {}) {
        commands_.push_back({kind, targetId, argument});
    }

    // Marks every pending change as delivered.
    void commit();

    // Called once per viewport draw. connected: a request will be written for
    // this draw (otherwise the debug recording clears the flags itself).
    void onDraw(bool connected);

    // Writes one line per tracked mesh on every draw to this file (empty
    // path: stop recording). Line format, space separated:
    //   frame shape geometryDirty transformDirty timeDependent timeChanged
    //   positionsHash positionsSum m00 .. m33 (world matrix, row-major)
    //   extractMicroseconds (building the extractor and reading positions)
    //   mapPositionsHash (the positions read through a point map built at an
    //   earlier recorded draw, read before the extractor runs so that it
    //   cannot have refreshed the mesh; 0 when there is no map yet)
    // A header line starting with '#' lists the time-dependent meshes.
    bool setRecordFile(const MString& path);
    bool recording() const { return record_ != nullptr; }

    // Names of the tracked meshes whose geometry or placement depends on time.
    std::vector<MString> timeDependentNames() const;


    // The id of the tracked mesh at this DAG path (as of the last update()),
    // or 0 when it is not streamed.
    uint64_t meshNodeId(const MDagPath& path) const;

    // The Maya name of a tracked node, its transform for a shape (empty for
    // an unknown id).
    MString nodeName(uint64_t id) const;
    // The luvLevelActor shape tracked as node `id`, invalid when none is.
    MDagPath levelActorShape(uint64_t id) const;

    // Visible mesh shapes kept in Maya with luvMayaOnly (as of the last update()).
    const MSelectionList& mayaOnlyShapes() const { return mayaOnly_; }

    // Streamed meshes that are selected themselves or through an ancestor.
    MSelectionList selectedStreamedShapes() const;

    // Visible scene items UE does not get (LuvNotSent), as of the last
    // update(). A Script Editor warning lists them when the tracker starts
    // and again when a category appears that was not there before.
    const std::vector<notSent::Item>& notSentItems() const { return notSent_; }
    const MString& notSentSummary() const { return notSentSummary_; }  // "NURBS 2, particles 1"

private:
    // The hash is kept from when the key is made: a handle's hash code
    // changes once its node is deleted, and the map must still find the key
    // to erase it.
    struct Key {
        Key(const MObjectHandle& handle, unsigned instanceNumber)
            : node(handle), instance(instanceNumber), hash(handle.hashCode()) {}
        MObjectHandle node;
        unsigned instance = 0;
        unsigned hash = 0;
        bool operator==(const Key& o) const { return instance == o.instance && node == o.node; }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const { return size_t(k.hash) * 31u + k.instance; }
    };
    struct CallbackTag {
        LuvSceneTracker* tracker;
        MObjectHandle node;
        bool isShape;
    };
    // One mesh of the next request, extracted by prepareMeshes().
    struct PreparedMesh {
        Node* node = nullptr;
        std::unique_ptr<LuvGeometry> geometry;
        bool sendTopology = false;
        bool sendIndices = false;
        uint64_t topologyHash = 0;
        uint64_t indicesHash = 0;
        std::vector<uint32_t> indices;
        std::vector<float> uv0;
        std::vector<float> uv1, colors;  // empty = not sent
        bool colorsOverwrite = false;  // the colors take the place of the material color
        std::vector<float> positions, normals;  // the frame stream
        uint32_t vertexCount = 0;
        bool throughMap = false;               // read through the node's point map, not extracted
        bool fromLayout = false;               // extracted with the node's layout, the mesh not asked
        std::unique_ptr<LuvPointMap> builtMap;  // a new point map from this extraction
        bool mapTried = false;                 // a map was attempted (builtMap empty = failed)
        float bboxMin[3] = {}, bboxMax[3] = {};
    };
    // A shading group used by a tracked mesh.
    struct Slot {
        MObjectHandle shadingGroup;
        bool delivered = false;
        bool send = false;  // set by prepareMeshes()
        bool watched = false;  // attribute-changed callback registered
        float sentColor[4] = {};
        float color[4] = {};  // read by prepareMeshes()
        LuvSlotMaterial sentMaterial;
        LuvSlotMaterial material;  // read by prepareMeshes()
    };

    LuvSceneTracker() = default;
    void clearCallbacks();
    void registerGlobalCallbacks();
    void rebuild();
    Node* ensureNode(const MDagPath& path, protocol::NodeKind kind, uint64_t parentId);
    // New NodeUpsert flags: the node goes out again when they changed.
    static void setFlags(Node& node, uint32_t flags) {
        if (node.flags == flags) return;
        node.flags = flags;
        node.upsert = true;
    }
    void watchNode(const MObject& node, bool isShape, std::unordered_set<unsigned>& watched);
    void computeTimeDependence();
    bool effectiveTransformDirty(const Node& node) const;
    void writeNodeRecords(protocol::RecordWriter& w) const;
    void writeMeshRecords(protocol::RecordWriter& w) const;
    void writeLightRecords(protocol::RecordWriter& w) const;
    void writeEngineActorRecords(protocol::RecordWriter& w) const;
    void writeLevelActorRecords(protocol::RecordWriter& w) const;
    void writeGpuCacheRecords(protocol::RecordWriter& w) const;
    void prepareLights();
    void prepareEngineActors();
    void prepareLevelActors();
    void prepareGpuCaches();
    void recordDraw();
    uint64_t recordThroughMap(const Node& mesh);
    void recordBuildMap(const Node& mesh, const LuvGeometry& geometry, const std::vector<float>& positions);
    void clearDirty();

    static void onTimeChanged(MTime& time, void* clientData);
    static void onNodeAddedOrRemoved(MObject& node, void* clientData);
    static void onDagChanged(MDagMessage::DagMessage msg, MDagPath& child, MDagPath& parent, void* clientData);
    static void onConnection(MPlug& src, MPlug& dst, bool made, void* clientData);
    static void onSceneReset(void* clientData);
    static void onNameChanged(MObject& node, const MString& previousName, void* clientData);
    static void onDirtyPlug(MObject& node, MPlug& plug, void* clientData);
    static void onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug& other, void* clientData);
    static bool isStructuralPlug(const MPlug& plug);
    // The evaluators that change how meshes are read: deformers on the GPU
    // (points read from the CPU mesh would be stale) and cached playback.
    static constexpr unsigned kGpuDeformers = 1, kCachedPlayback = 2;
    static unsigned enabledEvaluators();
    static bool readThroughMap(Node& n, PreparedMesh& p);
    static bool readWithLayout(Node& n, PreparedMesh& p);
    static void onSlotAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug& other, void* clientData);
    void clearSlots();

    bool active_ = false;
    bool fullSync_ = true;
    bool structureDirty_ = true;
    bool slotIdsStale_ = false;  // a shading group moved to another namespace: its slot id changed
    bool timeDependenceDirty_ = true;
    bool timeChanged_ = false;
    bool timeChangedThisDraw_ = false;
    double collectedTime_ = 0;  // Maya's time (s) when the changes were last collected
    uint64_t nextId_ = 1;
    std::unordered_map<Key, std::unique_ptr<Node>, KeyHash> nodes_;
    // nodes_ parents first (by depth, then id), made again whenever the set
    // changes, so a request does not sort the whole scene.
    std::vector<Node*> order_;
    std::vector<std::pair<uint64_t, int>> removed_;  // id, depth
    std::vector<PreparedMesh> prepared_;
    std::unordered_map<uint64_t, Slot> slots_;  // slot id -> shading group
    MCallbackIdArray slotCallbacks_;
    struct QueuedCommand {
        protocol::CommandKind kind;
        uint64_t targetId;
        std::string argument;
    };
    std::vector<QueuedCommand> commands_;
    std::string levelSent_;  // the level UE was last asked to open
    bool sendLights_ = true; // luvSettings sendLights as of the last rebuild
    MSelectionList mayaOnly_;
    std::vector<notSent::Item> notSent_;
    MString notSentSummary_;
    std::vector<std::string> notSentWarned_;  // categories already named in a warning
    std::unordered_set<unsigned> dirtyShapes_, dirtyTransforms_;  // MObjectHandle hash codes
    std::unordered_set<unsigned> shadingChangedShapes_;            // MObjectHandle hash codes
    std::unordered_set<unsigned> editedShapes_;                    // dirty while no time change was pending
    unsigned long long meshFramesMapped_ = 0, meshFramesExtracted_ = 0, meshFramesFromLayout_ = 0;
    std::vector<std::unique_ptr<CallbackTag>> tags_;
    MCallbackIdArray globalCallbacks_, nodeCallbacks_;
    FILE* record_ = nullptr;
    struct RecordMap {
        LuvPointMap map;
        std::vector<uint32_t> indices;
    };
    std::unordered_map<uint64_t, RecordMap> recordMaps_;  // node id -> map of the debug recording
};

}  // namespace luv

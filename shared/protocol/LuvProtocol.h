// LuvProtocol.h - wire format shared by the Maya plugin and the UE plugin.
//
// Header-only and free of platform headers. Every struct here lives in shared
// memory, so the layouts are pinned with static_assert.
//
// Requires C++20 (std::atomic_ref).
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>

namespace luv::protocol {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---------------------------------------------------------------------------
// Versions and magics
// ---------------------------------------------------------------------------

// 2.0: every editor's kernel objects carry its process id, so several
// editors can run at once and Maya picks one; the control block names the
// editor's project. 2.1: render settings carry view options (motion blur,
// exposure, bloom and other post effects). 2.2: material lists. 2.3: mesh
// topologies may carry UV1 and colors, and a Texture parameter may name an
// image file on disk instead of a UE asset. 2.4: GPU cache nodes (an
// Alembic file UE reads itself, at Maya's time). 2.5: camera properties may
// carry the shutter angle that sets UE's motion blur amount. 2.6: UE's asset
// picker for levels, textures and Engine Actor assets. 2.7: node flags carry
// lighting channels. 2.8: level actors (actors of UE's open level that Maya
// moves through a stand-in node). 2.9: Maya's scene save saves the level
// actors Maya moved in UE. 2.10: no camera properties: UE takes depth of
// field and motion blur from its level; Maya's camera gives the view's
// position, rotation and projection only. 2.11: no view options: UE renders
// with its level's own effects and exposure. 2.12: the control block names
// the connected client application and its version (shown by UE); an empty
// name means Maya. 2.13: every client (also the same process connecting
// again, told by connectSerial) gets a response region of its own;
// shared GPU sets are claimed by Maya (gpuClaim), and UE closes the handles
// of sets Maya never claimed; UE asks for a full update when Maya's scene
// is gone from its world (FullSyncRequest). 2.14: OpenAssetPicker also picks
// a material for Maya (kAssetKindMaterial), answered with AssetPicked.
inline constexpr u16 kVersionMajor = 2;
inline constexpr u16 kVersionMinor = 14;

// Shared GPU texture pairs (1.6): frames in flight on UE's GPU, plus the ready
// slot and Maya's read slot, plus one to spare.
inline constexpr u32 kGpuTextures = 6;
inline constexpr u32 kMayaGpuClaims = 2;            // ControlBlock::mayaGpu, 2.13
inline constexpr u32 kGpuClaimRetired = 0x80000000u;  // ControlBlock::gpuClaim, 2.13

constexpr u32 fourCC(char a, char b, char c, char d) {
    return u32(u8(a)) | (u32(u8(b)) << 8) | (u32(u8(c)) << 16) | (u32(u8(d)) << 24);
}

inline constexpr u32 kControlMagic = fourCC('L', 'U', 'V', 'C');
inline constexpr u32 kRequestMagic = fourCC('L', 'U', 'V', 'Q');
inline constexpr u32 kResponseMagic = fourCC('L', 'U', 'V', 'S');

inline constexpr u32 kAlign = 8;

constexpr u32 alignUp(u32 v, u32 a = kAlign) { return (v + (a - 1)) & ~(a - 1); }

// ---------------------------------------------------------------------------
// Atomic access to plain fields in shared memory
// ---------------------------------------------------------------------------

template <class T>
inline T atomicLoad(const T& field) {
    return std::atomic_ref<T>(const_cast<T&>(field)).load(std::memory_order_acquire);
}
template <class T>
inline void atomicStore(T& field, T value) {
    std::atomic_ref<T>(field).store(value, std::memory_order_release);
}
template <class T>
inline T atomicExchange(T& field, T value) {
    return std::atomic_ref<T>(field).exchange(value, std::memory_order_acq_rel);
}
// Stores desired when the field holds expected; true when it did.
template <class T>
inline bool atomicCompareExchange(T& field, T expected, T desired) {
    return std::atomic_ref<T>(field).compare_exchange_strong(expected, desired, std::memory_order_acq_rel);
}
template <class T>
inline T atomicIncrement(T& field) {
    return std::atomic_ref<T>(field).fetch_add(1, std::memory_order_acq_rel) + 1;
}

// ---------------------------------------------------------------------------
// References inside a region (offsets from the region start, 0 = none)
// ---------------------------------------------------------------------------

struct StringRef {
    u32 offset;
    u32 byteLength;  // authoritative; a trailing NUL is written but not counted
};
static_assert(sizeof(StringRef) == 8);

struct ArrayRef {
    u32 offset;
    u32 count;  // element count; float arrays count scalars (positions: 3 per vertex)
};
static_assert(sizeof(ArrayRef) == 8);

// ---------------------------------------------------------------------------
// Control block (created by UE, 4096 bytes)
// ---------------------------------------------------------------------------

enum class SessionState : u32 { Idle = 0, Connected = 1, Closing = 2 };
enum class BusyReason : u32 { None = 0, ShaderCompile = 1, LevelLoad = 2, RenderWarmup = 3 };

struct ControlBlock {
    u32 magic;
    u16 versionMajor;
    u16 versionMinor;
    u32 uePid;
    u32 mayaPid;     // 0 = no client
    u32 state;       // SessionState
    u32 busyReason;  // BusyReason
    u64 heartbeat;   // bumped every 100 ms by UE
    u32 reqGen;      // written by Maya
    u32 reqBytes;
    u32 respGen;     // written by UE
    u32 respBytes;
    u64 lastConsumedSeq;
    // GPU image sharing (1.6). Maya's side, written on connect.
    u32 mayaGpu;          // 1 = Maya's viewport runs on Direct3D 11 and can open shared textures;
                          // kMayaGpuClaims (2.13) = it also claims each set it uses (gpuClaim)
    u32 pad0;
    u64 mayaAdapterLuid;  // LUID of the adapter of Maya's device
    u64 mayaRelease[kGpuTextures];  // Maya fence value signaled after Maya copied each texture pair
    // UE's side, filled before gpuGen is bumped. Handles are NT handles valid
    // in process gpuPid only.
    u32 gpuGen;           // bumped when UE rebuilds the shared set; 0 = no shared set
    u32 gpuPid;
    u32 gpuWidth;
    u32 gpuHeight;
    u64 colorHandle[kGpuTextures];  // BGRA8
    u64 depthHandle[kGpuTextures];  // R32F linear depth, cm
    u64 ueFenceHandle;    // UE signals it after writing a pair
    u64 mayaFenceHandle;  // Maya signals it after copying a pair
    // The editor's project (2.0), UTF-8, NUL-terminated, written by UE before
    // magic: shown to the user when choosing among editors.
    char projectName[64];   // e.g. "MyGame"
    char projectFile[512];  // full path of the .uproject file
    // The connected client application (2.12), UTF-8, NUL-terminated,
    // written by the client before it stores its process id; UE clears both
    // when the client leaves. Empty = Maya (clients before 2.12).
    char clientName[32];     // e.g. "Maya", "Blender"
    char clientVersion[32];  // e.g. "2026", "5.3.0"
    // Ownership of the current shared set's handles in Maya (2.13). Maya
    // claims set gpuGen by compare-exchanging the value it read for gpuGen;
    // UE, before it replaces or drops a set, exchanges in
    // kGpuClaimRetired | gen. A set Maya claimed is Maya's to close; UE
    // closes the handles of a set that was retired unclaimed.
    u32 gpuClaim;
    // Bumped by the client on every connect, before it stores its process id
    // (2.13): a client that leaves and connects again before UE noticed is
    // still a new client to UE.
    u32 connectSerial;
    u8 reserved[4096 - 248 - 576 - 64 - 8];
};
static_assert(sizeof(ControlBlock) == 4096);
static_assert(offsetof(ControlBlock, mayaGpu) == 56);
static_assert(offsetof(ControlBlock, gpuGen) == 120);
static_assert(offsetof(ControlBlock, mayaFenceHandle) == 240);
static_assert(offsetof(ControlBlock, projectName) == 248);
static_assert(offsetof(ControlBlock, projectFile) == 312);
static_assert(offsetof(ControlBlock, clientName) == 824);
static_assert(offsetof(ControlBlock, clientVersion) == 856);
static_assert(offsetof(ControlBlock, gpuClaim) == 888);
static_assert(offsetof(ControlBlock, heartbeat) == 24);
static_assert(offsetof(ControlBlock, reqGen) == 32);
static_assert(offsetof(ControlBlock, lastConsumedSeq) == 48);

// ---------------------------------------------------------------------------
// Request region (created by Maya)
// ---------------------------------------------------------------------------

enum RequestFlags : u32 {
    kRequestFullSync = 1u << 0,
    kRequestDeterministic = 1u << 1,
    kRequestPlayblast = 1u << 2,
};

struct RequestHeader {
    u32 magic;
    u32 totalBytes;  // header + all records
    u64 seq;         // starts at 1, strictly increasing
    u32 flags;       // RequestFlags
    u32 recordCount;
    u32 firstRecord;  // offset
    u32 pad0;
    u64 eventsHandled;  // number of the last UE event Maya has handled (0 = none)
    u8 reserved[24];
};
static_assert(sizeof(RequestHeader) == 64);
static_assert(offsetof(RequestHeader, seq) == 8);
static_assert(offsetof(RequestHeader, firstRecord) == 24);
static_assert(offsetof(RequestHeader, eventsHandled) == 32);

struct RecordHeader {
    u16 type;
    u16 flags;
    u32 size;  // includes this header, multiple of 8
};
static_assert(sizeof(RecordHeader) == 8);

enum class RecordType : u16 {
    View = 0x01,
    Time = 0x02,
    RenderSettings = 0x03,
    NodeUpsert = 0x10,
    NodeRemove = 0x11,
    Transform = 0x12,
    MeshTopology = 0x20,
    MeshFrame = 0x21,
    MaterialSlot = 0x30,
    Light = 0x40,
    // 0x41: camera properties up to 2.9 (focal length, depth of field,
    // shutter angle), no longer sent or read.
    EngineActor = 0x50,
    GpuCache = 0x51,  // 2.4
    LevelActor = 0x52,  // 2.8
    Command = 0x60,
    // UE -> Maya events (response region)
    TopologyRequest = 0x81,
    MaterialPicked = 0x82,
    UeCamera = 0x83,
    NodeError = 0x84,
    Log = 0x85,
    MaterialInfo = 0x86,  // 1.2
    MaterialList = 0x87,  // 2.2
    AssetPicked = 0x88,   // 2.6
    LevelActorInfo = 0x89,   // 2.8
    LevelActorMoved = 0x8A,  // 2.8
    LevelActorRemoved = 0x8B,   // 2.8
    LevelActorListDone = 0x8C,  // 2.8
    LevelActorPick = 0x8D,      // 2.8
    LevelActorPickDone = 0x8E,  // 2.8
    LevelActorsSaved = 0x8F,    // 2.9
    FullSyncRequest = 0x90,     // 2.13
};

enum class UpAxis : u32 { Y = 0, Z = 1 };

// Matrices are row-major with row vectors (p' = p * M), as Maya's MMatrix.
struct Matrix44d {
    double m[4][4];
};
static_assert(sizeof(Matrix44d) == 128);

struct ViewRecord {
    static constexpr RecordType kType = RecordType::View;
    RecordHeader header;
    u32 width;
    u32 height;
    Matrix44d cameraWorld;  // Maya camera world matrix
    Matrix44d projection;   // Maya projection matrix
    double nearClip;
    double farClip;
    u32 ortho;   // 0 or 1
    u32 upAxis;  // UpAxis
};
static_assert(sizeof(ViewRecord) == 296);

enum TimeFlags : u32 { kTimePlaying = 1u << 0, kTimeScrubbing = 1u << 1 };

struct TimeRecord {
    static constexpr RecordType kType = RecordType::Time;
    RecordHeader header;
    double seconds;
    double frame;
    double fps;
    u32 flags;  // TimeFlags
    u32 pad;
};
static_assert(sizeof(TimeRecord) == 40);

enum class OutputMode : u32 { Lit = 0, Unlit = 1, Normal = 2, Depth = 3 };
enum RenderFlags : u32 {
    kRenderFixedExposure = 1u << 0,
    kRenderCameraCut = 1u << 1,  // drop temporal history (first playblast frame, camera switch)
};

struct RenderSettingsRecord {
    static constexpr RecordType kType = RecordType::RenderSettings;
    RecordHeader header;
    float screenPercentage;
    u32 warmupCount;  // render warm-up: passes at the same time, only the last is read back
    u32 outputMode;   // OutputMode
    u32 flags;        // RenderFlags
    // 1.1
    u32 engineWarmupCount;  // world ticks at the first playblast frame before it is rendered
    // 2.1-2.10 view options (effects turned off, exposure). Senders write 0;
    // UE renders with the level's own effects and exposure.
    u32 unused[3];
};
static_assert(sizeof(RenderSettingsRecord) == 40);
inline constexpr u32 kRenderSettingsSize10 = 24;  // protocol 1.0 record, without engineWarmupCount

enum class NodeKind : u32 { Transform = 0, Mesh = 1, Camera = 2, Light = 3, EngineActor = 4, GpuCache = 5, LevelActor = 6 };

// 1.4; older senders write 0.
enum NodeFlags : u32 {
    kNodeCollision = 1u << 0,  // Mesh: UE builds collision from it
    // 2.7, meshes, GPU caches and lights: the kNodeLightingChannel bits name
    // the UE lighting channels the node is in. Without kNodeLightingChannels
    // UE's default applies (channel 0 only).
    kNodeLightingChannels = 1u << 1,
    kNodeLightingChannel0 = 1u << 2,
    kNodeLightingChannel1 = 1u << 3,
    kNodeLightingChannel2 = 1u << 4,
};

struct NodeUpsertRecord {
    static constexpr RecordType kType = RecordType::NodeUpsert;
    RecordHeader header;
    u64 id;
    u64 parentId;  // 0 = root
    u32 kind;      // NodeKind
    u32 flags;     // NodeFlags
    StringRef name;
    u8 mayaUuid[16];
};
static_assert(sizeof(NodeUpsertRecord) == 56);

struct NodeRemoveRecord {
    static constexpr RecordType kType = RecordType::NodeRemove;
    RecordHeader header;
    u64 id;
};
static_assert(sizeof(NodeRemoveRecord) == 16);

struct TransformRecord {
    static constexpr RecordType kType = RecordType::Transform;
    RecordHeader header;
    u64 id;
    Matrix44d world;
    u32 visible;
    u32 pad;
};
static_assert(sizeof(TransformRecord) == 152);

struct MeshSection {
    u64 materialSlotId;
    u32 firstIndex;
    u32 indexCount;
};
static_assert(sizeof(MeshSection) == 16);

struct MeshTopologyRecord {
    static constexpr RecordType kType = RecordType::MeshTopology;
    RecordHeader header;
    u64 id;
    u64 topologyHash;
    u32 vertexCount;
    u32 indexCount;
    ArrayRef sections;  // MeshSection
    ArrayRef indices;   // u32 x indexCount, Maya winding
    ArrayRef uv0;       // float x 2 per vertex
    ArrayRef uv1;       // float x 2 per vertex, optional
    ArrayRef colors;    // float x 4 per vertex, optional
    float bboxMin[3];
    float bboxMax[3];
};
static_assert(sizeof(MeshTopologyRecord) == 96);

enum MeshFrameFlags : u32 {
    kMeshFrameHasTangents = 1u << 0,
    kMeshFrameHasIndices = 1u << 1,
    // 2.3: the topology's colors take the place of the material's color
    // (Maya's material blend "overwrite") instead of multiplying it.
    kMeshFrameColorsOverwrite = 1u << 2,
};

// The vertex layout of a mesh stays fixed while its topology hash holds, but
// the way Maya splits a non-planar polygon into triangles can change with the
// pose. A frame whose triangles differ from the last ones sent carries the new
// index array; it has the same length and section ranges as the topology's.
struct MeshFrameRecord {
    static constexpr RecordType kType = RecordType::MeshFrame;
    RecordHeader header;
    u64 id;
    u64 topologyHash;
    u32 vertexCount;
    u32 flags;           // MeshFrameFlags
    ArrayRef positions;  // float x 3 per vertex
    ArrayRef normals;    // float x 3 per vertex
    ArrayRef tangents;   // float x 4 per vertex, only with kMeshFrameHasTangents
    ArrayRef indices;    // u32, Maya winding, only with kMeshFrameHasIndices
};
static_assert(sizeof(MeshFrameRecord) == 64);

enum class ParamKind : u32 { Scalar = 0, Vector = 1, Texture = 2, Switch = 3 };

// One named value. Scalar uses value[0]; Switch uses value[0] != 0;
// Texture uses text: a UE asset path, or (2.3) an absolute path of an image
// file on disk (a drive letter or a UNC path), which UE reads into a texture
// of its own. The default material of a slot with no material path takes
// these from Maya's shader: BaseColorTexture (Texture), BaseColorTextureSrgb
// (Scalar, 1 = the image holds sRGB-encoded values) and BaseColorUV (Vector:
// Maya's repeat U, repeat V, offset U, offset V of the texture).
struct NamedParam {
    StringRef name;
    u32 kind;  // ParamKind
    u32 pad;
    float value[4];
    StringRef text;
};
static_assert(sizeof(NamedParam) == 40);

struct MaterialSlotRecord {
    static constexpr RecordType kType = RecordType::MaterialSlot;
    RecordHeader header;
    u64 slotId;
    StringRef materialPath;  // empty = default material
    ArrayRef params;         // NamedParam
    float baseColor[4];
};
static_assert(sizeof(MaterialSlotRecord) == 48);

enum class LightType : u32 { Directional = 0, Point = 1, Spot = 2, Area = 3 };
enum LightFlags : u32 { kLightCastShadow = 1u << 0 };

struct LightRecord {
    static constexpr RecordType kType = RecordType::Light;
    RecordHeader header;
    u64 id;
    u32 type;   // LightType
    u32 flags;  // LightFlags
    float color[3];         // linear
    float intensity;        // already converted to UE units (lux for Directional, candela otherwise)
    float innerConeAngle;   // Spot: half angles from the axis, degrees
    float outerConeAngle;
    ArrayRef extensions;    // NamedParam: UE light properties set by name
    // 1.3
    float areaSize[2];      // Area: full width and height, cm
};
static_assert(sizeof(LightRecord) == 64);
inline constexpr u32 kLightSize12 = 56;  // protocol 1.0-1.2 record, without areaSize

struct EngineActorRecord {
    static constexpr RecordType kType = RecordType::EngineActor;
    RecordHeader header;
    u64 id;
    StringRef assetPath;
    ArrayRef props;  // NamedParam
};
static_assert(sizeof(EngineActorRecord) == 32);

// 2.4: the Alembic file of a GpuCache node (absolute path, UTF-8) and the
// cache's geometry path inside it ("|" or empty = everything). Sent when
// either changes. UE reads the file itself and shows, at the Time record's
// seconds, the file's sample at round(seconds * file frame rate), as one mesh
// in the node's local space (Maya values, like MeshFrame). A file UE cannot
// read is answered with a NodeError event.
struct GpuCacheRecord {
    static constexpr RecordType kType = RecordType::GpuCache;
    RecordHeader header;
    u64 id;
    StringRef filePath;
    StringRef geometryPath;
};
static_assert(sizeof(GpuCacheRecord) == 32);

// 2.8: a LevelActor node stands for an actor that is already in UE's open
// level, found by its actor GUID (32 hex digits, as FGuid::ToString()).
// The node's Transform record moves that actor in the level; UE groups the
// moves of one drag into one undo step. The actor stays where it is when the
// node goes away. actorPath (the actor's path name) is for messages only.
// An actor UE cannot move is answered with a NodeError event. While
// kLevelActorAnimated is set (the node's placement is keyed), UE leaves the
// actor where it is and says so with a NodeError event.
enum LevelActorFlags : u32 {
    kLevelActorAnimated = 1u << 0,
};

struct LevelActorRecord {
    static constexpr RecordType kType = RecordType::LevelActor;
    RecordHeader header;
    u64 id;
    StringRef actorGuid;
    StringRef actorPath;
    u32 flags;  // LevelActorFlags
    u32 pad;
};
static_assert(sizeof(LevelActorRecord) == 40);

// ListMaterials (2.2): argument = content folder to search (empty = /Game);
// UE answers with one MaterialList event.
// OpenAssetPicker (2.6): argument = what to pick (kAssetKindLevel,
// kAssetKindTexture, kAssetKindEngineActor or, 2.14, kAssetKindMaterial), targetId = Maya's pick id; UE
// answers with an AssetPicked event for that id once the user picks.
// ImportSelectedActors (2.8): targetId = Maya's pick id; UE answers with one
// LevelActorInfo event per actor selected in its editor (a Log warning when
// none is).
// The level list (2.8): with every full sync (kRequestFullSync) UE sends one
// LevelActorInfo event (pickId 0) per actor listed in its outliner, over one
// or more responses, then one LevelActorListDone; afterwards it tells actors
// added (LevelActorInfo), renamed or moved to another folder (LevelActorInfo
// again) and deleted (LevelActorRemoved) on its own.
// PickLevelActors (2.8): targetId = Maya's pick id, argument = "x0 y0 x1 y1 s":
// the rectangle in the request's view, 0..1 from the top-left corner, and s = 1
// for a single click (only the actor under the rectangle's centre). UE answers
// in the response to that request with one LevelActorPick event per level actor
// seen in the rectangle, then one LevelActorPickDone.
enum class CommandKind : u32 {
    BakeToStaticMesh = 0,
    LoadLevel = 1,
    PullUeCamera = 2,
    OpenMaterialPicker = 3,
    ListMaterials = 4,
    OpenAssetPicker = 5,
    ImportSelectedActors = 6,
    PickLevelActors = 7,
    SaveLevelActors = 8,  // 2.9
};
inline constexpr std::string_view kAssetKindLevel = "level";              // UWorld
inline constexpr std::string_view kAssetKindTexture = "texture";          // UTexture
inline constexpr std::string_view kAssetKindEngineActor = "engineActor";  // mesh, Niagara system, Blueprint
inline constexpr std::string_view kAssetKindMaterial = "material";        // UMaterialInterface (2.14)

struct CommandRecord {
    static constexpr RecordType kType = RecordType::Command;
    RecordHeader header;
    u32 command;  // CommandKind
    u32 pad;
    u64 targetId;  // node or slot id, 0 if unused
    StringRef argument;
};
static_assert(sizeof(CommandRecord) == 32);

// ---------------------------------------------------------------------------
// Response region (created by UE)
// ---------------------------------------------------------------------------

enum class ColorFormat : u32 { None = 0, BGRA8_sRGB = 1 };
enum class DepthFormat : u32 { None = 0, R32F_LinearCm = 1 };

inline constexpr u32 kSlotCount = 3;
inline constexpr u32 kSlotNewFrameBit = 0x80000000u;
inline constexpr u32 kSlotIndexMask = 0x3u;

// How long UE spent on the frame in a slot, in milliseconds (0 = not known).
struct SlotTiming {
    float applyMs;     // applying the requests since the last rendered one (game thread)
    float renderMs;    // building and submitting the view (game thread)
    float readbackMs;  // from submit to publish: GPU work, readback wait and copy
    float copyMs;      // part of readbackMs: copying the read-back pixels into the slot
};
static_assert(sizeof(SlotTiming) == 16);

struct ResponseHeader {
    u32 magic;
    u32 uePid;
    u32 width;
    u32 height;
    u32 colorFormat;  // ColorFormat
    u32 depthFormat;  // DepthFormat
    u32 colorPitch;   // bytes per row
    u32 depthPitch;
    u32 slotOffset[kSlotCount];  // color plane; depth plane follows at + colorPitch * height
    u32 pad0;
    u64 slotSeq[kSlotCount];  // request seq rendered into each slot
    u32 readySlot;            // slot index | kSlotNewFrameBit
    // Event area: eventCount records starting at offset 0 of the area, which
    // begins at firstEvent. Offsets inside event records are relative to the
    // area. Events are numbered through the session; the first record in the
    // area has number firstEventNumber, the next one +1, and so on. UE keeps
    // them until a request's eventsHandled covers them all.
    u32 eventCount;
    u32 firstEvent;  // offset of the event area in the region
    u32 eventBytes;  // capacity of the event area
    u64 eventSeq;    // odd while UE rewrites the area, bumped to even after
    u64 firstEventNumber;
    SlotTiming slotTiming[kSlotCount];  // written with the slot, before it is published
    float slotGpuMs[kSlotCount];        // UE's last GPU frame time when the slot was published (0 = unknown)
    u32 pad1;
    // 1.6: when slotGpuValue is not 0, the slot's pixels are in shared texture
    // pair slotGpuPair (control block), complete once UE's fence reaches the
    // value; the slot's CPU planes are not written.
    u64 slotGpuValue[kSlotCount];
    u32 slotGpuPair[kSlotCount];
    u8 reserved[256 - 204];
};
static_assert(sizeof(ResponseHeader) == 256);
static_assert(offsetof(ResponseHeader, slotTiming) == 104);
static_assert(offsetof(ResponseHeader, slotSeq) == 48);
static_assert(offsetof(ResponseHeader, readySlot) == 72);
static_assert(offsetof(ResponseHeader, eventSeq) == 88);
static_assert(offsetof(ResponseHeader, firstEventNumber) == 96);
static_assert(offsetof(ResponseHeader, slotGpuMs) == 152);
static_assert(offsetof(ResponseHeader, slotGpuValue) == 168);

struct TopologyRequestEvent {
    static constexpr RecordType kType = RecordType::TopologyRequest;
    RecordHeader header;
    u64 id;
};
static_assert(sizeof(TopologyRequestEvent) == 16);

struct MaterialPickedEvent {
    static constexpr RecordType kType = RecordType::MaterialPicked;
    RecordHeader header;
    u64 slotId;
    StringRef materialPath;
};
static_assert(sizeof(MaterialPickedEvent) == 24);

struct UeCameraEvent {
    static constexpr RecordType kType = RecordType::UeCamera;
    RecordHeader header;
    Matrix44d cameraWorld;  // already in Maya's convention
    double horizontalFovRadians;
};
static_assert(sizeof(UeCameraEvent) == 144);

enum class MaterialLoad : u32 { Ok = 0, NotFound = 1, NotAMaterial = 2 };

// Sent by UE after it loaded a slot's material: the path it tried, how that
// went, and the material's parameters with their default values (empty
// unless the load worked). Added in 1.2; older readers skip it.
struct MaterialInfoEvent {
    static constexpr RecordType kType = RecordType::MaterialInfo;
    RecordHeader header;
    u64 slotId;
    u32 result;  // MaterialLoad
    u32 pad;
    StringRef materialPath;
    ArrayRef params;  // NamedParam
};
static_assert(sizeof(MaterialInfoEvent) == 40);

// UE's answer to Command(ListMaterials): the material and material instance
// assets under the folder asked for, as object paths (/Game/A/M_X.M_X), one
// per line. Added in 2.2; older readers skip it.
struct MaterialListEvent {
    static constexpr RecordType kType = RecordType::MaterialList;
    RecordHeader header;
    StringRef folder;  // as asked
    StringRef paths;   // '\n'-separated, no trailing newline
};
static_assert(sizeof(MaterialListEvent) == 24);

// UE's answer to Command(OpenAssetPicker): the asset the user chose, as an
// object path (/Game/Maps/L_Set.L_Set). Added in 2.6; older readers skip it.
struct AssetPickedEvent {
    static constexpr RecordType kType = RecordType::AssetPicked;
    RecordHeader header;
    u64 pickId;
    StringRef path;
};
static_assert(sizeof(AssetPickedEvent) == 24);

// UE's answer to Command(ImportSelectedActors), one per selected actor: its
// GUID, label (outliner name) and path name, its world matrix in Maya's
// convention, and the box around its components in the actor's own space,
// in Maya's axes (min > max when the actor has no bounds), and its outliner
// folder ("Lighting/Sky", empty at the top). pickId 0 = an entry of the level
// list (sent with each full sync). Added in 2.8.
struct LevelActorInfoEvent {
    static constexpr RecordType kType = RecordType::LevelActorInfo;
    RecordHeader header;
    u64 pickId;
    StringRef actorGuid;
    StringRef label;
    StringRef actorPath;
    Matrix44d world;
    double boundsMin[3];
    double boundsMax[3];
    StringRef folder;
};
static_assert(sizeof(LevelActorInfoEvent) == 224);

// A LevelActor node's actor was placed by UE rather than by Maya (moved in
// UE's editor, undone there, or found elsewhere than the node when it was
// bound): its world matrix in Maya's convention. Added in 2.8.
struct LevelActorMovedEvent {
    static constexpr RecordType kType = RecordType::LevelActorMoved;
    RecordHeader header;
    u64 id;
    Matrix44d world;
};
static_assert(sizeof(LevelActorMovedEvent) == 144);

// A listed level actor was deleted in UE (or its level unloaded). Added in 2.8.
struct LevelActorRemovedEvent {
    static constexpr RecordType kType = RecordType::LevelActorRemoved;
    RecordHeader header;
    StringRef actorGuid;
};
static_assert(sizeof(LevelActorRemovedEvent) == 16);

// The level list a full sync asked for is complete: `count`
// actors were listed; Maya drops list entries it did not hear about. Added in 2.8.
struct LevelActorListDoneEvent {
    static constexpr RecordType kType = RecordType::LevelActorListDone;
    RecordHeader header;
    u32 count;
    u32 reserved;
};
static_assert(sizeof(LevelActorListDoneEvent) == 16);

// One level actor seen in the rectangle of Command(PickLevelActors): its GUID
// and the point hit under the rectangle (Maya world space, cm). Added in 2.8.
struct LevelActorPickEvent {
    static constexpr RecordType kType = RecordType::LevelActorPick;
    RecordHeader header;
    u64 pickId;
    StringRef actorGuid;
    double hit[3];
};
static_assert(sizeof(LevelActorPickEvent) == 48);

// Command(PickLevelActors) is answered: `count` LevelActorPick events came
// before this one (0 = no level actor in the rectangle). Added in 2.8.
struct LevelActorPickDoneEvent {
    static constexpr RecordType kType = RecordType::LevelActorPickDone;
    RecordHeader header;
    u64 pickId;
    u32 count;
    u32 reserved;
};
static_assert(sizeof(LevelActorPickDoneEvent) == 24);

// Command(SaveLevelActors) asks UE to save the packages of the level actors
// Maya moved (an actor's own package in a level with one file per actor, the
// level's otherwise) that hold unsaved changes; targetId is Maya's number
// for the save. UE answers with this event: how many packages it saved and
// could not save, how long that took, the saved package names and the
// messages (why a package was not saved, other changes saved with it), each
// list one item per line. Actors not saved stay on UE's list for the next
// save. Added in 2.9.
struct LevelActorsSavedEvent {
    static constexpr RecordType kType = RecordType::LevelActorsSaved;
    RecordHeader header;
    u64 saveId;
    u32 saved;
    u32 failed;
    float elapsedMs;
    u32 reserved;
    StringRef packages;
    StringRef messages;
};
static_assert(sizeof(LevelActorsSavedEvent) == 48);

// UE lost the client's scene (another level was opened in the editor, or the
// root actor was deleted) and wants a full update. Added in 2.13.
struct FullSyncRequestEvent {
    static constexpr RecordType kType = RecordType::FullSyncRequest;
    RecordHeader header;
    u64 reserved;
};
static_assert(sizeof(FullSyncRequestEvent) == 16);

struct NodeErrorEvent {
    static constexpr RecordType kType = RecordType::NodeError;
    RecordHeader header;
    u64 id;
    u32 code;
    u32 pad;
    StringRef message;
};
static_assert(sizeof(NodeErrorEvent) == 32);

enum class LogLevel : u32 { Info = 0, Warning = 1, Error = 2 };

struct LogEvent {
    static constexpr RecordType kType = RecordType::Log;
    RecordHeader header;
    u32 level;  // LogLevel
    u32 pad;
    StringRef message;
};
static_assert(sizeof(LogEvent) == 24);

// Byte size of one image slot (color plane followed by depth plane).
constexpr u64 slotBytes(u64 colorPitch, u64 depthPitch, u64 height) {
    return (colorPitch * height + depthPitch * height + 255) & ~u64(255);
}

// ---------------------------------------------------------------------------
// RecordWriter: appends records into a fixed block of memory.
//
// Space runs out -> every later call returns null / empty refs, ok() turns
// false, and requiredBytes() tells how much the full write would have needed,
// so the caller can grow the region and write again.
// ---------------------------------------------------------------------------

class RecordWriter {
public:
    RecordWriter(void* base, u32 capacity, u32 startOffset)
        : base_(static_cast<std::byte*>(base)), capacity_(capacity), cursor_(alignUp(startOffset)) {
        if (cursor_ > capacity_) ok_ = false;
    }

    template <class T>
    T* begin() {
        static_assert(std::is_trivially_copyable_v<T>);
        static_assert(sizeof(T) % kAlign == 0);
        recordStart_ = cursor_;
        T* rec = static_cast<T*>(reserve(sizeof(T)));
        if (!rec) return nullptr;
        std::memset(rec, 0, sizeof(T));
        rec->header.type = static_cast<u16>(T::kType);
        return rec;
    }

    // Reserves an array inside the open record. Returns null on overflow or
    // for count 0 (out is then left empty).
    template <class E>
    E* reserveArray(u32 count, ArrayRef& out) {
        out = {};
        if (count == 0) return nullptr;
        padTo(alignof(E) < kAlign ? kAlign : u32(alignof(E)));
        u64 offset = cursor_;
        void* p = reserve(u64(sizeof(E)) * count);
        if (!p) return nullptr;
        out = {u32(offset), count};
        return static_cast<E*>(p);
    }

    template <class E>
    ArrayRef appendArray(const E* data, u32 count) {
        ArrayRef ref{};
        E* dst = reserveArray<E>(count, ref);
        if (dst) std::memcpy(dst, data, sizeof(E) * count);
        return ref;
    }

    // Writes the bytes plus a trailing NUL. An empty string gives {0, 0}.
    StringRef appendString(std::string_view s) {
        if (s.empty()) return {};
        u64 offset = cursor_;
        auto* p = static_cast<char*>(reserve(u64(s.size()) + 1));
        if (!p) return {};
        std::memcpy(p, s.data(), s.size());
        p[s.size()] = '\0';
        return {u32(offset), u32(s.size())};
    }

    // Closes the open record. rec is the pointer begin() returned (may be null).
    template <class T>
    void end(T* rec) {
        padTo(kAlign);
        if (rec && ok_) {
            rec->header.size = u32(cursor_ - recordStart_);
            ++recordCount_;
        }
    }

    bool ok() const { return ok_; }
    // Bytes written so far; after an overflow, the bytes the whole write needs.
    u32 used() const { return u32(cursor_); }
    u32 requiredBytes() const { return u32(cursor_); }
    u32 recordCount() const { return recordCount_; }
    std::byte* base() const { return base_; }

private:
    // Advances the cursor even on overflow so requiredBytes() stays accurate.
    void* reserve(u64 bytes) {
        u64 start = cursor_;
        cursor_ += bytes;
        if (!ok_ || cursor_ > capacity_) {
            ok_ = false;
            return nullptr;
        }
        return base_ + start;
    }

    void padTo(u32 a) {
        u64 aligned = (cursor_ + (a - 1)) & ~u64(a - 1);
        if (ok_ && aligned <= capacity_) std::memset(base_ + cursor_, 0, size_t(aligned - cursor_));
        if (aligned > capacity_) ok_ = false;
        cursor_ = aligned;
    }

    std::byte* base_;
    u64 capacity_;
    u64 cursor_;
    u64 recordStart_ = 0;
    u32 recordCount_ = 0;
    bool ok_ = true;
};

// Starts a request in a request region. Write records with the returned
// writer, then call finishRequest.
inline RecordWriter beginRequest(void* region, u32 capacity) {
    return RecordWriter(region, capacity, sizeof(RequestHeader));
}

// Fills the header. Returns false when the writer ran out of space.
// eventsHandled acknowledges the UE events the client has handled.
inline bool finishRequest(RecordWriter& w, u64 seq, u32 flags, u64 eventsHandled = 0) {
    if (!w.ok() || w.used() < sizeof(RequestHeader)) return false;
    auto* h = reinterpret_cast<RequestHeader*>(w.base());
    std::memset(h, 0, sizeof(RequestHeader));
    h->magic = kRequestMagic;
    h->totalBytes = w.used();
    h->seq = seq;
    h->flags = flags;
    h->recordCount = w.recordCount();
    h->firstRecord = sizeof(RequestHeader);
    h->eventsHandled = eventsHandled;
    return true;
}

// A NamedParam with its strings as views, for writing and reading lists.
struct Param {
    std::string_view name;
    ParamKind kind = ParamKind::Scalar;
    float value[4] = {};
    std::string_view text;
};

// Writes params as a NamedParam array (with its strings) inside the open
// record.
inline ArrayRef appendParams(RecordWriter& w, std::span<const Param> params) {
    ArrayRef ref{};
    NamedParam* dst = w.reserveArray<NamedParam>(u32(params.size()), ref);
    if (!dst) {
        // Out of space: still count the strings, so requiredBytes() covers them.
        for (const Param& p : params) {
            w.appendString(p.name);
            w.appendString(p.text);
        }
        return ref;
    }
    const u32 first = ref.offset;
    for (size_t i = 0; i < params.size(); ++i) {
        // Strings go after the array; the array stays where it was reserved.
        StringRef name = w.appendString(params[i].name);
        StringRef text = w.appendString(params[i].text);
        if (!w.ok()) continue;  // keep counting the rest for requiredBytes()
        auto* p = reinterpret_cast<NamedParam*>(w.base() + first) + i;
        std::memset(p, 0, sizeof(NamedParam));
        p->name = name;
        p->kind = u32(params[i].kind);
        std::memcpy(p->value, params[i].value, sizeof p->value);
        p->text = text;
    }
    return w.ok() ? ref : ArrayRef{};
}

// ---------------------------------------------------------------------------
// RecordReader: walks records in a block and resolves references, never
// reading past the block.
// ---------------------------------------------------------------------------

struct RecordView {
    RecordType type;
    u16 flags;
    u32 offset;  // from the block start
    u32 size;
    const std::byte* data;

    template <class T>
    const T* as() const {
        if (type != T::kType || size < sizeof(T)) return nullptr;
        return reinterpret_cast<const T*>(data);
    }
};

// Reads a RenderSettings record of any 1.x size into out; fields the sender's
// version did not have are 0. Returns false for another record type or a
// record shorter than the 1.0 layout.
inline bool readRenderSettings(const RecordView& rv, RenderSettingsRecord& out) {
    if (rv.type != RecordType::RenderSettings || rv.size < kRenderSettingsSize10) return false;
    out = RenderSettingsRecord{};
    std::memcpy(&out, rv.data, rv.size < sizeof(out) ? rv.size : sizeof(out));
    return true;
}

// Reads a Light record of any 1.x size into out; fields the sender's version
// did not have are 0. The record's fixed part ends where its extension list
// starts (the list and its strings are its only data), or at its end when
// the list is empty. Returns false for another record type, a fixed part
// shorter than the 1.0 layout or a list that starts outside the record.
inline bool readLight(const RecordView& rv, LightRecord& out) {
    if (rv.type != RecordType::Light || rv.size < kLightSize12) return false;
    ArrayRef ext;
    std::memcpy(&ext, rv.data + offsetof(LightRecord, extensions), sizeof ext);
    u64 fixed = rv.size;
    if (ext.count != 0) {
        if (ext.offset < u64(rv.offset) + kLightSize12 || ext.offset > u64(rv.offset) + rv.size) return false;
        fixed = ext.offset - rv.offset;
    }
    out = LightRecord{};
    std::memcpy(&out, rv.data, fixed < sizeof(out) ? size_t(fixed) : sizeof(out));
    return true;
}

class RecordReader {
public:
    // block/blockBytes: the whole region (offsets are relative to it).
    // first/count: where the records start and how many there are.
    RecordReader(const void* block, u32 blockBytes, u32 first, u32 count)
        : base_(static_cast<const std::byte*>(block)), bytes_(blockBytes), cursor_(first), remaining_(count) {}

    // Returns false at the end or on a malformed record (then error() is true).
    bool next(RecordView& out) {
        if (error_ || remaining_ == 0) return false;
        if (cursor_ % kAlign != 0 || u64(cursor_) + sizeof(RecordHeader) > bytes_) return fail();
        RecordHeader h;
        std::memcpy(&h, base_ + cursor_, sizeof h);
        if (h.size < sizeof(RecordHeader) || h.size % kAlign != 0 || u64(cursor_) + h.size > bytes_) return fail();
        out = {static_cast<RecordType>(h.type), h.flags, cursor_, h.size, base_ + cursor_};
        cursor_ += h.size;
        --remaining_;
        return true;
    }

    bool error() const { return error_; }

    template <class E>
    std::span<const E> array(ArrayRef ref) const {
        if (ref.count == 0) return {};
        u64 end = u64(ref.offset) + u64(ref.count) * sizeof(E);
        if (ref.offset == 0 || end > bytes_ || ref.offset % alignof(E) != 0) return {};
        return {reinterpret_cast<const E*>(base_ + ref.offset), ref.count};
    }

    // Returns false for a reference outside the block.
    bool string(StringRef ref, std::string_view& out) const {
        out = {};
        if (ref.byteLength == 0) return ref.offset == 0 || ref.offset < bytes_;
        if (ref.offset == 0 || u64(ref.offset) + ref.byteLength > bytes_) return false;
        out = {reinterpret_cast<const char*>(base_ + ref.offset), ref.byteLength};
        return true;
    }

private:
    bool fail() {
        error_ = true;
        return false;
    }

    const std::byte* base_;
    u32 bytes_;
    u32 cursor_;
    u32 remaining_;
    bool error_ = false;
};

// ---------------------------------------------------------------------------
// Mesh record checks, shared by every receiver. A record passes when each of
// its arrays lies inside the record itself, the counts agree with each other
// and every index points at a vertex.
// ---------------------------------------------------------------------------

template <class E>
inline bool arrayInRecord(const RecordReader& rd, const RecordView& rv, ArrayRef ref, u64 expectedCount) {
    if (ref.count != expectedCount) return false;
    if (expectedCount == 0) return true;
    const u64 begin = ref.offset, end = begin + u64(ref.count) * sizeof(E);
    if (begin < u64(rv.offset) + sizeof(RecordHeader) || end > u64(rv.offset) + rv.size) return false;
    return !rd.array<E>(ref).empty();
}

inline bool indicesBelow(std::span<const u32> indices, u32 vertexCount) {
    for (u32 i : indices)
        if (i >= vertexCount) return false;
    return true;
}

inline bool validMeshTopology(const RecordReader& rd, const RecordView& rv) {
    const auto* t = rv.as<MeshTopologyRecord>();
    if (!t || t->indexCount % 3 != 0 || t->sections.count == 0) return false;
    const u64 v = t->vertexCount;
    if (!arrayInRecord<u32>(rd, rv, t->indices, t->indexCount) ||
        !arrayInRecord<MeshSection>(rd, rv, t->sections, t->sections.count) ||
        !arrayInRecord<float>(rd, rv, t->uv0, v * 2) ||
        !arrayInRecord<float>(rd, rv, t->uv1, t->uv1.count ? v * 2 : 0) ||
        !arrayInRecord<float>(rd, rv, t->colors, t->colors.count ? v * 4 : 0))
        return false;
    for (const MeshSection& s : rd.array<MeshSection>(t->sections))
        if (s.firstIndex % 3 != 0 || s.indexCount % 3 != 0 || u64(s.firstIndex) + s.indexCount > t->indexCount)
            return false;
    return indicesBelow(rd.array<u32>(t->indices), t->vertexCount);
}

// topologyIndexCount: the index count of the topology the receiver holds for
// this mesh (a frame's own index array must have the same length).
inline bool validMeshFrame(const RecordReader& rd, const RecordView& rv, u32 topologyIndexCount) {
    const auto* f = rv.as<MeshFrameRecord>();
    if (!f) return false;
    const u64 v = f->vertexCount;
    const bool tangents = (f->flags & kMeshFrameHasTangents) != 0;
    const bool indices = (f->flags & kMeshFrameHasIndices) != 0;
    if (!arrayInRecord<float>(rd, rv, f->positions, v * 3) || !arrayInRecord<float>(rd, rv, f->normals, v * 3) ||
        !arrayInRecord<float>(rd, rv, f->tangents, tangents ? v * 4 : 0) ||
        !arrayInRecord<u32>(rd, rv, f->indices, indices ? topologyIndexCount : 0))
        return false;
    return !indices || indicesBelow(rd.array<u32>(f->indices), f->vertexCount);
}

// A string lies inside the record (or is empty).
inline bool stringInRecord(const RecordReader& rd, const RecordView& rv, StringRef ref) {
    if (ref.byteLength == 0) return true;
    const u64 begin = ref.offset, end = begin + ref.byteLength;
    std::string_view s;
    return begin >= u64(rv.offset) + sizeof(RecordHeader) && end <= u64(rv.offset) + rv.size && rd.string(ref, s);
}

// GpuCache (2.4): both strings inside the record, a file path given.
inline bool validGpuCache(const RecordReader& rd, const RecordView& rv) {
    const auto* r = rv.as<GpuCacheRecord>();
    return r && r->filePath.byteLength > 0 && stringInRecord(rd, rv, r->filePath) &&
           stringInRecord(rd, rv, r->geometryPath);
}

// Checks a record's NamedParam list (array and strings inside the record,
// known kinds, every name set), then calls each(const Param&) per entry.
// Returns false, without calling each, when a check fails.
template <class F>
inline bool readParams(const RecordReader& rd, const RecordView& rv, ArrayRef ref, F&& each) {
    if (!arrayInRecord<NamedParam>(rd, rv, ref, ref.count)) return false;
    std::span<const NamedParam> list = rd.array<NamedParam>(ref);
    for (const NamedParam& p : list)
        if (p.kind > u32(ParamKind::Switch) || p.name.byteLength == 0 || !stringInRecord(rd, rv, p.name) ||
            !stringInRecord(rd, rv, p.text))
            return false;
    for (const NamedParam& p : list) {
        Param out;
        rd.string(p.name, out.name);
        rd.string(p.text, out.text);
        out.kind = ParamKind(p.kind);
        std::memcpy(out.value, p.value, sizeof out.value);
        each(static_cast<const Param&>(out));
    }
    return true;
}

inline bool validLevelActor(const RecordReader& rd, const RecordView& rv) {
    const auto* r = rv.as<LevelActorRecord>();
    return r && r->actorGuid.byteLength == 32 && stringInRecord(rd, rv, r->actorGuid) &&
           stringInRecord(rd, rv, r->actorPath);
}

inline bool validLevelActorInfo(const RecordReader& rd, const RecordView& rv) {
    const auto* e = rv.as<LevelActorInfoEvent>();
    return e && e->actorGuid.byteLength == 32 && stringInRecord(rd, rv, e->actorGuid) &&
           stringInRecord(rd, rv, e->label) && stringInRecord(rd, rv, e->actorPath) &&
           stringInRecord(rd, rv, e->folder);
}

inline bool validLevelActorRemoved(const RecordReader& rd, const RecordView& rv) {
    const auto* e = rv.as<LevelActorRemovedEvent>();
    return e && e->actorGuid.byteLength == 32 && stringInRecord(rd, rv, e->actorGuid);
}

inline bool validLevelActorPick(const RecordReader& rd, const RecordView& rv) {
    const auto* e = rv.as<LevelActorPickEvent>();
    return e && e->actorGuid.byteLength == 32 && stringInRecord(rd, rv, e->actorGuid);
}

inline bool validLevelActorsSaved(const RecordReader& rd, const RecordView& rv) {
    const auto* e = rv.as<LevelActorsSavedEvent>();
    return e && stringInRecord(rd, rv, e->packages) && stringInRecord(rd, rv, e->messages);
}

inline bool validMaterialSlot(const RecordReader& rd, const RecordView& rv) {
    const auto* s = rv.as<MaterialSlotRecord>();
    return s && stringInRecord(rd, rv, s->materialPath) && readParams(rd, rv, s->params, [](const Param&) {});
}

inline bool validMaterialInfo(const RecordReader& rd, const RecordView& rv) {
    const auto* e = rv.as<MaterialInfoEvent>();
    return e && e->result <= u32(MaterialLoad::NotAMaterial) && stringInRecord(rd, rv, e->materialPath) &&
           readParams(rd, rv, e->params, [](const Param&) {});
}

inline bool validMaterialList(const RecordReader& rd, const RecordView& rv) {
    const auto* e = rv.as<MaterialListEvent>();
    return e && stringInRecord(rd, rv, e->folder) && stringInRecord(rd, rv, e->paths);
}

// A Light passes when its type is known, its numbers are finite (intensity
// and sizes not negative) and its extension list passes readParams.
inline bool validLight(const RecordReader& rd, const RecordView& rv) {
    LightRecord l;
    if (!readLight(rv, l) || l.type > u32(LightType::Area)) return false;
    const float values[] = {l.color[0], l.color[1], l.color[2], l.intensity, l.innerConeAngle, l.outerConeAngle,
                            l.areaSize[0], l.areaSize[1]};
    for (float v : values)
        if (!std::isfinite(v)) return false;
    if (l.intensity < 0.0f || l.areaSize[0] < 0.0f || l.areaSize[1] < 0.0f) return false;
    return readParams(rd, rv, l.extensions, [](const Param&) {});
}

// Validates a request header against the bytes actually available and
// returns a reader for its records. valid is false on a bad header.
inline RecordReader readRequest(const void* block, u32 availableBytes, const RequestHeader*& header, bool& valid) {
    header = nullptr;
    valid = false;
    if (availableBytes < sizeof(RequestHeader)) return RecordReader(block, 0, 0, 0);
    header = static_cast<const RequestHeader*>(block);
    if (header->magic != kRequestMagic || header->totalBytes < sizeof(RequestHeader) ||
        header->totalBytes > availableBytes || header->firstRecord < sizeof(RequestHeader)) {
        return RecordReader(block, 0, 0, 0);
    }
    valid = true;
    return RecordReader(block, header->totalBytes, header->firstRecord, header->recordCount);
}

}  // namespace luv::protocol

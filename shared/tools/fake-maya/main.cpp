// fake-maya: stands in for the Maya plugin while the UE side is developed.
//
// Sends View + Time + RenderSettings with a camera orbiting the origin.
//
// Options:
//   --suffix S                    kernel object name suffix (tests)
//   --mode interactive|deterministic   (default deterministic)
//   --frames N                    requests to send (default 100)
//   --width W --height H          view size (default 640 x 360)
//   --out DIR                     save color_<seq>.png and depth_<seq>.pfm
//   --check-fake                  verify the image content fake-ue draws
//   --check-time-color            verify fake-ue's --time-color image instead
//   --playblast                   deterministic requests also carry the Playblast
//                                 flag; the first one a camera cut
//   --no-stamps                   skip the seq stamps only fake-ue writes (real UE)
//   --warmup N                    render warm-up count in RenderSettings (default 1 for
//                                 deterministic requests, 0 for interactive ones)
//   --engine-warmup M             engine warm-up count in RenderSettings (default 0)
//   --frame-gap-ms N              deterministic: wait N ms after each frame before
//                                 sending the next (a heavy scene), default 0
//   --static-camera               keep the camera still (orbit angle 0.4 rad)
//   --connect-timeout-ms N        keep retrying the connection (default 5000)
//   --meshes                      also stream a rotating cube and a 32x32 plane
//                                 deformed by a sine wave, with a gray and a
//                                 red material slot
//   --topology-change-at N        re-tessellate the plane (24x24) at frame N
//   --hold-topology               at that frame, send the plane's frame before
//                                 its new topology (UE must ask for it)
//   --expect-topology-requests K  fail unless exactly K TopologyRequest events arrive
//   --materials SPEC              send MaterialSlot records with the first request:
//                                 slots separated by |, each <slot id>=<path> followed by
//                                 ;<name>=<value> parameters. A value is a switch
//                                 (true/false), a texture (starts with /), a vector
//                                 (comma-separated, up to 4) or a scalar
//   --pick SLOT                   send Command(OpenMaterialPicker, SLOT) with the first request
//   --expect-material-info        fail unless every sent slot comes back as MaterialInfo
//                                 with its path, and with its parameters when the load
//                                 worked (a path under /Missing/ must come back NotFound)
//   --expect-node-errors K        fail unless exactly K NodeError events arrive
//   --expect-picked PATH          fail unless MaterialPicked(SLOT of --pick, PATH) arrives
//   --lights SPEC                 send Light records with the first request: lights
//                                 separated by |, each <id>=<dir|point|spot|area>;<r,g,b>;
//                                 <intensity> followed by optional ;cone=<inner>,<outer>
//                                 ;area=<w>,<h> ;shadow and extension parameters
//                                 ;<name>=<value> (values as in --materials)
//
// UE events: TopologyRequest makes the next request carry that mesh's
// topology; an error Log event fails the run (exit 3). MaterialInfo,
// MaterialPicked and NodeError events are printed.
//
// Exit codes: 0 ok, 1 no connection, 2 UE went away, 3 bad frame, 4 UE not responding.
#include <chrono>
#include <cmath>
#include <map>
#include <string>
#include <set>
#include <thread>
#include <vector>

#include "LuvToolsCommon.h"
#include "LuvToolsSpecs.h"

using namespace luv;
using namespace luv::protocol;
using luv::tools::OwnedParam;
using luv::tools::parseParam;
using luv::tools::split;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kExitOk = 0, kExitNoConnection = 1, kExitDisconnected = 2, kExitBadFrame = 3, kExitTimeout = 4;

struct Options {
    std::wstring suffix;
    std::string clientName;     // --client-name: how UE shows this client (empty: as Maya)
    std::string clientVersion;  // --client-version
    bool deterministic = true;
    u32 frames = 100;
    u32 width = 640, height = 360;
    std::string outDir;
    bool checkFake = false;
    bool checkTimeColor = false;
    bool playblast = false;
    bool checkStamps = true;
    bool staticCamera = false;
    long long connectTimeoutMs = 5000;
    bool meshes = false;
    long long topologyChangeAt = 0;
    bool holdTopology = false;
    long long expectTopologyRequests = -1;
    long long warmup = -1;        // -1: 1 for deterministic requests, 0 otherwise
    long long engineWarmup = 0;
    long long frameGapMs = 0;
    std::string materials;
    u64 pickSlot = 0;
    bool expectMaterialInfo = false;
    long long expectNodeErrors = -1;
    std::string expectPicked;
    std::vector<tools::LightSpec> lights;
};

// ---------------------------------------------------------------------------
// Material slots from --materials, and what UE answered about them
// ---------------------------------------------------------------------------

struct SlotSpec {
    u64 slotId = 0;
    std::string path;
    std::vector<OwnedParam> params;
};

struct SlotAnswer {
    u32 result = 0;
    std::string path;
    std::vector<OwnedParam> params;
};

std::vector<SlotSpec> parseMaterials(const std::string& spec) {
    std::vector<SlotSpec> slots;
    if (spec.empty()) return slots;
    for (const std::string& slotText : split(spec, '|')) {
        std::vector<std::string> items = split(slotText, ';');
        SlotSpec s;
        const size_t eq = items[0].find('=');
        s.slotId = std::stoull(items[0].substr(0, eq));
        if (eq != std::string::npos) s.path = items[0].substr(eq + 1);
        for (size_t i = 1; i < items.size(); ++i) s.params.push_back(parseParam(items[i]));
        slots.push_back(std::move(s));
    }
    return slots;
}

void writeSpecSlot(RecordWriter& w, const SlotSpec& spec) {
    std::vector<Param> params = tools::paramViews(spec.params);
    auto* s = w.begin<MaterialSlotRecord>();
    if (s) {
        s->slotId = spec.slotId;
        s->materialPath = w.appendString(spec.path);
        s->params = appendParams(w, params);
        s->baseColor[0] = s->baseColor[1] = s->baseColor[2] = 0.5f, s->baseColor[3] = 1.0f;
    }
    w.end(s);
}

// ---------------------------------------------------------------------------
// Test meshes. Node ids: 1 cube transform, 2 cube shape, 3 plane transform,
// 4 plane shape. Maya-style data: Y-up, cm, counter-clockwise front faces.
// ---------------------------------------------------------------------------

constexpr u64 kCubeXform = 1, kCubeShape = 2, kPlaneXform = 3, kPlaneShape = 4;
constexpr u64 kSlotGray = 0x1001, kSlotRed = 0x1002;

struct MeshState {
    u32 planeGrid = 32;
    bool fullSyncDone = false;
    std::set<u64> topologyWanted;  // ids UE asked for
    long long topologyRequests = 0;
    bool errorLogged = false;
    std::vector<SlotSpec> slots;                 // from --materials
    std::map<u64, SlotAnswer> materialInfo;      // slot id -> last MaterialInfo
    std::map<u64, std::string> picked;           // slot id -> last MaterialPicked path
    long long nodeErrors = 0;
    bool badMaterialInfo = false;
};

u64 planeHash(u32 grid) { return 0x9E3779B97F4A7C15ull * grid + 0x51ull; }
constexpr u64 kCubeHash = 0xC0BEull;

Matrix44d identity() {
    Matrix44d m{};
    for (int i = 0; i < 4; ++i) m.m[i][i] = 1.0;
    return m;
}

void writeNode(RecordWriter& w, u64 id, u64 parent, NodeKind kind, const char* name) {
    auto* n = w.begin<NodeUpsertRecord>();
    if (n) {
        n->id = id;
        n->parentId = parent;
        n->kind = u32(kind);
        n->name = w.appendString(name);
        n->mayaUuid[0] = u8(id);
    }
    w.end(n);
}

void writeTransform(RecordWriter& w, u64 id, const Matrix44d& world) {
    auto* t = w.begin<TransformRecord>();
    if (t) {
        t->id = id;
        t->world = world;
        t->visible = 1;
    }
    w.end(t);
}

// A slot with UE's default material and a base color (linear).
void writeSlot(RecordWriter& w, u64 slotId, float r, float g, float b) {
    auto* s = w.begin<MaterialSlotRecord>();
    if (s) {
        s->slotId = slotId;
        s->baseColor[0] = r, s->baseColor[1] = g, s->baseColor[2] = b, s->baseColor[3] = 1.0f;
    }
    w.end(s);
}

// 100 cm cube centered at the origin, 24 vertices (hard edges), one section.
void writeCubeTopology(RecordWriter& w) {
    auto* t = w.begin<MeshTopologyRecord>();
    if (t) {
        t->id = kCubeShape;
        t->topologyHash = kCubeHash;
        t->vertexCount = 24;
        t->indexCount = 36;
        MeshSection s{kSlotGray, 0, 36};
        t->sections = w.appendArray(&s, 1);
        u32* idx = w.reserveArray<u32>(36, t->indices);
        if (idx)
            for (u32 f = 0; f < 6; ++f) {
                const u32 b = f * 4, tri[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
                for (u32 k = 0; k < 6; ++k) idx[f * 6 + k] = tri[k];
            }
        float* uv = w.reserveArray<float>(48, t->uv0);
        if (uv)
            for (u32 v = 0; v < 24; ++v) uv[v * 2] = float((v % 4) == 1 || (v % 4) == 2), uv[v * 2 + 1] = float((v % 4) >= 2);
        for (int a = 0; a < 3; ++a) t->bboxMin[a] = -50.0f, t->bboxMax[a] = 50.0f;
    }
    w.end(t);
}

void writeCubeFrame(RecordWriter& w) {
    // Face normal n, two tangent axes u and v (u x v = n), corners CCW.
    static const float faces[6][9] = {
        {1, 0, 0, 0, 1, 0, 0, 0, 1},  {-1, 0, 0, 0, 0, 1, 0, 1, 0}, {0, 1, 0, 0, 0, 1, 1, 0, 0},
        {0, -1, 0, 1, 0, 0, 0, 0, 1}, {0, 0, 1, 1, 0, 0, 0, 1, 0},  {0, 0, -1, 0, 1, 0, 1, 0, 0},
    };
    auto* f = w.begin<MeshFrameRecord>();
    if (f) {
        f->id = kCubeShape;
        f->topologyHash = kCubeHash;
        f->vertexCount = 24;
        float* p = w.reserveArray<float>(72, f->positions);
        float* n = w.reserveArray<float>(72, f->normals);
        if (p && n)
            for (u32 face = 0; face < 6; ++face) {
                const float* d = faces[face];
                const float corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
                for (u32 c = 0; c < 4; ++c) {
                    const u32 v = face * 4 + c;
                    for (int a = 0; a < 3; ++a) {
                        p[v * 3 + a] = 50.0f * (d[a] + corner[c][0] * d[3 + a] + corner[c][1] * d[6 + a]);
                        n[v * 3 + a] = d[a];
                    }
                }
            }
    }
    w.end(f);
}

// Plane of grid x grid quads, 400 cm wide, in the XZ plane facing +Y. The
// first half of the rows uses the gray slot, the rest the red one.
void writePlaneTopology(RecordWriter& w, u32 grid) {
    const u32 verts = (grid + 1) * (grid + 1), quads = grid * grid, indexCount = quads * 6;
    auto* t = w.begin<MeshTopologyRecord>();
    if (t) {
        t->id = kPlaneShape;
        t->topologyHash = planeHash(grid);
        t->vertexCount = verts;
        t->indexCount = indexCount;
        const u32 split = (grid / 2) * grid * 6;
        MeshSection s[2] = {{kSlotGray, 0, split}, {kSlotRed, split, indexCount - split}};
        t->sections = w.appendArray(s, 2);
        u32* idx = w.reserveArray<u32>(indexCount, t->indices);
        if (idx)
            for (u32 r = 0, k = 0; r < grid; ++r)
                for (u32 c = 0; c < grid; ++c) {
                    const u32 a = r * (grid + 1) + c, b = a + 1, d = a + grid + 1, e = d + 1;
                    const u32 tri[6] = {a, d, b, b, d, e};  // CCW seen from +Y
                    for (u32 q = 0; q < 6; ++q) idx[k++] = tri[q];
                }
        float* uv = w.reserveArray<float>(verts * 2, t->uv0);
        if (uv)
            for (u32 v = 0; v < verts; ++v) uv[v * 2] = float(v % (grid + 1)) / grid, uv[v * 2 + 1] = float(v / (grid + 1)) / grid;
        t->bboxMin[0] = t->bboxMin[2] = -200.0f, t->bboxMin[1] = -20.0f;
        t->bboxMax[0] = t->bboxMax[2] = 200.0f, t->bboxMax[1] = 20.0f;
    }
    w.end(t);
}

void writePlaneFrame(RecordWriter& w, u32 grid, u64 frame) {
    const u32 verts = (grid + 1) * (grid + 1);
    auto* f = w.begin<MeshFrameRecord>();
    if (f) {
        f->id = kPlaneShape;
        f->topologyHash = planeHash(grid);
        f->vertexCount = verts;
        float* p = w.reserveArray<float>(verts * 3, f->positions);
        float* n = w.reserveArray<float>(verts * 3, f->normals);
        if (p && n)
            for (u32 v = 0; v < verts; ++v) {
                const float x = -200.0f + 400.0f * float(v % (grid + 1)) / grid;
                const float z = -200.0f + 400.0f * float(v / (grid + 1)) / grid;
                const float phase = 0.03f * x + 0.15f * float(frame);
                p[v * 3] = x, p[v * 3 + 1] = 20.0f * std::sin(phase), p[v * 3 + 2] = z;
                const float slope = 20.0f * 0.03f * std::cos(phase), len = std::sqrt(1.0f + slope * slope);
                n[v * 3] = -slope / len, n[v * 3 + 1] = 1.0f / len, n[v * 3 + 2] = 0.0f;
            }
    }
    w.end(f);
}

void writeMeshRecords(RecordWriter& w, MeshState& m, const Options& o, u64 frame, bool fullSync) {
    const bool change = o.topologyChangeAt > 0 && frame == u64(o.topologyChangeAt);
    if (change) m.planeGrid = 24;
    if (fullSync) {
        writeNode(w, kCubeXform, 0, NodeKind::Transform, "cube");
        writeNode(w, kCubeShape, kCubeXform, NodeKind::Mesh, "cubeShape");
        writeNode(w, kPlaneXform, 0, NodeKind::Transform, "plane");
        writeNode(w, kPlaneShape, kPlaneXform, NodeKind::Mesh, "planeShape");
        writeTransform(w, kPlaneXform, identity());
        writeSlot(w, kSlotGray, 0.5f, 0.5f, 0.5f);
        writeSlot(w, kSlotRed, 0.8f, 0.05f, 0.05f);
    }
    // The cube spins about Y, 150 cm up (inside the static camera's view).
    Matrix44d cube = identity();
    const double a = 0.05 * double(frame);
    cube.m[0][0] = std::cos(a), cube.m[0][2] = -std::sin(a);
    cube.m[2][0] = std::sin(a), cube.m[2][2] = std::cos(a);
    cube.m[3][1] = 150.0;
    writeTransform(w, kCubeXform, cube);

    if (fullSync || m.topologyWanted.count(kCubeShape)) writeCubeTopology(w);
    if (fullSync || m.topologyWanted.count(kCubeShape)) writeCubeFrame(w);
    const bool planeTopology = fullSync || m.topologyWanted.count(kPlaneShape) || (change && !o.holdTopology);
    if (planeTopology) writePlaneTopology(w, m.planeGrid);
    writePlaneFrame(w, m.planeGrid, frame);
}

void handleEvents(ipc::ClientSession& c, MeshState& m) {
    c.readEvents([&](const RecordReader& rd, const RecordView& rv) {
        if (const auto* e = rv.as<TopologyRequestEvent>()) {
            m.topologyWanted.insert(e->id);
            ++m.topologyRequests;
        } else if (const auto* log = rv.as<LogEvent>()) {
            std::string_view text;
            rd.string(log->message, text);
            fprintf(stderr, "fake-maya: UE log: %.*s\n", int(text.size()), text.data());
            if (log->level == u32(LogLevel::Error)) m.errorLogged = true;
        } else if (const auto* info = rv.as<MaterialInfoEvent>()) {
            if (!validMaterialInfo(rd, rv)) {
                fprintf(stderr, "fake-maya: bad MaterialInfo for slot %llu\n", (unsigned long long)info->slotId);
                m.badMaterialInfo = true;
                return;
            }
            SlotAnswer a;
            a.result = info->result;
            std::string_view path;
            rd.string(info->materialPath, path);
            a.path = path;
            readParams(rd, rv, info->params, [&](const Param& p) { a.params.push_back(OwnedParam::from(p)); });
            printf("fake-maya: MaterialInfo slot %llu  result %u  '%s'  %zu params\n",
                   (unsigned long long)info->slotId, a.result, a.path.c_str(), a.params.size());
            m.materialInfo[info->slotId] = std::move(a);
        } else if (const auto* pick = rv.as<MaterialPickedEvent>()) {
            std::string_view path;
            rd.string(pick->materialPath, path);
            printf("fake-maya: MaterialPicked slot %llu  '%.*s'\n", (unsigned long long)pick->slotId, int(path.size()),
                   path.data());
            m.picked[pick->slotId] = std::string(path);
        } else if (const auto* err = rv.as<NodeErrorEvent>()) {
            std::string_view text;
            rd.string(err->message, text);
            printf("fake-maya: NodeError id %llu  code %u  %.*s\n", (unsigned long long)err->id, err->code,
                   int(text.size()), text.data());
            ++m.nodeErrors;
        }
    });
}

// Camera on a circle of radius 1000 cm around the origin at height 300 cm,
// looking at the origin (Maya Y-up, camera looks down its local -Z).
Matrix44d orbitCamera(double angle) {
    double ex = 1000.0 * std::sin(angle), ey = 300.0, ez = 1000.0 * std::cos(angle);
    double fx = -ex, fy = -ey, fz = -ez;  // forward
    double fl = std::sqrt(fx * fx + fy * fy + fz * fz);
    fx /= fl, fy /= fl, fz /= fl;
    // right = forward x up(0,1,0)
    double rx = -fz, ry = 0.0, rz = fx;
    double rl = std::sqrt(rx * rx + rz * rz);
    rx /= rl, rz /= rl;
    // up = right x forward
    double ux = ry * fz - rz * fy, uy = rz * fx - rx * fz, uz = rx * fy - ry * fx;
    Matrix44d m{};
    m.m[0][0] = rx, m.m[0][1] = ry, m.m[0][2] = rz;
    m.m[1][0] = ux, m.m[1][1] = uy, m.m[1][2] = uz;
    m.m[2][0] = -fx, m.m[2][1] = -fy, m.m[2][2] = -fz;  // camera +Z points away from the view
    m.m[3][0] = ex, m.m[3][1] = ey, m.m[3][2] = ez, m.m[3][3] = 1.0;
    return m;
}

// Symmetric perspective, 54.43 deg horizontal FOV (35 mm lens, 36 mm back),
// OpenGL-style clip space as Maya reports it.
Matrix44d perspective(u32 w, u32 h, double nearClip, double farClip) {
    double sx = 1.0 / std::tan(0.5 * 0.9500);
    double sy = sx * double(w) / double(h);
    Matrix44d p{};
    p.m[0][0] = sx;
    p.m[1][1] = sy;
    p.m[2][2] = -(farClip + nearClip) / (farClip - nearClip);
    p.m[2][3] = -1.0;
    p.m[3][2] = -2.0 * farClip * nearClip / (farClip - nearClip);
    return p;
}

bool writeRequest(ipc::ClientSession& c, const Options& o, u64 seq, u32 flags, MeshState& meshes) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        RecordWriter w = beginRequest(c.requestData(), c.requestCapacity());
        auto* v = w.begin<ViewRecord>();
        if (v) {
            v->width = o.width;
            v->height = o.height;
            v->cameraWorld = orbitCamera(o.staticCamera ? 0.4 : double(seq) * 0.02);
            v->nearClip = 0.1;
            v->farClip = 100000.0;
            v->projection = perspective(o.width, o.height, v->nearClip, v->farClip);
            v->upAxis = u32(UpAxis::Y);
        }
        w.end(v);
        auto* t = w.begin<TimeRecord>();
        if (t) {
            t->fps = 24.0;
            t->frame = double(seq);
            t->seconds = double(seq) / 24.0;
            t->flags = o.deterministic ? 0u : u32(kTimePlaying);
        }
        w.end(t);
        auto* r = w.begin<RenderSettingsRecord>();
        if (r) {
            r->screenPercentage = 100.0f;
            r->warmupCount = o.warmup >= 0 ? u32(o.warmup) : (o.deterministic ? 1u : 0u);
            r->engineWarmupCount = u32(o.engineWarmup);
            if (o.playblast && seq == 1) r->flags |= kRenderCameraCut;
        }
        w.end(r);
        if (o.meshes) writeMeshRecords(w, meshes, o, seq, (flags & kRequestFullSync) != 0);
        if (seq == 1) {
            for (const SlotSpec& spec : meshes.slots) writeSpecSlot(w, spec);
            for (const tools::LightSpec& light : o.lights) tools::writeLight(w, light);
            if (o.pickSlot) {
                if (u32 pid = c.serverPid()) AllowSetForegroundWindow(pid);
                auto* cmd = w.begin<CommandRecord>();
                if (cmd) {
                    cmd->command = u32(CommandKind::OpenMaterialPicker);
                    cmd->targetId = o.pickSlot;
                }
                w.end(cmd);
            }
        }
        if (finishRequest(w, seq, flags, c.eventsHandled())) {
            meshes.topologyWanted.clear();
            return true;
        }
        if (!c.growRequest(w.requiredBytes())) return false;
    }
    return false;
}

int meshVerdict(const MeshState& m, const Options& o) {
    if (m.errorLogged) return kExitBadFrame;
    if (o.expectTopologyRequests >= 0 && m.topologyRequests != o.expectTopologyRequests) {
        fprintf(stderr, "fake-maya: %lld TopologyRequest events, expected %lld\n", m.topologyRequests,
                o.expectTopologyRequests);
        return kExitBadFrame;
    }
    if (m.badMaterialInfo) return kExitBadFrame;
    if (o.expectMaterialInfo) {
        for (const SlotSpec& spec : m.slots) {
            auto it = m.materialInfo.find(spec.slotId);
            if (it == m.materialInfo.end()) {
                fprintf(stderr, "fake-maya: no MaterialInfo for slot %llu\n", (unsigned long long)spec.slotId);
                return kExitBadFrame;
            }
            const SlotAnswer& a = it->second;
            const bool missing = spec.path.rfind("/Missing/", 0) == 0;
            const u32 want = u32(missing ? MaterialLoad::NotFound : MaterialLoad::Ok);
            if (a.path != spec.path || a.result != want || (!missing && a.params != spec.params)) {
                fprintf(stderr, "fake-maya: MaterialInfo for slot %llu does not match what was sent\n",
                        (unsigned long long)spec.slotId);
                return kExitBadFrame;
            }
        }
    }
    if (o.expectNodeErrors >= 0 && m.nodeErrors != o.expectNodeErrors) {
        fprintf(stderr, "fake-maya: %lld NodeError events, expected %lld\n", m.nodeErrors, o.expectNodeErrors);
        return kExitBadFrame;
    }
    if (!o.expectPicked.empty()) {
        auto it = m.picked.find(o.pickSlot);
        if (it == m.picked.end() || it->second != o.expectPicked) {
            fprintf(stderr, "fake-maya: no MaterialPicked(%llu, %s)\n", (unsigned long long)o.pickSlot,
                    o.expectPicked.c_str());
            return kExitBadFrame;
        }
    }
    return kExitOk;
}

int checkFrame(const ipc::SlotView& s, const Options& o) {
    tools::Stamps st = tools::readStamps(s);
    if (o.checkStamps && (st.head != st.tail || st.head != s.seq)) {
        fprintf(stderr, "fake-maya: torn or mislabeled slot (seq %llu, stamps %llu / %llu)\n",
                (unsigned long long)s.seq, (unsigned long long)st.head, (unsigned long long)st.tail);
        return kExitBadFrame;
    }
    if (s.width != o.width || s.height != o.height) {
        fprintf(stderr, "fake-maya: size %ux%u, expected %ux%u\n", s.width, s.height, o.width, o.height);
        return kExitBadFrame;
    }
    if (o.checkTimeColor) {
        const u32 want = tools::timeColor(double(s.seq));  // fake-maya sends frame = seq
        const u32 xs[3] = {5, o.width / 2, o.width - 5};
        for (u32 x : xs) {
            if (tools::pixelColor(s, x, o.height / 2) != want) {
                fprintf(stderr, "fake-maya: frame %llu has the color of another frame\n", (unsigned long long)s.seq);
                return kExitBadFrame;
            }
        }
    } else if (o.checkFake) {
        const u32 xs[3] = {5, o.width / 2, o.width - 5};
        for (u32 x : xs) {
            u32 y = o.height / 2;
            if (tools::pixelColor(s, x, y) != tools::expectedColor(x, y) ||
                tools::pixelDepth(s, x, y) != tools::expectedDepth(x, y, s.width, s.height)) {
                fprintf(stderr, "fake-maya: unexpected pixel at (%u, %u)\n", x, y);
                return kExitBadFrame;
            }
        }
        if (!std::isinf(tools::pixelDepth(s, o.width / 2, 0))) {
            fprintf(stderr, "fake-maya: top band is not +inf\n");
            return kExitBadFrame;
        }
    }
    return kExitOk;
}

void saveFrame(const ipc::SlotView& s, const Options& o) {
    if (o.outDir.empty()) return;
    std::string base = o.outDir + "\\";
    std::string n = std::to_string(s.seq);
    tools::writePngBgra(base + "color_" + n + ".png", s.color, s.width, s.height, s.colorPitch);
    tools::writePfm(base + "depth_" + n + ".pfm", s.depth, s.width, s.height, s.depthPitch);
}

int runDeterministic(ipc::ClientSession& c, const Options& o) {
    MeshState meshes;
    meshes.slots = parseMaterials(o.materials);
    using Outcome = ipc::ClientSession::WaitOutcome;
    const auto stallLimit = std::chrono::seconds(2);
    const u32 base = kRequestDeterministic | (o.playblast ? u32(kRequestPlayblast) : 0u);
    auto verdict = [&](Outcome w, u64 seq) {
        if (w == Outcome::PeerDied) return kExitDisconnected;
        fprintf(stderr, "fake-maya: UE not responding at frame %llu\n", (unsigned long long)seq);
        return kExitTimeout;
    };
    for (u64 seq = 1; seq <= o.frames; ++seq) {
        if (seq > 1 && o.frameGapMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(o.frameGapMs));
        if (Outcome w = c.acquireSendWaiting(stallLimit); w != Outcome::Ok) return verdict(w, seq);
        if (!writeRequest(c, o, seq, base | (seq == 1 ? kRequestFullSync : 0u), meshes)) return kExitNoConnection;
        c.submit();
        ipc::SlotView s;
        if (Outcome w = c.waitForFrame(seq, s, stallLimit); w != Outcome::Ok) return verdict(w, seq);
        if (s.seq != seq) {
            fprintf(stderr, "fake-maya: frame %llu answered with seq %llu\n", (unsigned long long)seq,
                    (unsigned long long)s.seq);
            return kExitBadFrame;
        }
        if (int rc = checkFrame(s, o)) return rc;
        saveFrame(s, o);
        handleEvents(c, meshes);
    }
    if (int rc = meshVerdict(meshes, o)) return rc;
    printf("fake-maya: ok, %u deterministic frames\n", o.frames);
    return kExitOk;
}

int runInteractive(ipc::ClientSession& c, const Options& o) {
    u64 sent = 0, lastSeq = 0, received = 0;
    double maxSendMs = 0.0;
    MeshState meshes;
    meshes.slots = parseMaterials(o.materials);
    auto deadline = Clock::time_point::max();
    while (Clock::now() < deadline) {
        if (sent < o.frames) {
            auto t0 = Clock::now();
            if (c.tryAcquireSend(0)) {
                if (!writeRequest(c, o, sent + 1, sent == 0 ? kRequestFullSync : 0u, meshes)) return kExitNoConnection;
                c.submit();
                ++sent;
                if (sent == o.frames) deadline = Clock::now() + std::chrono::seconds(2);
            }
            maxSendMs = std::max(maxSendMs, std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        if (!c.connected() || c.serverDied()) return kExitDisconnected;
        handleEvents(c, meshes);

        ipc::SlotView s = c.acquireLatest();
        if (s && s.seq != lastSeq) {
            if (s.seq < lastSeq) {
                fprintf(stderr, "fake-maya: frame seq went backwards (%llu after %llu)\n", (unsigned long long)s.seq,
                        (unsigned long long)lastSeq);
                return kExitBadFrame;
            }
            if (int rc = checkFrame(s, o)) return rc;
            saveFrame(s, o);
            lastSeq = s.seq;
            ++received;
            if (lastSeq == o.frames) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));  // stands in for Maya drawing
    }
    printf("fake-maya: ok, sent %llu, received %llu distinct frames, max send %.2f ms\n", (unsigned long long)sent,
           (unsigned long long)received, maxSendMs);
    if (received == 0) return kExitTimeout;
    if (int rc = meshVerdict(meshes, o)) return rc;
    if (maxSendMs > 5.0) {
        fprintf(stderr, "fake-maya: a send blocked for %.2f ms\n", maxSendMs);
        return kExitBadFrame;
    }
    return kExitOk;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // Unbuffered, so a log file shows events while a long run is still going.
    setvbuf(stdout, nullptr, _IONBF, 0);
    tools::Args args(argc, argv);
    Options o;
    o.suffix = args.str(L"--suffix");
    o.clientName = tools::narrow(args.str(L"--client-name"));
    o.clientVersion = tools::narrow(args.str(L"--client-version"));
    o.deterministic = args.str(L"--mode", L"deterministic") != L"interactive";
    o.frames = u32(args.num(L"--frames", 100));
    o.width = u32(args.num(L"--width", 640));
    o.height = u32(args.num(L"--height", 360));
    o.outDir = tools::narrow(args.str(L"--out"));
    o.connectTimeoutMs = args.num(L"--connect-timeout-ms", 5000);
    o.topologyChangeAt = args.num(L"--topology-change-at", 0);
    o.expectTopologyRequests = args.num(L"--expect-topology-requests", -1);
    o.warmup = args.num(L"--warmup", -1);
    o.engineWarmup = args.num(L"--engine-warmup", 0);
    o.frameGapMs = args.num(L"--frame-gap-ms", 0);
    o.materials = tools::narrow(args.str(L"--materials"));
    o.pickSlot = u64(args.num(L"--pick", 0));
    o.expectNodeErrors = args.num(L"--expect-node-errors", -1);
    o.expectPicked = tools::narrow(args.str(L"--expect-picked"));
    o.lights = tools::parseLights(tools::narrow(args.str(L"--lights")));
    for (auto& a : args.items) {
        if (a == L"--meshes") o.meshes = true;
        if (a == L"--hold-topology") o.holdTopology = true;
        o.checkFake |= a == L"--check-fake";
        o.checkTimeColor |= a == L"--check-time-color";
        o.playblast |= a == L"--playblast";
        o.expectMaterialInfo |= a == L"--expect-material-info";
        if (a == L"--no-stamps") o.checkStamps = false;
        if (a == L"--static-camera") o.staticCamera = true;
    }
    if (!o.outDir.empty()) CreateDirectoryA(o.outDir.c_str(), nullptr);

    ipc::ClientSession client;
    client.setClientInfo(o.clientName, o.clientVersion);
    auto deadline = Clock::now() + std::chrono::milliseconds(o.connectTimeoutMs);
    ipc::ConnectResult cr;
    while ((cr = client.connect(o.suffix)) != ipc::ConnectResult::Ok) {
        if (cr == ipc::ConnectResult::VersionMismatch || cr == ipc::ConnectResult::AlreadyAttached ||
            Clock::now() >= deadline) {
            fprintf(stderr, "fake-maya: could not connect (code %d)\n", int(cr));
            return kExitNoConnection;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    int rc = o.deterministic ? runDeterministic(client, o) : runInteractive(client, o);
    if (rc == kExitDisconnected) fprintf(stderr, "fake-maya: UE went away\n");
    if (rc == kExitTimeout) fprintf(stderr, "fake-maya: UE not responding\n");
    return rc;
}

// fake-ue: stands in for the UE plugin while the Maya side is developed.
//
// Answers every request with a checkerboard color image and a depth image
// that rises from 100 cm (left) to 1000 cm (right), top 10 % of rows +inf.
//
// Options:
//   --suffix S      kernel object name suffix (tests)
//   --project NAME  project name shown to Maya when it lists the editors
//   --delay-ms N    extra render time per request
//   --busy N        on the first request, report "shader compile" and stall N s
//                   (the heartbeat keeps moving)
//   --busy-after K  stall at deterministic request K + 1 instead of the first
//                   request
//   --stall-after K after K deterministic requests, stop the heartbeat and
//                   stop answering (UE hung); the process stays alive
//                   (interactive requests do not count, so the draws before a
//                   playblast leave the count alone)
//   --time-color    fill the color image with tools::timeColor(Time.frame)
//   --quiet         no per-request log
//   --print-view    print the view record whenever the camera or size changes
//   --forget-topology-after N
//                   after the Nth request, forget every mesh topology once, so
//                   the next MeshFrame of each mesh asks for it again (tests)
//   --picked-path P answer Command(OpenMaterialPicker) with MaterialPicked(slot, P)
//                   and Command(OpenAssetPicker) with AssetPicked(id, P + "#" + kind)
//   --material-list L
//                   answer Command(ListMaterials) with MaterialList: L is a
//                   comma-separated list of object paths (default: the four
//                   /Game/LuvTests/Materials test materials); only those under
//                   the folder asked for are listed
//   --material-list-change-after N --material-list-changed L
//                   after the Nth request the list becomes L and is sent again
//                   for the folder last asked for, unasked, as UE does when
//                   materials are made, renamed or deleted there
//   --ue-camera M   answer Command(PullUeCamera) with UeCamera; M is 17
//                   comma-separated numbers: the camera world matrix (Maya
//                   convention, row by row) and the horizontal FOV in degrees
//   --level-actors SPEC
//                   the open level's actors, "GUID:label:x:y:z[:folder]"
//                   separated by ';' (Maya world position, cm; box +-50 cm;
//                   folder "A/B", empty at the top). A full sync lists them
//                   all (LevelActorInfo pick id 0, then
//                   LevelActorListDone). Command(PickLevelActors) is answered
//                   with the actors named by --pick-actors (all of them when
//                   that is not given; the first only for a single click),
//                   hit at the actor's position, then LevelActorPickDone.
//                   Every one is
//                   "selected": Command(ImportSelectedActors) is answered with
//                   a LevelActorInfo event for each. As UE, a LevelActor node
//                   is bound by GUID (unknown: NodeError), takes the actor's
//                   place when bound (LevelActorMoved, the node's Transform of
//                   that request is not applied), and afterwards moves the
//                   actor with its parent's Transform records unless the node
//                   is animated (NodeError). Each move is printed as
//                   "level actor GUID at x y z".
//   --move-level-actor K:GUID:x:y:z
//                   after the Kth request the actor is moved "in UE" and its
//                   bound nodes are told with LevelActorMoved
//   --pick-actors L labels (comma-separated) that a pick finds; "-" = none
//   --save-fails    Command(SaveLevelActors) is answered as if every package
//                   were read-only (otherwise each actor moved from Maya since
//                   the last save counts as one saved package
//                   "/Game/Fake/<GUID>"); prints "save N saved M failed K"
//   --level-change K:GUID[:label]
//                   after the Kth request the actor is renamed to label (a
//                   LevelActorInfo, pick id 0) or, with no label, deleted
//                   (LevelActorRemoved), as UE tells a listing Maya
//   --lose-scene-after K
//                   after the Kth request every mesh is forgotten, as when
//                   another level opens in UE: each later request is
//                   answered with a FullSyncRequest event until a full sync
//                   comes; prints "scene lost" and "full sync after the lost scene"
//   --expect-lights SPEC
//                   the lights (fake-maya's --lights format) a full sync must
//                   carry, and every later Light must match; a difference is
//                   answered with an error Log event
//
// Every Light is checked and printed (unless --quiet). Every MaterialSlot is answered with a MaterialInfo event that echoes its
// path and parameters as the material's parameters. A path under /Missing/
// stands for a material that does not exist: MaterialInfo says NotFound and
// a NodeError names the slot.
//
// Mesh records are checked as the UE plugin checks them. A MeshFrame whose
// topology hash is unknown is answered with a TopologyRequest event; a record
// that fails the checks is answered with an error Log event. Events are posted
// for requests without a view too (a small response region is made for them).
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <chrono>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "LuvToolsCommon.h"
#include "LuvToolsSpecs.h"

using namespace luv;
using namespace luv::protocol;
using Clock = std::chrono::steady_clock;

namespace {

// A MaterialSlot as received, kept until its MaterialInfo is posted.
struct SlotEcho {
    u64 slotId = 0;
    std::string path;
    std::vector<std::string> strings;  // owns the parameters' names and texts
    std::vector<Param> params;
};

SlotEcho copySlot(const RecordReader& rd, const RecordView& rv, const MaterialSlotRecord& rec) {
    SlotEcho e;
    e.slotId = rec.slotId;
    std::string_view path;
    rd.string(rec.materialPath, path);
    e.path = path;
    std::vector<Param> raw;
    readParams(rd, rv, rec.params, [&](const Param& p) { raw.push_back(p); });
    e.strings.reserve(raw.size() * 2);  // no reallocation: params point into it
    for (Param p : raw) {
        e.strings.emplace_back(p.name);
        p.name = e.strings.back();
        e.strings.emplace_back(p.text);
        p.text = e.strings.back();
        e.params.push_back(p);
    }
    return e;
}

bool isMissing(const std::string& path) { return path.rfind("/Missing/", 0) == 0; }

struct LevelActor {
    std::string guid, label, folder;
    double world[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

std::vector<std::string> splitOn(const std::string& text, char sep) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (size_t at; (at = text.find(sep, start)) != std::string::npos; start = at + 1)
        parts.push_back(text.substr(start, at - start));
    parts.push_back(text.substr(start));
    return parts;
}

// "GUID:label:x:y:z" -> actor; false when malformed.
bool parseLevelActor(const std::string& text, LevelActor& out) {
    const std::vector<std::string> parts = splitOn(text, ':');
    if ((parts.size() != 5 && parts.size() != 6) || parts[0].size() != 32) return false;
    out.guid = parts[0];
    out.label = parts[1];
    if (parts.size() == 6) out.folder = parts[5];
    for (int i = 0; i < 3; ++i) out.world[3][i] = std::atof(parts[2 + i].c_str());
    return true;
}

struct MeshEntry {
    u64 topologyHash = 0;
    u32 vertexCount = 0;
    u32 indexCount = 0;
};

// Applies the node and mesh records of one request. Returns the ids whose
// topology UE needs and the problems found.
void applyMeshRecords(RecordReader rd, bool fullSync, std::unordered_map<u64, MeshEntry>& meshes,
                      std::vector<u64>& wanted, std::vector<std::string>& problems, bool quiet) {
    if (fullSync) meshes.clear();
    RecordView rv;
    while (rd.next(rv)) {
        if (const auto* n = rv.as<NodeUpsertRecord>()) {
            if (n->kind == u32(NodeKind::Mesh)) meshes.try_emplace(n->id);
        } else if (const auto* r = rv.as<NodeRemoveRecord>()) {
            meshes.erase(r->id);
        } else if (const auto* t = rv.as<MeshTopologyRecord>()) {
            if (!validMeshTopology(rd, rv)) {
                problems.push_back("bad MeshTopology for id " + std::to_string(t->id));
                continue;
            }
            meshes[t->id] = {t->topologyHash, t->vertexCount, t->indexCount};
            if (!quiet) printf("  topology id %llu  %u vertices  %u indices\n", (unsigned long long)t->id, t->vertexCount, t->indexCount);
        } else if (const auto* f = rv.as<MeshFrameRecord>()) {
            auto it = meshes.find(f->id);
            if (it == meshes.end() || it->second.topologyHash != f->topologyHash ||
                it->second.vertexCount != f->vertexCount) {
                wanted.push_back(f->id);
                if (!quiet) printf("  frame id %llu dropped: topology unknown\n", (unsigned long long)f->id);
                continue;
            }
            if (!validMeshFrame(rd, rv, it->second.indexCount))
                problems.push_back("bad MeshFrame for id " + std::to_string(f->id));
        }
    }
    if (rd.error()) problems.push_back("malformed record list");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    tools::Args args(argc, argv);
    std::wstring suffix = args.str(L"--suffix");
    long long delayMs = args.num(L"--delay-ms", 0);
    long long busySeconds = args.num(L"--busy", 0);
    long long forgetAfter = args.num(L"--forget-topology-after", 0);
    long long loseSceneAfter = args.num(L"--lose-scene-after", 0);
    bool sceneLost = false;
    long long busyAfter = args.num(L"--busy-after", 0);
    long long stallAfter = args.num(L"--stall-after", 0);
    const std::string pickedPath = tools::narrow(args.str(L"--picked-path"));
    auto splitList = [](const std::string& all) {
        std::vector<std::string> items;
        size_t start = 0;
        while (start <= all.size()) {
            const size_t comma = all.find(',', start);
            const std::string item = all.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!item.empty()) items.push_back(item);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        return items;
    };
    std::vector<std::string> materialList;
    {
        std::string all = tools::narrow(args.str(L"--material-list"));
        if (all.empty())
            all = "/Game/LuvTests/Materials/M_LuvTestRed.M_LuvTestRed,/Game/LuvTests/Materials/M_LuvTestGreen.M_LuvTestGreen,"
                  "/Game/LuvTests/Materials/M_LuvTestBlue.M_LuvTestBlue,/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams";
        materialList = splitList(all);
    }
    const long long listChangeAfter = args.num(L"--material-list-change-after", 0);
    const std::vector<std::string> changedList = splitList(tools::narrow(args.str(L"--material-list-changed")));
    std::string lastListFolder;  // the folder Maya last asked for
    std::vector<double> ueCamera;
    {
        std::string text = tools::narrow(args.str(L"--ue-camera"));
        for (size_t pos = 0; !text.empty() && pos <= text.size();) {
            size_t comma = text.find(',', pos);
            if (comma == std::string::npos) comma = text.size();
            ueCamera.push_back(std::atof(text.substr(pos, comma - pos).c_str()));
            pos = comma + 1;
        }
        if (!ueCamera.empty() && ueCamera.size() != 17) {
            fprintf(stderr, "fake-ue: --ue-camera needs 17 numbers\n");
            return 2;
        }
    }
    std::vector<LevelActor> levelActors;
    {
        const std::string all = tools::narrow(args.str(L"--level-actors"));
        for (const std::string& item : all.empty() ? std::vector<std::string>{} : splitOn(all, ';')) {
            LevelActor a;
            if (!parseLevelActor(item, a)) {
                fprintf(stderr, "fake-ue: bad --level-actors item '%s'\n", item.c_str());
                return 2;
            }
            levelActors.push_back(a);
        }
    }
    long long moveAfter = 0;
    LevelActor moveTo;
    {
        const std::string text = tools::narrow(args.str(L"--move-level-actor"));
        if (!text.empty()) {
            const std::vector<std::string> parts = splitOn(text, ':');
            if (parts.size() != 5 ||
                !parseLevelActor(parts[1] + ":moved:" + parts[2] + ":" + parts[3] + ":" + parts[4], moveTo)) {
                fprintf(stderr, "fake-ue: --move-level-actor needs K:GUID:x:y:z\n");
                return 2;
            }
            moveAfter = std::atoll(parts[0].c_str());
        }
    }
    const std::string pickActors = tools::narrow(args.str(L"--pick-actors"));
    long long changeAfter = 0;
    std::string changeGuid, changeLabel;
    bool changeRemoves = false;
    {
        const std::string text = tools::narrow(args.str(L"--level-change"));
        if (!text.empty()) {
            const std::vector<std::string> parts = splitOn(text, ':');
            if (parts.size() < 2 || parts.size() > 3 || parts[1].size() != 32) {
                fprintf(stderr, "fake-ue: --level-change needs K:GUID[:label]\n");
                return 2;
            }
            changeAfter = std::atoll(parts[0].c_str());
            changeGuid = parts[1];
            changeRemoves = parts.size() == 2;
            if (!changeRemoves) changeLabel = parts[2];
        }
    }
    bool listing = false;  // Maya asked for the level list: changes are told
    const bool saveFails = std::find(args.items.begin(), args.items.end(), L"--save-fails") != args.items.end();
    std::vector<std::string> movedFromMaya;  // GUIDs, since the last save
    auto findActor = [&](const std::string& guid) -> LevelActor* {
        for (LevelActor& a : levelActors)
            if (a.guid == guid) return &a;
        return nullptr;
    };
    struct Bound {
        std::string guid;
        u64 parentId = 0;
        bool animated = false;
    };
    std::unordered_map<u64, Bound> bound;      // LevelActor node id -> actor
    std::unordered_map<u64, u64> nodeParents;  // every node's parent
    const std::wstring expectLightsText = args.str(L"--expect-lights");
    const std::vector<tools::LightSpec> expectLights = tools::parseLights(tools::narrow(expectLightsText));
    long long requestCount = 0;
    long long deterministicCount = 0;  // counted for --busy-after and --stall-after
    bool quiet = false, printView = false, timeColor = false;
    for (auto& a : args.items) {
        quiet |= a == L"--quiet";
        printView |= a == L"--print-view";
        timeColor |= a == L"--time-color";
    }
    std::atomic<bool> stalled{false};
    ViewRecord lastView{};
    std::unordered_map<u64, MeshEntry> meshes;

    ipc::ServerSession server;
    const std::string project = tools::narrow(args.str(L"--project"));
    if (!server.start(suffix, project.empty() ? "FakeUe" : project, "C:/fake-ue/" + project + ".uproject")) {
        fprintf(stderr, "fake-ue: could not create the session objects\n");
        return 1;
    }
    printf("fake-ue: waiting for Maya (pid %u)\n", ipc::currentPid());
    fflush(stdout);

    std::atomic<bool> running{true};
    std::thread heartbeat([&] {
        while (running) {
            if (!stalled) server.heartbeat();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });

    std::vector<std::byte> request;
    bool wasConnected = false;
    while (running) {
        ipc::WaitResult r = server.waitForRequest(200);
        if (r == ipc::WaitResult::PeerDied) {
            printf("fake-ue: Maya disconnected\n");
            fflush(stdout);
            wasConnected = false;
            bound.clear();
            continue;
        }
        if (r != ipc::WaitResult::Signaled) continue;
        if (stalled) continue;  // hung: requests are no longer taken
        auto start = Clock::now();
        if (!server.takeRequest(request)) {
            fprintf(stderr, "fake-ue: malformed request skipped\n");
            continue;
        }
        if (!wasConnected) {
            printf("fake-ue: Maya connected (pid %u)\n", server.clientPid());
            wasConnected = true;
        }

        const RequestHeader* h = nullptr;
        bool valid = false;
        RecordReader rd = readRequest(request.data(), u32(request.size()), h, valid);
        if (!valid) continue;
        const bool deterministic = (h->flags & kRequestDeterministic) != 0;
        if (deterministic && stallAfter > 0 && deterministicCount >= stallAfter) {
            printf("fake-ue: stalled after %lld deterministic requests\n", deterministicCount);
            fflush(stdout);
            stalled = true;
            continue;
        }
        if (deterministic) ++deterministicCount;
        u32 width = 0, height = 0;
        double mayaFrame = 0.0;
        std::vector<SlotEcho> slots;
        std::vector<u64> picks;
        std::vector<std::pair<u64, std::string>> assetPicks;  // (pick id, kind)
        std::vector<std::string> listFolders;  // one MaterialList answer each
        int cameraPulls = 0;
        std::vector<std::string> recordProblems;
        std::vector<tools::LightSpec> lights;
        std::vector<std::pair<u64, std::string>> missingCaches;  // GPU cache node, file
        std::vector<u64> actorImports;                         // ImportSelectedActors pick ids
        bool listAll = false;                                  // ListLevelActors
        std::vector<std::pair<u64, bool>> actorPicks;          // PickLevelActors id, single click
        std::vector<LevelActor> changedActors;                 // renamed: LevelActorInfo, pick id 0
        std::vector<std::string> removedActors;                // deleted: LevelActorRemoved
        std::vector<std::pair<u64, std::string>> nodeErrors;   // node, message
        std::vector<u64> movedNodes;                           // LevelActorMoved to send
        std::vector<u64> saves;                                // SaveLevelActors save ids
        std::unordered_map<u64, const TransformRecord*> transforms;
        RecordView rv;
        while (rd.next(rv)) {
            if (const auto* t = rv.as<TimeRecord>()) mayaFrame = t->frame;
            if (rv.type == RecordType::Light) {
                if (!validLight(rd, rv)) {
                    recordProblems.push_back("bad Light record");
                } else {
                    lights.push_back(tools::lightFromRecord(rd, rv));
                    if (!quiet) printf("  %s\n", tools::describeLight(lights.back()).c_str());
                }
            }
            if (const auto* m = rv.as<MaterialSlotRecord>()) {
                if (!validMaterialSlot(rd, rv)) {
                    recordProblems.push_back("bad MaterialSlot for slot " + std::to_string(m->slotId));
                } else {
                    slots.push_back(copySlot(rd, rv, *m));
                    if (!quiet) {
                        printf("  slot %llu  path '%s'  %zu params\n", (unsigned long long)m->slotId,
                               slots.back().path.c_str(), slots.back().params.size());
                        for (const Param& p : slots.back().params)
                            printf("    %.*s kind %u  %g %g %g %g  '%.*s'\n", int(p.name.size()), p.name.data(),
                                   u32(p.kind), p.value[0], p.value[1], p.value[2], p.value[3], int(p.text.size()),
                                   p.text.data());
                    }
                }
            }
            if (const auto* g = rv.as<GpuCacheRecord>()) {
                std::string_view file, geometry;
                if (!validGpuCache(rd, rv) || !rd.string(g->filePath, file) || !rd.string(g->geometryPath, geometry)) {
                    recordProblems.push_back("bad GpuCache for id " + std::to_string(g->id));
                } else {
                    if (!quiet)
                        printf("  gpu cache id %llu  file '%.*s'  geometry '%.*s'\n", (unsigned long long)g->id,
                               int(file.size()), file.data(), int(geometry.size()), geometry.data());
                    // As UE: a file it cannot open is answered with a node error.
                    if (!std::filesystem::exists(std::filesystem::path(std::u8string(file.begin(), file.end()))))
                        missingCaches.emplace_back(g->id, std::string(file));
                }
            }
            if (const auto* n = rv.as<NodeUpsertRecord>()) nodeParents[n->id] = n->parentId;
            if (const auto* t = rv.as<TransformRecord>()) transforms[t->id] = t;
            if (const auto* gone = rv.as<NodeRemoveRecord>()) bound.erase(gone->id);
            if (const auto* la = rv.as<LevelActorRecord>()) {
                std::string_view guid;
                if (!validLevelActor(rd, rv) || !rd.string(la->actorGuid, guid)) {
                    recordProblems.push_back("bad LevelActor for id " + std::to_string(la->id));
                } else if (!findActor(std::string(guid))) {
                    bound.erase(la->id);
                    nodeErrors.emplace_back(la->id, "no actor with GUID " + std::string(guid) + " in the open level");
                } else {
                    const bool first = !bound.count(la->id) || bound[la->id].guid != guid;
                    Bound& b = bound[la->id];
                    b.guid = guid;
                    b.parentId = nodeParents[la->id];
                    b.animated = (la->flags & kLevelActorAnimated) != 0;
                    if (b.animated)
                        nodeErrors.emplace_back(la->id, "the node's placement is keyed; the level actor is not moved");
                    if (first) movedNodes.push_back(la->id);  // the level's place wins when bound
                }
            }
            if (const auto* c = rv.as<CommandRecord>()) {
                if (c->command == u32(CommandKind::ImportSelectedActors)) actorImports.push_back(c->targetId);
                if (c->command == u32(CommandKind::SaveLevelActors)) saves.push_back(c->targetId);
                if (c->command == u32(CommandKind::PickLevelActors)) {
                    std::string_view rect;
                    if (stringInRecord(rd, rv, c->argument) && rd.string(c->argument, rect)) {
                        const std::vector<std::string> parts = splitOn(std::string(rect), ' ');
                        actorPicks.emplace_back(c->targetId, parts.size() == 5 && parts[4] == "1");
                        if (!quiet) printf("  pick %.*s\n", int(rect.size()), rect.data());
                    }
                }
                if (c->command == u32(CommandKind::OpenMaterialPicker)) picks.push_back(c->targetId);
                if (c->command == u32(CommandKind::OpenAssetPicker)) {
                    std::string_view kind;
                    if (stringInRecord(rd, rv, c->argument) && rd.string(c->argument, kind))
                        assetPicks.emplace_back(c->targetId, std::string(kind));
                }
                if (c->command == u32(CommandKind::PullUeCamera)) ++cameraPulls;
                if (c->command == u32(CommandKind::ListMaterials)) {
                    std::string_view folder;
                    if (stringInRecord(rd, rv, c->argument) && rd.string(c->argument, folder))
                        listFolders.emplace_back(folder.empty() ? std::string("/Game") : std::string(folder));
                }
            }
            if (const auto* v = rv.as<ViewRecord>()) {
                width = v->width;
                height = v->height;
                if (printView && std::memcmp(v, &lastView, sizeof lastView) != 0) {
                    lastView = *v;
                    printf("view seq %llu  %ux%u  near %g  far %g  ortho %u  up %u\n", (unsigned long long)h->seq,
                           v->width, v->height, v->nearClip, v->farClip, v->ortho, v->upAxis);
                    for (int i = 0; i < 4; ++i)
                        printf("  world [%10.4f %10.4f %10.4f %10.4f]   proj [%10.5f %10.5f %10.5f %10.5f]\n",
                               v->cameraWorld.m[i][0], v->cameraWorld.m[i][1], v->cameraWorld.m[i][2],
                               v->cameraWorld.m[i][3], v->projection.m[i][0], v->projection.m[i][1],
                               v->projection.m[i][2], v->projection.m[i][3]);
                    fflush(stdout);
                }
            }
        }
        // Moves from Maya: a bound node's parent Transform, unless the node was
        // bound by this request (then the level's place wins) or is animated.
        for (const auto& [id, b] : bound) {
            auto t = transforms.find(b.parentId);
            if (t == transforms.end() || b.animated ||
                std::find(movedNodes.begin(), movedNodes.end(), id) != movedNodes.end())
                continue;
            if (LevelActor* a = findActor(b.guid)) {
                const bool changed = std::memcmp(a->world, t->second->world.m, sizeof a->world) != 0;
                std::memcpy(a->world, t->second->world.m, sizeof a->world);
                printf("level actor %s at %.6f %.6f %.6f\n", a->guid.c_str(), a->world[3][0], a->world[3][1],
                       a->world[3][2]);
                fflush(stdout);
                if (changed && std::find(movedFromMaya.begin(), movedFromMaya.end(), a->guid) == movedFromMaya.end())
                    movedFromMaya.push_back(a->guid);
            }
        }
        if (moveAfter > 0 && requestCount + 1 == moveAfter) {
            if (LevelActor* a = findActor(moveTo.guid)) {
                for (int i = 0; i < 3; ++i) a->world[3][i] = moveTo.world[3][i];
                for (const auto& [id, b] : bound)
                    if (b.guid == a->guid && std::find(movedNodes.begin(), movedNodes.end(), id) == movedNodes.end())
                        movedNodes.push_back(id);
            }
        }
        if (changeAfter > 0 && requestCount + 1 == changeAfter) {
            auto it = std::find_if(levelActors.begin(), levelActors.end(),
                                   [&](const LevelActor& a) { return a.guid == changeGuid; });
            if (it != levelActors.end()) {
                if (changeRemoves) {
                    if (listing) removedActors.push_back(it->guid);
                    levelActors.erase(it);
                } else {
                    it->label = changeLabel;
                    if (listing) changedActors.push_back(*it);
                }
            }
        }
        if ((h->flags & kRequestFullSync) != 0 && !levelActors.empty()) listAll = listing = true;
        std::vector<u64> wanted;
        std::vector<std::string> problems;
        applyMeshRecords(readRequest(request.data(), u32(request.size()), h, valid), (h->flags & kRequestFullSync) != 0,
                         meshes, wanted, problems, quiet);
        problems.insert(problems.end(), recordProblems.begin(), recordProblems.end());
        if (!expectLightsText.empty()) {
            auto expected = [&](const tools::LightSpec& l) {
                for (const tools::LightSpec& e : expectLights)
                    if (e.id == l.id) return e == l;
                return false;
            };
            for (const tools::LightSpec& l : lights)
                if (!expected(l)) problems.push_back("unexpected " + tools::describeLight(l));
            if ((h->flags & kRequestFullSync) != 0 && lights.size() != expectLights.size())
                problems.push_back("full sync with " + std::to_string(lights.size()) + " lights, expected " +
                                   std::to_string(expectLights.size()));
        }
        for (const std::string& p : problems) fprintf(stderr, "fake-ue: %s\n", p.c_str());
        ++requestCount;
        if (sceneLost && (h->flags & kRequestFullSync) != 0) {
            sceneLost = false;
            if (!quiet) printf("  full sync after the lost scene\n");
        }
        if (requestCount == loseSceneAfter) {
            meshes.clear();
            sceneLost = true;
            if (!quiet) printf("  scene lost\n");
        }
        if (requestCount == forgetAfter) {
            for (auto& [id, entry] : meshes) entry.topologyHash = 0;
            if (!quiet) printf("  forgot every topology\n");
        }
        if (!listFolders.empty()) lastListFolder = listFolders.back();
        if (requestCount == listChangeAfter) {
            materialList = changedList;
            if (!lastListFolder.empty() && listFolders.empty()) listFolders.push_back(lastListFolder);
            if (!quiet) printf("  material list changed\n");
        }
        const bool anyEvents = sceneLost ||
            !wanted.empty() || !problems.empty() || !slots.empty() ||
            ((!picks.empty() || !assetPicks.empty()) && !pickedPath.empty()) || !listFolders.empty() ||
            !missingCaches.empty() || !actorImports.empty() || !nodeErrors.empty() || !movedNodes.empty() ||
            listAll || !actorPicks.empty() || !changedActors.empty() || !removedActors.empty() || !saves.empty() ||
                               (cameraPulls > 0 && !ueCamera.empty());
        auto postEvents = [&] {
            if (!anyEvents) return;
            server.postEvents([&](RecordWriter& w) {
                for (const SlotEcho& slot : slots) {
                    const bool missing = isMissing(slot.path);
                    auto* e = w.begin<MaterialInfoEvent>();
                    if (e) {
                        e->slotId = slot.slotId;
                        e->result = u32(missing ? MaterialLoad::NotFound : MaterialLoad::Ok);
                        e->materialPath = w.appendString(slot.path);
                        if (!missing) e->params = appendParams(w, slot.params);
                    }
                    w.end(e);
                    if (!missing) continue;
                    auto* err = w.begin<NodeErrorEvent>();
                    if (err) {
                        err->id = slot.slotId;
                        err->code = 1;
                        err->message = w.appendString("material not found: " + slot.path);
                    }
                    w.end(err);
                }
                for (const auto& [id, file] : missingCaches) {
                    auto* err = w.begin<NodeErrorEvent>();
                    if (err) {
                        err->id = id;
                        err->code = 2;
                        err->message = w.appendString("the GPU cache is not shown in UE: no such file: " + file);
                    }
                    w.end(err);
                }
                auto info = [&](u64 pick, const LevelActor& a) {
                    auto* e = w.begin<LevelActorInfoEvent>();
                    const StringRef guid = w.appendString(a.guid);
                    const StringRef label = w.appendString(a.label);
                    const StringRef path = w.appendString("/Game/Fake/L_Fake.L_Fake:PersistentLevel." + a.label);
                    const StringRef folder = w.appendString(a.folder);
                    if (e) {
                        e->pickId = pick;
                        e->actorGuid = guid;
                        e->label = label;
                        e->actorPath = path;
                        e->folder = folder;
                        std::memcpy(e->world.m, a.world, sizeof a.world);
                        for (int i = 0; i < 3; ++i) {
                            e->boundsMin[i] = -50.0;
                            e->boundsMax[i] = 50.0;
                        }
                    }
                    w.end(e);
                };
                for (u64 pick : actorImports)
                    for (const LevelActor& a : levelActors) info(pick, a);
                if (listAll) {
                    for (const LevelActor& a : levelActors) info(0, a);
                    auto* done = w.begin<LevelActorListDoneEvent>();
                    if (done) done->count = u32(levelActors.size());
                    w.end(done);
                }
                for (const LevelActor& a : changedActors) info(0, a);
                for (const std::string& gone : removedActors) {
                    auto* e = w.begin<LevelActorRemovedEvent>();
                    const StringRef guid = w.appendString(gone);
                    if (e) e->actorGuid = guid;
                    w.end(e);
                }
                for (const auto& [pick, single] : actorPicks) {
                    u32 count = 0;
                    const std::vector<std::string> named =
                        pickActors.empty() ? std::vector<std::string>{} : splitOn(pickActors, ',');
                    for (const LevelActor& a : levelActors) {
                        if (single && count > 0) break;
                        if (!pickActors.empty() && std::find(named.begin(), named.end(), a.label) == named.end())
                            continue;
                        auto* e = w.begin<LevelActorPickEvent>();
                        const StringRef guid = w.appendString(a.guid);
                        if (e) {
                            e->pickId = pick;
                            e->actorGuid = guid;
                            for (int i = 0; i < 3; ++i) e->hit[i] = a.world[3][i];
                        }
                        w.end(e);
                        ++count;
                    }
                    auto* done = w.begin<LevelActorPickDoneEvent>();
                    if (done) {
                        done->pickId = pick;
                        done->count = count;
                    }
                    w.end(done);
                }
                for (u64 save : saves) {
                    std::string packages, messages;
                    for (const std::string& guid : movedFromMaya) {
                        const std::string package = "/Game/Fake/" + guid;
                        std::string& list = saveFails ? messages : packages;
                        if (!list.empty()) list += "\n";
                        list += saveFails ? package + ": the file is read-only" : package;
                    }
                    const u32 count = u32(movedFromMaya.size());
                    auto* e = w.begin<LevelActorsSavedEvent>();
                    const StringRef packageRef = w.appendString(packages);
                    const StringRef messageRef = w.appendString(messages);
                    if (e) {
                        e->saveId = save;
                        e->saved = saveFails ? 0 : count;
                        e->failed = saveFails ? count : 0;
                        e->elapsedMs = 1.0f;
                        e->packages = packageRef;
                        e->messages = messageRef;
                    }
                    w.end(e);
                    printf("save %llu saved %u failed %u\n", (unsigned long long)save, saveFails ? 0 : count,
                           saveFails ? count : 0);
                    fflush(stdout);
                    if (!saveFails) movedFromMaya.clear();
                }
                for (u64 id : movedNodes) {
                    const LevelActor* a = findActor(bound[id].guid);
                    if (!a) continue;
                    auto* e = w.begin<LevelActorMovedEvent>();
                    if (e) {
                        e->id = id;
                        std::memcpy(e->world.m, a->world, sizeof a->world);
                    }
                    w.end(e);
                }
                for (const auto& [id, message] : nodeErrors) {
                    auto* err = w.begin<NodeErrorEvent>();
                    if (err) {
                        err->id = id;
                        err->code = 3;
                        err->message = w.appendString(message);
                    }
                    w.end(err);
                }
                for (const std::string& folder : listFolders) {
                    std::string joined;
                    const std::string prefix = folder.back() == '/' ? folder : folder + "/";
                    for (const std::string& p : materialList)
                        if (p.compare(0, prefix.size(), prefix) == 0) joined += (joined.empty() ? "" : "\n") + p;
                    auto* e = w.begin<MaterialListEvent>();
                    if (e) {
                        e->folder = w.appendString(folder);
                        e->paths = w.appendString(joined);
                    }
                    w.end(e);
                }
                if (!pickedPath.empty())
                    for (u64 slot : picks) {
                        auto* e = w.begin<MaterialPickedEvent>();
                        if (e) {
                            e->slotId = slot;
                            e->materialPath = w.appendString(pickedPath);
                        }
                        w.end(e);
                    }
                if (!pickedPath.empty())
                    for (const auto& [id, kind] : assetPicks) {
                        auto* e = w.begin<AssetPickedEvent>();
                        if (e) {
                            e->pickId = id;
                            e->path = w.appendString(pickedPath + "#" + kind);
                        }
                        w.end(e);
                    }
                if (!ueCamera.empty())
                    for (int i = 0; i < cameraPulls; ++i) {
                        auto* e = w.begin<UeCameraEvent>();
                        if (e) {
                            for (int k = 0; k < 16; ++k) e->cameraWorld.m[k / 4][k % 4] = ueCamera[k];
                            e->horizontalFovRadians = ueCamera[16] * 3.14159265358979323846 / 180.0;
                        }
                        w.end(e);
                    }
                if (sceneLost) {
                    auto* e = w.begin<FullSyncRequestEvent>();
                    w.end(e);
                }
                for (u64 id : wanted) {
                    auto* e = w.begin<TopologyRequestEvent>();
                    if (e) e->id = id;
                    w.end(e);
                }
                for (const std::string& p : problems) {
                    auto* e = w.begin<LogEvent>();
                    if (e) {
                        e->level = u32(LogLevel::Error);
                        e->message = w.appendString(p);
                    }
                    w.end(e);
                }
            });
        };
        if (width == 0 || height == 0) {  // nothing to render without a view
            // The region of this client (a client that attached again gets a new one).
            const ResponseHeader* rh = server.responseHeader();
            if (anyEvents && server.ensureResponse(rh ? rh->width : 64, rh ? rh->height : 64)) postEvents();
            fflush(stdout);
            continue;
        }

        if (busySeconds > 0 && (busyAfter == 0 || deterministicCount > busyAfter)) {
            server.setBusy(BusyReason::ShaderCompile);
            std::this_thread::sleep_for(std::chrono::seconds(busySeconds));
            server.setBusy(BusyReason::None);
            busySeconds = 0;
        }
        if (delayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));

        if (!server.ensureResponse(width, height)) {
            fprintf(stderr, "fake-ue: could not create the response region\n");
            continue;
        }
        postEvents();
        ipc::SlotView slot = server.writeSlot();
        tools::drawFakeFrame(slot);
        if (timeColor) tools::fillColor(slot, tools::timeColor(mayaFrame));
        tools::stampSlot(slot, h->seq);
        server.publish(h->seq);

        if (!quiet) {
            double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            printf("seq %llu  %ux%u  flags 0x%x  %.1f ms\n", (unsigned long long)h->seq, width, height, h->flags, ms);
            fflush(stdout);
        }
    }
    running = false;
    heartbeat.join();
    return 0;
}

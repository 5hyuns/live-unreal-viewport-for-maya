#include "LuvRequestBuilder.h"

#include <chrono>
#include <cstring>
#include <deque>
#include <set>
#include <string>

#include <maya/MGlobal.h>

#include "LuvAssetPick.h"
#include "LuvCameraPull.h"
#include "LuvConnection.h"
#include "LuvLevelActorNode.h"
#include "LuvLevelPick.h"
#include "LuvLevelSave.h"
#include "LuvMaterialAttrs.h"
#include "LuvSceneTracker.h"
#include "LuvViewWriter.h"

#define XXH_INLINE_ALL
#include "xxhash.h"

namespace luv {

using namespace protocol;

namespace {

// Returns false when the view has no size; the request is then not sent.
bool writeRecords(RecordWriter& w, const MHWRender::MFrameContext* frame, const RenderOptions& options = {}) {
    if (frame && !writeViewRecords(w, *frame, options)) return false;
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    if (tracker.active()) tracker.writeRecords(w);
    return true;
}

std::deque<std::string>& ueLog() {
    static std::deque<std::string> log;
    return log;
}

void showUeLog(LogLevel level, std::string_view text) {
    const char* names[] = {"info", "warning", "error"};
    const u32 index = u32(level) <= 2 ? u32(level) : 2;
    std::deque<std::string>& log = ueLog();
    log.push_back(std::string(names[index]) + ": " + std::string(text));
    while (log.size() > 20) log.pop_front();
    const MString message = MString("Live Unreal Viewport (UE): ") + MString(std::string(text).c_str());
    if (level == LogLevel::Info) MGlobal::displayInfo(message);
    else if (level == LogLevel::Warning) MGlobal::displayWarning(message);
    else MGlobal::displayError(message);
}

}  // namespace

std::vector<std::string> recentUeLog() { return {ueLog().begin(), ueLog().end()}; }

void readUeEvents(ipc::ClientSession& client) {
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    client.readEvents([&](const RecordReader& rd, const RecordView& rv) {
        if (const auto* e = rv.as<TopologyRequestEvent>()) {
            tracker.requestTopology(e->id);
        } else if (rv.as<FullSyncRequestEvent>()) {
            // UE lost the scene (another level opened there): send all of it.
            if (!tracker.fullSyncPending()) {
                tracker.requestFullSync();
                LuvConnection::get().redrawAfter(std::chrono::milliseconds(0));
            }
        } else if (const auto* pick = rv.as<MaterialPickedEvent>()) {
            std::string_view path;
            if (rd.string(pick->materialPath, path) && !path.empty())
                materialAttrs::onMaterialPicked(pick->slotId, std::string(path));
        } else if (const auto* asset = rv.as<AssetPickedEvent>()) {
            std::string_view path;
            if (rd.string(asset->path, path)) assetPick::onPicked(asset->pickId, std::string(path));
        } else if (const auto* info = rv.as<MaterialInfoEvent>()) {
            if (!validMaterialInfo(rd, rv)) return;
            std::string_view path;
            rd.string(info->materialPath, path);
            std::vector<LuvParamValue> params;
            readParams(rd, rv, info->params, [&](const Param& p) {
                LuvParamValue& v = params.emplace_back();
                v.name = p.name;
                v.kind = p.kind;
                std::memcpy(v.value, p.value, sizeof v.value);
                v.text = p.text;
            });
            materialAttrs::onMaterialInfo(info->slotId, MaterialLoad(info->result), std::string(path),
                                          std::move(params));
        } else if (const auto* list = rv.as<MaterialListEvent>()) {
            std::string_view folder, paths;
            if (validMaterialList(rd, rv) && rd.string(list->folder, folder) && rd.string(list->paths, paths))
                materialAttrs::onMaterialList(std::string(folder), std::string(paths));
        } else if (const auto* log = rv.as<LogEvent>()) {
            std::string_view text;
            if (rd.string(log->message, text)) showUeLog(LogLevel(log->level), text);
        } else if (const auto* cam = rv.as<UeCameraEvent>()) {
            cameraPull::onUeCamera(cam->cameraWorld.m, cam->horizontalFovRadians);
        } else if (const auto* actorInfo = rv.as<LevelActorInfoEvent>()) {
            std::string_view guid, label, path, folder;
            if (validLevelActorInfo(rd, rv) && rd.string(actorInfo->actorGuid, guid) && rd.string(actorInfo->label, label) &&
                rd.string(actorInfo->actorPath, path) && rd.string(actorInfo->folder, folder)) {
                if (actorInfo->pickId == 0)
                    levelActors::onListed(std::string(guid), std::string(label), std::string(path), std::string(folder),
                                          actorInfo->world.m, actorInfo->boundsMin, actorInfo->boundsMax);
                else
                    levelActors::onInfo(actorInfo->pickId, std::string(guid), std::string(label), std::string(path),
                                        actorInfo->world.m, actorInfo->boundsMin, actorInfo->boundsMax);
            }
        } else if (const auto* removed = rv.as<LevelActorRemovedEvent>()) {
            std::string_view guid;
            if (validLevelActorRemoved(rd, rv) && rd.string(removed->actorGuid, guid))
                levelActors::onRemoved(std::string(guid));
        } else if (const auto* listed = rv.as<LevelActorListDoneEvent>()) {
            levelActors::onListDone(listed->count);
        } else if (const auto* hit = rv.as<LevelActorPickEvent>()) {
            std::string_view guid;
            if (validLevelActorPick(rd, rv) && rd.string(hit->actorGuid, guid))
                levelPick::onPickHit(hit->pickId, std::string(guid), hit->hit);
        } else if (const auto* picked = rv.as<LevelActorPickDoneEvent>()) {
            levelPick::onPickDone(picked->pickId, picked->count);
        } else if (const auto* saved = rv.as<LevelActorsSavedEvent>()) {
            std::string_view packages, messages;
            if (validLevelActorsSaved(rd, rv) && rd.string(saved->packages, packages) &&
                rd.string(saved->messages, messages))
                levelSave::onSaved(saved->saveId, saved->saved, saved->failed, saved->elapsedMs, std::string(packages),
                                   std::string(messages));
        } else if (const auto* moved = rv.as<LevelActorMovedEvent>()) {
            levelActors::onMoved(LuvSceneTracker::get().levelActorShape(moved->id), moved->world.m);
        } else if (const auto* err = rv.as<NodeErrorEvent>()) {
            // Node errors name a slot or a node (a GPU cache UE cannot read,
            // an engine actor it cannot place): a warning once per message.
            std::string_view message;
            rd.string(err->message, message);
            if (!materialAttrs::shadingGroupOfSlot(err->id).isNull()) {
                materialAttrs::onSlotError(err->id, std::string(message));
            } else {
                static std::set<std::pair<uint64_t, std::string>> warned;
                if (warned.emplace(err->id, std::string(message)).second) {
                    MString text;
                    text.setUTF8(std::string(message).c_str());
                    const MString name = LuvSceneTracker::get().nodeName(err->id);
                    MGlobal::displayWarning("Live Unreal Viewport: " + (name.length() ? name + ": " : MString()) + text);
                }
            }
        }
    });
}

bool writeRequest(ipc::ClientSession& client, const MHWRender::MFrameContext* frame, uint64_t seq, uint32_t flags,
                  RequestTiming* timing, const RenderOptions& options, uint64_t* recordsHash) {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    const Clock::time_point start = Clock::now();
    LuvSceneTracker::get().prepareMeshes();
    const Clock::time_point extracted = Clock::now();
    bool written = false;
    // A request that does not fit tells how much it needs; the region grows
    // to that and the records are written again.
    for (int attempt = 0; attempt < 2 && !written; ++attempt) {
        RecordWriter w = beginRequest(client.requestData(), client.requestCapacity());
        if (!writeRecords(w, frame, options)) break;
        if (finishRequest(w, seq, flags, client.eventsHandled())) {
            written = true;
            if (recordsHash)
                *recordsHash = XXH3_64bits(w.base() + sizeof(RequestHeader), w.used() - sizeof(RequestHeader));
        } else if (!client.growRequest(w.requiredBytes())) {
            break;
        }
    }
    if (timing) {
        timing->extractMs = ms(start, extracted);
        timing->writeMs = ms(extracted, Clock::now());
    }
    return written;
}

bool buildRequest(std::vector<std::byte>& out, const MHWRender::MFrameContext* frame, uint64_t seq, uint32_t flags) {
    LuvSceneTracker::get().prepareMeshes();
    out.resize(64 * 1024);
    for (int attempt = 0; attempt < 2; ++attempt) {
        RecordWriter w = beginRequest(out.data(), uint32_t(out.size()));
        if (!writeRecords(w, frame)) return false;
        if (finishRequest(w, seq, flags)) {
            out.resize(w.used());
            return true;
        }
        out.resize(w.requiredBytes());
    }
    return false;
}

}  // namespace luv

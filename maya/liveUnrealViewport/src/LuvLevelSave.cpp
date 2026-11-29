#include "LuvLevelSave.h"

#include <maya/MCallbackIdArray.h>
#include <maya/MFileIO.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MMessage.h>
#include <maya/MSceneMessage.h>
#include <maya/M3dView.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

#include "LuvConnection.h"
#include "LuvLevelActorNode.h"
#include "LuvProtocol.h"
#include "LuvSceneTracker.h"

namespace luv::levelSave {

namespace {

constexpr const char* kOption = "luvSaveLevelWithScene";

MCallbackIdArray& callbacks() {
    static MCallbackIdArray ids;
    return ids;
}

MString& savingFile() {
    static MString file;
    return file;
}

bool gPending = false;
uint64_t gLastId = 0;

std::string normalized(const MString& path) {
    std::string s = path.asUTF8();
    for (char& c : s) c = c == '\\' ? '/' : char(std::tolower((unsigned char)c));
    return s;
}

bool sceneHasLevelActors() {
    for (MItDependencyNodes it(MFn::kPluginLocatorNode); !it.isDone(); it.next())
        if (MFnDependencyNode(it.thisNode()).typeId() == LuvLevelActorNode::kId) return true;
    return false;
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        if (end > start) out.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

MString utf8(const std::string& text) {
    MString s;
    s.setUTF8(text.c_str());
    return s;
}

// Asks the connected editor for the pending save, if a request can carry it.
void send() {
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    const ipc::ClientSession* session = LuvConnection::get().session();
    if (!session || !tracker.active()) return;  // asked for again on the next connection
    for (const ipc::ServerInfo& e : LuvConnection::editors()) {
        if (e.pid == session->serverPid() && e.versionMinor < 9) {
            static bool warned = false;
            if (!warned)
                MGlobal::displayWarning(
                    "Live Unreal Viewport: the UE plug-in of this editor does not save levels for Maya; "
                    "save the level in UE (or update the plug-in).");
            warned = true;
            return;
        }
    }
    tracker.queueCommand(protocol::CommandKind::SaveLevelActors, gLastId);
    if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::scheduleRefreshAllViews();
}

void onBeforeSave(void*) { savingFile() = MFileIO::beforeSaveFilename(); }

void onAfterSave(void*) {
    // An autosave or a copy saved under another name leaves the scene's own
    // file name as it was.
    if (normalized(savingFile()) != normalized(MFileIO::currentFile())) return;
    onSceneSaved();
}

}  // namespace

void install() {
    MStatus status;
    MCallbackId id = MSceneMessage::addCallback(MSceneMessage::kBeforeSave, onBeforeSave, nullptr, &status);
    if (status) callbacks().append(id);
    id = MSceneMessage::addCallback(MSceneMessage::kAfterSave, onAfterSave, nullptr, &status);
    if (status) callbacks().append(id);
}

void uninstall() {
    if (callbacks().length()) MMessage::removeCallbacks(callbacks());
    callbacks().clear();
}

bool enabled() {
    bool exists = false;
    const int value = MGlobal::optionVarIntValue(kOption, &exists);
    return !exists || value != 0;
}

void setEnabled(bool on) { MGlobal::setOptionVarValue(kOption, on ? 1 : 0); }

bool pending() { return gPending; }
uint64_t pendingId() { return gLastId; }

void onSceneSaved() {
    if (!enabled() || !sceneHasLevelActors()) return;
    gPending = true;
    ++gLastId;
    send();
}

void onSaved(uint64_t saveId, uint32_t saved, uint32_t failed, float elapsedMs, const std::string& packages,
             const std::string& messages) {
    if (saveId == gLastId) gPending = false;
    const std::vector<std::string> names = lines(packages);
    if (saved > 0) {
        std::string list;
        for (const std::string& name : names) list += (list.empty() ? "" : ", ") + name;
        char head[96];
        std::snprintf(head, sizeof head, "Live Unreal Viewport: saved in UE (%u package%s, %.0f ms): ", saved,
                      saved == 1 ? "" : "s", double(elapsedMs));
        MGlobal::displayInfo(MString(head) + utf8(list));
    }
    for (const std::string& line : lines(messages)) MGlobal::displayWarning("Live Unreal Viewport: UE save: " + utf8(line));
    if (failed > 0 && messages.empty()) {
        char text[160];
        std::snprintf(text, sizeof text, "Live Unreal Viewport: UE could not save %u package%s; see UE's Output Log and save the level in UE", failed,
                      failed == 1 ? "" : "s");
        MGlobal::displayWarning(text);
    }
}

}  // namespace luv::levelSave

#include "LuvConnection.h"

#include <algorithm>
#include <cstdlib>

#include <maya/M3dView.h>
#include <maya/MConditionMessage.h>
#include <maya/MGlobal.h>
#include <maya/MEventMessage.h>

#include "LuvIdle.h"
#include "LuvRenderOverride.h"

namespace luv {

namespace {

long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Tests run beside a real session by setting LUV_IPC_SUFFIX.
std::wstring suffixFromEnvironment() {
    wchar_t* value = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&value, &length, L"LUV_IPC_SUFFIX") != 0 || !value) return {};
    std::wstring s(value);
    free(value);
    return s;
}

const char* describe(ipc::ConnectResult r) {
    switch (r) {
        case ipc::ConnectResult::NoServer: return "No Unreal Editor with the Live Unreal Viewport plugin is running; start one with your project, then press Start Live.";
        case ipc::ConnectResult::AlreadyAttached: return "Another Maya session is already connected to that Unreal Editor; choose another editor, or disconnect the other Maya first.";
        case ipc::ConnectResult::SeveralServers:
            return "Several Unreal Editors are running; choose one in the Live Panel (from a script: -connect -editor <pid or project>):";
        case ipc::ConnectResult::VersionMismatch: return "The Unreal plugin is another version; install both parts from the same installer.";
        default: return "Could not open the connection to Unreal; restart Maya and the Unreal Editor, then press Start Live again.";
    }
}

// Why no editor serves Maya, with what to do about it: an editor whose
// plugin is another version is invisible to listServers(), and an editor
// without the plugin has no session at all.
std::string noEditorReason(const std::wstring& suffix) {
    const std::vector<ipc::UnservedEditor> unserved = ipc::listUnservedEditors(suffix);
    for (const ipc::UnservedEditor& e : unserved) {
        if (e.versionMajor != 0) {
            return "The Unreal Editor (pid " + std::to_string(e.pid) +
                   ") has a Live Unreal Viewport plugin of another version (protocol " +
                   std::to_string(e.versionMajor) + ", this Maya plug-in uses " +
                   std::to_string(protocol::kVersionMajor) +
                   "). Install both parts from the same installer; a project with its own copy of the plugin in "
                   "its Plugins folder uses that copy.";
        }
    }
    if (!unserved.empty()) {
        return "An Unreal Editor is running (pid " + std::to_string(unserved.front().pid) +
               ") but the Live Unreal Viewport plugin is not loaded in it. Enable it in Edit > Plugins, "
               "restart the editor, then press Start Live again.";
    }
    return "No Unreal Editor is running. Start Unreal Editor 5.4 with your project, wait until the level is open, "
           "then press Start Live again.";
}

// Who holds the editor with this process id (0: the only editor listed), as
// the client named itself ("Blender 5.3.0"); empty when it gave no name or
// the editor is not found.
std::string holderName(const std::vector<ipc::ServerInfo>& servers, uint32_t uePid) {
    for (const ipc::ServerInfo& s : servers) {
        if ((s.pid == uePid || (uePid == 0 && servers.size() == 1)) && s.mayaPid != 0 && !s.clientName.empty()) {
            return ipc::clientDisplayName(s.clientName, s.clientVersion);
        }
    }
    return {};
}

std::string alreadyAttachedText(const std::vector<ipc::ServerInfo>& servers, uint32_t uePid) {
    const std::string holder = holderName(servers, uePid);
    if (holder.empty()) return describe(ipc::ConnectResult::AlreadyAttached);
    return holder + " is already connected to that Unreal Editor; choose another editor, or disconnect " + holder +
           " first.";
}

}  // namespace


LuvConnection& LuvConnection::get() {
    static LuvConnection instance;
    return instance;
}

// At process exit Maya's commands are gone: nothing is put back from here.
LuvConnection::~LuvConnection() {
    userFillMode_.clear();
    gpuDeformersHeld_ = false;
    exitCallback_ = 0;
    disconnect();
}

std::vector<ipc::ServerInfo> LuvConnection::editors() { return ipc::listServers(suffixFromEnvironment()); }

std::string LuvConnection::connect(uint32_t uePid) {
    if (isConnected()) {
        if (uePid == 0 || client_->serverPid() == uePid) return {};
        // Switching editors: keep the current one unless the other is free.
        bool free = false;
        const std::vector<ipc::ServerInfo> servers = editors();
        for (const ipc::ServerInfo& s : servers) free |= s.pid == uePid && s.mayaPid == 0;
        const std::string holder = holderName(servers, uePid);
        if (!free && !holder.empty()) return alreadyAttachedText(servers, uePid);
        if (!free) return "That Unreal Editor is not running or another Maya session is connected to it; choose another editor, or disconnect the other Maya first.";
    }
    disconnect();  // clears a session whose UE went away, or leaves for another editor

    auto client = std::make_unique<ipc::ClientSession>();
    client->setClientInfo("Maya", MGlobal::mayaVersion().asUTF8());
    const std::wstring suffix = suffixFromEnvironment();
    ipc::ConnectResult r = uePid ? client->connectTo(uePid, suffix) : client->connect(suffix);
    if (r == ipc::ConnectResult::SeveralServers) {
        std::string text = describe(r);
        for (const ipc::ServerInfo& s : ipc::listServers(suffix)) {
            text += " " + (s.projectName.empty() ? std::string("?") : s.projectName) + " (pid " +
                    std::to_string(s.pid) + (s.mayaPid ? ", in use" : "") + ");";
        }
        text.pop_back();
        return text;
    }
    if (r == ipc::ConnectResult::NoServer && ipc::listServers(suffix).empty()) return noEditorReason(suffix);
    if (r == ipc::ConnectResult::AlreadyAttached) return alreadyAttachedText(ipc::listServers(suffix), uePid);
    if (r != ipc::ConnectResult::Ok) return describe(r);

    client_ = std::move(client);
    ++connectionId_;
    serverAlive_ = true;
    refreshQueued_ = false;
    redrawPanel_.clear();
    stopEvent_ = ipc::Handle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    wakeEvent_ = ipc::Handle(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    redrawAtMs_ = 0;
    watcher_ = std::thread([this] { watch(); });
    holdForegroundFill();
    holdCpuDeformers();
    return {};
}

void LuvConnection::disconnect() {
    if (watcher_.joinable()) {
        SetEvent(stopEvent_.get());
        watcher_.join();
    }
    stopEvent_.reset();
    wakeEvent_.reset();
    if (client_) client_->disconnect();
    client_.reset();
    serverAlive_ = false;
    releaseForegroundFill();
    releaseCpuDeformers();
}

void LuvConnection::holdForegroundFill() {
    if (userFillMode_.length()) return;
    MString mode;
    if (!MGlobal::executeCommand("cacheEvaluator -query -cacheFillMode", mode) || mode.length() == 0 ||
        mode == "syncOnly")
        return;
    if (!MGlobal::executeCommand("cacheEvaluator -cacheFillMode syncOnly")) return;
    userFillMode_ = mode;
    watchQuit();
}

// The user's mode comes back unless the user chose another one meanwhile.
void LuvConnection::releaseForegroundFill() {
    if (!gpuDeformersHeld_) unwatchQuit();
    if (userFillMode_.length() == 0) return;
    MString mode;
    // Maya copies the mode into its preference when it quits, before
    // quitApplication: the preference is put back too.
    if (MGlobal::executeCommand("cacheEvaluator -query -cacheFillMode", mode) && mode == "syncOnly") {
        MGlobal::executeCommand("cacheEvaluator -cacheFillMode " + userFillMode_);
        MGlobal::executeCommand("optionVar -stringValue cachedPlaybackFillType " + userFillMode_);
    }
    userFillMode_.clear();
}

// Asked through Python: the MEL query of an evaluator returns 0 or 1 at random.
// An evaluator that is not registered is not asked (that prints a warning).
static int deformerEvaluatorState() {
    int state = -1;  // -1: not registered, else 0 / 1
    MGlobal::executePythonCommand(
        "(lambda c: int(c.evaluator(name='deformer', query=True, enable=True)) "
        "if 'deformer' in (c.evaluator(query=True, name=True) or []) else -1)(__import__('maya.cmds').cmds)",
        state);
    return state;
}

void LuvConnection::holdCpuDeformers() {
    if (gpuDeformersHeld_ || deformerEvaluatorState() != 1) return;
    MGlobal::executePythonCommand("__import__('maya.cmds').cmds.evaluator(name='deformer', enable=False)");
    if (deformerEvaluatorState() != 0) return;
    gpuDeformersHeld_ = true;
    watchQuit();
}

void LuvConnection::releaseCpuDeformers() {
    if (userFillMode_.length() == 0) unwatchQuit();
    if (!gpuDeformersHeld_) return;
    gpuDeformersHeld_ = false;
    if (deformerEvaluatorState() == 0)
        MGlobal::executePythonCommand("__import__('maya.cmds').cmds.evaluator(name='deformer', enable=True)");
}

void LuvConnection::watchQuit() {
    if (exitCallback_) return;
    MStatus status;
    exitCallback_ = MEventMessage::addEventCallback("quitApplication", onQuitApplication, nullptr, &status);
    if (!status) exitCallback_ = 0;
}

void LuvConnection::unwatchQuit() {
    if (exitCallback_) MMessage::removeCallback(exitCallback_);
    exitCallback_ = 0;
}

// When Maya quits, before it saves its preferences, which keep the fill mode.
void LuvConnection::onQuitApplication(void*) {
    LuvConnection& self = get();
    self.exitCallback_ = 0;  // Maya is going: the callback is not removed from inside itself
    self.releaseForegroundFill();
    self.releaseCpuDeformers();
}

bool LuvConnection::isConnected() const {
    return client_ && serverAlive_ && !client_->serverDied();
}

void LuvConnection::watch() {
    HANDLE handles[4] = {stopEvent_.get(), client_->frameReadyEvent(), client_->serverProcess(), wakeEvent_.get()};
    for (;;) {
        const long long at = redrawAtMs_;
        const DWORD timeout = at == 0 ? INFINITE : DWORD(std::max(0LL, at - nowMs()));
        DWORD r = WaitForMultipleObjects(4, handles, FALSE, timeout);
        if (r == WAIT_OBJECT_0) return;  // disconnect() asked us to stop
        if (r == WAIT_OBJECT_0 + 2) {     // UE exited
            serverAlive_ = false;
            queueRefresh();
            return;
        }
        if (r == WAIT_OBJECT_0 + 1) {
            queueRefresh();
        } else if (r == WAIT_TIMEOUT) {
            long long expected = at;
            if (redrawAtMs_.compare_exchange_strong(expected, 0)) queueRefresh();
        } else if (r != WAIT_OBJECT_0 + 3) {
            return;
        }
    }
}

void LuvConnection::redrawAfter(std::chrono::milliseconds delay) {
    redrawAtMs_ = std::max(1LL, nowMs() + delay.count());
    if (wakeEvent_) SetEvent(wakeEvent_.get());
}

// At most one redraw task waits in Maya's idle queue: frames that arrive
// while Maya is busy redraw once when it gets back to its event loop.
void LuvConnection::queueRefresh() {
    if (refreshQueued_.exchange(true)) return;
    idle::queue(redrawOnIdle);
}

// Redraws the live panel that asked UE last. `refresh -cv` would draw the
// active view only, and only when Maya sees a change in it: a UE frame that
// arrives after the camera stopped (the settled image) would wait for the
// next user action. A playblast draws its own frames.
void LuvConnection::redrawOnIdle() {
    LuvConnection& self = get();
    self.refreshQueued_ = false;
    if (idle::unloaded()) return;  // queued before the plug-in was unloaded
    // UE went away: the session ends here, on the main thread, so Maya's
    // playback and deformer settings come back without a user action.
    if (self.client_ && (!self.serverAlive_ || self.client_->serverDied())) self.disconnect();
    if (MConditionMessage::getConditionState("playblasting") || self.redrawPanel_.length() == 0) return;
    M3dView view;
    if (M3dView::getM3dViewFromModelPanel(self.redrawPanel_, view) != MS::kSuccess) return;
    if (view.renderOverrideName() == LuvRenderOverride::kName) view.refresh(false, true);
}

}  // namespace luv

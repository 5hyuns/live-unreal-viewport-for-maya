// LuvConnection - the Maya side of the session with UE (one per Maya).
//
// connect() and disconnect() run on Maya's main thread (the client lock is a
// mutex, tied to the thread that took it). A watcher thread waits for new
// frames and for UE to exit, and asks Maya to redraw on idle.
//
// While connected, cached playback fills its cache during playback only
// (fill mode syncOnly): a redraw for a UE frame while Maya fills the cache in
// the background corrupts Maya's memory. The user's fill mode comes back on
// disconnect and when Maya quits.
//
// GPU deformation (the deformer evaluator) is off while connected: Maya does
// not draw the streamed meshes itself, and reading each deformed mesh back
// from the GPU for UE costs more than deforming it on the CPU. It comes back
// on disconnect and when Maya quits, unless the user turned it on meanwhile.
#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <maya/MMessage.h>
#include <maya/MString.h>

#include "LuvIpc.h"

namespace luv {

class LuvConnection {
public:
    static LuvConnection& get();

    // Returns an empty string on success, otherwise a reason for the user.
    // uePid 0 picks the one editor no other Maya is connected to.
    std::string connect(uint32_t uePid = 0);

    // The editors serving Maya now (the suffix of the tests applies).
    static std::vector<ipc::ServerInfo> editors();
    // Why no editor serves Maya and what to do (another plugin version, the
    // plugin not loaded, no editor running).
    static std::string whyNoEditor();
    void disconnect();

    // True while connected and UE is alive.
    bool isConnected() const;

    // Changes on every successful connect, so per-connection state can reset.
    uint64_t connectionId() const { return connectionId_; }

    ipc::ClientSession* session() { return isConnected() ? client_.get() : nullptr; }

    // The panel whose draw sent the last interactive request: a UE frame
    // (or a booked redraw) redraws that panel only, so two live panels never
    // take turns asking UE for their own views. Main thread only.
    void setRedrawPanel(const MString& panel) { redrawPanel_ = panel; }

    // Redraws that panel once `delay` has passed (a later call replaces an
    // earlier one), with no UE frame needed.
    void redrawAfter(std::chrono::milliseconds delay);

    ~LuvConnection();

private:
    LuvConnection() = default;
    void watch();
    void queueRefresh();
    void holdForegroundFill();
    void releaseForegroundFill();
    void holdCpuDeformers();
    void releaseCpuDeformers();
    void watchQuit();
    void unwatchQuit();
    static void onQuitApplication(void*);
    static void redrawOnIdle(void*);

    std::unique_ptr<ipc::ClientSession> client_;
    std::thread watcher_;
    ipc::Handle stopEvent_;
    ipc::Handle wakeEvent_;  // redrawAfter() changed the deadline
    std::atomic<long long> redrawAtMs_{0};  // 0: none
    std::atomic<bool> serverAlive_{false};
    std::atomic<bool> refreshQueued_{false};  // a redraw task waits in Maya's idle queue
    MString redrawPanel_;
    MString userFillMode_;  // the fill mode to put back; empty: none held
    bool gpuDeformersHeld_ = false;  // the deformer evaluator was turned off on connect
    MCallbackId exitCallback_ = 0;
    uint64_t connectionId_ = 0;
};

}  // namespace luv

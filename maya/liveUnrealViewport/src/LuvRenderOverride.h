// LuvRenderOverride - Viewport 2.0 render override that shows the UE image.
//
// Operations, in order:
//   1 luvUeImage   quad: UE color, and depth rebuilt from UE linear depth
//                  (skipped while not connected or before the first frame)
//   2 luvSelectionDepth   quad, depth only: UE depth moved slightly away
//                  from the camera, so the wireframe of 3 stays in front of
//                  the surface it lies on
//   3 luvSelection over the UE image: selected streamed meshes as wireframe
//   4 luvRestoreDepth     quad, depth only: UE depth as in 1
//   5 luvMaya      the Maya scene without manipulators, depth-tested against
//                  the UE depth; over the UE image without polygon meshes,
//                  since UE draws the streamed ones
//   6 luvMayaOnly  over the UE image: the luvMayaOnly meshes, depth-tested
//   7 luvManipulators     manipulators alone, into an offscreen color/depth pair
//   8 luvManipComposite   quad: manipulator pixels nearer than the UE depth
//   9 luvHud       Maya's HUD plus a connection status line
//  10 luvPresent   present
// Operations 2-4 run only when a streamed mesh is selected, 6 only when it
// has something to draw.
// Select it with: modelEditor -e -rendererOverrideName liveUnrealViewportOverride <panel>
#pragma once

#include <maya/MMessage.h>
#include <maya/MString.h>
#include <maya/MViewport2Renderer.h>

#include <chrono>
#include <cstdint>
#include <memory>

#include "LuvIpc.h"
#include "LuvViewWriter.h"

namespace luv {

class LuvImageQuad;
class LuvSceneRender;
class LuvListRender;
class LuvUeDepthQuad;
class LuvManipRender;
class LuvManipComposite;
class LuvHudRender;
struct RequestTiming;

class LuvRenderOverride : public MHWRender::MRenderOverride {
public:
    static const char* kName;

    explicit LuvRenderOverride(const MString& name);
    ~LuvRenderOverride() override;

    MHWRender::DrawAPI supportedDrawAPIs() const override;
    // The seq for a request sent outside a draw (a pick); every request takes one.
    static uint64_t takeSeq() { return nextSeq_++; }
    MString uiName() const override { return "Live Unreal Viewport"; }

    MStatus setup(const MString& destination) override;
    MStatus cleanup() override;

    bool startOperationIterator() override;
    MHWRender::MRenderOperation* renderOperation() override;
    bool nextRenderOperation() override;

    // Folder holding luvComposite.fx / .ogsfx.
    static void setShaderFolder(const MString& folder);

private:
    void exchangeWithUe(const MHWRender::MFrameContext& frame);
    uint64_t sendRequest(ipc::ClientSession& session, const MHWRender::MFrameContext& frame, uint32_t flags,
                         const RenderOptions& options);
    void sendInteractive(ipc::ClientSession& session, const MHWRender::MFrameContext& frame);
    uint64_t submitWritten(ipc::ClientSession& session, const RequestTiming& timing);
    void sendPlayblastFrame(ipc::ClientSession& session, const MHWRender::MFrameContext& frame);
    bool ensureManipTargets();
    void releaseManipTargets();
    bool takesLivePanel(const MString& destination);

    std::unique_ptr<LuvImageQuad> quad_;
    std::unique_ptr<LuvSceneRender> scene_;
    std::unique_ptr<LuvListRender> mayaOnly_;
    std::unique_ptr<LuvListRender> selection_;
    std::unique_ptr<LuvUeDepthQuad> selectionDepth_;
    std::unique_ptr<LuvUeDepthQuad> restoreDepth_;
    std::unique_ptr<LuvManipRender> manip_;
    std::unique_ptr<LuvManipComposite> manipComposite_;
    std::unique_ptr<LuvHudRender> hud_;
    std::unique_ptr<MHWRender::MPresentTarget> present_;
    MHWRender::MRenderTarget* manipColor_ = nullptr;
    MHWRender::MRenderTarget* manipDepth_ = nullptr;
    MHWRender::MRenderOperation* ops_[12] = {};
    int opCount_ = 0;
    int current_ = -1;

    static inline uint64_t nextSeq_ = 1;  // one count for every request Maya sends
    uint64_t connectionId_ = 0;
    uint64_t shownSeq_ = 0;
    static constexpr uint32_t kNoSlot = ~0u;
    uint32_t shownSlot_ = kNoSlot;  // the response slot shownSeq_ came in
    bool showImage_ = false;
    MString destination_;  // the panel this draw is for
    // UE renders one view, so one panel shows it: the live panel. Another
    // panel with the override draws Maya's own view and says why, until the
    // live panel is closed, hidden or switched to another renderer.
    MString livePanel_;
    bool otherPanelWarned_ = false;
    // Interactive settle: the records hash of the last request sent without
    // warm-up, and whether its settled copy (with warm-up) went too.
    uint64_t lastRequestHash_ = 0;
    bool settleSent_ = false;
    std::chrono::steady_clock::time_point lastSendTime_;
    std::chrono::steady_clock::time_point lastChangeTime_;  // request last differed

    // Playblast state, reset whenever the "playblasting" condition changes.
    bool inPlayblast_ = false;
    // Set when a playblast starts, also one right after another with no
    // draw of the override in between (so inPlayblast_ never went false).
    bool playblastStarted_ = false;
    MCallbackId playblastCallback_ = 0;
    bool cameraCutPending_ = false;  // the first playblast frame sent carries a camera cut
    MString playblastCamera_;        // camera of the last playblast frame sent; another one is a cut
    bool ueUnresponsive_ = false;    // a wait timed out; frames no longer wait
    uint64_t unansweredSeq_ = 0;     // the request that timed out; its frame ends ueUnresponsive_
    RenderOptions playblastOptions_;
};

// Test hook behind `liveUnrealViewport -debugDrawLog <path>`: from now on,
// one line per draw of the override (Maya time, output target size, the
// "playblasting" condition, playing, destination). An empty path closes it.
bool debugDrawLog(const MString& path);

// Counters behind `liveUnrealViewport -status -verbose`, since the current
// connection, as space-separated key=value pairs: draws, requests, ueFrames
// and the *MsTotal sums (extract and write per request; UE apply, render and
// readback per UE frame shown), then drawFps, ueFps and the per-item averages
// of the last whole second.
MString verboseStatus();

// Test hook behind `liveUnrealViewport -debugSaveFrame <folder>`. The first
// call starts keeping a copy of every UE frame the viewport shows. Each call
// writes the last kept frame as <folder>/ue_<maya frame>.png (color) and .pfm
// (linear depth in cm) and returns "<maya frame> <request seq>", or "none"
// when no frame was kept yet.
bool debugSaveUeFrame(const MString& folder, MString& result);

}  // namespace luv

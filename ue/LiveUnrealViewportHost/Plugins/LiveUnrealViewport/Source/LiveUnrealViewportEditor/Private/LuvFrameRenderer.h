// LuvFrameRenderer - renders the editor world for Maya's camera into an
// offscreen target and hands color + linear depth to the response region.
//
// Game thread:   Render(), Poll(), WaitForFrame().
// Render thread: everything that touches readbacks or the response region.
//                The server's response side is used from the render thread
//                only.
// Poll thread:   while a readback is in flight, queues a check on the render
//                thread every luv.ReadbackPollMs, so a finished frame does not
//                wait for the next editor tick.
#pragma once

#include <atomic>
#include <memory>
#include <thread>

#include "CoreMinimal.h"
#include "LuvCoords.h"
#include "SceneTypes.h"
#include "UObject/GCObject.h"

class FLuvDepthViewExtension;
class UTextureRenderTarget2D;

namespace luv::ipc
{
class ServerSession;
}

struct FLuvViewRequest
{
	uint64 Seq = 0;
	uint32 Width = 0;
	uint32 Height = 0;
	double CameraWorld[4][4] = {};
	double Projection[4][4] = {};
	double NearClip = 0.1;
	double FarClip = 100000.0;
	bool bOrtho = false;
	LuvCoords::EMayaUp Up = LuvCoords::EMayaUp::Y;
	bool bDeterministic = false;
	// Extra passes at the same time and camera before the one read back, so
	// temporal effects (TSR, Lumen, exposure) settle.
	uint32 WarmupPasses = 0;
	bool bCameraCut = false;  // the first pass drops temporal history
	// Maya's lens (CameraProps). Depth of field follows Maya's camera when
	// it is on there; otherwise the level's post process settings stay.
	// Maya's scene settings (RenderSettings): render resolution in percent
	// of the view, and the image kind (protocol OutputMode: lit, unlit,
	// world normals, scene depth).
	float ScreenPercentage = 100.0f;
	uint32 OutputMode = 0;
	// View options (protocol ViewFlags: a set bit turns an effect of the
	// level off) and the exposure they use.
	uint32 ViewFlags = 0;
	float ExposureCompensation = 0.0f;  // EV added to the auto exposure bias
	float FixedEV100 = 1.0f;            // with kViewFixedExposure
	bool bDepthOfField = false;
	float FStop = 5.6f;
	float FocusDistance = 500.0f;  // cm
	float SensorWidthMm = 36.0f;
	// Camera shutter in degrees: motion blur amount = ShutterAngle / 360.
	// 0 keeps the level's amount.
	float ShutterAngle = 0.0f;
	// Game-thread time spent applying the requests this frame shows (ms).
	double ApplyMs = 0.0;
};

class FLuvFrameRenderer : public FGCObject
{
public:
	explicit FLuvFrameRenderer(luv::ipc::ServerSession& InServer);
	virtual ~FLuvFrameRenderer() override;

	// Queues one frame. Returns its ticket (the renderer's own submit order,
	// independent of Maya's seq, which starts again at 1 with every Maya
	// session), or 0 when nothing was queued.
	uint64 Render(const FLuvViewRequest& Request);

	// Publishes every finished frame (non-blocking).
	void Poll();

	// While Maya plays back: Maya draws every PeriodSeconds, and drew (sent
	// a request) at DrawSeconds (FPlatformTime::Seconds()). Finished frames
	// are then published between two of Maya's draws, so each draw finds a
	// new one. PeriodSeconds 0 publishes every frame as soon as it is done.
	void SetPlaybackPacing(double PeriodSeconds, double DrawSeconds);

	// Blocks until the frame with this ticket is published, or the timeout.
	bool WaitForFrame(uint64 Ticket, double TimeoutSeconds);
	double LastRenderMs() const { return LastRenderMsValue; }

	// FGCObject
	virtual void AddReferencedObjects(FReferenceCollector& Collector) override;
	virtual FString GetReferencerName() const override { return TEXT("FLuvFrameRenderer"); }

private:
	struct FRingState;

	void EnsureTarget(uint32 Width, uint32 Height);
	// One BeginRenderingViewFamily of the editor world with Maya's camera.
	// AdaptSeconds: the time step auto exposure adapts over in this pass; a
	// negative value keeps the editor world's own tick.
	void RenderPass(UWorld* World, FTextureRenderTargetResource* TargetResource, const FLuvViewRequest& Request,
		bool bCameraCut, float AdaptSeconds = -1.0f);

	luv::ipc::ServerSession& Server;
	TObjectPtr<UTextureRenderTarget2D> Target = nullptr;
	TSharedPtr<FLuvDepthViewExtension, ESPMode::ThreadSafe> DepthExtension;
	FSceneViewStateReference ViewState;
	std::shared_ptr<FRingState> Ring;
	std::thread PollThread;
	std::atomic<bool> bStopPolling{false};
	uint64 SubmitOrder = 0;  // the last ticket handed out
	double LastRenderMsValue = 0.0;
	double LastInteractiveSeconds = 0.0;  // when the last interactive frame was rendered
};

// LuvSession - the UE side of the connection to Maya.
//
// Threads:
//   IO thread        waits for requests, copies them out of shared memory,
//                    notices when Maya goes away.
//   heartbeat thread bumps the heartbeat every 100 ms, so Maya can tell a
//                    slow UE from a dead one.
//   game thread      Tick(): applies queued requests and answers them.
//
// During a playblast (requests with the Playblast flag) the game thread runs
// in lockstep with Maya: Tick() answers one frame, then waits for Maya's next
// request before it returns, so the editor world ticks exactly once (by the
// fixed time step 1 / fps) between two playblast frames. See LuvPlayblast.h.
#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include "Containers/Queue.h"
#include "LuvCoords.h"
#include "LuvFrameRenderer.h"
#include "LuvLevelActors.h"
#include "LuvLevelList.h"
#include "LuvMaterialSlots.h"
#include "LuvPlayblast.h"
#include "LuvSceneReplica.h"
#include "HAL/Runnable.h"
#include "Tickable.h"
#include "TickableEditorObject.h"

namespace luv::ipc
{
class ServerSession;
}

class FEvent;
class FRunnableThread;
class FLuvAssetPicker;
class FLuvWorldAdvance;

// Snapshot of the session for the editor tab (game thread only).
struct FLuvSessionStatus
{
	bool bStarted = false;
	bool bConnected = false;
	uint32 MayaPid = 0;
	FString ClientName;  // "Maya 2026", "Blender 5.3.0"; empty while not connected
	uint64 LastSeq = 0;
	uint32 Width = 0;
	uint32 Height = 0;
	double LastApplyMs = 0.0;
	double LastRenderMs = 0.0;
	uint64 RequestsHandled = 0;
	int32 NodeCount = 0;
	bool bThrottleOverrideActive = false;
	int32 WorldAdvanceMode = 0;
	bool bPlayblast = false;
};

// Name of the connected client application for user-facing text ("Maya 2026",
// "Blender 5.3.0"), or "Maya" while none is connected. Game thread.
FString LuvClientName();

class FLuvSession : public FTickableEditorObject
{
public:
	FLuvSession();
	virtual ~FLuvSession() override;

	// Creates the shared objects and starts the threads. Returns false when
	// another editor already owns the session.
	bool Start();
	void Stop();

	const FLuvSessionStatus& GetStatus() const { return Status; }

	// FTickableEditorObject
	virtual void Tick(float DeltaTime) override;
	virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Always; }
	virtual TStatId GetStatId() const override;

private:
	struct FIoEvent
	{
		enum class EKind : uint8 { Request, Disconnected };
		EKind Kind = EKind::Request;
		uint32 ClientPid = 0;
		FString ClientName;  // as the client named itself, "Maya" for clients before protocol 2.12
		double ReceivedSeconds = 0.0;  // FPlatformTime::Seconds() when the IO thread took the request
		std::vector<std::byte> Bytes;
	};

	class FIoRunnable;
	class FHeartbeatRunnable;

	void RunIo();
	void RunHeartbeat();

	void OnConnected(uint32 Pid, const FString& ClientName);
	void OnDisconnected();
	// Applies the request to the replicated scene; renders it when bRender.
	void HandleRequest(const std::vector<std::byte>& Bytes, bool bRender);
	// Opens Maya's level (CommandKind::LoadLevel); the outcome goes to Applied's log lists.
	void LoadLevel(const FString& Path, FLuvSceneReplica::FApplyResult& Applied);
	void RenderView(FLuvViewRequest& View);
	// Sends MaterialPicked or AssetPicked for every pick made in the asset picker.
	void PostPicks();
	void PostMaterialLists();
	// LevelActorMoved and LevelActorInfo events (Imports: pick id -> the
	// actors selected in UE), and level actor node errors.
	void PostLevelSave(uint64 SaveId, const FLuvLevelActors::FSaveResult& Result);
	void PostLevelActorEvents(const FLuvLevelActors::FOut& Out,
		const TArray<TPair<uint64, TArray<FLuvLevelActorInfo>>>& Imports);
	// The level list (asked for by each full sync) in pieces: one piece waits
	// for Maya to take it before the next goes, so the event area keeps room
	// for answers to Maya's clicks.
	void PostLevelList();
	// Answers Command(PickLevelActors) for the request's view.
	void PostLevelPicks(const FLuvViewRequest& View, const TArray<TPair<uint64, FString>>& Picks);
	// Playblast lockstep: waits until Maya's next request is queued; leaves
	// the playblast state when none comes within FLuvPlayblast::kIdleSeconds.
	void WaitForNextPlayblastRequest();

	// Editor environment while connected (see design UE section 2a).
	void BeginThrottleOverride();
	void EndThrottleOverride();
	bool KeepEditorAtFullSpeed() const { return true; }
	void BeginLowLatency();
	void EndLowLatency();

	std::unique_ptr<luv::ipc::ServerSession> Server;
	TUniquePtr<FLuvFrameRenderer> Renderer;
	TUniquePtr<FLuvSceneReplica> Replica;
	TUniquePtr<FLuvWorldAdvance> WorldAdvance;
	TUniquePtr<FLuvAssetPicker> AssetPicker;
	FLuvLevelActors LevelActors;
	FLuvLevelList LevelList;
	FLuvViewRequest LastView;  // of the last request with a view: what Maya shows
	FLuvLevelList::FOut LevelListPending;  // not posted yet
	bool bLevelListPieceOut = false;        // a piece Maya has not taken yet
	TArray<FString> MaterialListFolders;  // Command(ListMaterials) not answered yet
	FLuvMaterialListWatch MaterialListWatch;
	TQueue<FIoEvent, EQueueMode::Spsc> IoEvents;
	FEvent* IoEventQueued = nullptr;  // triggered by the IO thread after each Enqueue

	class FAppTimeStep : public ILuvTimeStepTarget
	{
	public:
		virtual FLuvTimeStep Get() const override;
		virtual void Set(const FLuvTimeStep& Step) override;
	};
	FAppTimeStep AppTimeStep;
	FLuvPlayblast Playblast{AppTimeStep};
	FDelegateHandle WorldTickHandle;
	// An edit made in the editor (a property, a material recompiled) while
	// Maya is connected: the last view is rendered again without waiting for
	// Maya's next request, which only comes when Maya redraws.
	FDelegateHandle PropertyChangedHandle;
	bool bEditorChanged = false;
	bool bWasCompiling = false;
	uint64 RenderCount = 0;  // frames handed to the renderer
	// Renders LastView again when the editor changed something and no
	// request of Maya's was rendered this tick.
	void RenderEditorChange(bool bRenderedRequest, bool bCompiling);
	// First playblast frame held back while the engine warm-up ticks run.
	bool bHoldingFrame = false;
	uint32 HoldTicksLeft = 0;
	FLuvViewRequest HeldView;

	std::atomic<bool> bStopping{false};
	std::atomic<uint32> AtomicClientPid{0};

	TUniquePtr<FIoRunnable> IoRunnable;
	TUniquePtr<FHeartbeatRunnable> HeartbeatRunnable;
	FRunnableThread* IoThread = nullptr;
	FRunnableThread* HeartbeatThread = nullptr;

	FLuvSessionStatus Status;
	bool bSavedThrottleSetting = true;
	bool bLowLatencyActive = false;  // luv.LowLatency: r.OneFrameThreadLag 0 for the session
	int32 SavedThreadLag = 1;
	bool bMayaPlaying = false;     // the last request's time: Maya plays back (not a playblast)
	double MayaFps = 0.0;          // the last request's time: Maya's frame rate
	LuvCoords::EMayaUp LastUp = LuvCoords::EMayaUp::Y;
	double ApplyMsSinceRender = 0.0;
	double NextFileCheckAt = 0.0;  // when texture files in use are checked for changes  // applied requests not yet shown in a rendered frame
};

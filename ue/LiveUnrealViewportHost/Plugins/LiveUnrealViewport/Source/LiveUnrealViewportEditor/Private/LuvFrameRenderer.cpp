#include "LuvFrameRenderer.h"

#include <cstring>
#include <limits>

#include "CanvasTypes.h"
#include "Editor.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineModule.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "LegacyScreenPercentageDriver.h"
#include "LuvDepthViewExtension.h"
#include "LuvGpuShare.h"
#include "LuvIpcInclude.h"
#include "LuvLog.h"
#include "RHI.h"
#include "RHIGPUReadback.h"
#include "RHIUtilities.h"
#include "RenderingThread.h"
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "ShaderCompiler.h"
#include "TextureResource.h"
#include "Misc/ScopeLock.h"

namespace
{
constexpr int32 kRingSize = 3;

TAutoConsoleVariable<int32> CVarCameraCutWarmup(TEXT("luv.CameraCutWarmup"), 64,
	TEXT("Render warm-up passes of a frame with a camera cut (the first playblast frame), at least the warm-up Maya asks for. ")
	TEXT("The cut drops all temporal history, so this frame needs more passes than the frames after it."),
	ECVF_Default);

TAutoConsoleVariable<int32> CVarFrameHistoryReset(TEXT("luv.FrameHistoryReset"), 0,
	TEXT("N > 0: every frame with warm-up passes (playblast frames) drops temporal history at warm-up pass N - 1, so its ")
	TEXT("image is built from its own later passes only, not reprojected from the previous frame. 0: off."),
	ECVF_Default);

TAutoConsoleVariable<float> CVarReadbackPollMs(TEXT("luv.ReadbackPollMs"), 1.0f,
	TEXT("While a frame's readback is in flight, check every this many milliseconds whether it is finished, so the frame ")
	TEXT("reaches Maya without waiting for the next editor tick. 0: check once per editor tick only."),
	ECVF_Default);

// GAreScreenMessagesEnabled while one of our view families renders (render thread only).
bool GLuvSavedScreenMessages = true;

// Parts of a Maya draw interval in which no frame is published while Maya
// plays back (see InPublishWindow).
constexpr double kPaceEarlySeconds = 0.002;
constexpr double kPaceLateSeconds = 0.006;
}

// The slots are used on the render thread and, for frames on the shared GPU
// path, on the poll thread, always under Lock. LastPublishedOrder,
// PendingCount and bPollQueued are atomics.
struct FLuvFrameRenderer::FRingState
{
	struct FSlot
	{
		TUniquePtr<FRHIGPUTextureReadback> Color;
		TUniquePtr<FRHIGPUTextureReadback> Depth;
		uint64 Seq = 0;
		uint64 Order = 0;
		uint32 Width = 0;
		uint32 Height = 0;
		FIntPoint AllocatedSize = FIntPoint::ZeroValue;  // size the readbacks were used for
		bool bPending = false;
		bool bDepthValid = false;
		float ApplyMs = 0.0f;
		float RenderMs = 0.0f;
		double SubmitSeconds = 0.0;  // FPlatformTime::Seconds() when the frame was submitted
		// Shared GPU path: the pair the frame went to and UE's fence value
		// that marks it written (INDEX_NONE / 0: CPU readback).
		int32 GpuPair = INDEX_NONE;
		uint64 GpuValue = 0;
	};

	explicit FRingState(luv::ipc::ServerSession& InServer) : Server(InServer), Gpu(MakeUnique<FLuvGpuShare>(InServer))
	{
		for (int32 I = 0; I < kRingSize; ++I)
		{
			Slots[I].Color = MakeUnique<FRHIGPUTextureReadback>(TEXT("LuvColorReadback"));
			Slots[I].Depth = MakeUnique<FRHIGPUTextureReadback>(TEXT("LuvDepthReadback"));
		}
	}

	// Picks a free slot, or drops the oldest pending frame. A slot's
	// readbacks keep staging textures of the size they last copied, so they
	// are replaced when the image size changes.
	int32 Acquire(FIntPoint Size)
	{
		const int32 Index = AcquireIndex();
		FSlot& Slot = Slots[Index];
		if (Slot.AllocatedSize != Size)
		{
			Slot.Color = MakeUnique<FRHIGPUTextureReadback>(TEXT("LuvColorReadback"));
			Slot.Depth = MakeUnique<FRHIGPUTextureReadback>(TEXT("LuvDepthReadback"));
			Slot.AllocatedSize = Size;
		}
		return Index;
	}

	int32 AcquireIndex()
	{
		int32 Oldest = 0;
		for (int32 I = 0; I < kRingSize; ++I)
		{
			if (!Slots[I].bPending)
			{
				return I;
			}
			if (Slots[I].Order < Slots[Oldest].Order)
			{
				Oldest = I;
			}
		}
		SetPending(Slots[Oldest], false);
		return Oldest;
	}

	// Publishes finished frames in the order they were rendered.
	void Poll()
	{
		FScopeLock Guard(&Lock);
		for (;;)
		{
			if (Staged.bValid)
			{
				return;  // the poll thread hands it to Maya first
			}
			int32 Next = INDEX_NONE;
			for (int32 I = 0; I < kRingSize; ++I)
			{
				if (Slots[I].bPending && (Next == INDEX_NONE || Slots[I].Order < Slots[Next].Order))
				{
					Next = I;
				}
			}
			if (Next == INDEX_NONE)
			{
				return;
			}
			FSlot& Slot = Slots[Next];
			if (Slot.GpuValue != 0 && PacePeriod.load() > 0.0)
			{
				return;  // paced by the poll thread
			}
			const bool bReady = Slot.GpuValue != 0
				? Gpu->IsDone(Slot.GpuValue)
				: Slot.Color->IsReady() && (!Slot.bDepthValid || Slot.Depth->IsReady());
			if (!bReady)
			{
				return;
			}
			if (Slot.GpuValue == 0 && PacePeriod.load() > 0.0)
			{
				// Copied now (the readback is read on this thread), handed
				// to Maya by the poll thread at the paced time.
				Stage(Slot);
				SetPending(Slot, false);
				continue;
			}
			Publish(Slot);
			SetPending(Slot, false);
		}
	}

	// Poll thread: publishes finished frames of the shared GPU path as soon
	// as UE's fence passes their value, without waiting for the render
	// thread to get to a poll command (it may be in the middle of a long
	// frame). The frames then reach Maya as evenly spaced as they were
	// rendered. Stops at a frame on the CPU path: its readback is read on
	// the render thread. While pacing, it also hands Maya the CPU-path frame
	// the render thread staged.
	void PollGpu()
	{
		FScopeLock Guard(&Lock);
		if (Staged.bValid)
		{
			if (!InPublishWindow())
			{
				return;
			}
			CommitStaged();
		}
		for (;;)
		{
			int32 Next = INDEX_NONE;
			for (int32 I = 0; I < kRingSize; ++I)
			{
				if (Slots[I].bPending && (Next == INDEX_NONE || Slots[I].Order < Slots[Next].Order))
				{
					Next = I;
				}
			}
			if (Next == INDEX_NONE || Slots[Next].GpuValue == 0 || !Gpu->IsDone(Slots[Next].GpuValue))
			{
				return;
			}
			if (!InPublishWindow())
			{
				return;
			}
			Publish(Slots[Next]);
			SetPending(Slots[Next], false);
		}
	}

	// Maya shows the newest frame at each of its draws, so two frames
	// published between the same two draws lose the first one, and a frame
	// published just before a draw may miss it. While Maya plays back, at
	// most one frame is published per draw interval, and not in its first
	// kPaceEarlySeconds or last kPaceLateSeconds: a frame finished late in
	// an interval waits for the next one.
	bool InPublishWindow()
	{
		const double Period = PacePeriod.load();
		if (Period <= 0.0)
		{
			return true;
		}
		const double Now = FPlatformTime::Seconds();
		const double Draw = PaceDraw.load();
		const double Interval = FMath::FloorToDouble((Now - Draw) / Period);
		const double IntervalStart = Draw + Interval * Period;
		const double Phase = Now - IntervalStart;
		if (LastPacedPublish >= IntervalStart || Phase < kPaceEarlySeconds || Phase > Period - kPaceLateSeconds)
		{
			return false;
		}
		LastPacedPublish = Now;
		return true;
	}

	void Publish(FSlot& Slot)
	{
		if (!Server.ensureResponse(Slot.Width, Slot.Height))
		{
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Could not create the response region (%ux%u)."), Slot.Width, Slot.Height);
			LastPublishedOrder.store(Slot.Order);  // given up: nobody waits for it any longer
			return;
		}
		if (Slot.GpuValue != 0)
		{
			luv::protocol::SlotTiming Timing{};
			Timing.applyMs = Slot.ApplyMs;
			Timing.renderMs = Slot.RenderMs;
			Timing.readbackMs = float((FPlatformTime::Seconds() - Slot.SubmitSeconds) * 1000.0);
			const float GpuMs = float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
			Server.publish(Slot.Seq, Timing, GpuMs, Slot.GpuValue, uint32(Slot.GpuPair));
			LastPublishedOrder.store(Slot.Order);
			return;
		}
		luv::protocol::SlotTiming Timing{};
		float GpuMs = 0.0f;
		CopyToWriteSlot(Slot, Timing, GpuMs);
		Server.publish(Slot.Seq, Timing, GpuMs);
		LastPublishedOrder.store(Slot.Order);
	}

	// CPU path while pacing: the frame goes into the write slot (UE's own
	// until it is published) and waits there for the poll thread.
	void Stage(FSlot& Slot)
	{
		if (!Server.ensureResponse(Slot.Width, Slot.Height))
		{
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Could not create the response region (%ux%u)."), Slot.Width, Slot.Height);
			LastPublishedOrder.store(Slot.Order);
			return;
		}
		CopyToWriteSlot(Slot, Staged.Timing, Staged.GpuMs);
		Staged.Seq = Slot.Seq;
		Staged.Order = Slot.Order;
		Staged.bValid = true;
		bHasStaged.store(true);
	}

	void CommitStaged()
	{
		Server.publish(Staged.Seq, Staged.Timing, Staged.GpuMs);
		LastPublishedOrder.store(Staged.Order);
		Staged.bValid = false;
		bHasStaged.store(false);
	}

	void CopyToWriteSlot(FSlot& Slot, luv::protocol::SlotTiming& Timing, float& GpuMs)
	{
		const luv::ipc::SlotView Out = Server.writeSlot();
		const size_t RowBytes = size_t(Slot.Width) * 4;
		const double CopyStart = FPlatformTime::Seconds();

		int32 ColorPitchPixels = 0;
		const uint8* Color = static_cast<const uint8*>(Slot.Color->Lock(ColorPitchPixels));
		if (Color)
		{
			for (uint32 Y = 0; Y < Slot.Height; ++Y)
			{
				std::memcpy(Out.color + size_t(Out.colorPitch) * Y, Color + size_t(ColorPitchPixels) * 4 * Y, RowBytes);
			}
		}
		Slot.Color->Unlock();

		std::byte* DepthBase = reinterpret_cast<std::byte*>(Out.depth);
		int32 DepthPitchPixels = 0;
		const uint8* Depth = Slot.bDepthValid ? static_cast<const uint8*>(Slot.Depth->Lock(DepthPitchPixels)) : nullptr;
		if (Depth)
		{
			for (uint32 Y = 0; Y < Slot.Height; ++Y)
			{
				std::memcpy(DepthBase + size_t(Out.depthPitch) * Y, Depth + size_t(DepthPitchPixels) * 4 * Y, RowBytes);
			}
		}
		else
		{
			FillDepth(Out, std::numeric_limits<float>::infinity());
		}
		if (Slot.bDepthValid)
		{
			Slot.Depth->Unlock();
		}

		Timing = luv::protocol::SlotTiming{};
		Timing.applyMs = Slot.ApplyMs;
		Timing.renderMs = Slot.RenderMs;
		const double Now = FPlatformTime::Seconds();
		Timing.readbackMs = float((Now - Slot.SubmitSeconds) * 1000.0);
		Timing.copyMs = float((Now - CopyStart) * 1000.0);
		// GPU time of the last finished RHI frame: the whole editor frame, which
		// in a session is mostly this view's render.
		GpuMs = float(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()));
	}

	static void FillDepth(const luv::ipc::SlotView& Out, float Value)
	{
		for (uint32 Y = 0; Y < Out.height; ++Y)
		{
			float* Row = reinterpret_cast<float*>(reinterpret_cast<std::byte*>(Out.depth) + size_t(Out.depthPitch) * Y);
			for (uint32 X = 0; X < Out.width; ++X)
			{
				Row[X] = Value;
			}
		}
	}

	// Used when the scene cannot be rendered (no world, null RHI).
	void PublishPlaceholder(uint64 Seq, uint64 Order, uint32 Width, uint32 Height)
	{
		FScopeLock Guard(&Lock);
		if (Staged.bValid)
		{
			CommitStaged();
		}
		if (!Server.ensureResponse(Width, Height))
		{
			LastPublishedOrder.store(Order);
			return;
		}
		const luv::ipc::SlotView Out = Server.writeSlot();
		for (uint32 Y = 0; Y < Out.height; ++Y)
		{
			uint32* Row = reinterpret_cast<uint32*>(Out.color + size_t(Out.colorPitch) * Y);
			for (uint32 X = 0; X < Out.width; ++X)
			{
				Row[X] = 0xFF808080u;
			}
		}
		FillDepth(Out, std::numeric_limits<float>::infinity());
		Server.publish(Seq);
		LastPublishedOrder.store(Order);
	}

	bool PairInFlight(int32 Pair) const
	{
		for (const FSlot& Slot : Slots)
		{
			if (Slot.bPending && Slot.GpuPair == Pair)
			{
				return true;
			}
		}
		return false;
	}

	luv::ipc::ServerSession& Server;
	TUniquePtr<FLuvGpuShare> Gpu;
	FSlot Slots[kRingSize];
	// Frames are published in submit order, so every ticket up to this one is
	// done (published or dropped for a newer frame).
	std::atomic<uint64> LastPublishedOrder{0};
	// Frames whose readback is in flight, and whether a poll is already queued
	// on the render thread (read by the poll thread).
	std::atomic<int32> PendingCount{0};
	std::atomic<bool> bPollQueued{false};
	FCriticalSection Lock;
	std::atomic<double> PacePeriod{0.0};  // seconds between Maya's draws while it plays back, 0: off
	std::atomic<double> PaceDraw{0.0};    // FPlatformTime::Seconds() of one of Maya's draws
	double LastPacedPublish = 0.0;        // when a frame was last published while pacing (under Lock)
	// A CPU-path frame copied into the write slot, not yet handed to Maya
	// (under Lock; bHasStaged is read by the poll thread without it).
	struct FStaged
	{
		bool bValid = false;
		uint64 Seq = 0;
		uint64 Order = 0;
		luv::protocol::SlotTiming Timing{};
		float GpuMs = 0.0f;
	} Staged;
	std::atomic<bool> bHasStaged{false};

	void SetPending(FSlot& Slot, bool bPending)
	{
		if (Slot.bPending != bPending)
		{
			PendingCount.fetch_add(bPending ? 1 : -1);
		}
		Slot.bPending = bPending;
	}
};

// ---------------------------------------------------------------------------

FLuvFrameRenderer::FLuvFrameRenderer(luv::ipc::ServerSession& InServer)
	: Server(InServer)
	, Ring(std::make_shared<FRingState>(InServer))
{
	DepthExtension = FSceneViewExtensions::NewExtension<FLuvDepthViewExtension>();
	ViewState.Allocate(GMaxRHIFeatureLevel);

	std::shared_ptr<FRingState> RingRef = Ring;
	PollThread = std::thread([this, RingRef]() {
		while (!bStopPolling.load())
		{
			const float IntervalMs = CVarReadbackPollMs.GetValueOnAnyThread();
			if (IntervalMs > 0.0f && (RingRef->PendingCount.load() > 0 || RingRef->bHasStaged.load()))
			{
				RingRef->PollGpu();
			}
			if (IntervalMs > 0.0f && RingRef->PendingCount.load() > 0 && !RingRef->bPollQueued.exchange(true))
			{
				ENQUEUE_RENDER_COMMAND(LuvPollSoon)([RingRef](FRHICommandListImmediate&) {
					RingRef->bPollQueued.store(false);
					RingRef->Poll();
				});
			}
			FPlatformProcess::Sleep(IntervalMs > 0.0f ? FMath::Min(IntervalMs, 100.0f) / 1000.0f : 0.01f);
		}
	});
}

FLuvFrameRenderer::~FLuvFrameRenderer()
{
	bStopPolling.store(true);
	if (PollThread.joinable())
	{
		PollThread.join();
	}
	FlushRenderingCommands();
	ViewState.Destroy();
	DepthExtension.Reset();
	FlushRenderingCommands();
	Ring.reset();
}

void FLuvFrameRenderer::AddReferencedObjects(FReferenceCollector& Collector)
{
	Collector.AddReferencedObject(Target);
}

void FLuvFrameRenderer::EnsureTarget(uint32 Width, uint32 Height)
{
	if (!Target)
	{
		Target = NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient);
		Target->RenderTargetFormat = RTF_RGBA8;  // BGRA8, display-encoded output of the tonemapper
		// A render target defaults to linear gamma, and the tonemapper then
		// undoes its display encoding: midtones come out about a stop and a
		// half darker than in the editor viewport. Encode for the display, as
		// a viewport does.
		Target->bForceLinearGamma = false;
		Target->ClearColor = FLinearColor::Black;
		Target->bAutoGenerateMips = false;
		Target->InitAutoFormat(Width, Height);
		Target->UpdateResourceImmediate(true);
	}
	else if (Target->SizeX != int32(Width) || Target->SizeY != int32(Height))
	{
		Target->ResizeTarget(Width, Height);
	}
}

uint64 FLuvFrameRenderer::Render(const FLuvViewRequest& Request)
{
	const double Start = FPlatformTime::Seconds();
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	std::shared_ptr<FRingState> RingRef = Ring;
	const uint64 Order = ++SubmitOrder;

	if (!World || !World->Scene || GUsingNullRHI)
	{
		const uint64 Seq = Request.Seq;
		const uint32 W = Request.Width;
		const uint32 H = Request.Height;
		ENQUEUE_RENDER_COMMAND(LuvPlaceholder)([RingRef, Seq, Order, W, H](FRHICommandListImmediate&) {
			RingRef->PublishPlaceholder(Seq, Order, W, H);
		});
		return Order;
	}

	EnsureTarget(Request.Width, Request.Height);
	FTextureRenderTargetResource* TargetResource = Target->GameThread_GetRenderTargetResource();
	const FIntPoint Size(int32(Request.Width), int32(Request.Height));

	// 1. Pick a ring slot for the readbacks.
	TSharedPtr<FLuvDepthViewExtension, ESPMode::ThreadSafe> Extension = DepthExtension;
	TSharedPtr<int32, ESPMode::ThreadSafe> SlotIndex = MakeShared<int32, ESPMode::ThreadSafe>(INDEX_NONE);
	ENQUEUE_RENDER_COMMAND(LuvBeginFrame)([RingRef, SlotIndex, Size](FRHICommandListImmediate&) {
		// A readback that finished while the render thread was busy with the
		// rest of its frame is published before this frame is rendered, not
		// after it.
		RingRef->Poll();
		FScopeLock Guard(&RingRef->Lock);
		*SlotIndex = RingRef->Acquire(Size);
		FRingState::FSlot& Slot = RingRef->Slots[*SlotIndex];
		Slot.GpuValue = 0;
		Slot.GpuPair = RingRef->Gpu->AcquirePair(Size, [&RingRef](int32 Pair) { return RingRef->PairInFlight(Pair); });
	});

	// Components this request changed get their render state now, not at the
	// end of the engine frame: a mesh that starts deforming gets a new scene
	// proxy, which this frame must already draw. A deterministic frame also
	// waits for shaders still compiling, so it never shows a stand-in.
	World->SendAllEndOfFrameUpdates();
	if (Request.bDeterministic && GShaderCompilingManager && GShaderCompilingManager->IsCompiling())
	{
		GShaderCompilingManager->FinishAllCompilation();
	}

	// A camera cut starts from a new view state: its frame index drives the
	// jitter and noise sequences, so the same playblast gives the same pixels
	// whatever was rendered before it.
	if (Request.bCameraCut)
	{
		ViewState.Destroy();
		ViewState.Allocate(GMaxRHIFeatureLevel);
	}

	// 2. Render the editor world with Maya's camera: the warm-up passes and
	// the pass that is read back. Each pass gets its own scene frame number,
	// so temporal history advances as over that many frames. The depth pass
	// runs on the read-back pass only (its target is set just before it).
	//
	// What moved since the last request (transforms, deformed poses) has
	// velocity in the first pass only: each further pass starts a new frame
	// for velocity, as the engine does once per engine frame, so its history
	// is reprojected from where the pixels are now. Otherwise every warm-up
	// pass would look up the history of a moving character where it was a
	// frame ago, and its lighting (TSR, Lumen) would never settle.
	FSceneInterface* Scene = World->Scene;
	uint32 PassesDone = 0;
	auto Pass = [&](bool bCut, float Adapt)
	{
		if (PassesDone++ > 0)
		{
			ENQUEUE_RENDER_COMMAND(LuvVelocityFrame)([Scene](FRHICommandListImmediate&) { Scene->StartFrame(); });
		}
		RenderPass(World, TargetResource, Request, bCut, Adapt);
	};
	uint32 Warmup = Request.WarmupPasses;
	if (Request.bCameraCut)
	{
		Warmup = FMath::Max<uint32>(Warmup, uint32(FMath::Max(CVarCameraCutWarmup.GetValueOnGameThread(), 0)));
	}
	const uint32 Passes = FMath::Min<uint32>(Warmup, 256) + 1;
	const int32 ResetSetting = CVarFrameHistoryReset.GetValueOnGameThread();
	const uint32 ResetPass = Request.bCameraCut ? 0u
		: (Warmup > 0 && ResetSetting > 0) ? FMath::Min<uint32>(uint32(ResetSetting - 1), Passes - 2)
										   : MAX_uint32;
	// A playblast frame that continues a shot is read back from its first
	// pass, as a game frame at the playblast's time step: its history is the
	// previous frame, settled by that frame's warm-up passes, and its velocity
	// gives the motion blur. Its own warm-up passes run after the read-back,
	// so the next frame starts from settled history. A camera cut or a still
	// view (the settle after a move) has no previous frame to build on: its
	// warm-up passes come first.
	const bool bWarmupAfter = Request.bDeterministic && !Request.bCameraCut && ResetPass == MAX_uint32;
	const uint32 PassesBefore = bWarmupAfter ? 0u : Passes - 1;
	// Auto exposure adapts by the view family's time step. For interactive
	// frames that is the time since the previous one (UE's own viewport
	// renders every editor tick; this view renders only when Maya asks), and
	// the warm-up passes of a still view each stand for a longer step, so its
	// exposure reaches the level it would have in the editor viewport.
	// Playblast frames keep the fixed step of the world.
	constexpr float kMaxFrameAdapt = 0.25f;
	constexpr float kWarmupAdapt = 0.25f;
	float FrameAdapt = -1.0f;
	float WarmupAdapt = -1.0f;
	if (!Request.bDeterministic)
	{
		const double Now = FPlatformTime::Seconds();
		FrameAdapt = LastInteractiveSeconds > 0.0 ? float(FMath::Clamp(Now - LastInteractiveSeconds, 0.0, double(kMaxFrameAdapt))) : 0.0f;
		LastInteractiveSeconds = Now;
		WarmupAdapt = kWarmupAdapt;
		if (Warmup > 0)
		{
			FrameAdapt = kWarmupAdapt;
		}
	}
	for (uint32 Index = 0; Index < PassesBefore; ++Index)
	{
		Pass(Index == ResetPass, WarmupAdapt);
	}
	auto SetReadbackTarget = [&RingRef, &Extension, &SlotIndex, Size]()
	{
		ENQUEUE_RENDER_COMMAND(LuvReadbackPass)([RingRef, Extension, SlotIndex, Size](FRHICommandListImmediate&) {
			FScopeLock Guard(&RingRef->Lock);
			FRingState::FSlot& Slot = RingRef->Slots[*SlotIndex];
			if (Slot.GpuPair != INDEX_NONE)
			{
				Extension->SetTextureTarget_RenderThread(RingRef->Gpu->Depth(Slot.GpuPair), Size);
			}
			else
			{
				Extension->SetTarget_RenderThread(Slot.Depth.Get(), Size);
			}
		});
	};
	SetReadbackTarget();
	Pass(Request.bCameraCut && Passes == 1, FrameAdapt);
	bool bRenderedAgain = false;

	// The editor compiles a shader a material lacks when something first draws
	// with it (a mesh that has just started deforming uses another vertex
	// factory), and draws a stand-in material until then. A playblast frame
	// waits for those shaders and is rendered again from a new view state,
	// as after a camera cut, so neither the stand-in nor its history shows.
	for (int32 Retry = 0; Request.bDeterministic && GShaderCompilingManager && Retry < 4; ++Retry)
	{
		FlushRenderingCommands();
		if (!GShaderCompilingManager->IsCompiling())
		{
			break;
		}
		GShaderCompilingManager->FinishAllCompilation();
		World->SendAllEndOfFrameUpdates();
		ViewState.Destroy();
		ViewState.Allocate(GMaxRHIFeatureLevel);
		const uint32 CutWarmup = uint32(FMath::Clamp(CVarCameraCutWarmup.GetValueOnGameThread(), 0, 256));
		for (uint32 Index = 0; Index < CutWarmup; ++Index)
		{
			Pass(Index == 0, WarmupAdapt);
		}
		SetReadbackTarget();
		Pass(CutWarmup == 0, FrameAdapt);
		bRenderedAgain = true;
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("Playblast frame rendered again after shaders compiled (%u warm-up passes)."), CutWarmup);
	}

	// 3. Queue the color readback and mark the slot pending.
	const uint64 Seq = Request.Seq;
	const uint32 W = Request.Width;
	const uint32 H = Request.Height;
	const float ApplyMs = float(Request.ApplyMs);
	const double SubmitSeconds = FPlatformTime::Seconds();
	const float RenderMs = float((SubmitSeconds - Start) * 1000.0);
	ENQUEUE_RENDER_COMMAND(LuvEndFrame)([RingRef, Extension, SlotIndex, TargetResource, Seq, Order, W, H, ApplyMs,
											RenderMs, SubmitSeconds](FRHICommandListImmediate& RHICmdList) {
		FScopeLock Guard(&RingRef->Lock);
		FRingState::FSlot& Slot = RingRef->Slots[*SlotIndex];
		// The depth pass clears its target once it has run. If it is still
		// set, the renderer took a path without a deferred base pass.
		const bool bDepthRan = !Extension->HasTarget_RenderThread();
		Extension->SetTarget_RenderThread(nullptr, FIntPoint::ZeroValue);
		if (Slot.GpuPair != INDEX_NONE)
		{
			TransitionAndCopyTexture(RHICmdList, TargetResource->GetRenderTargetTexture(), RingRef->Gpu->Color(Slot.GpuPair), FRHICopyTextureInfo());
			Slot.GpuValue = RingRef->Gpu->EndFrame(RHICmdList, Slot.GpuPair);
		}
		else
		{
			Slot.Color->EnqueueCopy(RHICmdList, TargetResource->GetRenderTargetTexture());
		}
		Slot.Seq = Seq;
		Slot.Width = W;
		Slot.Height = H;
		Slot.Order = Order;
		Slot.bDepthValid = bDepthRan;
		Slot.ApplyMs = ApplyMs;
		Slot.RenderMs = RenderMs;
		Slot.SubmitSeconds = SubmitSeconds;
		RingRef->SetPending(Slot, true);
		// Hand the copy to the GPU now rather than at the end of the render
		// thread's frame, so its fence can signal as soon as the GPU is done.
		RHICmdList.ImmediateFlush(EImmediateFlushType::DispatchToRHIThread);
	});

	// 4. The warm-up passes of a frame read back from its first pass. The
	// copy above is queued before them, so they do not change its image.
	if (bWarmupAfter && !bRenderedAgain)
	{
		for (uint32 Index = 0; Index + 1 < Passes; ++Index)
		{
			Pass(false, WarmupAdapt);
		}
	}

	LastRenderMsValue = (FPlatformTime::Seconds() - Start) * 1000.0;
	return Order;
}

void FLuvFrameRenderer::RenderPass(UWorld* World, FTextureRenderTargetResource* TargetResource,
	const FLuvViewRequest& Request, bool bCameraCut, float AdaptSeconds)
{
	const FIntPoint Size(int32(Request.Width), int32(Request.Height));
	const LuvCoords::FCameraPose Pose = LuvCoords::CameraToUE(Request.CameraWorld, Request.Up);
	const FMatrix Projection = LuvCoords::ProjectionToUE(Request.Projection, Request.bOrtho, Request.NearClip, Request.FarClip);

	FEngineShowFlags ShowFlags(ESFIM_Game);
	const EViewModeIndex ViewMode = Request.OutputMode == 1 ? VMI_Unlit
		: Request.OutputMode == 2 || Request.OutputMode == 3 ? VMI_VisualizeBuffer
															 : VMI_Lit;
	ApplyViewMode(ViewMode, true, ShowFlags);
	EngineShowFlagOverride(ESFIM_Game, ViewMode, ShowFlags, false);  // as a level viewport does
	const FGameTime WorldTime = World->GetTime();
	const FGameTime Time = AdaptSeconds < 0.0f ? WorldTime
		: FGameTime::CreateDilated(WorldTime.GetRealTimeSeconds(), AdaptSeconds, WorldTime.GetWorldTimeSeconds(), AdaptSeconds);
	FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(TargetResource, World->Scene, ShowFlags)
									   .SetTime(Time)
									   .SetRealtimeUpdate(true));
	// The engine's own view extensions, as a level viewport gathers them:
	// without them, Landscape never computes its per-view LOD and draws its
	// components as loose tilted quads.
	Family.ViewExtensions = GEngine->ViewExtensions->GatherActiveExtensions(FSceneViewExtensionContext(World->Scene));
	Family.ViewExtensions.Add(DepthExtension.ToSharedRef());
	for (const FSceneViewExtensionRef& Extension : Family.ViewExtensions)
	{
		Extension->SetupViewFamily(Family);
	}
	const float Fraction = FMath::Clamp(Request.ScreenPercentage / 100.0f,
		ISceneViewFamilyScreenPercentage::kMinResolutionFraction, ISceneViewFamilyScreenPercentage::kMaxResolutionFraction);
	Family.SetScreenPercentageInterface(new FLegacyScreenPercentageDriver(Family, Fraction));

	FSceneViewInitOptions Options;
	Options.ViewFamily = &Family;
	Options.SetViewRectangle(FIntRect(FIntPoint::ZeroValue, Size));
	Options.ViewOrigin = Pose.Location;
	Options.ViewRotationMatrix = LuvCoords::ViewRotationMatrixForPose(Pose);
	Options.ProjectionMatrix = Projection;
	Options.SceneViewStateInterface = ViewState.GetReference();
	Options.BackgroundColor = FLinearColor::Black;
	Options.FOV = Options.DesiredFOV = Request.bOrtho ? 90.0f : LuvCoords::HorizontalFovDegrees(Request.Projection);
	Options.bInCameraCut = bCameraCut;

	FSceneView* View = new FSceneView(Options);
	if (ViewMode == VMI_VisualizeBuffer)
	{
		View->CurrentBufferVisualizationMode = Request.OutputMode == 2 ? FName(TEXT("WorldNormal")) : FName(TEXT("SceneDepth"));
	}
	Family.Views.Add(View);
	View->StartFinalPostprocessSettings(Pose.Location);
	View->EndFinalPostprocessSettings(Options);
	for (const FSceneViewExtensionRef& Extension : Family.ViewExtensions)
	{
		Extension->SetupView(Family, *View);
	}

	// The renderer writes its warnings (several directional lights competing
	// for forward shading, sky light waiting for data ...) as text into the
	// image it renders. They are meant for the editor's own viewports, not for
	// the picture Maya shows and playblasts. The switch is engine-wide, so it
	// is turned off only while the render thread draws this view family.
	ENQUEUE_RENDER_COMMAND(LuvHideScreenWarnings)([](FRHICommandListImmediate&) {
		GLuvSavedScreenMessages = GAreScreenMessagesEnabled;
		GAreScreenMessagesEnabled = false;
	});
	FCanvas Canvas(TargetResource, nullptr, World, World->GetFeatureLevel());
	GetRendererModule().BeginRenderingViewFamily(&Canvas, &Family);
	ENQUEUE_RENDER_COMMAND(LuvRestoreScreenWarnings)([](FRHICommandListImmediate&) {
		GAreScreenMessagesEnabled = GLuvSavedScreenMessages;
	});
}

void FLuvFrameRenderer::SetPlaybackPacing(double PeriodSeconds, double DrawSeconds)
{
	Ring->PaceDraw.store(DrawSeconds);
	Ring->PacePeriod.store(PeriodSeconds);
}

void FLuvFrameRenderer::Poll()
{
	std::shared_ptr<FRingState> RingRef = Ring;
	ENQUEUE_RENDER_COMMAND(LuvPoll)([RingRef](FRHICommandListImmediate&) { RingRef->Poll(); });
}

bool FLuvFrameRenderer::WaitForFrame(uint64 Ticket, double TimeoutSeconds)
{
	const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
	while (Ring->LastPublishedOrder.load() < Ticket)
	{
		Poll();
		FlushRenderingCommands();
		if (Ring->LastPublishedOrder.load() >= Ticket)
		{
			break;
		}
		if (FPlatformTime::Seconds() > Deadline)
		{
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Frame (ticket %llu) was not ready within %.1f s."), (unsigned long long)Ticket, TimeoutSeconds);
			return false;
		}
		FPlatformProcess::Sleep(0.001f);
	}
	return true;
}

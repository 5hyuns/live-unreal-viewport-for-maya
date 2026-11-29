#include "LuvSession.h"

#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "Editor/EditorPerformanceSettings.h"
#include "HAL/IConsoleManager.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "MovieSceneSequencePlayer.h"
#include "LiveUnrealViewportRoot.h"
#include "LiveUnrealViewportSubsystem.h"
#include "Engine/World.h"
#include "HAL/Event.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/RunnableThread.h"
#include "LuvFrameRenderer.h"
#include "Engine/StaticMesh.h"
#include "LuvBake.h"
#include "LuvCameraPull.h"
#include "LuvLevel.h"
#include "LuvLevelPick.h"
#include "LuvProperties.h"
#include "LuvIpcInclude.h"
#include "LuvLog.h"
#include "LuvAssetPicker.h"
#include "LuvMaterialSlots.h"
#include "LuvMeshComponent.h"
#include "LuvSceneReplica.h"
#include "LuvWorldAdvance.h"
#include "Editor.h"
#include "NiagaraComponent.h"
#include "UObject/UObjectIterator.h"
#include "ShaderCompiler.h"

using namespace luv::protocol;

namespace
{
TAutoConsoleVariable<int32> CVarSequencerSync(TEXT("luv.SequencerSync"), 0,
	TEXT("1: while a level sequence is open in Sequencer, move its playhead to Maya's time plus luv.SequencerSyncOffset."),
	ECVF_Default);
TAutoConsoleVariable<float> CVarSequencerSyncOffset(TEXT("luv.SequencerSyncOffset"), 0.0f,
	TEXT("Seconds added to Maya's time when luv.SequencerSync moves the Sequencer playhead."), ECVF_Default);
TAutoConsoleVariable<int32> CVarLowLatency(TEXT("luv.LowLatency"), 1,
	TEXT("1: while Maya is connected, the render thread does not run a frame behind the game thread ")
	TEXT("(r.OneFrameThreadLag 0), so each frame reaches Maya sooner. While Maya plays back, the previous value ")
	TEXT("applies, so every frame is rendered. The previous value comes back on disconnect."),
	ECVF_Default);

TAutoConsoleVariable<int32> CVarPlayblastResetParticles(TEXT("luv.PlayblastResetParticles"), 0,
	TEXT("1: particle systems in the level start over when a playblast starts, so a one-shot effect plays from its ")
	TEXT("start in every playblast. Their random numbers are not repeated, so two playblasts of the same frames ")
	TEXT("can differ where particles are. 0 (default): they carry on from wherever they are."),
	ECVF_Default);

// Starts every particle system of World over (its simulation and spawning),
// as at the moment it was activated.
void ResetParticles(UWorld* World)
{
	if (!World)
	{
		return;
	}
	int32 Count = 0;
	for (TObjectIterator<UNiagaraComponent> It; It; ++It)
	{
		UNiagaraComponent* Component = *It;
		if (Component->GetWorld() == World && Component->IsRegistered() && Component->GetAsset())
		{
			Component->ResetSystem();
			++Count;
		}
	}
	UE_LOG(LogLiveUnrealViewport, Verbose, TEXT("Playblast start: %d particle system(s) started over."), Count);
}

// Moves the open level sequence's playhead to Maya's time (luv.SequencerSync).
void SyncSequencer(const FLuvMayaTime& Time)
{
	if (CVarSequencerSync.GetValueOnGameThread() == 0 || !ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence())
	{
		return;
	}
	const float Seconds = float(Time.Seconds + CVarSequencerSyncOffset.GetValueOnGameThread());
	ULevelSequenceEditorBlueprintLibrary::SetGlobalPosition(
		FMovieSceneSequencePlaybackParams(Seconds, EUpdatePositionMethod::Scrub));
}

std::string ToUtf8(const FString& S)
{
	const FTCHARToUTF8 Converted(*S);
	return std::string(Converted.Get(), Converted.Length());
}

// MaterialInfo for each slot whose material was loaded, NodeError for each
// slot that fell back to the default material and for each engine actor that
// could not be placed, a warning Log event for each ignored parameter.
void WriteMaterialEvents(RecordWriter& W, const FLuvSceneReplica::FApplyResult& Applied)
{
	for (const FLuvMaterialInfo& Info : Applied.MaterialInfos)
	{
		std::vector<std::string> Strings;  // owns what Params points at
		Strings.reserve(size_t(Info.Params.Num()) * 2);
		std::vector<Param> Params;
		for (const FLuvParam& In : Info.Params)
		{
			Param& P = Params.emplace_back();
			P.name = Strings.emplace_back(ToUtf8(In.Name.ToString()));
			P.text = Strings.emplace_back(ToUtf8(In.Text));
			P.kind = In.Kind;
			P.value[0] = In.Value.R;
			P.value[1] = In.Value.G;
			P.value[2] = In.Value.B;
			P.value[3] = In.Value.A;
		}
		MaterialInfoEvent* E = W.begin<MaterialInfoEvent>();
		if (E)
		{
			E->slotId = Info.SlotId;
			E->result = uint32(Info.Result);
			E->materialPath = W.appendString(ToUtf8(Info.Path));
			E->params = appendParams(W, Params);
		}
		W.end(E);
	}
	for (const FLuvSlotProblem& Problem : Applied.SlotProblems)
	{
		if (Problem.bError)
		{
			NodeErrorEvent* E = W.begin<NodeErrorEvent>();
			if (E)
			{
				E->id = Problem.SlotId;
				E->code = Problem.Code;
				E->message = W.appendString(ToUtf8(Problem.Message));
			}
			W.end(E);
		}
		else
		{
			LogEvent* E = W.begin<LogEvent>();
			if (E)
			{
				E->level = uint32(LogLevel::Warning);
				E->message = W.appendString(ToUtf8(FString::Printf(TEXT("material slot %llu: %s"),
					(unsigned long long)Problem.SlotId, *Problem.Message)));
			}
			W.end(E);
		}
	}
	for (const FLuvNodeError& Error : Applied.NodeErrors)
	{
		NodeErrorEvent* E = W.begin<NodeErrorEvent>();
		if (E)
		{
			E->id = Error.Id;
			E->code = Error.Code;
			E->message = W.appendString(ToUtf8(Error.Message));
		}
		W.end(E);
	}
	for (const FString& Info : Applied.Infos)
	{
		LogEvent* E = W.begin<LogEvent>();
		if (E)
		{
			E->level = uint32(LogLevel::Info);
			E->message = W.appendString(ToUtf8(Info));
		}
		W.end(E);
	}
	for (const FString& Warning : Applied.Warnings)
	{
		LogEvent* E = W.begin<LogEvent>();
		if (E)
		{
			E->level = uint32(LogLevel::Warning);
			E->message = W.appendString(ToUtf8(Warning));
		}
		W.end(E);
	}
}
}  // namespace

// ---------------------------------------------------------------------------
// Thread bodies
// ---------------------------------------------------------------------------

class FLuvSession::FIoRunnable : public FRunnable
{
public:
	explicit FIoRunnable(FLuvSession& InOwner) : Owner(InOwner) {}
	virtual uint32 Run() override
	{
		Owner.RunIo();
		return 0;
	}

private:
	FLuvSession& Owner;
};

class FLuvSession::FHeartbeatRunnable : public FRunnable
{
public:
	explicit FHeartbeatRunnable(FLuvSession& InOwner) : Owner(InOwner) {}
	virtual uint32 Run() override
	{
		Owner.RunHeartbeat();
		return 0;
	}

private:
	FLuvSession& Owner;
};

// ---------------------------------------------------------------------------

FLuvTimeStep FLuvSession::FAppTimeStep::Get() const
{
	return FLuvTimeStep{FApp::UseFixedTimeStep(), FApp::GetFixedDeltaTime()};
}

void FLuvSession::FAppTimeStep::Set(const FLuvTimeStep& Step)
{
	FApp::SetFixedDeltaTime(Step.FixedDelta);
	FApp::SetUseFixedTimeStep(Step.bFixed);
}

FLuvSession::FLuvSession() = default;

FLuvSession::~FLuvSession()
{
	Stop();
}

TStatId FLuvSession::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(FLuvSession, STATGROUP_Tickables);
}

bool FLuvSession::Start()
{
	if (Server)
	{
		return true;
	}
	auto NewServer = std::make_unique<luv::ipc::ServerSession>();
	// Maya shows the project when several editors are running.
	const FString ProjectFile = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
	if (!NewServer->start({}, std::string(TCHAR_TO_UTF8(FApp::GetProjectName())),
			std::string(TCHAR_TO_UTF8(*ProjectFile))))
	{
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("Could not create the session objects (error %u)."),
			unsigned(::GetLastError()));
		return false;
	}
	Server = std::move(NewServer);
	bStopping = false;
	IoEventQueued = FPlatformProcess::GetSynchEventFromPool(false);
	WorldTickHandle = FWorldDelegates::OnWorldTickStart.AddLambda([this](UWorld* World, ELevelTick, float) {
		if (World && GEditor && World == GEditor->GetEditorWorldContext().World())
		{
			Playblast.OnWorldTick();
		}
	});
	PropertyChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddLambda(
		[this](UObject* Object, FPropertyChangedEvent&) {
			// The replica's own objects are transient; they change with Maya's requests.
			if (Status.bConnected && Object && !Object->HasAnyFlags(RF_Transient) &&
				!Object->IsIn(GetTransientPackage()))
			{
				bEditorChanged = true;
			}
		});

	IoRunnable = MakeUnique<FIoRunnable>(*this);
	HeartbeatRunnable = MakeUnique<FHeartbeatRunnable>(*this);
	IoThread = FRunnableThread::Create(IoRunnable.Get(), TEXT("LiveUnrealViewportIO"), 0, TPri_AboveNormal);
	HeartbeatThread = FRunnableThread::Create(HeartbeatRunnable.Get(), TEXT("LiveUnrealViewportHeartbeat"));

	Status = FLuvSessionStatus();
	Status.bStarted = true;
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Session ready, waiting for Maya (protocol %u.%u, process id %u)."),
		unsigned(kVersionMajor), unsigned(kVersionMinor), unsigned(luv::ipc::currentPid()));
	return true;
}

void FLuvSession::Stop()
{
	if (!Server)
	{
		return;
	}
	bStopping = true;
	if (IoThread)
	{
		IoThread->WaitForCompletion();
		delete IoThread;
		IoThread = nullptr;
	}
	if (HeartbeatThread)
	{
		HeartbeatThread->WaitForCompletion();
		delete HeartbeatThread;
		HeartbeatThread = nullptr;
	}
	IoRunnable.Reset();
	HeartbeatRunnable.Reset();

	if (Status.bConnected)
	{
		OnDisconnected();
	}
	Playblast.OnDisconnect();
	bHoldingFrame = false;
	FWorldDelegates::OnWorldTickStart.Remove(WorldTickHandle);
	WorldTickHandle.Reset();
	FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(PropertyChangedHandle);
	PropertyChangedHandle.Reset();
	bEditorChanged = false;
	EndThrottleOverride();
	EndLowLatency();
	WorldAdvance.Reset();
	Renderer.Reset();  // flushes the render thread, which uses the server
	Replica.Reset();
	AssetPicker.Reset();
	Server->stop();
	Server.reset();
	IoEvents.Empty();
	FPlatformProcess::ReturnSynchEventToPool(IoEventQueued);
	IoEventQueued = nullptr;
	Status = FLuvSessionStatus();
}

// IO thread: never touches UObjects, only the server's request side.
void FLuvSession::RunIo()
{
	uint32 KnownPid = 0;
	while (!bStopping)
	{
		const luv::ipc::WaitResult Result = Server->waitForRequest(100);
		if (Result == luv::ipc::WaitResult::PeerDied)
		{
			if (KnownPid != 0)
			{
				FIoEvent Event;
				Event.Kind = FIoEvent::EKind::Disconnected;
				Event.ClientPid = KnownPid;  // the client that went away
				IoEvents.Enqueue(MoveTemp(Event));
				IoEventQueued->Trigger();
				KnownPid = 0;
			}
			continue;
		}
		if (Result != luv::ipc::WaitResult::Signaled)
		{
			continue;
		}
		FIoEvent Event;
		if (!Server->takeRequest(Event.Bytes))
		{
			continue;
		}
		KnownPid = Server->clientPid();
		Event.ClientPid = KnownPid;
		Event.ReceivedSeconds = FPlatformTime::Seconds();
		IoEvents.Enqueue(MoveTemp(Event));
		IoEventQueued->Trigger();
	}
}

void FLuvSession::RunHeartbeat()
{
	while (!bStopping)
	{
		Server->heartbeat();
		FPlatformProcess::Sleep(0.1f);
	}
}

// ---------------------------------------------------------------------------
// Game thread
// ---------------------------------------------------------------------------

void FLuvSession::Tick(float DeltaTime)
{
	if (!Server)
	{
		return;
	}
	const bool bCompiling = GShaderCompilingManager && GShaderCompilingManager->IsCompiling();
	Server->setBusy(bCompiling ? BusyReason::ShaderCompile : BusyReason::None);
	// Shaders finished compiling (a material edited in UE): the new look
	// goes to Maya with the next render.
	if (bWasCompiling && !bCompiling && Status.bConnected)
	{
		bEditorChanged = true;
	}
	bWasCompiling = bCompiling;
	if (Renderer)
	{
		Renderer->Poll();
	}
	PostPicks();
	PostMaterialLists();
	if (Status.bConnected)
	{
		FLuvLevelActors::FOut LevelOut;
		LevelActors.Tick(FPlatformTime::Seconds(), LevelOut);
		PostLevelActorEvents(LevelOut, {});
		FLuvLevelList::FOut ListOut;
		LevelList.Tick(GEditor ? GEditor->GetEditorWorldContext().World() : nullptr, Replica ? Replica->GetRoot() : nullptr,
			FPlatformTime::Seconds(), ListOut);
		LevelListPending.Upserts.Append(MoveTemp(ListOut.Upserts));
		LevelListPending.Removed.Append(MoveTemp(ListOut.Removed));
		if (ListOut.ListDone >= 0)
		{
			LevelListPending.ListDone = ListOut.ListDone;
		}
		PostLevelList();
	}
	// Texture and GPU cache files edited on disk while in use: their
	// materials and meshes take the new data with Maya's next redraw.
	if (Replica && FPlatformTime::Seconds() >= NextFileCheckAt)
	{
		NextFileCheckAt = FPlatformTime::Seconds() + 1.0;
		Replica->GetMaterials().ReloadChangedFiles();
		Replica->ReloadChangedCacheFiles();
	}

	// Engine warm-up: the first playblast frame waits here while the world
	// ticks (one tick per editor frame, by the fixed time step). Maya waits
	// for that frame meanwhile, so no request arrives.
	if (bHoldingFrame)
	{
		if (HoldTicksLeft > 0 && --HoldTicksLeft > 0)
		{
			return;
		}
		bHoldingFrame = false;
		RenderView(HeldView);
		WaitForNextPlayblastRequest();
		return;
	}

	// Every request is applied to the replicated scene, but of the
	// interactive ones only the newest is rendered. Deterministic requests
	// are each rendered.
	TArray<FIoEvent> Pending;
	FIoEvent Event;
	while (IoEvents.Dequeue(Event))
	{
		if (Event.Kind == FIoEvent::EKind::Disconnected)
		{
			// That client's requests that arrived before the disconnect are
			// dropped. A disconnect for a client that is already replaced by
			// a new one (quick reconnect) leaves the new one alone.
			Pending.RemoveAll([&Event](const FIoEvent& Request) { return Request.ClientPid == Event.ClientPid; });
			if (Status.bConnected && Status.MayaPid == Event.ClientPid)
			{
				OnDisconnected();
			}
			continue;
		}
		if (!Status.bConnected || Status.MayaPid != Event.ClientPid)
		{
			if (Status.bConnected)
			{
				OnDisconnected();
			}
			OnConnected(Event.ClientPid);
		}
		Pending.Add(MoveTemp(Event));
	}

	const uint64 RendersBefore = RenderCount;
	for (int32 Index = 0; Index < Pending.Num(); ++Index)
	{
		const std::vector<std::byte>& Bytes = Pending[Index].Bytes;
		const auto* Header = reinterpret_cast<const RequestHeader*>(Bytes.data());
		const bool bLast = Index == Pending.Num() - 1;
		const bool bDeterministic = (Header->flags & kRequestDeterministic) != 0;
		HandleRequest(Bytes, bLast || bDeterministic);
		// Maya sends a request as it draws: the time it arrived marks one of
		// Maya's draws.
		if (Renderer)
		{
			Renderer->SetPlaybackPacing(bMayaPlaying && MayaFps > 0.0 ? 1.0 / MayaFps : 0.0, Pending[Index].ReceivedSeconds);
		}
	}
	RenderEditorChange(RenderCount != RendersBefore, bCompiling);
	Status.bPlayblast = Playblast.IsActive();
	if (Playblast.IsActive() && !bHoldingFrame)
	{
		WaitForNextPlayblastRequest();
	}
}

void FLuvSession::WaitForNextPlayblastRequest()
{
	const double Deadline = FPlatformTime::Seconds() + FLuvPlayblast::kIdleSeconds;
	while (IoEvents.IsEmpty())
	{
		const double Left = Deadline - FPlatformTime::Seconds();
		if (Left <= 0.0)
		{
			Playblast.OnIdleTimeout();
			Status.bPlayblast = false;
			return;
		}
		IoEventQueued->Wait(FTimespan::FromSeconds(Left));
	}
}

void FLuvSession::OnConnected(uint32 Pid)
{
	Status.bConnected = true;
	Status.MayaPid = Pid;
	BeginThrottleOverride();
	BeginLowLatency();
	if (!WorldAdvance)
	{
		WorldAdvance = MakeUnique<FLuvWorldAdvance>();
	}
	WorldAdvance->Begin();
	Status.WorldAdvanceMode = WorldAdvance->ActiveMode();
	MaterialListWatch.Start();
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Maya connected (pid %u)."), Pid);
}

void FLuvSession::OnDisconnected()
{
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Maya disconnected (pid %u)."), Status.MayaPid);
	Status.bConnected = false;
	Status.MayaPid = 0;
	MaterialListWatch.Stop();
	Playblast.OnDisconnect();
	Status.bPlayblast = false;
	bHoldingFrame = false;
	bMayaPlaying = false;
	if (Renderer)
	{
		Renderer->SetPlaybackPacing(0.0, 0.0);
	}
	LevelActors.Reset();  // the actors stay where they are
	LevelList.Stop();
	LevelListPending = FLuvLevelList::FOut();
	bLevelListPieceOut = false;
	if (Replica)
	{
		Replica->Clear();
	}
	if (AssetPicker)
	{
		AssetPicker->Close();
		AssetPicker->TakePicks();
	}
	Status.NodeCount = 0;
	EndThrottleOverride();
	EndLowLatency();
	if (WorldAdvance)
	{
		WorldAdvance->End();
	}
	Status.WorldAdvanceMode = 0;
}

void FLuvSession::LoadLevel(const FString& Path, FLuvSceneReplica::FApplyResult& Applied)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	// Loading blocks the game thread; Maya sees "busy: level load" through
	// the heartbeat meanwhile. Tick sets the busy reason again next frame.
	Server->setBusy(BusyReason::LevelLoad);
	const FLuvLevelResult Result = LuvLevel::Load(Path, World, [this]()
	{
		// Nothing of ours may keep the old world alive.
		if (Replica)
		{
			Replica->Clear();
		}
		Status.NodeCount = 0;
	});
	if (Result.Outcome == FLuvLevelResult::EOutcome::Failed)
	{
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Result.Message);
		Applied.Warnings.Add(Result.Message);
	}
	else
	{
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("%s"), *Result.Message);
		Applied.Infos.Add(Result.Message);
	}
}

void FLuvSession::HandleRequest(const std::vector<std::byte>& Bytes, bool bRender)
{
	const double ApplyStart = FPlatformTime::Seconds();
	const RequestHeader* Header = nullptr;
	bool bValid = false;
	RecordReader Reader = readRequest(Bytes.data(), uint32(Bytes.size()), Header, bValid);
	if (!bValid)
	{
		return;
	}
	FLuvViewRequest View;
	TArray<uint64> BakeIds;
	FString LevelPath;
	int32 CameraPulls = 0;
	TArray<uint64> ActorImports;
	TArray<uint64> LevelSaves;  // SaveLevelActors save ids
	TArray<TPair<uint64, FString>> ActorPicks;
	View.Seq = Header->seq;
	bLevelListPieceOut = false;  // a new request: Maya took the events posted before it
	View.bDeterministic = (Header->flags & kRequestDeterministic) != 0;
	bool bHaveView = false;
	double Fps = 0.0;
	bool bHaveTime = false;
	FLuvMayaTime MayaTime;
	uint32 EngineWarmup = 0;
	bool bCameraCutFlag = false;
	RecordView Record;
	while (Reader.next(Record))
	{
		if (const TimeRecord* T = Record.as<TimeRecord>())
		{
			Fps = T->fps;
			MayaTime.Seconds = T->seconds;
			MayaTime.Frame = T->frame;
			MayaTime.Fps = T->fps;
			MayaTime.bPlaying = (T->flags & kTimePlaying) != 0;
			bHaveTime = true;
		}
		RenderSettingsRecord Settings;
		if (readRenderSettings(Record, Settings))
		{
			View.WarmupPasses = Settings.warmupCount;
			View.ScreenPercentage = Settings.screenPercentage > 0.0f ? Settings.screenPercentage : 100.0f;
			View.OutputMode = Settings.outputMode <= uint32(OutputMode::Depth) ? Settings.outputMode : 0;
			View.ViewFlags = Settings.viewFlags;
			View.ExposureCompensation = FMath::IsFinite(Settings.exposureCompensation) ? Settings.exposureCompensation : 0.0f;
			View.FixedEV100 = FMath::IsFinite(Settings.fixedEv100) ? Settings.fixedEv100 : 1.0f;
			EngineWarmup = Settings.engineWarmupCount;
			bCameraCutFlag = (Settings.flags & kRenderCameraCut) != 0;
		}
		if (const CommandRecord* C = Record.as<CommandRecord>())
		{
			if (C->command == uint32(CommandKind::OpenMaterialPicker))
			{
				if (!AssetPicker)
				{
					AssetPicker = MakeUnique<FLuvAssetPicker>();
				}
				AssetPicker->Open(C->targetId);
			}
			else if (C->command == uint32(CommandKind::OpenAssetPicker))
			{
				std::string_view Word;
				ELuvAssetKind Kind;
				if (stringInRecord(Reader, Record, C->argument) && Reader.string(C->argument, Word) &&
					LuvAssetKindFromName(LuvProperties::ToString(Word), Kind))
				{
					if (!AssetPicker)
					{
						AssetPicker = MakeUnique<FLuvAssetPicker>();
					}
					AssetPicker->Open(C->targetId, Kind);
				}
			}
			else if (C->command == uint32(CommandKind::BakeToStaticMesh))
			{
				BakeIds.AddUnique(C->targetId);  // after the request's frames are applied
			}
			else if (C->command == uint32(CommandKind::PullUeCamera))
			{
				++CameraPulls;
			}
			else if (C->command == uint32(CommandKind::ImportSelectedActors))
			{
				ActorImports.Add(C->targetId);
			}
			else if (C->command == uint32(CommandKind::SaveLevelActors))
			{
				LevelSaves.Add(C->targetId);  // after this request's moves
			}
			else if (C->command == uint32(CommandKind::PickLevelActors))
			{
				std::string_view Rect;
				if (stringInRecord(Reader, Record, C->argument) && Reader.string(C->argument, Rect))
				{
					ActorPicks.Emplace(C->targetId, LuvProperties::ToString(Rect));
				}
			}
			else if (C->command == uint32(CommandKind::ListMaterials))
			{
				std::string_view Folder;
				if (stringInRecord(Reader, Record, C->argument) && Reader.string(C->argument, Folder))
				{
					const FString Text = LuvProperties::ToString(Folder);
					MaterialListFolders.Add(Text.IsEmpty() ? FString(TEXT("/Game")) : Text);
				}
			}
			else if (C->command == uint32(CommandKind::LoadLevel))
			{
				std::string_view Path;
				if (stringInRecord(Reader, Record, C->argument) && Reader.string(C->argument, Path))
				{
					LevelPath = LuvProperties::ToString(Path);
				}
			}
		}
		if (const CameraPropsRecord* Lens = Record.as<CameraPropsRecord>())
		{
			View.bDepthOfField = (Lens->flags & kCameraDepthOfField) != 0 && Lens->fStop > 0.0 &&
				Lens->focusDistance > 0.0 && Lens->filmBackWidth > 0.0;
			View.FStop = float(Lens->fStop);
			View.FocusDistance = float(Lens->focusDistance);
			View.SensorWidthMm = float(Lens->filmBackWidth);
			View.ShutterAngle = FMath::IsFinite(Lens->shutterAngle) ? Lens->shutterAngle : 0.0f;
		}
		if (const ViewRecord* V = Record.as<ViewRecord>())
		{
			View.Width = V->width;
			View.Height = V->height;
			std::memcpy(View.CameraWorld, V->cameraWorld.m, sizeof View.CameraWorld);
			std::memcpy(View.Projection, V->projection.m, sizeof View.Projection);
			View.NearClip = V->nearClip;
			View.FarClip = V->farClip;
			View.bOrtho = V->ortho != 0;
			View.Up = V->upAxis == uint32(UpAxis::Z) ? LuvCoords::EMayaUp::Z : LuvCoords::EMayaUp::Y;
			bHaveView = true;
		}
	}
	if (bHaveView)
	{
		LastUp = View.Up;
		LastView = View;
	}
	const FLuvPlayblast::FFrame Frame =
		Playblast.OnRequest((Header->flags & kRequestPlayblast) != 0, Fps, EngineWarmup, bCameraCutFlag);
	View.bCameraCut = Frame.bCameraCut;
	if (Frame.bPlayblast && Frame.bCameraCut && CVarPlayblastResetParticles.GetValueOnGameThread() != 0)
	{
		ResetParticles(GEditor ? GEditor->GetEditorWorldContext().World() : nullptr);
	}
	// Maya's time goes out before the scene is applied and rendered, so
	// whatever follows it (OnMayaTimeChanged) is seen in this frame.
	if (bHaveTime)
	{
		bMayaPlaying = MayaTime.bPlaying && !View.bDeterministic;
		MayaFps = MayaTime.Fps;
		SetThreadLagForPlayback(bMayaPlaying);
		if (WorldAdvance)
		{
			WorldAdvance->SetMayaPlaying(bMayaPlaying);
		}
		MayaTime.bPlayblast = Frame.bPlayblast;
		if (ULiveUnrealViewportSubsystem* Subsystem = ULiveUnrealViewportSubsystem::Get())
		{
			Subsystem->SetMayaTime(MayaTime);
		}
		SyncSequencer(MayaTime);
	}

	if (!Replica)
	{
		Replica = MakeUnique<FLuvSceneReplica>();
	}
	FLuvSceneReplica::FApplyResult Applied;
	Replica->Apply(GEditor ? GEditor->GetEditorWorldContext().World() : nullptr, Bytes.data(), uint32(Bytes.size()),
		LastUp, Applied);
	Status.NodeCount = Replica->NumNodes();
	// Level actors move after Apply: the replica keeps the level's dirty
	// state as it was, a level actor's move makes it dirty.
	{
		if (Header->flags & kRequestFullSync)
		{
			LevelActors.Reset();  // every node binds again and takes its actor's place
			LevelList.Start();    // and Maya hears the level list again
			LevelListPending = FLuvLevelList::FOut();
		}
		FLuvLevelActors::FOut LevelOut;
		LevelActors.Update(GEditor ? GEditor->GetEditorWorldContext().World() : nullptr, Replica->LevelActorNodes(),
			Replica->GetRoot(), FPlatformTime::Seconds(), LevelOut);
		TArray<TPair<uint64, TArray<FLuvLevelActorInfo>>> Imports;
		for (uint64 Pick : ActorImports)
		{
			Imports.Emplace(Pick, FLuvLevelActors::Selected(Replica->GetRoot()));
			if (Imports.Last().Value.Num() == 0)
			{
				const FString Message = TEXT("no actor selected in UE to import (select level actors in the outliner or viewport)");
				UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Message);
				Applied.Warnings.Add(Message);
			}
		}
		PostLevelActorEvents(LevelOut, Imports);
	}
	for (uint64 SaveId : LevelSaves)
	{
		PostLevelSave(SaveId, FLuvLevelActors::SaveMoved());
	}
	for (uint64 Id : BakeIds)
	{
		USceneComponent* Component = Replica->FindComponent(Id);
		// Named after the Maya node, not the component (whose name carries
		// the suffix that keeps it unique among the root's components).
		FString Name = Replica->FindMayaName(Id);
		if (Name.IsEmpty())
		{
			Name = Component ? Component->GetName() : FString::Printf(TEXT("node %llu"), (unsigned long long)Id);
		}
		const FLuvBakeResult Baked = LuvBake::Bake(Cast<ULuvMeshComponent>(Component), Name, true);
		if (!Baked.Error.IsEmpty())
		{
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Baked.Error);
			Applied.Warnings.Add(Baked.Error);
		}
		if (Baked.Mesh)
		{
			const FString Message = FString::Printf(TEXT("baked '%s' to %s"), *Name, *Baked.Mesh->GetPathName());
			UE_LOG(LogLiveUnrealViewport, Log, TEXT("%s"), *Message);
			Applied.Infos.Add(Message);
		}
	}
	// The level goes last: the request's scene was applied to the old
	// level and goes away with it; Maya sends a full sync after a LoadLevel.
	if (!LevelPath.IsEmpty())
	{
		LoadLevel(LevelPath, Applied);
	}
	// UE's viewport camera, in Maya's convention for the up axis Maya uses.
	TArray<FLuvUeCamera> Cameras;
	for (int32 Pull = 0; Pull < CameraPulls; ++Pull)
	{
		FLuvUeCamera Camera;
		if (LuvCameraPull::ActiveViewportCamera(Camera))
		{
			Cameras.Add(Camera);
			double Maya[4][4];
			LuvCoords::CameraToMaya(Camera.Pose, LastUp, Maya);
			const FString Message = FString::Printf(TEXT("viewport camera sent: position %.4f %.4f %.4f, horizontal FOV %.4f"),
				Maya[3][0], Maya[3][1], Maya[3][2], Camera.HorizontalFovDegrees);
			UE_LOG(LogLiveUnrealViewport, Log, TEXT("%s"), *Message);
			Applied.Infos.Add(Message);
		}
		else
		{
			const FString Message = TEXT("no perspective level viewport to take the camera from");
			UE_LOG(LogLiveUnrealViewport, Warning, TEXT("%s"), *Message);
			Applied.Warnings.Add(Message);
		}
	}
	if (Cameras.Num() > 0)
	{
		const LuvCoords::EMayaUp Up = LastUp;
		Server->postEvents([&Cameras, Up](RecordWriter& W)
		{
			for (const FLuvUeCamera& Camera : Cameras)
			{
				UeCameraEvent* E = W.begin<UeCameraEvent>();
				if (E)
				{
					LuvCoords::CameraToMaya(Camera.Pose, Up, E->cameraWorld.m);
					E->horizontalFovRadians = FMath::DegreesToRadians(Camera.HorizontalFovDegrees);
				}
				W.end(E);
			}
		});
	}
	if (Applied.TopologyWanted.Num() > 0 || Applied.MaterialInfos.Num() > 0 || Applied.SlotProblems.Num() > 0 ||
		Applied.Warnings.Num() > 0 || Applied.NodeErrors.Num() > 0 || Applied.Infos.Num() > 0)
	{
		Server->postEvents([&Applied](RecordWriter& W)
		{
			for (uint64 Id : Applied.TopologyWanted)
			{
				TopologyRequestEvent* E = W.begin<TopologyRequestEvent>();
				if (E)
				{
					E->id = Id;
				}
				W.end(E);
			}
			WriteMaterialEvents(W, Applied);
		});
	}
	if (ActorPicks.Num() > 0)
	{
		PostLevelPicks(LastView, ActorPicks);  // a pick comes alone: the view last drawn
	}
	Status.LastApplyMs = (FPlatformTime::Seconds() - ApplyStart) * 1000.0;
	// Requests applied but not rendered add to the next rendered frame's time.
	ApplyMsSinceRender += Status.LastApplyMs;
	Status.LastSeq = Header->seq;
	++Status.RequestsHandled;
	if (!bRender || !bHaveView || View.Width == 0 || View.Height == 0 || View.Width > 16384 || View.Height > 16384)
	{
		return;
	}

	if (Frame.EngineWarmupTicks > 0)
	{
		HeldView = View;
		HoldTicksLeft = Frame.EngineWarmupTicks;
		bHoldingFrame = true;
		return;
	}
	RenderView(View);
}

// Answers each Command(ListMaterials) with the material and material
// instance assets under its folder (subfolders too), sorted by path, and
// sends the last asked folder's list again when material assets changed and
// the list differs from the one Maya has.
void FLuvSession::PostMaterialLists()
{
	if (!Status.bConnected)
	{
		MaterialListFolders.Reset();
		return;
	}
	TArray<TPair<FString, FString>> Answers;
	for (const FString& Folder : MaterialListFolders)
	{
		Answers.Emplace(Folder, FString::Join(LuvListMaterials(Folder), TEXT("\n")));
	}
	MaterialListFolders.Reset();
	FString Again;
	if (Answers.Num() == 0 && MaterialListWatch.Due(FPlatformTime::Seconds(), Again))
	{
		FString Paths = FString::Join(LuvListMaterials(Again), TEXT("\n"));
		if (Paths != MaterialListWatch.LastPaths())
		{
			UE_LOG(LogLiveUnrealViewport, Log, TEXT("Materials under %s changed: sending the list again."), *Again);
			Answers.Emplace(Again, MoveTemp(Paths));
		}
	}
	if (Answers.Num() == 0)
	{
		return;
	}
	for (const TPair<FString, FString>& Answer : Answers)
	{
		MaterialListWatch.Answered(Answer.Key, Answer.Value);
	}
	Server->postEvents([&Answers](RecordWriter& W)
	{
		for (const TPair<FString, FString>& Answer : Answers)
		{
			MaterialListEvent* E = W.begin<MaterialListEvent>();
			if (E)
			{
				E->folder = W.appendString(ToUtf8(Answer.Key));
				E->paths = W.appendString(ToUtf8(Answer.Value));
			}
			W.end(E);
		}
	});
}

namespace
{
void WriteLevelActorInfo(RecordWriter& W, uint64 PickId, const FLuvLevelActorInfo& Info, LuvCoords::EMayaUp Up)
{
	LevelActorInfoEvent* E = W.begin<LevelActorInfoEvent>();
	const StringRef Guid = W.appendString(ToUtf8(Info.Guid));
	const StringRef Label = W.appendString(ToUtf8(Info.Label));
	const StringRef Path = W.appendString(ToUtf8(Info.Path));
	const StringRef Folder = W.appendString(ToUtf8(Info.Folder));
	if (E)
	{
		E->pickId = PickId;
		E->actorGuid = Guid;
		E->label = Label;
		E->actorPath = Path;
		E->folder = Folder;
		LuvCoords::MatrixToMaya(Info.World.ToMatrixWithScale(), Up, E->world.m);
		// The box's corners in Maya's axes: still a box along the axes.
		FBox Maya(ForceInit);
		if (Info.LocalBounds.IsValid)
		{
			Maya += LuvCoords::PointToMaya(Info.LocalBounds.Min, Up);
			Maya += LuvCoords::PointToMaya(Info.LocalBounds.Max, Up);
		}
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			E->boundsMin[Axis] = Maya.IsValid ? Maya.Min[Axis] : 1.0;
			E->boundsMax[Axis] = Maya.IsValid ? Maya.Max[Axis] : -1.0;
		}
	}
	W.end(E);
}
}  // namespace

void FLuvSession::PostLevelActorEvents(const FLuvLevelActors::FOut& Out,
	const TArray<TPair<uint64, TArray<FLuvLevelActorInfo>>>& Imports)
{
	bool bAny = !Out.IsEmpty();
	for (const TPair<uint64, TArray<FLuvLevelActorInfo>>& Import : Imports)
	{
		bAny |= Import.Value.Num() > 0;
	}
	if (!bAny || !Server)
	{
		return;
	}
	for (const FLuvNodeError& Error : Out.Errors)
	{
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("level actor node %llu: %s"), (unsigned long long)Error.Id, *Error.Message);
	}
	const LuvCoords::EMayaUp Up = LastUp;
	Server->postEvents([&Out, &Imports, Up](RecordWriter& W)
	{
		for (const TPair<uint64, TArray<FLuvLevelActorInfo>>& Import : Imports)
		{
			for (const FLuvLevelActorInfo& Info : Import.Value)
			{
				WriteLevelActorInfo(W, Import.Key, Info, Up);
			}
		}
		for (const TPair<uint64, FTransform>& Moved : Out.Moved)
		{
			LevelActorMovedEvent* E = W.begin<LevelActorMovedEvent>();
			if (E)
			{
				E->id = Moved.Key;
				LuvCoords::MatrixToMaya(Moved.Value.ToMatrixWithScale(), Up, E->world.m);
			}
			W.end(E);
		}
		for (const FLuvNodeError& Error : Out.Errors)
		{
			NodeErrorEvent* E = W.begin<NodeErrorEvent>();
			if (E)
			{
				E->id = Error.Id;
				E->code = Error.Code;
				E->message = W.appendString(ToUtf8(Error.Message));
			}
			W.end(E);
		}
	});
}

void FLuvSession::PostLevelSave(uint64 SaveId, const FLuvLevelActors::FSaveResult& Result)
{
	for (const FString& Message : Result.Messages)
	{
		UE_LOG(LogLiveUnrealViewport, Warning, TEXT("save with Maya's scene: %s"), *Message);
	}
	if (!Server)
	{
		return;
	}
	Server->postEvents([SaveId, &Result](RecordWriter& W)
	{
		LevelActorsSavedEvent* E = W.begin<LevelActorsSavedEvent>();
		const StringRef Packages = W.appendString(ToUtf8(FString::Join(Result.Saved, TEXT("\n"))));
		const StringRef Messages = W.appendString(ToUtf8(FString::Join(Result.Messages, TEXT("\n"))));
		if (E)
		{
			E->saveId = SaveId;
			E->saved = uint32(Result.Saved.Num());
			E->failed = uint32(Result.Failed);
			E->elapsedMs = float(Result.Seconds * 1000.0);
			E->packages = Packages;
			E->messages = Messages;
		}
		W.end(E);
	});
}

void FLuvSession::PostLevelList()
{
	if (!Server || bLevelListPieceOut || LevelListPending.IsEmpty())
	{
		return;
	}
	// About 400 bytes an actor: a piece stays well inside the event area.
	constexpr int32 PieceActors = 600;
	const int32 Count = FMath::Min(PieceActors, LevelListPending.Upserts.Num());
	const bool bLast = Count == LevelListPending.Upserts.Num();
	const LuvCoords::EMayaUp Up = LastUp;
	const FLuvLevelList::FOut& Pending = LevelListPending;
	const bool bPosted = Server->postEvents([&Pending, Count, bLast, Up](RecordWriter& W)
	{
		for (int32 I = 0; I < Count; ++I)
		{
			WriteLevelActorInfo(W, 0, Pending.Upserts[I], Up);
		}
		if (!bLast)
		{
			return;
		}
		for (const FString& Gone : Pending.Removed)
		{
			LevelActorRemovedEvent* E = W.begin<LevelActorRemovedEvent>();
			const StringRef Guid = W.appendString(ToUtf8(Gone));
			if (E)
			{
				E->actorGuid = Guid;
			}
			W.end(E);
		}
		if (Pending.ListDone >= 0)
		{
			LevelActorListDoneEvent* E = W.begin<LevelActorListDoneEvent>();
			if (E)
			{
				E->count = uint32(Pending.ListDone);
			}
			W.end(E);
		}
	});
	if (!bPosted)
	{
		return;  // the area is full: again after Maya's next request
	}
	bLevelListPieceOut = true;
	LevelListPending.Upserts.RemoveAt(0, Count);
	if (bLast)
	{
		if (LevelListPending.ListDone >= 0)
		{
			UE_LOG(LogLiveUnrealViewport, Log, TEXT("level list sent to Maya: %d actors"), LevelListPending.ListDone);
		}
		LevelListPending = FLuvLevelList::FOut();
	}
}

void FLuvSession::PostLevelPicks(const FLuvViewRequest& View, const TArray<TPair<uint64, FString>>& Picks)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	const AActor* Root = Replica ? Replica->GetRoot() : nullptr;
	const LuvCoords::EMayaUp Up = LastUp;
	for (const TPair<uint64, FString>& Pick : Picks)
	{
		const double Start = FPlatformTime::Seconds();
		FIntRect Rect;
		bool bSingle = false;
		TArray<FLuvPickHit> Hits;
		if (LuvLevelPick::ParseRect(Pick.Value, View.Width, View.Height, Rect, bSingle))
		{
			Hits = LuvLevelPick::Pick(World, View, Rect, bSingle, Root);
		}
		TArray<TPair<FString, FVector>> Found;
		for (const FLuvPickHit& Hit : Hits)
		{
			if (const AActor* Actor = Hit.Actor.Get())
			{
				Found.Emplace(Actor->GetActorGuid().ToString(EGuidFormats::Digits), LuvCoords::PointToMaya(Hit.Hit, Up));
			}
		}
		const uint64 PickId = Pick.Key;
		Server->postEvents([&Found, PickId](RecordWriter& W)
		{
			for (const TPair<FString, FVector>& Hit : Found)
			{
				LevelActorPickEvent* E = W.begin<LevelActorPickEvent>();
				const StringRef Guid = W.appendString(ToUtf8(Hit.Key));
				if (E)
				{
					E->pickId = PickId;
					E->actorGuid = Guid;
					E->hit[0] = Hit.Value.X;
					E->hit[1] = Hit.Value.Y;
					E->hit[2] = Hit.Value.Z;
				}
				W.end(E);
			}
			LevelActorPickDoneEvent* Done = W.begin<LevelActorPickDoneEvent>();
			if (Done)
			{
				Done->pickId = PickId;
				Done->count = uint32(Found.Num());
			}
			W.end(Done);
		});
		UE_LOG(LogLiveUnrealViewport, Verbose, TEXT("pick %s: %d level actors in %.1f ms"), *Pick.Value, Found.Num(),
			(FPlatformTime::Seconds() - Start) * 1000.0);
	}
}

void FLuvSession::PostPicks()
{
	if (!AssetPicker)
	{
		return;
	}
	TArray<FLuvAssetPick> Picks = AssetPicker->TakePicks();
	if (Picks.Num() == 0 || !Status.bConnected)
	{
		return;
	}
	Server->postEvents([&Picks](RecordWriter& W)
	{
		for (const FLuvAssetPick& Pick : Picks)
		{
			if (Pick.Kind == ELuvAssetKind::Material)
			{
				MaterialPickedEvent* E = W.begin<MaterialPickedEvent>();
				if (E)
				{
					E->slotId = Pick.TargetId;
					E->materialPath = W.appendString(ToUtf8(Pick.Path));
				}
				W.end(E);
				continue;
			}
			AssetPickedEvent* E = W.begin<AssetPickedEvent>();
			if (E)
			{
				E->pickId = Pick.TargetId;
				E->path = W.appendString(ToUtf8(Pick.Path));
			}
			W.end(E);
		}
	});
}

void FLuvSession::RenderEditorChange(bool bRenderedRequest, bool bCompiling)
{
	if (!bEditorChanged || bCompiling)
	{
		return;  // a material still compiling: rendered once it is done
	}
	if (bRenderedRequest)
	{
		bEditorChanged = false;  // Maya's own request showed the change
		return;
	}
	if (!Status.bConnected || Playblast.IsActive() || bHoldingFrame || LastView.bDeterministic ||
		LastView.Width == 0 || LastView.Height == 0 || LastView.Width > 16384 || LastView.Height > 16384)
	{
		return;
	}
	bEditorChanged = false;
	// The image keeps the request's sequence number: Maya tells it apart by
	// the slot it arrives in.
	FLuvViewRequest View = LastView;
	View.bCameraCut = false;
	RenderView(View);
}

void FLuvSession::RenderView(FLuvViewRequest& View)
{
	if (!Renderer)
	{
		Renderer = MakeUnique<FLuvFrameRenderer>(*Server);
	}
	const double RenderStart = FPlatformTime::Seconds();
	View.ApplyMs = ApplyMsSinceRender;
	ApplyMsSinceRender = 0.0;
	const uint64 Ticket = Renderer->Render(View);
	++RenderCount;
	if (View.bDeterministic && Ticket != 0)
	{
		Renderer->WaitForFrame(Ticket, 30.0);
	}
	Status.Width = View.Width;
	Status.Height = View.Height;
	Status.LastRenderMs = (FPlatformTime::Seconds() - RenderStart) * 1000.0;
}

// The editor normally drops to a few frames per second in the background.
// The user works in Maya, so the editor is always in the background while
// connected. The setting is changed in memory only and never saved, so the
// user's preference file is not touched.
void FLuvSession::BeginThrottleOverride()
{
	if (Status.bThrottleOverrideActive)
	{
		return;
	}
	UEditorPerformanceSettings* Settings = GetMutableDefault<UEditorPerformanceSettings>();
	bSavedThrottleSetting = Settings->bThrottleCPUWhenNotForeground;
	Settings->bThrottleCPUWhenNotForeground = false;
	// The editor also slows down when all its windows are minimized, whatever
	// the setting says; this delegate keeps it at full speed.
	if (GEditor)
	{
		GEditor->ShouldDisableCPUThrottlingDelegates.Add(
			UEditorEngine::FShouldDisableCPUThrottling::CreateRaw(this, &FLuvSession::KeepEditorAtFullSpeed));
	}
	Status.bThrottleOverrideActive = true;
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Background throttling turned off while Maya is connected (was %s)."),
		bSavedThrottleSetting ? TEXT("on") : TEXT("off"));
}

void FLuvSession::BeginLowLatency()
{
	IConsoleVariable* ThreadLag = IConsoleManager::Get().FindConsoleVariable(TEXT("r.OneFrameThreadLag"));
	if (bLowLatencyActive || !ThreadLag || CVarLowLatency.GetValueOnGameThread() == 0)
	{
		return;
	}
	SavedThreadLag = ThreadLag->GetInt();
	// Set with the priority it already has, so a value from the command line
	// or an ini is overridden for the session and put back afterwards.
	ThreadLag->Set(0, EConsoleVariableFlags(ThreadLag->GetFlags() & ECVF_SetByMask));
	bLowLatencyActive = true;
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("r.OneFrameThreadLag 0 while Maya is connected (was %d)."), SavedThreadLag);
}

// While Maya plays back, every one of its frames must be rendered: the
// render thread goes back to running a frame behind the game thread (the
// value from before the session), so a frame of the game thread and one of
// the render thread overlap instead of following each other. With both in
// one frame, a scene where everything moves can take longer than one frame
// of Maya's, and the older of two requests that arrive in one editor frame
// is not rendered. Camera moves and edits keep the shorter delay.
void FLuvSession::SetThreadLagForPlayback(bool bPlaying)
{
	if (!bLowLatencyActive || bPlaying == bLagForPlayback)
	{
		return;
	}
	if (IConsoleVariable* ThreadLag = IConsoleManager::Get().FindConsoleVariable(TEXT("r.OneFrameThreadLag")))
	{
		bLagForPlayback = bPlaying;
		ThreadLag->Set(bPlaying ? SavedThreadLag : 0, EConsoleVariableFlags(ThreadLag->GetFlags() & ECVF_SetByMask));
	}
}

void FLuvSession::EndLowLatency()
{
	if (!bLowLatencyActive)
	{
		return;
	}
	bLowLatencyActive = false;
	bLagForPlayback = false;
	if (IConsoleVariable* ThreadLag = IConsoleManager::Get().FindConsoleVariable(TEXT("r.OneFrameThreadLag")))
	{
		ThreadLag->Set(SavedThreadLag, EConsoleVariableFlags(ThreadLag->GetFlags() & ECVF_SetByMask));
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("r.OneFrameThreadLag restored (%d)."), SavedThreadLag);
	}
}

void FLuvSession::EndThrottleOverride()
{
	if (!Status.bThrottleOverrideActive)
	{
		return;
	}
	UEditorPerformanceSettings* Settings = GetMutableDefault<UEditorPerformanceSettings>();
	Settings->bThrottleCPUWhenNotForeground = bSavedThrottleSetting;
	if (GEditor)
	{
		GEditor->ShouldDisableCPUThrottlingDelegates.RemoveAll(
			[this](const UEditorEngine::FShouldDisableCPUThrottling& D) { return D.IsBoundToObject(this); });
	}
	Status.bThrottleOverrideActive = false;
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("Background throttling restored (%s)."),
		bSavedThrottleSetting ? TEXT("on") : TEXT("off"));
}

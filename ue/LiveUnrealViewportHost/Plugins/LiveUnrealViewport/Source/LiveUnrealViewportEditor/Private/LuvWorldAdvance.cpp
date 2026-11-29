#include "LuvWorldAdvance.h"

#include "Editor.h"
#include "Engine/World.h"
#include "EditorViewportClient.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "LevelEditorViewport.h"
#include "LuvLog.h"

#define LOCTEXT_NAMESPACE "LiveUnrealViewport"

namespace
{
TAutoConsoleVariable<int32> CVarWorldAdvance(TEXT("luv.WorldAdvance"), 2,
	TEXT("How the editor world keeps advancing while Maya is connected.\n")
	TEXT(" 0: leave the editor as it is\n")
	TEXT(" 1: realtime override on the level viewports (they keep rendering)\n")
	TEXT(" 2: invisible realtime viewport client (no extra rendering)"),
	ECVF_Default);

// Test aid: forces the level viewports out of Realtime mode while Maya is
// connected, the state in which the world stops advancing on its own.
TAutoConsoleVariable<int32> CVarDebugDisableViewportRealtime(TEXT("luv.Debug.DisableViewportRealtime"), 0,
	TEXT("Test aid: 1 forces the level viewports out of Realtime mode while Maya is connected."),
	ECVF_Default);

TAutoConsoleVariable<int32> CVarPauseViewportsDuringPlayback(TEXT("luv.PauseLevelViewportsDuringPlayback"), 1,
	TEXT("1: while Maya plays back and the editor is not the active application, the level viewports leave Realtime\n")
	TEXT("mode (they stop redrawing the scene every editor frame) and come back when Maya stops or the editor is\n")
	TEXT("brought to the front, which leaves the editor more time to render Maya's frames.\n")
	TEXT("0: the level viewports keep their mode."),
	ECVF_Default);

const FText& PlaybackOverrideName()
{
	static const FText Name = LOCTEXT("RealtimeOverridePlayback", "Live Unreal Viewport (Maya playing)");
	return Name;
}

const FText& OverrideName()
{
	static const FText Name = LOCTEXT("RealtimeOverride", "Live Unreal Viewport");
	return Name;
}

const FText& DebugOverrideName()
{
	static const FText Name = LOCTEXT("RealtimeOverrideDebug", "Live Unreal Viewport (test)");
	return Name;
}
}  // namespace

FLuvWorldAdvance::~FLuvWorldAdvance()
{
	End();
}

void FLuvWorldAdvance::Begin()
{
	if (!GEditor)
	{
		return;
	}
	End();

	if (CVarDebugDisableViewportRealtime.GetValueOnGameThread() != 0)
	{
		for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			Client->AddRealtimeOverride(false, DebugOverrideName());
		}
		bDebugOverrideAdded = true;
	}

	FullTickCount = 0;
	TimeOnlyTickCount = 0;
	TickHandle = FWorldDelegates::OnWorldTickStart.AddLambda([this](UWorld* World, ELevelTick TickType, float) {
		if (World && GEditor && World == GEditor->GetEditorWorldContext().World())
		{
			(TickType == LEVELTICK_TimeOnly ? TimeOnlyTickCount : FullTickCount)++;
		}
	});

	Mode = FMath::Clamp(CVarWorldAdvance.GetValueOnGameThread(), 0, 2);
	if (Mode == 1)
	{
		for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			Client->AddRealtimeOverride(true, OverrideName());
		}
	}
	else if (Mode == 2)
	{
		// Registers itself with the editor in its constructor. It has no
		// viewport, so it is never drawn; it only counts as a realtime client.
		TickClient = MakeUnique<FEditorViewportClient>(nullptr);
		TickClient->SetRealtime(true);
	}
	UE_LOG(LogLiveUnrealViewport, Log, TEXT("World advancing mode %d%s."), Mode,
		bDebugOverrideAdded ? TEXT(" (level viewports forced out of Realtime for testing)") : TEXT(""));
}

void FLuvWorldAdvance::End()
{
	if (!GEditor)
	{
		return;
	}
	if (TickHandle.IsValid())
	{
		FWorldDelegates::OnWorldTickStart.Remove(TickHandle);
		TickHandle.Reset();
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("Editor world ticks while connected (mode %d): %d full, %d time-only."), Mode, FullTickCount, TimeOnlyTickCount);
	}
	if (Mode == 1)
	{
		for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			Client->RemoveRealtimeOverride(OverrideName(), false);
		}
	}
	TickClient.Reset();
	SetMayaPlaying(false);
	if (bDebugOverrideAdded)
	{
		for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
		{
			Client->RemoveRealtimeOverride(DebugOverrideName(), false);
		}
		bDebugOverrideAdded = false;
	}
	Mode = 0;
}

void FLuvWorldAdvance::SetMayaPlaying(bool bPlaying)
{
	if (!GEditor)
	{
		return;
	}
	const bool bPause = bPlaying && Mode != 0 && CVarPauseViewportsDuringPlayback.GetValueOnGameThread() != 0 &&
		!FPlatformApplicationMisc::IsThisApplicationForeground();
	if (bPause == bPlaybackOverrideAdded)
	{
		return;
	}
	for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
	{
		if (bPause)
		{
			Client->AddRealtimeOverride(false, PlaybackOverrideName());
		}
		else
		{
			Client->RemoveRealtimeOverride(PlaybackOverrideName(), false);
		}
	}
	bPlaybackOverrideAdded = bPause;
}

#undef LOCTEXT_NAMESPACE

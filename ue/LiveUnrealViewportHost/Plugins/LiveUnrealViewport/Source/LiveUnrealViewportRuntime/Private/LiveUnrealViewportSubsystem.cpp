#include "LiveUnrealViewportSubsystem.h"

#include "Engine/Engine.h"

ULiveUnrealViewportSubsystem* ULiveUnrealViewportSubsystem::Get()
{
	return GEngine ? GEngine->GetEngineSubsystem<ULiveUnrealViewportSubsystem>() : nullptr;
}

void ULiveUnrealViewportSubsystem::SetMayaTime(const FLuvMayaTime& NewTime)
{
	const bool bChanged = !Time.bValid || Time.Seconds != NewTime.Seconds || Time.Frame != NewTime.Frame ||
		Time.Fps != NewTime.Fps || Time.bPlaying != NewTime.bPlaying || Time.bPlayblast != NewTime.bPlayblast;
	Time = NewTime;
	Time.bValid = true;
	if (bChanged)
	{
		OnMayaTimeChangedNative.Broadcast(Time);
		OnMayaTimeChanged.Broadcast(Time);
	}
}

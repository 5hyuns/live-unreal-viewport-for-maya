// ULiveUnrealViewportSubsystem - Maya's time as the last request carried it,
// for anything in the level that should follow Maya's timeline.
//
// The session sets it before it renders the request, and OnMayaTimeChanged
// fires right then, so a handler that moves something is seen in that same
// frame. Code that reads the time in its own Tick sees it one world tick
// later during a playblast; bind the event when that matters.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/EngineSubsystem.h"

#include "LiveUnrealViewportSubsystem.generated.h"

USTRUCT(BlueprintType)
struct LIVEUNREALVIEWPORTRUNTIME_API FLuvMayaTime
{
	GENERATED_BODY()

	// Maya's current time in seconds.
	UPROPERTY(BlueprintReadOnly, Category = "Live Unreal Viewport")
	double Seconds = 0.0;

	// Maya's current frame in its time unit (may be fractional).
	UPROPERTY(BlueprintReadOnly, Category = "Live Unreal Viewport")
	double Frame = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Live Unreal Viewport")
	double Fps = 24.0;

	// Maya is playing back (interactive playback, not a playblast).
	UPROPERTY(BlueprintReadOnly, Category = "Live Unreal Viewport")
	bool bPlaying = false;

	// A playblast is running and UE renders its frames one by one.
	UPROPERTY(BlueprintReadOnly, Category = "Live Unreal Viewport")
	bool bPlayblast = false;

	// False until Maya sent a time.
	UPROPERTY(BlueprintReadOnly, Category = "Live Unreal Viewport")
	bool bValid = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FLuvMayaTimeChanged, const FLuvMayaTime&, Time);
DECLARE_MULTICAST_DELEGATE_OneParam(FLuvMayaTimeChangedNative, const FLuvMayaTime&);

UCLASS()
class LIVEUNREALVIEWPORTRUNTIME_API ULiveUnrealViewportSubsystem : public UEngineSubsystem
{
	GENERATED_BODY()

public:
	static ULiveUnrealViewportSubsystem* Get();

	const FLuvMayaTime& GetMayaTime() const { return Time; }

	// Called by the session for every request with a Time record.
	void SetMayaTime(const FLuvMayaTime& NewTime);

	// Fires when the time (seconds, playing or playblast state) changes.
	UPROPERTY(BlueprintAssignable, Category = "Live Unreal Viewport")
	FLuvMayaTimeChanged OnMayaTimeChanged;

	FLuvMayaTimeChangedNative OnMayaTimeChangedNative;

private:
	FLuvMayaTime Time;
};

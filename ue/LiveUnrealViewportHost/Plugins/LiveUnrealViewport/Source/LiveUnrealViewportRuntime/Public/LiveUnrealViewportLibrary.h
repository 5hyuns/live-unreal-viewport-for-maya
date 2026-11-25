// Blueprint access to Maya's time.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "LiveUnrealViewportSubsystem.h"

#include "LiveUnrealViewportLibrary.generated.h"

UCLASS()
class LIVEUNREALVIEWPORTRUNTIME_API ULiveUnrealViewportLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	// Maya's time as the last request carried it (bValid false before Maya
	// sent one). To follow a playblast frame by frame, bind
	// OnMayaTimeChanged on the Live Unreal Viewport subsystem instead of
	// reading this in Tick.
	UFUNCTION(BlueprintPure, Category = "Live Unreal Viewport")
	static FLuvMayaTime GetMayaTime();
};

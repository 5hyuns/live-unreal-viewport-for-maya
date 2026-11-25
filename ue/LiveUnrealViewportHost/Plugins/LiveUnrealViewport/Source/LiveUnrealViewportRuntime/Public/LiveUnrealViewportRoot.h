// ALiveUnrealViewportRoot - the one actor that holds everything replicated
// from Maya. Maya nodes become components under it, not actors of their own.
// It is transient: it is never saved with the level.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "LiveUnrealViewportRoot.generated.h"

UCLASS(Transient, NotPlaceable, NotBlueprintable)
class LIVEUNREALVIEWPORTRUNTIME_API ALiveUnrealViewportRoot : public AActor
{
	GENERATED_BODY()

public:
	ALiveUnrealViewportRoot();
};

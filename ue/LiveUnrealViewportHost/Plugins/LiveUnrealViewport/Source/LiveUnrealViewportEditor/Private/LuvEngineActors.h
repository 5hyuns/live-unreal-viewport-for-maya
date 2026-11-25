// LuvEngineActors - spawns the UE actor a Maya luvEngineActor node asks for.
// Game thread only.
//
// By asset type: UStaticMesh -> AStaticMeshActor, UBlueprint (or an actor
// class) -> that class, UNiagaraSystem -> ANiagaraActor, USkeletalMesh ->
// ASkeletalMeshActor. Actors are transient and movable; the replica attaches
// them to the node's component, so they follow the Maya transform.
#pragma once

#include "CoreMinimal.h"
#include "LuvMaterialSlots.h"

class AActor;
class UWorld;

// A NodeError event for Maya.
struct FLuvNodeError
{
	uint64 Id = 0;
	uint32 Code = 0;  // engine actors: 1 asset not found, 3 not placeable
	FString Message;
};

namespace LuvEngineActors
{
inline constexpr uint32 kErrorNotFound = 1;
inline constexpr uint32 kErrorNotPlaceable = 3;

// Loads the asset and spawns its actor. On failure returns null and sets
// OutCode / OutMessage.
AActor* Spawn(UWorld* World, const FString& AssetPath, const FString& Label, uint32& OutCode, FString& OutMessage);

// Sets each prop on the actor, or else on its root component. Names that
// match neither are added to OutUnknown.
void ApplyProps(AActor* Actor, const TArray<FLuvParam>& Props, TArray<FString>& OutUnknown);

// Hides or shows the actor in every view.
void SetHidden(AActor* Actor, bool bHidden);

void Destroy(AActor* Actor);
}  // namespace LuvEngineActors

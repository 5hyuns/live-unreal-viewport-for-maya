// LuvBake - turns the current shape of a streamed mesh into a static mesh
// asset and places it in the level (Maya's -bake). Game thread only.
//
// The asset goes to /Game/LiveUnrealViewport/Baked/<node name> (a numbered
// name when that is taken), one material slot per section. A slot's dynamic
// material instance cannot be saved, so a slot whose instance carries
// parameter values or static switches from Maya gets a material instance
// constant next to the mesh (<asset>_Slot<N>) with the same parent, values
// and switches; other slots refer to their material. The placed
// AStaticMeshActor is a normal level actor at the mesh's world transform.
#pragma once

#include "CoreMinimal.h"

class AStaticMeshActor;
class UMaterialInstanceConstant;
class UStaticMesh;
class ULuvMeshComponent;

struct FLuvBakeResult
{
	UStaticMesh* Mesh = nullptr;
	TWeakObjectPtr<AStaticMeshActor> Actor;
	// The material instance constants made for the slots.
	TArray<UMaterialInstanceConstant*> Materials;
	FString Error;
};

namespace LuvBake
{
// bSave writes the new package to disk.
FLuvBakeResult Bake(ULuvMeshComponent* Mesh, const FString& NodeName, bool bSave);
}  // namespace LuvBake

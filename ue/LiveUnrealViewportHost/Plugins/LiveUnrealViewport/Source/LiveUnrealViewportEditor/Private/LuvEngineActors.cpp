#include "LuvEngineActors.h"

#include "Animation/SkeletalMeshActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "LuvProperties.h"
#include "NiagaraActor.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"

namespace
{
UClass* ActorClassOf(UObject* Asset)
{
	if (Cast<UStaticMesh>(Asset))
	{
		return AStaticMeshActor::StaticClass();
	}
	if (Cast<USkeletalMesh>(Asset))
	{
		return ASkeletalMeshActor::StaticClass();
	}
	if (Cast<UNiagaraSystem>(Asset))
	{
		return ANiagaraActor::StaticClass();
	}
	UClass* Class = Cast<UClass>(Asset);
	if (UBlueprint* Blueprint = Cast<UBlueprint>(Asset))
	{
		Class = Blueprint->GeneratedClass;
	}
	if (Class && Class->IsChildOf(AActor::StaticClass()) && !Class->HasAnyClassFlags(CLASS_Abstract))
	{
		return Class;
	}
	return nullptr;
}

// Gives the actor its asset (classes need nothing more).
void SetAsset(AActor* Actor, UObject* Asset)
{
	if (AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor))
	{
		MeshActor->GetStaticMeshComponent()->SetStaticMesh(Cast<UStaticMesh>(Asset));
	}
	else if (ASkeletalMeshActor* SkeletalActor = Cast<ASkeletalMeshActor>(Actor))
	{
		SkeletalActor->GetSkeletalMeshComponent()->SetSkeletalMeshAsset(Cast<USkeletalMesh>(Asset));
	}
	else if (ANiagaraActor* NiagaraActor = Cast<ANiagaraActor>(Actor))
	{
		UNiagaraComponent* Component = NiagaraActor->GetNiagaraComponent();
		Component->SetAsset(Cast<UNiagaraSystem>(Asset));
		Component->Activate(true);
	}
}
}  // namespace

namespace LuvEngineActors
{
AActor* Spawn(UWorld* World, const FString& AssetPath, const FString& Label, uint32& OutCode, FString& OutMessage)
{
	UObject* Asset = AssetPath.IsEmpty() ? nullptr
		: StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Asset)
	{
		OutCode = kErrorNotFound;
		OutMessage = FString::Printf(TEXT("engine actor '%s': asset '%s' not found"), *Label, *AssetPath);
		return nullptr;
	}
	UClass* Class = ActorClassOf(Asset);
	if (!Class || !World)
	{
		OutCode = kErrorNotPlaceable;
		OutMessage = FString::Printf(TEXT("engine actor '%s': '%s' (%s) cannot be placed as an actor"), *Label,
			*AssetPath, *Asset->GetClass()->GetName());
		return nullptr;
	}

	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.bDeferConstruction = false;
	AActor* Actor = World->SpawnActor<AActor>(Class, FTransform::Identity, Params);
	if (!Actor)
	{
		OutCode = kErrorNotPlaceable;
		OutMessage = FString::Printf(TEXT("engine actor '%s': spawning '%s' failed; see UE's Output Log"), *Label, *AssetPath);
		return nullptr;
	}
	if (USceneComponent* Root = Actor->GetRootComponent())
	{
		Root->SetMobility(EComponentMobility::Movable);
	}
	SetAsset(Actor, Asset);
#if WITH_EDITOR
	Actor->SetActorLabel(Label, false);
	Actor->SetFolderPath(TEXT("LiveUnrealViewport"));
#endif
	return Actor;
}

void ApplyProps(AActor* Actor, const TArray<FLuvParam>& Props, TArray<FString>& OutUnknown)
{
	USceneComponent* Root = Actor ? Actor->GetRootComponent() : nullptr;
	bool bComponentChanged = false;
	for (const FLuvParam& P : Props)
	{
		if (LuvProperties::Set(Actor, P))
		{
			continue;
		}
		if (LuvProperties::Set(Root, P))
		{
			bComponentChanged = true;
			continue;
		}
		OutUnknown.Add(P.Name.ToString());
	}
	if (bComponentChanged)
	{
		Root->MarkRenderStateDirty();
	}
}

void SetHidden(AActor* Actor, bool bHidden)
{
	if (!Actor || Actor->IsHidden() == bHidden)
	{
		return;
	}
	Actor->SetActorHiddenInGame(bHidden);
#if WITH_EDITOR
	Actor->SetIsTemporarilyHiddenInEditor(bHidden);
#endif
}

void Destroy(AActor* Actor)
{
	if (IsValid(Actor) && Actor->GetWorld())
	{
		Actor->GetWorld()->DestroyActor(Actor);
	}
}
}  // namespace LuvEngineActors

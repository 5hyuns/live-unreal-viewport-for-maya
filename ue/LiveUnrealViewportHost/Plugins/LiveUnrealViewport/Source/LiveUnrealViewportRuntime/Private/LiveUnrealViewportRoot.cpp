#include "LiveUnrealViewportRoot.h"

#include "Components/SceneComponent.h"

ALiveUnrealViewportRoot::ALiveUnrealViewportRoot()
{
	PrimaryActorTick.bCanEverTick = false;
	SetCanBeDamaged(false);
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent->SetMobility(EComponentMobility::Movable);
}

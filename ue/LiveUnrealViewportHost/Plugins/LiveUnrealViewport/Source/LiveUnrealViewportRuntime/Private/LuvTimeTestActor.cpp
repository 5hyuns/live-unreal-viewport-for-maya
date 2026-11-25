#include "LuvTimeTestActor.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "UObject/ConstructorHelpers.h"

ALuvTimeTestActor::ALuvTimeTestActor()
{
	PrimaryActorTick.bCanEverTick = false;
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (Cube.Succeeded())
	{
		Mesh->SetStaticMesh(Cube.Object);
	}
	Mesh->SetRelativeScale3D(FVector(0.5));  // a 50 cm cube
	Mesh->CastShadow = false;
	Mesh->SetMobility(EComponentMobility::Movable);
}

FVector ALuvTimeTestActor::LocationAt(const FVector& InOrigin, double MayaSeconds)
{
	return InOrigin + FVector(100.0 * MayaSeconds, 0.0, 30.0 * FMath::Sin(2.0 * MayaSeconds));
}

void ALuvTimeTestActor::ApplyMayaTime(const FLuvMayaTime& Time)
{
	if (Time.bValid)
	{
		SetActorLocation(LocationAt(Origin, Time.Seconds));
	}
}

void ALuvTimeTestActor::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
	if (HasAnyFlags(RF_ClassDefaultObject) || TimeHandle.IsValid())
	{
		return;
	}
	if (ULiveUnrealViewportSubsystem* Subsystem = ULiveUnrealViewportSubsystem::Get())
	{
		TimeHandle = Subsystem->OnMayaTimeChangedNative.AddUObject(this, &ALuvTimeTestActor::ApplyMayaTime);
		ApplyMayaTime(Subsystem->GetMayaTime());
	}
}

void ALuvTimeTestActor::PostUnregisterAllComponents()
{
	if (TimeHandle.IsValid())
	{
		if (ULiveUnrealViewportSubsystem* Subsystem = ULiveUnrealViewportSubsystem::Get())
		{
			Subsystem->OnMayaTimeChangedNative.Remove(TimeHandle);
		}
		TimeHandle.Reset();
	}
	Super::PostUnregisterAllComponents();
}

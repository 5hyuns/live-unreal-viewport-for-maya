// ALuvTimeTestActor - a cube that moves as a function of Maya's time, for the
// checks that compare UE frames with Maya frames (playblast frames, repeated playblast):
//   location = Origin + (100 t, 0, 30 sin 2t) cm, t = Maya time in seconds.
// It follows OnMayaTimeChanged, so in a playblast every frame shows it where
// that frame's time puts it. Give it an unlit, flat-colored material so a
// check can find it in an image by color.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "LiveUnrealViewportSubsystem.h"

#include "LuvTimeTestActor.generated.h"

class UStaticMeshComponent;

UCLASS()
class LIVEUNREALVIEWPORTRUNTIME_API ALuvTimeTestActor : public AActor
{
	GENERATED_BODY()

public:
	ALuvTimeTestActor();

	// Where the actor is at Maya time 0 (cm, UE world space).
	UPROPERTY(EditAnywhere, Category = "Live Unreal Viewport")
	FVector Origin = FVector::ZeroVector;

	UPROPERTY(VisibleAnywhere, Category = "Live Unreal Viewport")
	TObjectPtr<UStaticMeshComponent> Mesh;

	static FVector LocationAt(const FVector& InOrigin, double MayaSeconds);

	void ApplyMayaTime(const FLuvMayaTime& Time);

	virtual void PostRegisterAllComponents() override;
	virtual void PostUnregisterAllComponents() override;

private:
	FDelegateHandle TimeHandle;
};

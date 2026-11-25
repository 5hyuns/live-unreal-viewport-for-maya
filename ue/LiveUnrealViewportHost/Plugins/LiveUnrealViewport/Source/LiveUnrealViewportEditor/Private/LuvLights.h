// LuvLights - turns a Maya Light record into a UE light component.
// Game thread only.
//
// Directional -> UDirectionalLightComponent (lux), Point -> UPointLightComponent,
// Spot -> USpotLightComponent, Area -> URectLightComponent (all three in
// candela). The values come already converted from Maya; extension entries
// name a light component property and are set last, so they win over the
// converted values.
#pragma once

#include "CoreMinimal.h"
#include "LuvCoords.h"
#include "LuvMaterialSlots.h"
#include "LuvProtocolInclude.h"

class ULightComponent;

struct FLuvLightValues
{
	luv::protocol::LightType Type = luv::protocol::LightType::Point;
	FLinearColor Color = FLinearColor::White;
	float Intensity = 0.0f;
	float InnerConeAngle = 0.0f;  // degrees, half angles
	float OuterConeAngle = 0.0f;
	FVector2f AreaSize = FVector2f::ZeroVector;  // cm
	bool bCastShadow = false;
	TArray<FLuvParam> Extensions;
};

namespace LuvLights
{
// Reads a record that passed validLight.
FLuvLightValues Read(const luv::protocol::RecordReader& Reader, const luv::protocol::RecordView& Record);

// The component class for a light type.
UClass* ComponentClass(luv::protocol::LightType Type);

// The light component's rotation relative to the Maya light's node: UE
// lights shine along +X, Maya lights along their local -Z; a rect light's
// width runs along its Y and height along its Z, an area light's along X
// and Y.
FRotator RelativeRotation(LuvCoords::EMayaUp Up);

// Sets every value on a component of ComponentClass(Values.Type). Extension
// names that match no property (or a property of a type they cannot set)
// are added to OutUnknown.
void Apply(ULightComponent* Light, const FLuvLightValues& Values, TArray<FString>& OutUnknown);
}  // namespace LuvLights

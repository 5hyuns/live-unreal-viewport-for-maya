#include "LuvLights.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/RectLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "LuvProperties.h"

using namespace luv::protocol;

namespace
{
// Maya lights reach everywhere; UE local lights stop at their attenuation
// radius. This default keeps a typical previz set lit; an extension entry
// (AttenuationRadius) sets another.
constexpr float kDefaultAttenuationRadius = 10000.0f;
}  // namespace

namespace LuvLights
{
FLuvLightValues Read(const RecordReader& Reader, const RecordView& Record)
{
	LightRecord L{};
	readLight(Record, L);
	FLuvLightValues V;
	V.Type = LightType(L.type);
	V.Color = FLinearColor(L.color[0], L.color[1], L.color[2], 1.0f);
	V.Intensity = L.intensity;
	V.InnerConeAngle = L.innerConeAngle;
	V.OuterConeAngle = L.outerConeAngle;
	V.AreaSize = FVector2f(L.areaSize[0], L.areaSize[1]);
	V.bCastShadow = (L.flags & kLightCastShadow) != 0;
	V.Extensions = LuvProperties::ReadParams(Reader, Record, L.extensions);
	return V;
}

UClass* ComponentClass(LightType Type)
{
	switch (Type)
	{
	case LightType::Directional: return UDirectionalLightComponent::StaticClass();
	case LightType::Spot: return USpotLightComponent::StaticClass();
	case LightType::Area: return URectLightComponent::StaticClass();
	case LightType::Point: break;
	}
	return UPointLightComponent::StaticClass();
}

FRotator RelativeRotation(LuvCoords::EMayaUp Up)
{
	const FVector Forward(LuvCoords::VectorToUE(FVector3f(0.0f, 0.0f, -1.0f), Up));
	const FVector Height(LuvCoords::VectorToUE(FVector3f(0.0f, 1.0f, 0.0f), Up));
	return FRotationMatrix::MakeFromXZ(Forward, Height).Rotator();
}

void Apply(ULightComponent* Light, const FLuvLightValues& V, TArray<FString>& OutUnknown)
{
	// UE keeps the color as an 8-bit sRGB value; true converts our linear one to it.
	Light->SetLightColor(V.Color, true);
	Light->SetCastShadows(V.bCastShadow);
	if (ULocalLightComponent* Local = Cast<ULocalLightComponent>(Light))
	{
		Local->SetIntensityUnits(ELightUnits::Candelas);
		Local->SetAttenuationRadius(kDefaultAttenuationRadius);
	}
	Light->SetIntensity(V.Intensity);
	if (USpotLightComponent* Spot = Cast<USpotLightComponent>(Light))
	{
		Spot->SetInnerConeAngle(V.InnerConeAngle);
		Spot->SetOuterConeAngle(V.OuterConeAngle);
	}
	if (URectLightComponent* Rect = Cast<URectLightComponent>(Light))
	{
		Rect->SetSourceWidth(V.AreaSize.X);
		Rect->SetSourceHeight(V.AreaSize.Y);
	}
	bool bSetAny = false;
	for (const FLuvParam& P : V.Extensions)
	{
		if (LuvProperties::Set(Light, P))
		{
			bSetAny = true;
		}
		else
		{
			OutUnknown.Add(P.Name.ToString());
		}
	}
	if (bSetAny)
	{
		Light->MarkRenderStateDirty();
	}
}
}  // namespace LuvLights

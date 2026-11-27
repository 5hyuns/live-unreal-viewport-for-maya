// Automation tests for Maya lights in FLuvSceneReplica (records built here,
// applied directly). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Light" -testexit="Automation Test Queue Empty"
#include <vector>

#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/RectLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Editor.h"
#include "Engine/World.h"
#include "LuvProtocolInclude.h"
#include "LuvSceneReplica.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

using namespace luv::protocol;

namespace LuvLightTestHelpers
{
UWorld* World()
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

struct FLightSpec
{
	uint64 Id = 0;
	LightType Type = LightType::Point;
	float Color[3] = {1.0f, 0.5f, 0.25f};
	float Intensity = 100.0f;
	float Cone[2] = {};
	float Area[2] = {};
	bool bShadow = false;
	std::vector<Param> Extensions;
};

struct FBuilder
{
	std::vector<std::byte> Block = std::vector<std::byte>(1 << 16);
	RecordWriter Writer = beginRequest(Block.data(), uint32(Block.size()));

	// A transform at a Maya translation with a light shape under it (ids Id,
	// Id + 1), the shape with these NodeUpsert flags.
	FBuilder& LightNode(uint64 Id, const char* Name, const FVector& MayaTranslation, uint32 ShapeFlags = 0)
	{
		for (int32 K = 0; K < 2; ++K)
		{
			NodeUpsertRecord* R = Writer.begin<NodeUpsertRecord>();
			if (R)
			{
				R->id = Id + K;
				R->parentId = K ? Id : 0;
				R->kind = uint32(K ? NodeKind::Light : NodeKind::Transform);
				R->flags = K ? ShapeFlags : 0u;
				R->name = Writer.appendString(K ? std::string(Name) + "Shape" : std::string(Name));
			}
			Writer.end(R);
		}
		TransformRecord* T = Writer.begin<TransformRecord>();
		if (T)
		{
			T->id = Id;
			for (int32 I = 0; I < 4; ++I)
			{
				T->world.m[I][I] = 1.0;
			}
			T->world.m[3][0] = MayaTranslation.X;
			T->world.m[3][1] = MayaTranslation.Y;
			T->world.m[3][2] = MayaTranslation.Z;
			T->visible = 1;
		}
		Writer.end(T);
		return *this;
	}

	FBuilder& Light(const FLightSpec& S)
	{
		LightRecord* R = Writer.begin<LightRecord>();
		const ArrayRef Ext = appendParams(Writer, S.Extensions);
		if (R)
		{
			R->id = S.Id;
			R->type = uint32(S.Type);
			R->flags = S.bShadow ? uint32(kLightCastShadow) : 0u;
			FMemory::Memcpy(R->color, S.Color, sizeof R->color);
			R->intensity = S.Intensity;
			R->innerConeAngle = S.Cone[0];
			R->outerConeAngle = S.Cone[1];
			R->areaSize[0] = S.Area[0];
			R->areaSize[1] = S.Area[1];
			R->extensions = Ext;
		}
		Writer.end(R);
		return *this;
	}

	FBuilder& Remove(uint64 Id)
	{
		NodeRemoveRecord* R = Writer.begin<NodeRemoveRecord>();
		if (R)
		{
			R->id = Id;
		}
		Writer.end(R);
		return *this;
	}

	void ApplyTo(FLuvSceneReplica& Replica, FLuvSceneReplica::FApplyResult& Out, uint32 Flags = 0)
	{
		check(finishRequest(Writer, 1, Flags));
		Replica.Apply(World(), Block.data(), Writer.used(), LuvCoords::EMayaUp::Y, Out);
	}
};

FLightSpec Spec(uint64 Id, LightType Type)
{
	FLightSpec S;
	S.Id = Id;
	S.Type = Type;
	return S;
}
}  // namespace LuvLightTestHelpers

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLightTypesTest, "LiveUnrealViewport.Light.Types", LUV_TEST_FLAGS)
bool FLuvLightTypesTest::RunTest(const FString& Parameters)
{
	using namespace LuvLightTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FLightSpec Sun = Spec(2, LightType::Directional);
	Sun.Intensity = 3.0f;
	Sun.bShadow = true;
	FLightSpec Bulb = Spec(12, LightType::Point);
	FLightSpec Cone = Spec(22, LightType::Spot);
	Cone.Cone[0] = 20.0f, Cone.Cone[1] = 25.0f;
	FLightSpec Panel = Spec(32, LightType::Area);
	Panel.Area[0] = 200.0f, Panel.Area[1] = 50.0f;
	FBuilder()
		.LightNode(1, "sun", FVector::ZeroVector).LightNode(11, "bulb", FVector(0, 300, 0))
		.LightNode(21, "cone", FVector(100, 0, 0)).LightNode(31, "panel", FVector(0, 0, 100))
		.Light(Sun).Light(Bulb).Light(Cone).Light(Panel)
		.ApplyTo(Replica, Out, kRequestFullSync);
	TestEqual(TEXT("no bad records"), Out.BadRecords, 0);
	TestEqual(TEXT("no unknown ids"), Out.UnknownIds, 0);

	UDirectionalLightComponent* D = Cast<UDirectionalLightComponent>(Replica.FindLight(2));
	USpotLightComponent* S = Cast<USpotLightComponent>(Replica.FindLight(22));
	URectLightComponent* R = Cast<URectLightComponent>(Replica.FindLight(32));
	UPointLightComponent* P = Cast<UPointLightComponent>(Replica.FindLight(12));
	if (!TestNotNull(TEXT("directional"), D) || !TestNotNull(TEXT("point"), P) || !TestNotNull(TEXT("spot"), S) ||
		!TestNotNull(TEXT("rect"), R))
	{
		Replica.Clear();
		return false;
	}
	TestFalse(TEXT("point is not a spot"), P->IsA<USpotLightComponent>());
	TestEqual(TEXT("directional intensity (lux)"), D->Intensity, 3.0f);
	TestTrue(TEXT("directional casts shadows"), D->CastShadows);
	TestFalse(TEXT("point casts no shadows"), P->CastShadows);
	TestTrue(TEXT("color is linear (8-bit sRGB inside)"), D->GetLightColor().Equals(FLinearColor(1.0f, 0.5f, 0.25f), 0.01f));
	TestEqual(TEXT("point intensity"), P->Intensity, 100.0f);
	TestTrue(TEXT("point in candela"), P->IntensityUnits == ELightUnits::Candelas);
	TestEqual(TEXT("spot inner"), S->InnerConeAngle, 20.0f);
	TestEqual(TEXT("spot outer"), S->OuterConeAngle, 25.0f);
	TestEqual(TEXT("rect width"), R->SourceWidth, 200.0f);
	TestEqual(TEXT("rect height"), R->SourceHeight, 50.0f);
	// Y-up Maya: a light shines down its -Z, which is UE's -Y; its +Y (the
	// rect height) is UE's +Z.
	TestTrue(TEXT("shines along UE -Y"), D->GetForwardVector().Equals(FVector(0, -1, 0), 1e-6));
	TestTrue(TEXT("rect height along UE +Z"), R->GetUpVector().Equals(FVector(0, 0, 1), 1e-6));
	TestTrue(TEXT("bulb at the transform"), P->GetComponentLocation().Equals(FVector(0, 0, 300), 1e-6));
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLightChangeTest, "LiveUnrealViewport.Light.TypeChangeAndRemove", LUV_TEST_FLAGS)
bool FLuvLightChangeTest::RunTest(const FString& Parameters)
{
	using namespace LuvLightTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FBuilder().LightNode(1, "l", FVector::ZeroVector).Light(Spec(2, LightType::Point)).ApplyTo(Replica, Out, kRequestFullSync);
	ULightComponent* First = Replica.FindLight(2);
	TestNotNull(TEXT("point light"), Cast<UPointLightComponent>(First));

	FLightSpec Brighter = Spec(2, LightType::Point);
	Brighter.Intensity = 500.0f;
	FBuilder().Light(Brighter).ApplyTo(Replica, Out);
	TestTrue(TEXT("same component for the same type"), Replica.FindLight(2) == First);
	TestEqual(TEXT("new intensity"), First->Intensity, 500.0f);

	FBuilder().Light(Spec(2, LightType::Spot)).ApplyTo(Replica, Out);
	ULightComponent* Second = Replica.FindLight(2);
	TestNotNull(TEXT("spot light"), Cast<USpotLightComponent>(Second));
	TestTrue(TEXT("old component destroyed"), !IsValid(First) || First->IsBeingDestroyed());

	FLuvSceneReplica::FApplyResult Removed;
	FBuilder().Remove(1).ApplyTo(Replica, Removed);
	TestNull(TEXT("light gone with its node"), Replica.FindLight(2));
	TestTrue(TEXT("component destroyed"), !IsValid(Second) || Second->IsBeingDestroyed());

	FLuvSceneReplica::FApplyResult Unknown;
	FBuilder().Light(Spec(2, LightType::Point)).ApplyTo(Replica, Unknown);
	TestEqual(TEXT("light for a removed node is unknown"), Unknown.UnknownIds, 1);
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLightExtensionTest, "LiveUnrealViewport.Light.Extensions", LUV_TEST_FLAGS)
bool FLuvLightExtensionTest::RunTest(const FString& Parameters)
{
	using namespace LuvLightTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	FLightSpec S = Spec(2, LightType::Point);
	S.Extensions = {
		{"AttenuationRadius", ParamKind::Scalar, {1200.0f, 0, 0, 0}, {}},
		{"Intensity", ParamKind::Scalar, {42.0f, 0, 0, 0}, {}},
		{"bUseTemperature", ParamKind::Switch, {1.0f, 0, 0, 0}, {}},
		{"NoSuchProperty", ParamKind::Scalar, {1.0f, 0, 0, 0}, {}},
	};
	FBuilder().LightNode(1, "l", FVector::ZeroVector).Light(S).ApplyTo(Replica, Out, kRequestFullSync);
	UPointLightComponent* P = Cast<UPointLightComponent>(Replica.FindLight(2));
	if (!TestNotNull(TEXT("point light"), P))
	{
		Replica.Clear();
		return false;
	}
	TestEqual(TEXT("attenuation radius from the extension"), P->AttenuationRadius, 1200.0f);
	TestEqual(TEXT("extension wins over the converted intensity"), P->Intensity, 42.0f);
	TestTrue(TEXT("switch set"), P->bUseTemperature != 0);
	TestEqual(TEXT("one warning for the unknown name"), Out.Warnings.Num(), 1);

	FLuvSceneReplica::FApplyResult Again;
	FBuilder().Light(S).ApplyTo(Replica, Again);
	TestEqual(TEXT("warned only once"), Again.Warnings.Num(), 0);

	// Without the list, the properties go back to their defaults.
	FLuvSceneReplica::FApplyResult Plain;
	FBuilder().Light(Spec(2, LightType::Point)).ApplyTo(Replica, Plain);
	UPointLightComponent* Fresh = Cast<UPointLightComponent>(Replica.FindLight(2));
	if (TestNotNull(TEXT("point light"), Fresh))
	{
		TestFalse(TEXT("temperature back to default"), Fresh->bUseTemperature != 0);
		TestEqual(TEXT("converted intensity again"), Fresh->Intensity, 100.0f);
	}
	Replica.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLightChannelsTest, "LiveUnrealViewport.Light.LightingChannels", LUV_TEST_FLAGS)
bool FLuvLightChannelsTest::RunTest(const FString& Parameters)
{
	using namespace LuvLightTestHelpers;
	if (!TestNotNull(TEXT("editor world"), World()))
	{
		return false;
	}
	auto Channels = [](const ULightComponent* L)
	{
		return FIntVector(L->LightingChannels.bChannel0, L->LightingChannels.bChannel1, L->LightingChannels.bChannel2);
	};
	FLuvSceneReplica Replica;
	FLuvSceneReplica::FApplyResult Out;
	const uint32 OneAndTwo = kNodeLightingChannels | kNodeLightingChannel1 | kNodeLightingChannel2;
	FBuilder().LightNode(1, "l", FVector::ZeroVector, OneAndTwo).Light(Spec(2, LightType::Point))
		.ApplyTo(Replica, Out, kRequestFullSync);
	ULightComponent* Light = Replica.FindLight(2);
	if (!TestNotNull(TEXT("light"), Light))
	{
		Replica.Clear();
		return false;
	}
	TestEqual(TEXT("channels 1 and 2"), Channels(Light), FIntVector(0, 1, 1));

	// A new component (another light type) keeps them.
	FBuilder().Light(Spec(2, LightType::Spot)).ApplyTo(Replica, Out);
	TestEqual(TEXT("spot: channels 1 and 2"), Channels(Replica.FindLight(2)), FIntVector(0, 1, 1));

	// Without the attribute again: UE's default.
	FBuilder().LightNode(1, "l", FVector::ZeroVector, 0).ApplyTo(Replica, Out);
	TestEqual(TEXT("default channel 0"), Channels(Replica.FindLight(2)), FIntVector(1, 0, 0));
	Replica.Clear();
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS

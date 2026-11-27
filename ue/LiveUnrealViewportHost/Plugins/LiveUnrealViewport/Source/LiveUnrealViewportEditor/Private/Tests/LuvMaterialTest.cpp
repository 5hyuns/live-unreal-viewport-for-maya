// Automation tests for FLuvMaterialSlots, with the test materials of
// /Game/LuvTests/Materials (Scripts/make_test_materials.py). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Material" -testexit="Automation Test Queue Empty"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture.h"
#include "HAL/PlatformTime.h"
#include "LuvMaterialSlots.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

using luv::protocol::MaterialLoad;
using luv::protocol::ParamKind;

namespace
{
const TCHAR* const kRed = TEXT("/Game/LuvTests/Materials/M_LuvTestRed.M_LuvTestRed");
const TCHAR* const kBlue = TEXT("/Game/LuvTests/Materials/M_LuvTestBlue.M_LuvTestBlue");
const TCHAR* const kParams = TEXT("/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams");
const TCHAR* const kWhite = TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture");

FLuvParam Scalar(const TCHAR* Name, float V)
{
	FLuvParam P;
	P.Name = Name;
	P.Kind = ParamKind::Scalar;
	P.Value = FLinearColor(V, 0, 0, 0);
	return P;
}
FLuvParam Vector(const TCHAR* Name, const FLinearColor& V)
{
	FLuvParam P;
	P.Name = Name;
	P.Kind = ParamKind::Vector;
	P.Value = V;
	return P;
}
FLuvParam Texture(const TCHAR* Name, const TCHAR* Path)
{
	FLuvParam P;
	P.Name = Name;
	P.Kind = ParamKind::Texture;
	P.Text = Path;
	return P;
}
FLuvParam Switch(const TCHAR* Name, bool bOn)
{
	FLuvParam P;
	P.Name = Name;
	P.Kind = ParamKind::Switch;
	P.Value = FLinearColor(bOn ? 1.0f : 0.0f, 0, 0, 0);
	return P;
}

const FLuvParam* FindParam(const FLuvMaterialInfo& Info, const TCHAR* Name)
{
	return Info.Params.FindByPredicate([Name](const FLuvParam& P) { return P.Name == FName(Name); });
}

FString ParentName(UMaterialInterface* Material)
{
	UMaterialInstance* Instance = Cast<UMaterialInstance>(Material);
	UMaterialInterface* Parent = Instance ? Instance->Parent.Get() : nullptr;
	// A static-switch slot's instance sits on a transient constant instance.
	while (UMaterialInstance* Inner = Cast<UMaterialInstance>(Parent))
	{
		Parent = Inner->Parent.Get();
	}
	return Parent ? Parent->GetName() : FString();
}
}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialPathTest, "LiveUnrealViewport.Material.Path", LUV_TEST_FLAGS)
bool FLuvMaterialPathTest::RunTest(const FString& Parameters)
{
	FLuvMaterialSlots Slots;
	Slots.Apply(1, kRed, {}, FLinearColor::Gray);
	UMaterialInterface* M = Slots.Find(1);
	TestTrue(TEXT("an instance of the red material"), Cast<UMaterialInstanceDynamic>(M) && ParentName(M) == TEXT("M_LuvTestRed"));
	TArray<FLuvMaterialInfo> Infos = Slots.TakeInfos();
	if (TestEqual(TEXT("one MaterialInfo"), Infos.Num(), 1))
	{
		TestEqual(TEXT("result Ok"), Infos[0].Result, MaterialLoad::Ok);
		TestEqual(TEXT("path"), Infos[0].Path, FString(kRed));
		const FLuvParam* Color = FindParam(Infos[0], TEXT("Color"));
		TestTrue(TEXT("Color listed with its default"), Color && Color->Kind == ParamKind::Vector &&
			Color->Value.Equals(FLinearColor(1, 0, 0, 1)));
	}

	Slots.Apply(1, kRed, {}, FLinearColor::Gray);
	TestEqual(TEXT("the same path loads nothing and sends no MaterialInfo"), Slots.TakeInfos().Num(), 0);

	Slots.Apply(1, kBlue, {}, FLinearColor::Gray);
	TestEqual(TEXT("a new path gives a new parent"), ParentName(Slots.Find(1)), FString(TEXT("M_LuvTestBlue")));
	TestEqual(TEXT("and a new MaterialInfo"), Slots.TakeInfos().Num(), 1);

	const FLinearColor Orange(0.9f, 0.4f, 0.1f, 1.0f);
	Slots.Apply(1, FString(), {}, Orange);
	UMaterialInstanceDynamic* Default = Cast<UMaterialInstanceDynamic>(Slots.Find(1));
	FLinearColor Color;
	TestTrue(TEXT("no path: the default material with the base color"), Default && ParentName(Default) == TEXT("M_LuvDefault") &&
		Default->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("BaseColor")), Color) && Color.Equals(Orange));
	TestEqual(TEXT("no MaterialInfo for the default material"), Slots.TakeInfos().Num(), 0);
	TestEqual(TEXT("no problems"), Slots.TakeProblems().Num(), 0);
	TestNull(TEXT("an unknown slot has no material"), Slots.Find(99));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialValuesTest, "LiveUnrealViewport.Material.Values", LUV_TEST_FLAGS)
bool FLuvMaterialValuesTest::RunTest(const FString& Parameters)
{
	FLuvMaterialSlots Slots;
	const FLinearColor Red(1, 0, 0, 1);
	Slots.Apply(2, kParams, {Scalar(TEXT("Rough"), 0.2f), Vector(TEXT("Tint"), Red), Texture(TEXT("Albedo"), kWhite), Scalar(TEXT("Nope"), 1.0f)},
		FLinearColor::Gray);
	UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(Slots.Find(2));
	if (!TestNotNull(TEXT("an instance"), Mid))
	{
		return false;
	}
	float Rough = 0;
	FLinearColor Tint;
	UTexture* Albedo = nullptr;
	TestTrue(TEXT("Rough set"), Mid->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Rough")), Rough) && FMath::IsNearlyEqual(Rough, 0.2f));
	TestTrue(TEXT("Tint set"), Mid->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Tint")), Tint) && Tint.Equals(Red));
	TestTrue(TEXT("Albedo set"), Mid->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Albedo")), Albedo) && Albedo &&
		Albedo->GetName() == TEXT("WhiteSquareTexture"));
	TArray<FLuvSlotProblem> Problems = Slots.TakeProblems();
	TestTrue(TEXT("the unknown name is reported once, as a warning"), Problems.Num() == 1 && !Problems[0].bError &&
		Problems[0].Message.Contains(TEXT("Nope")));

	// The same list again: same instance, no second warning.
	Slots.Apply(2, kParams, {Scalar(TEXT("Rough"), 0.7f), Scalar(TEXT("Nope"), 1.0f)}, FLinearColor::Gray);
	TestTrue(TEXT("same instance"), Slots.Find(2) == Mid);
	TestTrue(TEXT("new Rough"), Mid->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Rough")), Rough) && FMath::IsNearlyEqual(Rough, 0.7f));
	TestTrue(TEXT("a value left out of the list goes back to the default"),
		Mid->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Tint")), Tint) && Tint.Equals(FLinearColor::White));
	TestEqual(TEXT("no second warning"), Slots.TakeProblems().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialSwitchTest, "LiveUnrealViewport.Material.StaticSwitch", LUV_TEST_FLAGS)
bool FLuvMaterialSwitchTest::RunTest(const FString& Parameters)
{
	FLuvMaterialSlots Slots;
	Slots.Apply(3, kParams, {Switch(TEXT("UseTint"), true)}, FLinearColor::Gray);
	bool bOn = false;
	FGuid Guid;
	UMaterialInterface* M = Slots.Find(3);
	TestTrue(TEXT("switch on"), M && M->GetStaticSwitchParameterValue(FHashedMaterialParameterInfo(TEXT("UseTint")), bOn, Guid) && bOn);
	TestEqual(TEXT("one permutation built"), Slots.PermutationBuilds(3), 1);
	TestEqual(TEXT("still the test material underneath"), ParentName(M), FString(TEXT("M_LuvTestParams")));

	Slots.Apply(3, kParams, {Switch(TEXT("UseTint"), true), Scalar(TEXT("Rough"), 0.3f)}, FLinearColor::Gray);
	TestEqual(TEXT("a scalar change builds no permutation"), Slots.PermutationBuilds(3), 1);
	float Rough = 0;
	TestTrue(TEXT("the scalar still reaches the instance"),
		Slots.Find(3)->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Rough")), Rough) && FMath::IsNearlyEqual(Rough, 0.3f));

	Slots.Apply(3, kParams, {Switch(TEXT("UseTint"), false)}, FLinearColor::Gray);
	TestEqual(TEXT("a switch change builds a new permutation"), Slots.PermutationBuilds(3), 2);
	M = Slots.Find(3);
	TestTrue(TEXT("switch off"), M && M->GetStaticSwitchParameterValue(FHashedMaterialParameterInfo(TEXT("UseTint")), bOn, Guid) && !bOn);

	Slots.Apply(3, kParams, {}, FLinearColor::Gray);
	TestEqual(TEXT("no switch in the list: back to the material itself, no build"), Slots.PermutationBuilds(3), 2);
	TestEqual(TEXT("parent"), ParentName(Slots.Find(3)), FString(TEXT("M_LuvTestParams")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialMissingTest, "LiveUnrealViewport.Material.Missing", LUV_TEST_FLAGS)
bool FLuvMaterialMissingTest::RunTest(const FString& Parameters)
{
	FLuvMaterialSlots Slots;
	Slots.Apply(4, TEXT("/Game/LuvTests/NoSuchFolder/M_Nothing.M_Nothing"), {}, FLinearColor::Gray);
	TestEqual(TEXT("a missing path falls back to the default material"), ParentName(Slots.Find(4)), FString(TEXT("M_LuvDefault")));
	TArray<FLuvMaterialInfo> Infos = Slots.TakeInfos();
	TestTrue(TEXT("MaterialInfo NotFound"), Infos.Num() == 1 && Infos[0].Result == MaterialLoad::NotFound && Infos[0].Params.Num() == 0);
	TArray<FLuvSlotProblem> Problems = Slots.TakeProblems();
	TestTrue(TEXT("one error for the slot"), Problems.Num() == 1 && Problems[0].bError && Problems[0].SlotId == 4);

	Slots.Apply(5, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"), {}, FLinearColor::Gray);
	Infos = Slots.TakeInfos();
	TestTrue(TEXT("a texture is not a material"), Infos.Num() == 1 && Infos[0].Result == MaterialLoad::NotAMaterial);
	TestEqual(TEXT("its error"), Slots.TakeProblems().Num(), 1);
	TestEqual(TEXT("default material"), ParentName(Slots.Find(5)), FString(TEXT("M_LuvDefault")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialInfoTest, "LiveUnrealViewport.Material.Info", LUV_TEST_FLAGS)
bool FLuvMaterialInfoTest::RunTest(const FString& Parameters)
{
	FLuvMaterialSlots Slots;
	Slots.Apply(6, kParams, {}, FLinearColor::Gray);
	TArray<FLuvMaterialInfo> Infos = Slots.TakeInfos();
	if (!TestEqual(TEXT("one MaterialInfo"), Infos.Num(), 1))
	{
		return false;
	}
	const FLuvMaterialInfo& Info = Infos[0];
	TestEqual(TEXT("slot"), Info.SlotId, uint64(6));
	TestEqual(TEXT("four parameters"), Info.Params.Num(), 4);
	const FLuvParam* Rough = FindParam(Info, TEXT("Rough"));
	const FLuvParam* Tint = FindParam(Info, TEXT("Tint"));
	const FLuvParam* Albedo = FindParam(Info, TEXT("Albedo"));
	const FLuvParam* UseTint = FindParam(Info, TEXT("UseTint"));
	TestTrue(TEXT("Rough: scalar 0.5"), Rough && Rough->Kind == ParamKind::Scalar && FMath::IsNearlyEqual(Rough->Value.R, 0.5f));
	TestTrue(TEXT("Tint: vector white"), Tint && Tint->Kind == ParamKind::Vector && Tint->Value.Equals(FLinearColor::White));
	TestTrue(TEXT("Albedo: texture with the engine default"), Albedo && Albedo->Kind == ParamKind::Texture &&
		Albedo->Text == TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
	TestTrue(TEXT("UseTint: switch off"), UseTint && UseTint->Kind == ParamKind::Switch && UseTint->Value.R == 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialListTest, "LiveUnrealViewport.Material.List", LUV_TEST_FLAGS)
bool FLuvMaterialListTest::RunTest(const FString&)
{
	// The default folder is /Game, searched with its subfolders.
	const TArray<FString> All = LuvListMaterials(TEXT(""));
	TestTrue(TEXT("/Game holds the red test material"), All.Contains(kRed));
	TestTrue(TEXT("/Game holds the blue test material"), All.Contains(kBlue));
	TArray<FString> Sorted = All;
	Sorted.Sort();
	TestEqual(TEXT("sorted by path"), All, Sorted);
	for (const FString& Path : All)
	{
		TestTrue(*FString::Printf(TEXT("%s is under /Game"), *Path), Path.StartsWith(TEXT("/Game/")));
	}

	// A folder narrows the list; a trailing slash is the same folder.
	const TArray<FString> Folder = LuvListMaterials(TEXT("/Game/LuvTests/Materials/"));
	TestTrue(TEXT("folder holds the red test material"), Folder.Contains(kRed));
	TestTrue(TEXT("folder is a part of /Game"), Folder.Num() > 0 && Folder.Num() <= All.Num());
	for (const FString& Path : Folder)
	{
		TestTrue(*FString::Printf(TEXT("%s is under the folder"), *Path),
			Path.StartsWith(TEXT("/Game/LuvTests/Materials/")));
	}
	TestEqual(TEXT("a folder without materials gives none"), LuvListMaterials(TEXT("/Game/NoSuchFolder")).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialListWatchTest, "LiveUnrealViewport.Material.ListWatch", LUV_TEST_FLAGS)
bool FLuvMaterialListWatchTest::RunTest(const FString&)
{
	const double Quiet = FLuvMaterialListWatch::kQuietSeconds;
	{
		FLuvMaterialListWatch Watch;
		FString Folder;
		Watch.Changed(10.0);
		TestFalse(TEXT("nothing is due before Maya asked for a list"), Watch.Due(20.0, Folder));
		Watch.Answered(TEXT("/Game"), TEXT("/Game/A.A"));
		TestEqual(TEXT("the list sent is kept"), Watch.LastPaths(), FString(TEXT("/Game/A.A")));
		Watch.Changed(30.0);
		TestFalse(TEXT("not due while changes are recent"), Watch.Due(30.0 + Quiet * 0.5, Folder));
		Watch.Changed(30.0 + Quiet * 0.5);
		TestFalse(TEXT("a later change waits again"), Watch.Due(30.0 + Quiet * 1.2, Folder));
		TestTrue(TEXT("due after the quiet time"), Watch.Due(30.0 + Quiet * 1.6, Folder));
		TestEqual(TEXT("for the folder Maya asked for"), Folder, FString(TEXT("/Game")));
		TestFalse(TEXT("due once per change"), Watch.Due(40.0, Folder));
		Watch.Stop();
		Watch.Changed(50.0);
		TestFalse(TEXT("nothing is due after the session ends"), Watch.Due(60.0, Folder));
	}

	TestTrue(TEXT("a material counts"), FLuvMaterialListWatch::IsMaterialClass(UMaterial::StaticClass()->GetClassPathName()));
	TestTrue(TEXT("a material instance counts"),
		FLuvMaterialListWatch::IsMaterialClass(UMaterialInstanceConstant::StaticClass()->GetClassPathName()));
	TestFalse(TEXT("a texture does not"), FLuvMaterialListWatch::IsMaterialClass(UTexture::StaticClass()->GetClassPathName()));

	// A material made in UE reaches the watch through the asset registry and
	// shows in the list; deleting it changes the list again.
	FLuvMaterialListWatch Watch;
	Watch.Start();
	Watch.Answered(TEXT("/Game/LuvTests"), TEXT(""));
	const FString Name = TEXT("M_LuvWatchTest");
	UPackage* Package = CreatePackage(*(FString(TEXT("/Game/LuvTests/Watch/")) + Name));
	// Not transient: the registry takes only real assets. Never saved; deleted below.
	UMaterial* Material = NewObject<UMaterial>(Package, *Name, RF_Public | RF_Standalone);
	FAssetRegistryModule::AssetCreated(Material);
	FString Folder;
	TestTrue(TEXT("a new material is a change"), Watch.Due(FPlatformTime::Seconds() + Quiet * 2.0, Folder));
	TestTrue(TEXT("the list holds the new material"),
		LuvListMaterials(Folder).Contains(Material->GetPathName()));
	// Deleting in UE removes the registry entry and the object.
	const FString Path = Material->GetPathName();
	FAssetRegistryModule::AssetDeleted(Material);
	Material->ClearFlags(RF_Public | RF_Standalone);
	Material->MarkAsGarbage();
	TestTrue(TEXT("a deleted material is a change"), Watch.Due(FPlatformTime::Seconds() + Quiet * 2.0, Folder));
	TestFalse(TEXT("the list no longer holds it"), LuvListMaterials(Folder).Contains(Path));
	Watch.Stop();
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS

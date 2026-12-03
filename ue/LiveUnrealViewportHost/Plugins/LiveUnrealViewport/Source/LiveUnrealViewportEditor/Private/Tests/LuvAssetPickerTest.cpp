// Automation tests for FLuvAssetPicker without its window (slot and pick
// logic only). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.AssetPicker" -testexit="Automation Test Queue Empty"
#include "LuvAssetPicker.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvAssetPickerPickTest, "LiveUnrealViewport.AssetPicker.Pick", LUV_TEST_FLAGS)
bool FLuvAssetPickerPickTest::RunTest(const FString&)
{
	FLuvAssetPicker Picker(false);
	const FString Path = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");

	Picker.Pick(Path);
	TestEqual(TEXT("closed picker: a pick is ignored"), Picker.TakePicks().Num(), 0);

	Picker.Open(1);
	TestTrue(TEXT("open"), Picker.IsOpen());
	TestEqual(TEXT("target slot 1"), Picker.Target(), uint64(1));
	Picker.Pick(FString());
	TestTrue(TEXT("empty path: still open"), Picker.IsOpen());
	Picker.Pick(Path);
	TestFalse(TEXT("closed after the pick"), Picker.IsOpen());
	TArray<FLuvAssetPick> Picks = Picker.TakePicks();
	if (TestEqual(TEXT("one pick"), Picks.Num(), 1))
	{
		TestEqual(TEXT("pick slot"), Picks[0].TargetId, uint64(1));
		TestEqual(TEXT("pick path"), Picks[0].Path, Path);
	}
	TestEqual(TEXT("picks taken once"), Picker.TakePicks().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvAssetPickerRetargetTest, "LiveUnrealViewport.AssetPicker.RetargetAndClose", LUV_TEST_FLAGS)
bool FLuvAssetPickerRetargetTest::RunTest(const FString&)
{
	FLuvAssetPicker Picker(false);
	Picker.Open(1);
	Picker.Open(7);
	TestTrue(TEXT("still open after a second command"), Picker.IsOpen());
	TestEqual(TEXT("retargeted to slot 7"), Picker.Target(), uint64(7));
	Picker.Pick(TEXT("/Game/M.M"));
	TArray<FLuvAssetPick> Picks = Picker.TakePicks();
	if (TestEqual(TEXT("one pick"), Picks.Num(), 1))
	{
		TestEqual(TEXT("pick goes to the new slot"), Picks[0].TargetId, uint64(7));
	}

	Picker.Open(3);
	Picker.Close();
	TestFalse(TEXT("closed"), Picker.IsOpen());
	Picker.Pick(TEXT("/Game/M.M"));
	TestEqual(TEXT("closing picks nothing"), Picker.TakePicks().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvAssetPickerKindTest, "LiveUnrealViewport.AssetPicker.Kinds", LUV_TEST_FLAGS)
bool FLuvAssetPickerKindTest::RunTest(const FString&)
{
	ELuvAssetKind Kind = ELuvAssetKind::Material;
	TestTrue(TEXT("level"), LuvAssetKindFromName(TEXT("level"), Kind) && Kind == ELuvAssetKind::Level);
	TestTrue(TEXT("texture"), LuvAssetKindFromName(TEXT("texture"), Kind) && Kind == ELuvAssetKind::Texture);
	TestTrue(TEXT("engineActor"), LuvAssetKindFromName(TEXT("engineActor"), Kind) && Kind == ELuvAssetKind::EngineActor);
	TestTrue(TEXT("material, for Maya's selection"),
		LuvAssetKindFromName(TEXT("material"), Kind) && Kind == ELuvAssetKind::MayaMaterial);
	TestFalse(TEXT("an unknown word"), LuvAssetKindFromName(TEXT("mesh"), Kind));
	TestFalse(TEXT("case matters"), LuvAssetKindFromName(TEXT("Level"), Kind));

	// A pick carries the kind it was opened for; a new kind retargets the
	// open picker.
	FLuvAssetPicker Picker(false);
	Picker.Open(4, ELuvAssetKind::Level);
	Picker.Open(9, ELuvAssetKind::Texture);
	TestTrue(TEXT("still open"), Picker.IsOpen());
	TestTrue(TEXT("now textures"), Picker.Kind() == ELuvAssetKind::Texture);
	Picker.Pick(TEXT("/Game/T.T"));
	TArray<FLuvAssetPick> Picks = Picker.TakePicks();
	if (TestEqual(TEXT("one pick"), Picks.Num(), 1))
	{
		TestTrue(TEXT("texture pick"), Picks[0].Kind == ELuvAssetKind::Texture);
		TestEqual(TEXT("for pick 9"), Picks[0].TargetId, uint64(9));
	}
	return true;
}

#endif

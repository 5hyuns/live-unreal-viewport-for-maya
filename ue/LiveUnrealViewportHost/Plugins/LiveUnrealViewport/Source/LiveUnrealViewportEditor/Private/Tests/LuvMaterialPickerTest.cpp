// Automation tests for FLuvMaterialPicker without its window (slot and pick
// logic only). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.MaterialPicker" -testexit="Automation Test Queue Empty"
#include "LuvMaterialPicker.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialPickerPickTest, "LiveUnrealViewport.MaterialPicker.Pick", LUV_TEST_FLAGS)
bool FLuvMaterialPickerPickTest::RunTest(const FString&)
{
	FLuvMaterialPicker Picker(false);
	const FString Path = TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial");

	Picker.Pick(Path);
	TestEqual(TEXT("closed picker: a pick is ignored"), Picker.TakePicks().Num(), 0);

	Picker.Open(1);
	TestTrue(TEXT("open"), Picker.IsOpen());
	TestEqual(TEXT("target slot 1"), Picker.TargetSlot(), uint64(1));
	Picker.Pick(FString());
	TestTrue(TEXT("empty path: still open"), Picker.IsOpen());
	Picker.Pick(Path);
	TestFalse(TEXT("closed after the pick"), Picker.IsOpen());
	TArray<FLuvMaterialPick> Picks = Picker.TakePicks();
	if (TestEqual(TEXT("one pick"), Picks.Num(), 1))
	{
		TestEqual(TEXT("pick slot"), Picks[0].SlotId, uint64(1));
		TestEqual(TEXT("pick path"), Picks[0].Path, Path);
	}
	TestEqual(TEXT("picks taken once"), Picker.TakePicks().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvMaterialPickerRetargetTest, "LiveUnrealViewport.MaterialPicker.RetargetAndClose", LUV_TEST_FLAGS)
bool FLuvMaterialPickerRetargetTest::RunTest(const FString&)
{
	FLuvMaterialPicker Picker(false);
	Picker.Open(1);
	Picker.Open(7);
	TestTrue(TEXT("still open after a second command"), Picker.IsOpen());
	TestEqual(TEXT("retargeted to slot 7"), Picker.TargetSlot(), uint64(7));
	Picker.Pick(TEXT("/Game/M.M"));
	TArray<FLuvMaterialPick> Picks = Picker.TakePicks();
	if (TestEqual(TEXT("one pick"), Picks.Num(), 1))
	{
		TestEqual(TEXT("pick goes to the new slot"), Picks[0].SlotId, uint64(7));
	}

	Picker.Open(3);
	Picker.Close();
	TestFalse(TEXT("closed"), Picker.IsOpen());
	Picker.Pick(TEXT("/Game/M.M"));
	TestEqual(TEXT("closing picks nothing"), Picker.TakePicks().Num(), 0);
	return true;
}

#endif

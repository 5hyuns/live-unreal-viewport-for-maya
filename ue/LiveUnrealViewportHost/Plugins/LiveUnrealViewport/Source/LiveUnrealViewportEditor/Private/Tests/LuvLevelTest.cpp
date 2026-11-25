// Automation tests for opening Maya's level. Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Level" -testexit="Automation Test Queue Empty"
// Replacing the level itself is checked against the real editor, since the
// save prompt before it needs a user.
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "LuvLevel.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelPathTest, "LiveUnrealViewport.Level.PackageName", LUV_TEST_FLAGS)
bool FLuvLevelPathTest::RunTest(const FString&)
{
	TestEqual(TEXT("package name"), LuvLevel::ToPackageName(TEXT("/Game/Maps/Stage")), FString(TEXT("/Game/Maps/Stage")));
	TestEqual(TEXT("object path"), LuvLevel::ToPackageName(TEXT("/Game/Maps/Stage.Stage")), FString(TEXT("/Game/Maps/Stage")));
	TestEqual(TEXT("spaces trimmed"), LuvLevel::ToPackageName(TEXT("  /Game/Maps/Stage ")), FString(TEXT("/Game/Maps/Stage")));
	TestTrue(TEXT("empty"), LuvLevel::ToPackageName(TEXT("")).IsEmpty());
	TestTrue(TEXT("no root"), LuvLevel::ToPackageName(TEXT("Maps/Stage")).IsEmpty());
	TestTrue(TEXT("file path"), LuvLevel::ToPackageName(TEXT("C:/Maps/Stage.umap")).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvLevelLoadTest, "LiveUnrealViewport.Level.Load", LUV_TEST_FLAGS)
bool FLuvLevelLoadTest::RunTest(const FString&)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!TestNotNull(TEXT("editor world"), World))
	{
		return false;
	}
	int32 BeforeLoadCalls = 0;
	auto BeforeLoad = [&BeforeLoadCalls]() { ++BeforeLoadCalls; };

	// The open level: nothing happens.
	const FString Current = World->PersistentLevel->GetOutermost()->GetName();
	TestTrue(TEXT("current level is open"), LuvLevel::IsOpen(World, Current));
	FLuvLevelResult Result = LuvLevel::Load(Current, World, BeforeLoad);
	TestTrue(TEXT("already open"), Result.Outcome == FLuvLevelResult::EOutcome::AlreadyOpen);
	TestTrue(TEXT("same level, other case"), LuvLevel::IsOpen(World, Current.ToUpper()));

	Result = LuvLevel::Load(TEXT("not a path"), World, BeforeLoad);
	TestTrue(TEXT("invalid path fails"), Result.Outcome == FLuvLevelResult::EOutcome::Failed);
	TestTrue(TEXT("invalid path message"), Result.Message.Contains(TEXT("not a valid")));

	Result = LuvLevel::Load(TEXT("/Game/LuvTests/L_DoesNotExist"), World, BeforeLoad);
	TestTrue(TEXT("missing level fails"), Result.Outcome == FLuvLevelResult::EOutcome::Failed);
	TestTrue(TEXT("missing level message"), Result.Message.Contains(TEXT("not found")));

	Result = LuvLevel::Load(TEXT("/Game/LuvTests/Materials/M_LuvTestRed"), World, BeforeLoad);
	TestTrue(TEXT("material is not a level"), Result.Outcome == FLuvLevelResult::EOutcome::Failed);
	TestTrue(TEXT("not a level message"), Result.Message.Contains(TEXT("not a level")));

	TestEqual(TEXT("the level was never replaced"), BeforeLoadCalls, 0);
	TestTrue(TEXT("world unchanged"), GEditor->GetEditorWorldContext().World() == World);
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS

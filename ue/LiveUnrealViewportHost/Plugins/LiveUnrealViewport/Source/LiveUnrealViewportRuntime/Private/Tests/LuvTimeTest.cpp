// Automation tests for Maya's time in UE. Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Time" -testexit="Automation Test Queue Empty"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "LiveUnrealViewportLibrary.h"
#include "LiveUnrealViewportSubsystem.h"
#include "LuvTimeTestActor.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace
{
FLuvMayaTime MakeTime(double Seconds, double Fps = 24.0)
{
	FLuvMayaTime T;
	T.Seconds = Seconds;
	T.Fps = Fps;
	T.Frame = Seconds * Fps;
	T.bValid = true;
	return T;
}
}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvTimeSubsystemTest, "LiveUnrealViewport.Time.Subsystem", LUV_TEST_FLAGS)
bool FLuvTimeSubsystemTest::RunTest(const FString&)
{
	ULiveUnrealViewportSubsystem* Subsystem = ULiveUnrealViewportSubsystem::Get();
	if (!TestNotNull(TEXT("subsystem exists"), Subsystem))
	{
		return false;
	}
	int32 Calls = 0;
	FLuvMayaTime Seen;
	const FDelegateHandle Handle = Subsystem->OnMayaTimeChangedNative.AddLambda([&](const FLuvMayaTime& T) {
		++Calls;
		Seen = T;
	});
	FLuvMayaTime T = MakeTime(1.5, 30.0);
	T.bPlaying = true;
	T.bValid = false;  // the subsystem marks it valid
	Subsystem->SetMayaTime(T);
	const FLuvMayaTime Got = ULiveUnrealViewportLibrary::GetMayaTime();
	TestEqual(TEXT("seconds"), Got.Seconds, 1.5);
	TestEqual(TEXT("frame"), Got.Frame, 45.0);
	TestEqual(TEXT("fps"), Got.Fps, 30.0);
	TestTrue(TEXT("playing"), Got.bPlaying);
	TestTrue(TEXT("valid"), Got.bValid);
	TestEqual(TEXT("event fired once"), Calls, 1);
	TestEqual(TEXT("event carries the time"), Seen.Seconds, 1.5);

	Subsystem->SetMayaTime(T);
	TestEqual(TEXT("same time: no event"), Calls, 1);
	T.bPlayblast = true;
	Subsystem->SetMayaTime(T);
	TestEqual(TEXT("playblast state change: event"), Calls, 2);
	Subsystem->OnMayaTimeChangedNative.Remove(Handle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvTimeActorFormulaTest, "LiveUnrealViewport.Time.ActorFormula", LUV_TEST_FLAGS)
bool FLuvTimeActorFormulaTest::RunTest(const FString&)
{
	const FVector Origin(10.0, -20.0, 30.0);
	for (double T : {0.0, 0.5, 2.0})
	{
		const FVector Want = Origin + FVector(100.0 * T, 0.0, 30.0 * FMath::Sin(2.0 * T));
		const FVector Got = ALuvTimeTestActor::LocationAt(Origin, T);
		TestTrue(*FString::Printf(TEXT("t = %.1f within 1e-4 cm"), T), Got.Equals(Want, 1e-4));
	}
	TestTrue(TEXT("t = 0.5 by hand"), ALuvTimeTestActor::LocationAt(FVector::ZeroVector, 0.5)
		.Equals(FVector(50.0, 0.0, 30.0 * 0.8414709848), 1e-4));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvTimeActorFollowsTest, "LiveUnrealViewport.Time.ActorFollows", LUV_TEST_FLAGS)
bool FLuvTimeActorFollowsTest::RunTest(const FString&)
{
	UWorld* World = nullptr;
	for (const FWorldContext& Context : GEngine->GetWorldContexts())
	{
		if (Context.WorldType == EWorldType::Editor)
		{
			World = Context.World();
		}
	}
	ULiveUnrealViewportSubsystem* Subsystem = ULiveUnrealViewportSubsystem::Get();
	if (!TestNotNull(TEXT("editor world"), World) || !TestNotNull(TEXT("subsystem"), Subsystem))
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.ObjectFlags = RF_Transient;
	ALuvTimeTestActor* Actor = World->SpawnActor<ALuvTimeTestActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("spawned"), Actor))
	{
		return false;
	}
	Actor->Origin = FVector(0.0, 100.0, 50.0);
	Subsystem->SetMayaTime(MakeTime(0.75));
	TestTrue(TEXT("moved by the event"),
		Actor->GetActorLocation().Equals(ALuvTimeTestActor::LocationAt(Actor->Origin, 0.75), 1e-3));
	Subsystem->SetMayaTime(MakeTime(2.0));
	TestTrue(TEXT("moved again"),
		Actor->GetActorLocation().Equals(ALuvTimeTestActor::LocationAt(Actor->Origin, 2.0), 1e-3));
	World->DestroyActor(Actor);
	Subsystem->SetMayaTime(MakeTime(3.0));  // a destroyed actor is no longer called
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS

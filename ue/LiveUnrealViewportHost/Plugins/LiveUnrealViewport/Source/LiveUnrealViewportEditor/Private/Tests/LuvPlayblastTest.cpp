// Automation tests for FLuvPlayblast (the state machine alone, with a fake
// time-step target). Run with:
//   UnrealEditor-Cmd <uproject> -nullrhi -unattended
//     -ExecCmds="Automation RunTests LiveUnrealViewport.Playblast" -testexit="Automation Test Queue Empty"
#include "LuvPlayblast.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#define LUV_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace
{
struct FFakeTimeStep : ILuvTimeStepTarget
{
	FLuvTimeStep Step{false, 1.0 / 30.0};
	int32 Sets = 0;
	virtual FLuvTimeStep Get() const override { return Step; }
	virtual void Set(const FLuvTimeStep& InStep) override
	{
		Step = InStep;
		++Sets;
	}
};
}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvPlayblastEnterLeaveTest, "LiveUnrealViewport.Playblast.EnterLeave", LUV_TEST_FLAGS)
bool FLuvPlayblastEnterLeaveTest::RunTest(const FString&)
{
	FFakeTimeStep Engine;
	const FLuvTimeStep Before = Engine.Step;
	FLuvPlayblast P(Engine);

	FLuvPlayblast::FFrame F = P.OnRequest(false, 24.0, 0, false);
	TestFalse(TEXT("interactive request: not active"), P.IsActive());
	TestFalse(TEXT("interactive request: not a playblast frame"), F.bPlayblast);
	TestEqual(TEXT("interactive request: time step untouched"), Engine.Sets, 0);

	F = P.OnRequest(true, 24.0, 0, false);
	TestTrue(TEXT("playblast request enters"), P.IsActive());
	TestTrue(TEXT("fixed time step on"), Engine.Step.bFixed);
	TestEqual(TEXT("fixed delta 1/24"), Engine.Step.FixedDelta, 1.0 / 24.0);
	P.OnRequest(true, 24.0, 0, false);
	P.OnRequest(true, 24.0, 0, false);
	TestEqual(TEXT("three frames"), P.Frames(), 3);
	TestEqual(TEXT("time step set once"), Engine.Sets, 1);

	F = P.OnRequest(false, 24.0, 0, false);
	TestFalse(TEXT("interactive request leaves"), P.IsActive());
	TestTrue(TEXT("restored after an interactive request"), Engine.Step == Before);

	P.OnRequest(true, 30.0, 0, false);
	P.OnDisconnect();
	TestFalse(TEXT("disconnect leaves"), P.IsActive());
	TestTrue(TEXT("restored after a disconnect"), Engine.Step == Before);

	P.OnRequest(true, 30.0, 0, false);
	P.OnIdleTimeout();
	TestFalse(TEXT("idle timeout leaves"), P.IsActive());
	TestTrue(TEXT("restored after an idle timeout"), Engine.Step == Before);

	const int32 Sets = Engine.Sets;
	P.OnDisconnect();
	P.OnIdleTimeout();
	TestEqual(TEXT("leaving twice changes nothing"), Engine.Sets, Sets);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvPlayblastRestoreFixedTest, "LiveUnrealViewport.Playblast.RestoresUserFixedStep", LUV_TEST_FLAGS)
bool FLuvPlayblastRestoreFixedTest::RunTest(const FString&)
{
	FFakeTimeStep Engine;
	Engine.Step = FLuvTimeStep{true, 1.0 / 50.0};  // the user already runs a fixed step
	FLuvPlayblast P(Engine);
	P.OnRequest(true, 25.0, 0, false);
	TestEqual(TEXT("playblast delta"), Engine.Step.FixedDelta, 1.0 / 25.0);
	P.OnRequest(false, 25.0, 0, false);
	TestTrue(TEXT("user's fixed step back"), Engine.Step == (FLuvTimeStep{true, 1.0 / 50.0}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvPlayblastFpsTest, "LiveUnrealViewport.Playblast.FixedDelta", LUV_TEST_FLAGS)
bool FLuvPlayblastFpsTest::RunTest(const FString&)
{
	for (double Fps : {23.976, 24.0, 25.0, 30.0, 60.0})
	{
		FFakeTimeStep Engine;
		FLuvPlayblast P(Engine);
		P.OnRequest(true, Fps, 0, false);
		TestEqual(*FString::Printf(TEXT("delta for %.3f fps"), Fps), Engine.Step.FixedDelta, 1.0 / Fps, 1e-12);
	}
	TestEqual(TEXT("fps not sent counts as 24"), FLuvPlayblast::FixedDeltaFor(0.0), 1.0 / 24.0);

	FFakeTimeStep Engine;
	FLuvPlayblast P(Engine);
	P.OnRequest(true, 24.0, 0, false);
	P.OnRequest(true, 30.0, 0, false);
	TestEqual(TEXT("fps change during a playblast follows"), Engine.Step.FixedDelta, 1.0 / 30.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuvPlayblastFirstFrameTest, "LiveUnrealViewport.Playblast.FirstFrame", LUV_TEST_FLAGS)
bool FLuvPlayblastFirstFrameTest::RunTest(const FString&)
{
	FFakeTimeStep Engine;
	FLuvPlayblast P(Engine);
	FLuvPlayblast::FFrame F = P.OnRequest(true, 24.0, 5, false);
	TestTrue(TEXT("first frame: camera cut"), F.bCameraCut);
	TestEqual(TEXT("first frame: engine warm-up"), F.EngineWarmupTicks, 5u);
	F = P.OnRequest(true, 24.0, 5, false);
	TestFalse(TEXT("second frame: no camera cut"), F.bCameraCut);
	TestEqual(TEXT("second frame: no engine warm-up"), F.EngineWarmupTicks, 0u);
	F = P.OnRequest(true, 24.0, 5, true);
	TestTrue(TEXT("camera cut asked by Maya is passed on"), F.bCameraCut);

	P.OnWorldTick();
	P.OnWorldTick();
	TestEqual(TEXT("world ticks counted while active"), P.WorldTicks(), 2);
	TestEqual(TEXT("ticks up to the last frame: none yet"), P.WorldTicksBetweenFrames(), 0);
	P.OnRequest(true, 24.0, 0, false);
	TestEqual(TEXT("ticks up to the last frame"), P.WorldTicksBetweenFrames(), 2);
	P.OnWorldTick();
	TestEqual(TEXT("a tick after the last frame does not count there"), P.WorldTicksBetweenFrames(), 2);
	P.OnIdleTimeout();
	P.OnWorldTick();
	TestEqual(TEXT("not counted after leaving"), P.WorldTicks(), 3);

	F = P.OnRequest(true, 24.0, 0, false);
	TestTrue(TEXT("next playblast: camera cut again"), F.bCameraCut);
	TestEqual(TEXT("next playblast: counters reset"), P.WorldTicks(), 0);
	TestEqual(TEXT("next playblast: one frame"), P.Frames(), 1);
	return true;
}

#endif  // WITH_DEV_AUTOMATION_TESTS

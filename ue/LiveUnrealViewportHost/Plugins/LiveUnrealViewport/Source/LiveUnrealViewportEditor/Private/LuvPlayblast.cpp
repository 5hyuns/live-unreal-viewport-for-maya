#include "LuvPlayblast.h"

#include "LuvLog.h"

double FLuvPlayblast::FixedDeltaFor(double Fps)
{
	return 1.0 / (Fps > 0.0 ? Fps : 24.0);
}

FLuvPlayblast::FFrame FLuvPlayblast::OnRequest(bool bPlayblastFlag, double Fps, uint32 EngineWarmup, bool bCameraCutFlag)
{
	FFrame Frame;
	if (!bPlayblastFlag)
	{
		Leave(TEXT("an interactive request"));
		return Frame;
	}
	Frame.bPlayblast = true;
	Frame.bCameraCut = bCameraCutFlag;
	const FLuvTimeStep Step{true, FixedDeltaFor(Fps)};
	if (!bActive)
	{
		bActive = true;
		Saved = Target.Get();
		FrameCount = 0;
		WorldTickCount = 0;
		TicksAtLastFrame = 0;
		Frame.bCameraCut = true;
		Frame.EngineWarmupTicks = EngineWarmup;
		Target.Set(Step);
		UE_LOG(LogLiveUnrealViewport, Log, TEXT("Playblast started: fixed time step 1/%.3f s, engine warm-up %u ticks."),
			1.0 / Step.FixedDelta, EngineWarmup);
	}
	else if (!(Target.Get() == Step))
	{
		Target.Set(Step);  // Maya's frame rate changed during the playblast
	}
	++FrameCount;
	TicksAtLastFrame = WorldTickCount;
	return Frame;
}

void FLuvPlayblast::OnWorldTick()
{
	if (bActive)
	{
		++WorldTickCount;
	}
}

void FLuvPlayblast::Leave(const TCHAR* Why)
{
	if (!bActive)
	{
		return;
	}
	bActive = false;
	Target.Set(Saved);
	const FLuvTimeStep Now = Target.Get();
	UE_LOG(LogLiveUnrealViewport, Log,
		TEXT("Playblast ended (%s): %d frames, %d world ticks between the first and the last, %d in all; "
			 "time step restored (fixed %s, delta %.6f s)."),
		Why, FrameCount, TicksAtLastFrame, WorldTickCount, Now.bFixed ? TEXT("on") : TEXT("off"), Now.FixedDelta);
}

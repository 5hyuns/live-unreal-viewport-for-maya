// LuvPlayblast - the playblast state of the session (design UE section 7).
//
// While Maya runs a playblast, its requests carry the Playblast flag. The
// first one enters the playblast state: the engine switches to a fixed time
// step of 1 / fps, so every world tick advances the world by one Maya frame,
// and the session runs in lockstep with Maya (one world tick per frame).
// A request without the flag, a disconnect or a long pause leaves the state
// and puts the time step back as it was.
//
// The class only decides; reading and changing the engine's time step goes
// through ILuvTimeStepTarget, so the state machine can be tested alone.
#pragma once

#include "CoreMinimal.h"

struct FLuvTimeStep
{
	bool bFixed = false;
	double FixedDelta = 1.0 / 30.0;

	bool operator==(const FLuvTimeStep& Other) const
	{
		return bFixed == Other.bFixed && FixedDelta == Other.FixedDelta;
	}
};

class ILuvTimeStepTarget
{
public:
	virtual ~ILuvTimeStepTarget() = default;
	virtual FLuvTimeStep Get() const = 0;
	virtual void Set(const FLuvTimeStep& Step) = 0;
};

class FLuvPlayblast
{
public:
	// No request for this long ends the playblast state. A heavy Maya scene
	// takes seconds between two playblast frames (evaluating the rig, writing
	// a large image); leaving the state then would let the world run in real
	// time until the next frame and start that frame as a camera cut. After a
	// playblast, Maya's next redraw (an interactive request) leaves at once.
	static constexpr double kIdleSeconds = 30.0;

	explicit FLuvPlayblast(ILuvTimeStepTarget& InTarget) : Target(InTarget) {}

	// What the session does with one request.
	struct FFrame
	{
		bool bPlayblast = false;      // the request belongs to a playblast
		bool bCameraCut = false;      // drop temporal history before rendering it
		uint32 EngineWarmupTicks = 0; // world ticks before it is rendered (first frame only)
	};

	// Called for every request before it is applied. Enters or leaves the
	// state as the flag says.
	FFrame OnRequest(bool bPlayblastFlag, double Fps, uint32 EngineWarmup, bool bCameraCutFlag);

	// Leave the state, if in it.
	void OnDisconnect() { Leave(TEXT("Maya disconnected")); }
	void OnIdleTimeout() { Leave(TEXT("no request for 30 s")); }

	// Counts editor world ticks while in the state.
	void OnWorldTick();

	bool IsActive() const { return bActive; }
	int32 Frames() const { return FrameCount; }
	int32 WorldTicks() const { return WorldTickCount; }
	// World ticks between the first and the last frame of this playblast:
	// frames - 1 plus the engine warm-up when the lockstep holds.
	int32 WorldTicksBetweenFrames() const { return TicksAtLastFrame; }

	// 1 / fps; fps 0 or below (not sent) counts as 24.
	static double FixedDeltaFor(double Fps);

private:
	void Leave(const TCHAR* Why);

	ILuvTimeStepTarget& Target;
	bool bActive = false;
	FLuvTimeStep Saved;
	int32 FrameCount = 0;
	int32 WorldTickCount = 0;
	int32 TicksAtLastFrame = 0;
};

// LuvCameraPull - UE's viewport camera for Maya's -pullCamera
// (Command PullUeCamera, answered with a UeCamera event). Game thread only.
#pragma once

#include "CoreMinimal.h"
#include "LuvCoords.h"

struct FLuvUeCamera
{
	LuvCoords::FCameraPose Pose;
	double HorizontalFovDegrees = 90.0;
};

namespace LuvCameraPull
{
// The camera of the level viewport the user worked in last, else the first
// perspective level viewport. False when there is none (for example with
// -RenderOffscreen there may be no level viewport).
bool ActiveViewportCamera(FLuvUeCamera& Out);
}  // namespace LuvCameraPull

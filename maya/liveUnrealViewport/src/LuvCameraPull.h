// LuvCameraPull - moves a Maya camera to UE's viewport camera
// (`liveUnrealViewport -pullCamera`).
//
// The command remembers the camera and queues Command(PullUeCamera); UE
// answers with a UeCamera event (camera world matrix in Maya's convention and
// the horizontal field of view). The camera's transform takes that world
// matrix and its focal length gives that field of view across the camera's
// horizontal film aperture. Both are set with undoable commands, on idle in
// the GUI (events are read while Maya draws), right away without a GUI.
#pragma once

#include <maya/MDagPath.h>

namespace luv::cameraPull {

// The camera (shape) the next UeCamera event moves.
void setTarget(const MDagPath& cameraShape);

// Focal length (mm) that gives this horizontal field of view across a film
// aperture of this width (mm).
double focalLengthFor(double horizontalFovRadians, double filmApertureMm);

// Handles a UeCamera event. Does nothing when no pull is pending.
void onUeCamera(const double cameraWorld[4][4], double horizontalFovRadians);

}  // namespace luv::cameraPull

#include "LuvCameraPull.h"

#include <cmath>
#include <cstdio>
#include <string>

#include <maya/MDistance.h>
#include <maya/MFnCamera.h>
#include <maya/MGlobal.h>
#include <maya/MString.h>

namespace luv::cameraPull {

namespace {

constexpr double kInchToMm = 25.4;

MDagPath& target() {
    static MDagPath path;
    return path;
}

std::string quoted(const MString& s) { return "\"" + std::string(s.asUTF8()) + "\""; }

}  // namespace

void setTarget(const MDagPath& cameraShape) { target() = cameraShape; }

double focalLengthFor(double horizontalFovRadians, double filmApertureMm) {
    return filmApertureMm * 0.5 / std::tan(horizontalFovRadians * 0.5);
}

void onUeCamera(const double m[4][4], double horizontalFovRadians) {
    MDagPath shape = target();
    target() = MDagPath();
    if (!shape.isValid()) return;
    MFnCamera camera(shape);
    MDagPath transform = shape;
    transform.pop();
    if (!(horizontalFovRadians > 0.0 && horizontalFovRadians < 3.1)) {
        MGlobal::displayWarning("Live Unreal Viewport: UE sent a camera without a usable field of view; look through a perspective viewport in UE, then pull again.");
        return;
    }
    const double focal = focalLengthFor(horizontalFovRadians, camera.horizontalFilmAperture() * kInchToMm);

    // The event is in centimeters; xform takes the UI's linear unit.
    const double toUi = MDistance(1.0, MDistance::kCentimeters).as(MDistance::uiUnit());
    std::string cmd = "xform -worldSpace -matrix";
    char number[64];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            std::snprintf(number, sizeof number, " %.17g", r == 3 && c < 3 ? m[r][c] * toUi : m[r][c]);
            cmd += number;
        }
    cmd += " " + quoted(transform.fullPathName()) + ";";
    std::snprintf(number, sizeof number, " %.17g;", focal);
    cmd += " setAttr " + quoted(shape.fullPathName() + ".focalLength") + number;
    cmd += " print(\"Live Unreal Viewport: " + std::string(transform.partialPathName().asUTF8()) +
           " moved to UE's viewport camera.\\n\");";

    // Events are read while Maya draws, when the scene must not change.
    // Without a GUI there is no draw and no idle queue, so it runs right away.
    if (MGlobal::mayaState() == MGlobal::kInteractive) MGlobal::executeCommandOnIdle(cmd.c_str(), false);
    else MGlobal::executeCommand(cmd.c_str(), false, true);
}

}  // namespace luv::cameraPull

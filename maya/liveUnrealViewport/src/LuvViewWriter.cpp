#include "LuvViewWriter.h"

#include "LuvSettings.h"

#include <maya/MAnimControl.h>
#include <maya/MDagPath.h>
#include <maya/MFnCamera.h>
#include <maya/MFrameContext.h>
#include <maya/MGlobal.h>
#include <maya/MMatrix.h>
#include <maya/MTime.h>

#include <set>
#include <string>

namespace luv {

using namespace protocol;

namespace {

constexpr double kInchToMm = 25.4;

void copyMatrix(const MMatrix& in, Matrix44d& out) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out.m[r][c] = in(r, c);
}

// Maya's default focus distance is 5 cm: a camera with depth of field turned
// on and that distance left as it is shows everything farther away blurred.
// Warned once per camera.
void warnDefaultFocus(const MDagPath& cameraPath, const MFnCamera& camera) {
    static std::set<std::string> warned;
    if (!camera.isDepthOfField() || camera.focusDistance() > 5.0 + 1e-6) return;
    const std::string name = cameraPath.partialPathName().asUTF8();
    if (!warned.insert(name).second) return;
    MString text;
    text.setUTF8(("Live Unreal Viewport: " + name +
                  " has depth of field on with a focus distance of 5 cm (Maya's default), so UE blurs everything "
                  "farther away. Set the camera's Focus Distance to the distance of what should be sharp (Live Unreal > Focus Camera on Selection).")
                     .c_str());
    MGlobal::displayWarning(text);
}

}  // namespace

bool writeViewRecords(RecordWriter& w, const MHWRender::MFrameContext& frame, const RenderOptions& options) {
    int originX = 0, originY = 0, width = 0, height = 0;
    frame.getViewportDimensions(originX, originY, width, height);
    if (width <= 0 || height <= 0) return false;

    MStatus status;
    MDagPath cameraPath = frame.getCurrentCameraPath(&status);
    MFnCamera camera;
    bool haveCamera = status && camera.setObject(cameraPath) == MS::kSuccess;

    if (auto* v = w.begin<ViewRecord>()) {
        v->width = uint32_t(width);
        v->height = uint32_t(height);
        copyMatrix(frame.getMatrix(MHWRender::MFrameContext::kViewInverseMtx), v->cameraWorld);
        copyMatrix(frame.getMatrix(MHWRender::MFrameContext::kProjectionMtx), v->projection);
        v->nearClip = haveCamera ? camera.nearClippingPlane() : 0.1;
        v->farClip = haveCamera ? camera.farClippingPlane() : 100000.0;
        v->ortho = haveCamera && camera.isOrtho() ? 1u : 0u;
        v->upAxis = MGlobal::isYAxisUp() ? uint32_t(UpAxis::Y) : uint32_t(UpAxis::Z);
        w.end(v);
    } else {
        w.end<ViewRecord>(nullptr);
    }

    if (auto* t = w.begin<TimeRecord>()) {
        const MTime now = MAnimControl::currentTime();
        t->seconds = now.asUnits(MTime::kSeconds);
        t->frame = now.value();
        t->fps = MTime(1.0, MTime::kSeconds).asUnits(MTime::uiUnit());
        t->flags = MAnimControl::isPlaying() ? uint32_t(kTimePlaying) : 0u;
        w.end(t);
    } else {
        w.end<TimeRecord>(nullptr);
    }

    const LuvSettings settings = LuvSettings::load();
    if (auto* r = w.begin<RenderSettingsRecord>()) {
        r->screenPercentage = settings.screenPercentage;
        r->warmupCount = options.warmupCount;
        r->outputMode = settings.outputMode;
        r->flags = options.flags;
        r->engineWarmupCount = options.engineWarmupCount;
        r->viewFlags = settings.viewFlags;
        r->exposureCompensation = settings.exposureCompensation;
        r->fixedEv100 = settings.fixedEv100;
        w.end(r);
    } else {
        w.end<RenderSettingsRecord>(nullptr);
    }

    if (haveCamera) {
        if (auto* c = w.begin<CameraPropsRecord>()) {
            c->id = 0;  // the viewport camera; scene cameras use their node ids
            c->focalLength = camera.focalLength();
            c->filmBackWidth = camera.horizontalFilmAperture() * kInchToMm;
            c->filmBackHeight = camera.verticalFilmAperture() * kInchToMm;
            c->fStop = camera.fStop();
            c->focusDistance = camera.focusDistance();
            c->flags = camera.isDepthOfField() ? uint32_t(kCameraDepthOfField) : 0u;
            // Maya keeps the angle in radians.
            c->shutterAngle = settings.shutterFromCamera ? float(camera.shutterAngle() * 180.0 / 3.14159265358979323846) : 0.0f;
            w.end(c);
            warnDefaultFocus(cameraPath, camera);
        } else {
            w.end<CameraPropsRecord>(nullptr);
        }
    }
    return true;
}

}  // namespace luv

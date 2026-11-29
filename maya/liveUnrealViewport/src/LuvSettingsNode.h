// LuvSettingsNode - per-scene settings of the plugin ("luvSettings", one per
// scene, made by `liveUnrealViewport -settingsNode` or -loadLevel). They
// travel with the scene file; while the node exists its values win over the
// optionVars (see LuvSettings).
//
// Attributes: levelPath (UE level to open), screenPercentage, renderWarmup,
// engineWarmup, sendLights, lightIntensityScale, outputMode (Lit, Unlit,
// Normal, Depth), and the view options UE renders with: motionBlur,
// autoExposure, exposureCompensation (EV, with auto exposure), fixedEv100
// (without), bloom, lensFlares, vignette, fog, ambientOcclusion, filmGrain
// (all on by default: the level's own look). shutterFromCamera is hidden and
// read by nothing: it stays so scenes saved when it set UE's motion blur
// amount still open without errors.
#pragma once

#include <maya/MObject.h>
#include <maya/MPxNode.h>
#include <maya/MString.h>
#include <maya/MTypeId.h>

namespace luv {

class LuvSettingsNode : public MPxNode {
public:
    static const MTypeId kId;
    static const MString kTypeName;
    static MObject aLevelPath, aScreenPercentage, aRenderWarmup, aEngineWarmup, aSendLights, aLightIntensityScale,
        aOutputMode, aMotionBlur, aAutoExposure, aExposureCompensation, aFixedEv100, aBloom, aLensFlares, aVignette,
        aFog, aAmbientOcclusion, aFilmGrain, aShutterFromCamera;

    static void* creator() { return new LuvSettingsNode(); }
    static MStatus initialize();
    void postConstructor() override;

    // The scene's settings node, or a null object. Every node of this type
    // is remembered when it is made, so finding it does not walk the scene
    // (it is asked for several times per request).
    static MObject find();
    // The settings node, created when the scene has none.
    static MObject findOrCreate();
};

}  // namespace luv

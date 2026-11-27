#include "LuvSettings.h"

#include <maya/MGlobal.h>
#include <maya/MPlug.h>

#include <algorithm>
#include <utility>

#include "LuvProtocol.h"
#include "LuvSettingsNode.h"

namespace luv {

namespace {
const char* kRenderWarmup = "luvRenderWarmup";
const char* kEngineWarmup = "luvEngineWarmup";
const char* kLightIntensityScale = "luvLightIntensityScale";

uint32_t readInt(const char* name, uint32_t fallback) {
    bool exists = false;
    const int value = MGlobal::optionVarIntValue(name, &exists);
    return exists && value >= 0 ? uint32_t(value) : fallback;
}
}  // namespace

LuvSettings LuvSettings::load() {
    LuvSettings s;
    s.renderWarmup = readInt(kRenderWarmup, s.renderWarmup);
    s.engineWarmup = readInt(kEngineWarmup, s.engineWarmup);
    bool exists = false;
    const double scale = MGlobal::optionVarDoubleValue(kLightIntensityScale, &exists);
    if (exists && scale >= 0.0) s.lightIntensityScale = float(scale);

    const MObject node = LuvSettingsNode::find();
    if (node.isNull()) return s;
    s.levelPath = MPlug(node, LuvSettingsNode::aLevelPath).asString().asUTF8();
    s.screenPercentage = MPlug(node, LuvSettingsNode::aScreenPercentage).asFloat();
    s.renderWarmup = uint32_t(std::max(0, MPlug(node, LuvSettingsNode::aRenderWarmup).asInt()));
    s.engineWarmup = uint32_t(std::max(0, MPlug(node, LuvSettingsNode::aEngineWarmup).asInt()));
    s.sendLights = MPlug(node, LuvSettingsNode::aSendLights).asBool();
    s.lightIntensityScale = std::max(0.0f, MPlug(node, LuvSettingsNode::aLightIntensityScale).asFloat());
    s.outputMode = uint32_t(MPlug(node, LuvSettingsNode::aOutputMode).asShort());
    // Each "on" attribute, with the flag that turns its effect off.
    const std::pair<const MObject*, uint32_t> effects[] = {
        {&LuvSettingsNode::aMotionBlur, protocol::kViewNoMotionBlur},
        {&LuvSettingsNode::aAutoExposure, protocol::kViewFixedExposure},
        {&LuvSettingsNode::aBloom, protocol::kViewNoBloom},
        {&LuvSettingsNode::aLensFlares, protocol::kViewNoLensFlares},
        {&LuvSettingsNode::aVignette, protocol::kViewNoVignette},
        {&LuvSettingsNode::aFog, protocol::kViewNoFog},
        {&LuvSettingsNode::aAmbientOcclusion, protocol::kViewNoAmbientOcclusion},
        {&LuvSettingsNode::aFilmGrain, protocol::kViewNoFilmGrain},
    };
    for (const auto& [attribute, flag] : effects)
        if (!MPlug(node, *attribute).asBool()) s.viewFlags |= flag;
    s.exposureCompensation = MPlug(node, LuvSettingsNode::aExposureCompensation).asFloat();
    s.fixedEv100 = MPlug(node, LuvSettingsNode::aFixedEv100).asFloat();
    s.shutterFromCamera = MPlug(node, LuvSettingsNode::aShutterFromCamera).asBool();
    return s;
}

// With a settings node the value goes there (it would hide the optionVar).
void LuvSettings::saveRenderWarmup(uint32_t value) {
    const MObject node = LuvSettingsNode::find();
    if (!node.isNull()) MPlug(node, LuvSettingsNode::aRenderWarmup).setInt(int(value));
    else MGlobal::setOptionVarValue(kRenderWarmup, int(value));
}

void LuvSettings::saveEngineWarmup(uint32_t value) {
    const MObject node = LuvSettingsNode::find();
    if (!node.isNull()) MPlug(node, LuvSettingsNode::aEngineWarmup).setInt(int(value));
    else MGlobal::setOptionVarValue(kEngineWarmup, int(value));
}

void LuvSettings::saveLightIntensityScale(float value) {
    const MObject node = LuvSettingsNode::find();
    if (!node.isNull()) MPlug(node, LuvSettingsNode::aLightIntensityScale).setFloat(value);
    else MGlobal::setOptionVarValue(kLightIntensityScale, double(value));
}

}  // namespace luv

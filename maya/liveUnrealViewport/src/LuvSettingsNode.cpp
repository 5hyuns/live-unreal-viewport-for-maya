#include "LuvSettingsNode.h"

#include <maya/MDGModifier.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MObjectHandle.h>

#include <algorithm>
#include <vector>

#include "LuvProtocol.h"

namespace luv {

// Local plug-in id range, next to luvEngineActor.
const MTypeId LuvSettingsNode::kId(0x0007F4A1);
const MString LuvSettingsNode::kTypeName("luvSettings");
MObject LuvSettingsNode::aLevelPath;
MObject LuvSettingsNode::aScreenPercentage;
MObject LuvSettingsNode::aRenderWarmup;
MObject LuvSettingsNode::aEngineWarmup;
MObject LuvSettingsNode::aSendLights;
MObject LuvSettingsNode::aLightIntensityScale;
MObject LuvSettingsNode::aOutputMode;
MObject LuvSettingsNode::aMotionBlur;
MObject LuvSettingsNode::aAutoExposure;
MObject LuvSettingsNode::aExposureCompensation;
MObject LuvSettingsNode::aFixedEv100;
MObject LuvSettingsNode::aBloom;
MObject LuvSettingsNode::aLensFlares;
MObject LuvSettingsNode::aVignette;
MObject LuvSettingsNode::aFog;
MObject LuvSettingsNode::aAmbientOcclusion;
MObject LuvSettingsNode::aFilmGrain;
MObject LuvSettingsNode::aShutterFromCamera;

MStatus LuvSettingsNode::initialize() {
    MFnTypedAttribute t;
    MFnNumericAttribute n;
    MFnEnumAttribute e;
    aLevelPath = t.create("levelPath", "lvp", MFnData::kString, MFnStringData().create(""));
    aScreenPercentage = n.create("screenPercentage", "scp", MFnNumericData::kFloat, 100.0);
    n.setMin(1.0);
    n.setMax(400.0);
    aRenderWarmup = n.create("renderWarmup", "rwu", MFnNumericData::kInt, 16);
    n.setMin(0);
    aEngineWarmup = n.create("engineWarmup", "ewu", MFnNumericData::kInt, 0);
    n.setMin(0);
    aSendLights = n.create("sendLights", "sdl", MFnNumericData::kBoolean, 1);
    aLightIntensityScale = n.create("lightIntensityScale", "lis", MFnNumericData::kFloat, 1.0);
    n.setMin(0.0);
    aOutputMode = e.create("outputMode", "otm", 0);
    e.addField("Lit", short(protocol::OutputMode::Lit));
    e.addField("Unlit", short(protocol::OutputMode::Unlit));
    e.addField("Normal", short(protocol::OutputMode::Normal));
    e.addField("Depth", short(protocol::OutputMode::Depth));
    // Unused, kept for saved scenes (see header).
    aMotionBlur = n.create("motionBlur", "mbl", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aAutoExposure = n.create("autoExposure", "aex", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aExposureCompensation = n.create("exposureCompensation", "exc", MFnNumericData::kFloat, 0.0);
    n.setHidden(true);
    aFixedEv100 = n.create("fixedEv100", "fev", MFnNumericData::kFloat, 1.0);
    n.setHidden(true);
    aBloom = n.create("bloom", "blm", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aLensFlares = n.create("lensFlares", "lfl", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aVignette = n.create("vignette", "vgn", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aFog = n.create("fog", "fog", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aAmbientOcclusion = n.create("ambientOcclusion", "aoc", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aFilmGrain = n.create("filmGrain", "fgr", MFnNumericData::kBoolean, 1);
    n.setHidden(true);
    aShutterFromCamera = n.create("shutterFromCamera", "sfc", MFnNumericData::kBoolean, 0);
    n.setHidden(true);
    for (const MObject& a : {aLevelPath, aScreenPercentage, aRenderWarmup, aEngineWarmup, aSendLights,
                             aLightIntensityScale, aOutputMode, aMotionBlur, aAutoExposure, aExposureCompensation,
                             aFixedEv100, aBloom, aLensFlares, aVignette, aFog, aAmbientOcclusion, aFilmGrain,
                             aShutterFromCamera}) {
        MStatus status = addAttribute(a);
        if (!status) return status;
    }
    return MS::kSuccess;
}

namespace {
// Nodes of this type made so far. A deleted node stays in the list while it
// can come back with undo (alive, not valid); a freed one is dropped.
std::vector<MObjectHandle>& madeNodes() {
    static std::vector<MObjectHandle> nodes;
    return nodes;
}
}  // namespace

void LuvSettingsNode::postConstructor() {
    madeNodes().emplace_back(thisMObject());
}

MObject LuvSettingsNode::find() {
    auto& nodes = madeNodes();
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [](const MObjectHandle& h) { return !h.isAlive(); }),
                nodes.end());
    for (const MObjectHandle& h : nodes)
        if (h.isValid()) return h.object();
    return MObject();
}

MObject LuvSettingsNode::findOrCreate() {
    MObject node = find();
    if (!node.isNull()) return node;
    MDGModifier mod;
    node = mod.createNode(kId);
    mod.renameNode(node, kTypeName);
    if (!mod.doIt()) return MObject();
    return node;
}

}  // namespace luv

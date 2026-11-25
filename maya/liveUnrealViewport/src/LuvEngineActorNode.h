// LuvEngineActorNode - a Maya locator that stands for a UE asset placed in
// the UE scene (static mesh, Blueprint, Niagara system, skeletal mesh).
//
// Attributes:
//   assetPath  string    UE object path of the asset
//   props[]    compound  values set on the spawned actor by property name
//                        (same children as a shading group's luvUeParams)
// The tracker sends one EngineActor record per visible node; its transform
// places the actor. In Maya the node draws a small box and the asset name.
#pragma once

#include <maya/MPxDrawOverride.h>
#include <maya/MPxLocatorNode.h>
#include <maya/MString.h>
#include <maya/MTypeId.h>

#include <string>
#include <vector>

#include "LuvMaterialAttrs.h"

namespace luv {

struct LuvEngineActorValues {
    std::string assetPath;
    std::vector<LuvParamValue> props;
    bool operator==(const LuvEngineActorValues& o) const { return assetPath == o.assetPath && props == o.props; }
};

class LuvEngineActorNode : public MPxLocatorNode {
public:
    static const MTypeId kId;
    static const MString kTypeName;
    static const MString kDrawClassification;
    static const MString kDrawRegistrantId;
    static MObject aAssetPath;
    static MObject aProps;

    static void* creator() { return new LuvEngineActorNode(); }
    static MStatus initialize();

    // Reads a luvEngineActor shape. False when the object is not one.
    static bool read(const MObject& node, LuvEngineActorValues& out);

    bool isBounded() const override { return true; }
    MBoundingBox boundingBox() const override;
};

class LuvEngineActorDrawOverride : public MHWRender::MPxDrawOverride {
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj) { return new LuvEngineActorDrawOverride(obj); }

    MHWRender::DrawAPI supportedDrawAPIs() const override { return MHWRender::kAllDevices; }
    bool isBounded(const MDagPath&, const MDagPath&) const override { return true; }
    MBoundingBox boundingBox(const MDagPath& objPath, const MDagPath& cameraPath) const override;
    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;
    bool hasUIDrawables() const override { return true; }
    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

private:
    explicit LuvEngineActorDrawOverride(const MObject& obj) : MHWRender::MPxDrawOverride(obj, nullptr, false) {}
};

}  // namespace luv

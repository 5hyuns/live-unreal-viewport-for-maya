#include "LuvEngineActorNode.h"

#include <maya/MBoundingBox.h>
#include <maya/MColor.h>
#include <maya/MDagPath.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFrameContext.h>
#include <maya/MHWGeometryUtilities.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MPointArray.h>
#include <maya/MUIDrawManager.h>
#include <maya/MUserData.h>

namespace luv {

namespace {

constexpr double kHalf = 10.0;  // the box is 20 cm across

class DrawData : public MUserData {
public:
    DrawData() : MUserData() {}
    MString label;
    MColor color;
};

// The asset name without its folder and object suffix
// ("/Game/Props/SM_Chair.SM_Chair" -> "SM_Chair").
MString labelOf(const std::string& path) {
    if (path.empty()) return "(no asset)";
    std::string name = path.substr(path.find_last_of('/') + 1);
    const size_t dot = name.find('.');
    if (dot != std::string::npos) name.resize(dot);
    return MString(name.c_str());
}

}  // namespace

// Local plug-in id range (0x00000-0x7FFFF); a published build needs a
// registered id block.
const MTypeId LuvEngineActorNode::kId(0x0007F4A0);
const MString LuvEngineActorNode::kTypeName("luvEngineActor");
const MString LuvEngineActorNode::kDrawClassification("drawdb/geometry/luvEngineActor");
const MString LuvEngineActorNode::kDrawRegistrantId("luvEngineActorDraw");
MObject LuvEngineActorNode::aAssetPath;
MObject LuvEngineActorNode::aProps;

MStatus LuvEngineActorNode::initialize() {
    MStatus status;
    MFnTypedAttribute t;
    aAssetPath = t.create("assetPath", "asp", MFnData::kString, MFnStringData().create(""), &status);
    if (!status) return status;
    status = addAttribute(aAssetPath);
    if (!status) return status;
    aProps = materialAttrs::createParamsAttribute("props", "prp", &status);
    if (!status) return status;
    return addAttribute(aProps);
}

bool LuvEngineActorNode::read(const MObject& node, LuvEngineActorValues& out) {
    MFnDependencyNode fn(node);
    if (fn.typeId() != kId) return false;
    out.assetPath = MPlug(node, aAssetPath).asString().asUTF8();
    materialAttrs::readParams(MPlug(node, aProps), out.props);
    return true;
}

MBoundingBox LuvEngineActorNode::boundingBox() const {
    return MBoundingBox(MPoint(-kHalf, -kHalf, -kHalf), MPoint(kHalf, kHalf, kHalf));
}

MBoundingBox LuvEngineActorDrawOverride::boundingBox(const MDagPath&, const MDagPath&) const {
    return MBoundingBox(MPoint(-kHalf, -kHalf, -kHalf), MPoint(kHalf, kHalf, kHalf));
}

MUserData* LuvEngineActorDrawOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                      const MHWRender::MFrameContext&, MUserData* oldData) {
    auto* data = dynamic_cast<DrawData*>(oldData);
    if (!data) data = new DrawData();
    LuvEngineActorValues values;
    LuvEngineActorNode::read(objPath.node(), values);
    data->label = labelOf(values.assetPath);
    data->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);
    return data;
}

void LuvEngineActorDrawOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                                const MHWRender::MFrameContext&, const MUserData* userData) {
    const auto* data = dynamic_cast<const DrawData*>(userData);
    if (!data) return;
    dm.beginDrawable();
    dm.setColor(data->color);
    dm.box(MPoint(0.0, 0.0, 0.0), MVector(0.0, 1.0, 0.0), MVector(1.0, 0.0, 0.0), kHalf, kHalf, kHalf, false);
    dm.text(MPoint(0.0, kHalf * 1.5, 0.0), data->label, MHWRender::MUIDrawManager::kCenter);
    dm.endDrawable();
}

}  // namespace luv

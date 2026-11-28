#include "LuvLevelActorNode.h"

#include <maya/MBoundingBox.h>
#include <maya/MColor.h>
#include <maya/MDagPath.h>
#include <maya/MDistance.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MFrameContext.h>
#include <maya/MGlobal.h>
#include <maya/MHWGeometryUtilities.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MUIDrawManager.h>
#include <maya/MUserData.h>

#include <cctype>
#include <cstdio>
#include <set>

namespace luv {

namespace {

constexpr double kDefaultHalf = 10.0;  // a box 20 cm across for an actor without bounds

class DrawData : public MUserData {
public:
    DrawData() : MUserData() {}
    MString label;
    MColor color;
    MPoint min, max;
};

MPoint readPoint(const MObject& node, const MObject& attr) {
    MPlug plug(node, attr);
    return MPoint(plug.child(0).asDouble(), plug.child(1).asDouble(), plug.child(2).asDouble());
}

// The node's box; a box with min above max (no bounds) is the default one.
MBoundingBox boxOf(const MObject& node) {
    const MPoint min = readPoint(node, LuvLevelActorNode::aBoundsMin);
    const MPoint max = readPoint(node, LuvLevelActorNode::aBoundsMax);
    if (!(min.x <= max.x && min.y <= max.y && min.z <= max.z))
        return MBoundingBox(MPoint(-kDefaultHalf, -kDefaultHalf, -kDefaultHalf),
                            MPoint(kDefaultHalf, kDefaultHalf, kDefaultHalf));
    return MBoundingBox(min, max);
}

// A MEL string literal holding `text` (UTF-8 kept as it is).
std::string melLiteral(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '\\' || c == '"') out += '\\';
        if (c == '\n' || c == '\r') continue;
        out += c;
    }
    return out + "\"";
}

// A Maya node name from an outliner label: letters, digits and '_'.
std::string nodeNameFor(const std::string& label) {
    std::string out;
    for (unsigned char c : label) out += std::isalnum(c) ? char(c) : '_';
    if (out.empty() || std::isdigit((unsigned char)out[0])) out = "ue_" + out;
    return out;
}

// " m00 m01 ... m33" with the translation in the UI's linear unit (xform's).
std::string matrixArgs(const double m[4][4]) {
    const double toUi = MDistance(1.0, MDistance::kCentimeters).as(MDistance::uiUnit());
    std::string out;
    char number[64];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            std::snprintf(number, sizeof number, " %.17g", r == 3 && c < 3 ? m[r][c] * toUi : m[r][c]);
            out += number;
        }
    return out;
}

std::string double3(const double v[3]) {
    char text[128];
    std::snprintf(text, sizeof text, " %.17g %.17g %.17g", v[0], v[1], v[2]);
    return text;
}

// Events are read while Maya draws, when the scene must not change. Without
// a GUI there is no draw and no idle queue, so the command runs right away.
void runMel(const std::string& cmd) {
    if (MGlobal::mayaState() == MGlobal::kInteractive) MGlobal::executeCommandOnIdle(cmd.c_str(), false);
    else MGlobal::executeCommand(cmd.c_str(), false, true);
}

MDagPath shapeWithGuid(const std::string& guid) {
    for (MItDependencyNodes it(MFn::kPluginLocatorNode); !it.isDone(); it.next()) {
        MObject node = it.thisNode();
        LuvLevelActorValues values;
        if (!LuvLevelActorNode::read(node, values) || values.guid != guid) continue;
        MDagPath path;
        if (MDagPath::getAPathTo(node, path) == MS::kSuccess) return path;
    }
    return MDagPath();
}

}  // namespace

// Local plug-in id range (0x00000-0x7FFFF); a published build needs a
// registered id block.
const MTypeId LuvLevelActorNode::kId(0x0007F4A2);
const MString LuvLevelActorNode::kTypeName("luvLevelActor");
const MString LuvLevelActorNode::kDrawClassification("drawdb/geometry/luvLevelActor");
const MString LuvLevelActorNode::kDrawRegistrantId("luvLevelActorDraw");
MObject LuvLevelActorNode::aActorGuid;
MObject LuvLevelActorNode::aActorLabel;
MObject LuvLevelActorNode::aActorPath;
MObject LuvLevelActorNode::aBoundsMin;
MObject LuvLevelActorNode::aBoundsMax;

MStatus LuvLevelActorNode::initialize() {
    MStatus status;
    MFnTypedAttribute t;
    MFnNumericAttribute n;
    aActorGuid = t.create("actorGuid", "aguid", MFnData::kString, MFnStringData().create(""), &status);
    if (!status) return status;
    aActorLabel = t.create("actorLabel", "alabel", MFnData::kString, MFnStringData().create(""), &status);
    if (!status) return status;
    aActorPath = t.create("actorPath", "apath", MFnData::kString, MFnStringData().create(""), &status);
    if (!status) return status;
    aBoundsMin = n.create("boundsMin", "bmin", MFnNumericData::k3Double, 1.0, &status);
    if (!status) return status;
    aBoundsMax = n.create("boundsMax", "bmax", MFnNumericData::k3Double, -1.0, &status);
    if (!status) return status;
    for (MObject* a : {&aActorGuid, &aActorLabel, &aActorPath, &aBoundsMin, &aBoundsMax}) {
        status = addAttribute(*a);
        if (!status) return status;
    }
    return MS::kSuccess;
}

bool LuvLevelActorNode::read(const MObject& node, LuvLevelActorValues& out) {
    MFnDependencyNode fn(node);
    if (fn.typeId() != kId) return false;
    out.guid = MPlug(node, aActorGuid).asString().asUTF8();
    out.path = MPlug(node, aActorPath).asString().asUTF8();
    return true;
}

MBoundingBox LuvLevelActorNode::boundingBox() const { return boxOf(thisMObject()); }

MBoundingBox LuvLevelActorDrawOverride::boundingBox(const MDagPath& objPath, const MDagPath&) const {
    return boxOf(objPath.node());
}

MUserData* LuvLevelActorDrawOverride::prepareForDraw(const MDagPath& objPath, const MDagPath&,
                                                     const MHWRender::MFrameContext&, MUserData* oldData) {
    auto* data = dynamic_cast<DrawData*>(oldData);
    if (!data) data = new DrawData();
    const MObject node = objPath.node();
    data->label = MPlug(node, LuvLevelActorNode::aActorLabel).asString();
    if (data->label.length() == 0) data->label = "(UE actor)";
    data->color = MHWRender::MGeometryUtilities::wireframeColor(objPath);
    const MBoundingBox box = boxOf(node);
    data->min = box.min();
    data->max = box.max();
    return data;
}

void LuvLevelActorDrawOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                               const MHWRender::MFrameContext&, const MUserData* userData) {
    const auto* data = dynamic_cast<const DrawData*>(userData);
    if (!data) return;
    const MPoint center = (data->min + data->max) * 0.5;
    const MVector half = (data->max - data->min) * 0.5;
    dm.beginDrawable();
    dm.setColor(data->color);
    dm.box(center, MVector(0.0, 1.0, 0.0), MVector(1.0, 0.0, 0.0), half.x, half.y, half.z, false);
    dm.text(MPoint(center.x, data->max.y, center.z), data->label, MHWRender::MUIDrawManager::kCenter);
    dm.endDrawable();
}

namespace levelActors {

uint64_t beginImport() {
    static uint64_t next = 0;
    return ++next;
}

void onInfo(uint64_t importId, const std::string& guid, const std::string& label, const std::string& path,
            const double world[4][4], const double boundsMin[3], const double boundsMax[3]) {
    if (guid.size() != 32) return;
    // The first actor of an import replaces the selection; the others add to it.
    static std::set<uint64_t> started;
    const bool first = started.insert(importId).second;

    std::string cmd = "{ string $luvT, $luvS; ";
    const MDagPath existing = shapeWithGuid(guid);
    if (existing.isValid()) {
        MDagPath transform = existing;
        transform.pop();
        cmd += "$luvS = " + melLiteral(existing.fullPathName().asUTF8()) + "; $luvT = " +
               melLiteral(transform.fullPathName().asUTF8()) + "; ";
    } else {
        const std::string name = nodeNameFor(label.empty() ? guid : label);
        cmd += "$luvT = `createNode -skipSelect transform -n " + melLiteral(name) + "`; $luvS = `createNode -skipSelect luvLevelActor -n " +
               melLiteral(name + "Shape") + " -p $luvT`; ";
        cmd += "setAttr -type \"string\" ($luvS + \".actorGuid\") " + melLiteral(guid) + "; ";
    }
    cmd += "setAttr -type \"string\" ($luvS + \".actorLabel\") " + melLiteral(label) + "; ";
    cmd += "setAttr -type \"string\" ($luvS + \".actorPath\") " + melLiteral(path) + "; ";
    cmd += "setAttr ($luvS + \".boundsMin\")" + double3(boundsMin) + "; ";
    cmd += "setAttr ($luvS + \".boundsMax\")" + double3(boundsMax) + "; ";
    if (!existing.isValid() || !placementDriven(existing)) cmd += "xform -worldSpace -matrix" + matrixArgs(world) + " $luvT; ";
    cmd += std::string(first ? "select -replace" : "select -add") + " $luvT; ";
    cmd += "print(\"Live Unreal Viewport: " + std::string(existing.isValid() ? "updated " : "imported ") +
           melLiteral(label).substr(1, melLiteral(label).size() - 2) + " from UE.\\n\"); }";
    runMel(cmd);
}

bool placementDriven(const MDagPath& transform) {
    MDagPath t = transform;
    if (t.node().hasFn(MFn::kShape)) t.pop();
    MFnDagNode fn(t);
    for (const char* name : {"translate", "rotate", "scale", "rotateOrder", "shear", "offsetParentMatrix"}) {
        MStatus status;
        MPlug plug = fn.findPlug(name, true, &status);
        if (!status) continue;
        if (plug.isDestination() || plug.isLocked()) return true;
        for (unsigned i = 0; plug.isCompound() && i < plug.numChildren(); ++i)
            if (plug.child(i).isDestination() || plug.child(i).isLocked()) return true;
    }
    return false;
}

void onMoved(const MDagPath& shape, const double world[4][4]) {
    if (!shape.isValid()) return;
    MDagPath transform = shape;
    transform.pop();
    if (placementDriven(transform)) {
        static std::set<std::string> warned;
        const std::string name = transform.partialPathName().asUTF8();
        if (warned.insert(name).second) {
            MString text;
            text.setUTF8(("Live Unreal Viewport: " + name +
                          ": the actor was moved in UE, but this node's placement is keyed, connected or locked, "
                          "so it stays where it is.").c_str());
            MGlobal::displayWarning(text);
        }
        return;
    }
    // UE's own moves are not Maya edits: they stay out of Maya's undo queue.
    runMel("undoInfo -stateWithoutFlush off; catch(`xform -worldSpace -matrix" + matrixArgs(world) + " " +
           melLiteral(transform.fullPathName().asUTF8()) + "`); undoInfo -stateWithoutFlush on;");
}

}  // namespace levelActors

}  // namespace luv

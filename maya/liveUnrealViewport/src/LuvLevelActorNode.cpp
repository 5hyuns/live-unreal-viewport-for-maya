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
#include <maya/MDagModifier.h>
#include <maya/MDrawContext.h>
#include <maya/MFnTransform.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MMatrix.h>
#include <maya/MPointArray.h>
#include <maya/MSelectionContext.h>
#include <maya/MSelectionList.h>
#include <maya/MTransformationMatrix.h>
#include <maya/M3dView.h>
#include <maya/MPlug.h>
#include <maya/MPoint.h>
#include <maya/MUIDrawManager.h>
#include <maya/MUserData.h>

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "LuvConnection.h"
#include "LuvLevelPick.h"

namespace luv {

namespace {

constexpr double kDefaultHalf = 10.0;  // a box 20 cm across for an actor without bounds

class DrawData : public MUserData {
public:
    DrawData() : MUserData() {}
    MString label;
    MColor color;
    MPoint min, max;
    bool shown = false;  // selected or highlighted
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
    // The level list holds many nodes: only selected ones draw their box.
    const MHWRender::DisplayStatus status = MHWRender::MGeometryUtilities::displayStatus(objPath);
    data->shown = status == MHWRender::kActive || status == MHWRender::kLead || status == MHWRender::kHilite ||
                  status == MHWRender::kActiveComponent || status == MHWRender::kActiveAffected;
    const MBoundingBox box = boxOf(node);
    data->min = box.min();
    data->max = box.max();
    return data;
}

void LuvLevelActorDrawOverride::addUIDrawables(const MDagPath&, MHWRender::MUIDrawManager& dm,
                                               const MHWRender::MFrameContext&, const MUserData* userData) {
    const auto* data = dynamic_cast<const DrawData*>(userData);
    if (!data || !data->shown) return;
    const MPoint center = (data->min + data->max) * 0.5;
    const MVector half = (data->max - data->min) * 0.5;
    dm.beginDrawable();
    dm.setColor(data->color);
    dm.box(center, MVector(0.0, 1.0, 0.0), MVector(1.0, 0.0, 0.0), half.x, half.y, half.z, false);
    dm.text(MPoint(center.x, data->max.y, center.z), data->label, MHWRender::MUIDrawManager::kCenter);
    dm.endDrawable();
}

bool LuvLevelActorDrawOverride::userSelect(const MHWRender::MSelectionInfo& selectInfo,
                                           const MHWRender::MDrawContext& context, const MDagPath& objPath,
                                           const MUserData*, MSelectionList& selectionList,
                                           MPointArray& worldSpaceHitPts) {
    if (!LuvConnection::get().isConnected()) return false;
    // UE answers for the view it draws: the live panel's.
    M3dView view = M3dView::active3dView();
    if (view.renderOverrideName() != "liveUnrealViewportOverride") return false;
    unsigned int x = 0, y = 0, w = 0, h = 0;
    int ox = 0, oy = 0, vw = 0, vh = 0;
    if (!selectInfo.selectRect(x, y, w, h) || !context.getViewportDimensions(ox, oy, vw, vh) || vw <= 0 || vh <= 0)
        return false;
    // Maya's rectangle starts at the bottom left; UE's at the top left.
    const double x0 = (double(x) - ox) / vw, x1 = (double(x) + w - ox) / vw;
    const double y0 = 1.0 - (double(y) + h - oy) / vh, y1 = 1.0 - (double(y) - oy) / vh;
    const bool single = selectInfo.singleSelection();
    const std::vector<levelPick::Hit>* hits = levelPick::cachedPick(x0, y0, x1, y1, single);
    static std::vector<levelPick::Hit> fresh;
    if (!hits) {
        if (!levelPick::pick(x0, y0, x1, y1, single, fresh)) return false;
        hits = &fresh;
    }
    const std::string guid = MPlug(objPath.node(), LuvLevelActorNode::aActorGuid).asString().asUTF8();
    for (const levelPick::Hit& hit : *hits) {
        if (hit.guid != guid) continue;
        selectionList.add(objPath);
        worldSpaceHitPts.append(MPoint(hit.point[0], hit.point[1], hit.point[2]));
        return true;
    }
    return false;
}

namespace levelActors {

const char* const kGroupName = "UE_Level";

namespace {

struct ListEntry {
    std::string guid, label, path, folder;
    double world[4][4];
    double boundsMin[3], boundsMax[3];
};

struct ListState {
    std::vector<ListEntry> upserts;
    std::vector<std::string> removed;
    bool done = false;
    uint32_t doneCount = 0;
    bool scheduled = false;
    std::set<std::string> listed;  // GUIDs of the list being received
    std::chrono::steady_clock::time_point firstAt;
    bool timing = false;
};
ListState gList;

MObject nodeAt(const std::string& path) {
    MSelectionList list;
    if (list.add(MString(path.c_str())) != MS::kSuccess) return MObject();
    MDagPath dag;
    if (list.getDagPath(0, dag) != MS::kSuccess) return MObject();
    return dag.node();
}

// A child transform of `parent` named `name`, made when missing.
MObject childTransform(const MObject& parent, const std::string& parentPath, const std::string& name) {
    MObject found = nodeAt(parentPath + "|" + name);
    if (!found.isNull()) return found;
    MDagModifier mod;
    MObject made = mod.createNode("transform", parent);
    mod.renameNode(made, MString(name.c_str()));
    mod.doIt();
    return made;
}

std::string groupPath() { return std::string("|") + kGroupName; }

MObject groupNode() {
    MObject group = nodeAt(groupPath());
    if (!group.isNull()) return group;
    MDagModifier mod;
    group = mod.createNode("transform", MObject::kNullObj);
    mod.renameNode(group, kGroupName);
    mod.doIt();
    return group;
}

// The transform for an outliner folder ("Lighting/Sky") inside the group.
MObject folderNode(const std::string& folder, std::map<std::string, MObject>& made) {
    auto known = made.find(folder);
    if (known != made.end()) return known->second;
    MObject node = groupNode();
    std::string path = groupPath();
    size_t start = 0;
    while (start < folder.size()) {
        size_t end = folder.find('/', start);
        if (end == std::string::npos) end = folder.size();
        if (end > start) {
            const std::string name = nodeNameFor(folder.substr(start, end - start));
            node = childTransform(node, path, name);
            path += "|" + name;
        }
        start = end + 1;
    }
    made[folder] = node;
    return node;
}

bool insideGroup(const MDagPath& transform) {
    const std::string path = transform.fullPathName().asUTF8();
    const std::string prefix = groupPath() + "|";
    return path.compare(0, prefix.size(), prefix) == 0;
}

std::map<std::string, MDagPath> shapesByGuid() {
    std::map<std::string, MDagPath> out;
    for (MItDependencyNodes it(MFn::kPluginLocatorNode); !it.isDone(); it.next()) {
        MObject node = it.thisNode();
        LuvLevelActorValues values;
        MDagPath path;
        if (LuvLevelActorNode::read(node, values) && values.guid.size() == 32 &&
            MDagPath::getAPathTo(node, path) == MS::kSuccess)
            out.emplace(values.guid, path);
    }
    return out;
}

void setString(const MObject& node, const MObject& attr, const std::string& text) {
    MString value;
    value.setUTF8(text.c_str());
    MPlug(node, attr).setString(value);
}

void setDouble3(const MObject& node, const MObject& attr, const double v[3]) {
    MPlug plug(node, attr);
    for (unsigned i = 0; i < 3; ++i) plug.child(i).setDouble(v[i]);
}

void setWorld(const MObject& transform, const double world[4][4]) {
    MMatrix m(world);
    MDagPath path;
    if (MDagPath::getAPathTo(transform, path) != MS::kSuccess) return;
    const MMatrix parent = path.exclusiveMatrix();
    MFnTransform(path).set(MTransformationMatrix(m * parent.inverse()));
}

void applyList() {
    gList.scheduled = false;
    std::vector<ListEntry> upserts;
    upserts.swap(gList.upserts);
    std::vector<std::string> removed;
    removed.swap(gList.removed);
    const bool done = gList.done;
    gList.done = false;

    std::map<std::string, MDagPath> shapes = shapesByGuid();
    std::map<std::string, MObject> folders;
    // New nodes go in with one modifier: a large level makes thousands.
    struct Made {
        const ListEntry* entry;
        MObject transform, shape;
    };
    std::vector<Made> made;
    MDagModifier create;
    for (const ListEntry& e : upserts) {
        gList.listed.insert(e.guid);
        const std::string name = nodeNameFor(e.label.empty() ? e.guid : e.label);
        auto it = shapes.find(e.guid);
        if (it == shapes.end()) {
            const MObject parent = folderNode(e.folder, folders);
            Made m{&e, create.createNode("transform", parent), MObject()};
            create.renameNode(m.transform, MString(name.c_str()));
            m.shape = create.createNode(LuvLevelActorNode::kId, m.transform);
            create.renameNode(m.shape, MString((name + "Shape").c_str()));
            made.push_back(m);
            continue;
        }
        const MObject shape = it->second.node();
        setString(shape, LuvLevelActorNode::aActorLabel, e.label);
        setString(shape, LuvLevelActorNode::aActorPath, e.path);
        setDouble3(shape, LuvLevelActorNode::aBoundsMin, e.boundsMin);
        setDouble3(shape, LuvLevelActorNode::aBoundsMax, e.boundsMax);
        MDagPath transform = it->second;
        transform.pop();
        if (!insideGroup(transform)) continue;  // the user's own place for it
        MFnDagNode fn(transform);
        if (std::string(fn.name().asUTF8()).rfind(name, 0) != 0) fn.setName(MString(name.c_str()));
        const MObject folder = folderNode(e.folder, folders);
        if (fn.parent(0) != folder) {
            MDagModifier move;
            move.reparentNode(transform.node(), folder);
            move.doIt();
        }
    }
    if (!made.empty()) create.doIt();
    for (const Made& m : made) {
        setString(m.shape, LuvLevelActorNode::aActorGuid, m.entry->guid);
        setString(m.shape, LuvLevelActorNode::aActorLabel, m.entry->label);
        setString(m.shape, LuvLevelActorNode::aActorPath, m.entry->path);
        setDouble3(m.shape, LuvLevelActorNode::aBoundsMin, m.entry->boundsMin);
        setDouble3(m.shape, LuvLevelActorNode::aBoundsMax, m.entry->boundsMax);
        setWorld(m.transform, m.entry->world);
    }

    // Gone from the level: removed, or left out of a complete list.
    std::set<std::string> gone(removed.begin(), removed.end());
    if (done) {
        for (const auto& [guid, path] : shapes)
            if (!gList.listed.count(guid)) gone.insert(guid);
    }
    MDagModifier remove;
    bool removing = false;
    for (const std::string& guid : gone) {
        auto it = shapes.find(guid);
        if (it == shapes.end()) continue;
        MDagPath transform = it->second;
        transform.pop();
        if (!insideGroup(transform)) continue;
        remove.deleteNode(transform.node());
        removing = true;
    }
    if (removing) remove.doIt();
    if (done) {
        gList.listed.clear();
        if (gList.timing) {
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gList.firstAt).count();
            char text[160];
            std::snprintf(text, sizeof text, "Live Unreal Viewport: %u UE level actors listed under |%s (%.0f ms).",
                          gList.doneCount, kGroupName, ms);
            MGlobal::displayInfo(text);
            gList.timing = false;
        }
    }
}

void applyOnIdle(void*) { applyList(); }

// Events are read while Maya draws, when the scene must not change.
void scheduleApply() {
    if (MGlobal::mayaState() != MGlobal::kInteractive) {
        applyList();
        return;
    }
    if (gList.scheduled) return;
    gList.scheduled = true;
    MGlobal::executeTaskOnIdle(applyOnIdle, nullptr, MGlobal::kHighIdlePriority);
}

}  // namespace

void onListed(const std::string& guid, const std::string& label, const std::string& path, const std::string& folder,
              const double world[4][4], const double boundsMin[3], const double boundsMax[3]) {
    if (guid.size() != 32) return;
    if (!gList.timing) {
        gList.timing = true;
        gList.firstAt = std::chrono::steady_clock::now();
    }
    ListEntry e{guid, label, path, folder, {}, {}, {}};
    std::memcpy(e.world, world, sizeof e.world);
    std::memcpy(e.boundsMin, boundsMin, sizeof e.boundsMin);
    std::memcpy(e.boundsMax, boundsMax, sizeof e.boundsMax);
    gList.upserts.push_back(std::move(e));
    scheduleApply();
}

void onRemoved(const std::string& guid) {
    gList.removed.push_back(guid);
    scheduleApply();
}

void onListDone(uint32_t count) {
    gList.done = true;
    gList.doneCount = count;
    scheduleApply();
}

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

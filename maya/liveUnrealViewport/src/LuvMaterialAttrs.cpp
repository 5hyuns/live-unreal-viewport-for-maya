#include "LuvMaterialAttrs.h"

#include <maya/MDGModifier.h>
#include <maya/MFnCompoundAttribute.h>
#include <maya/MFileObject.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnNumericData.h>
#include <maya/MFnStringData.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MGlobal.h>
#include <maya/MItDependencyNodes.h>
#include <maya/MPlug.h>
#include <maya/MSelectionList.h>

#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "LuvGeometry.h"

namespace luv {

using namespace protocol;

bool LuvParamValue::operator==(const LuvParamValue& o) const {
    return name == o.name && kind == o.kind && std::memcmp(value, o.value, sizeof value) == 0 && text == o.text;
}

namespace materialAttrs {
namespace {

constexpr const char* kPath = "luvUeMaterial";
constexpr const char* kParams = "luvUeParams";

struct SlotState {
    bool haveInfo = false;
    MaterialLoad result = MaterialLoad::Ok;
    std::string path;
    std::vector<LuvParamValue> params;
    std::string lastError;
};

std::unordered_map<uint64_t, SlotState>& states() {
    static std::unordered_map<uint64_t, SlotState> s;
    return s;
}

const char* kindWord(ParamKind kind) {
    switch (kind) {
        case ParamKind::Scalar: return "scalar";
        case ParamKind::Vector: return "vector";
        case ParamKind::Texture: return "texture";
        case ParamKind::Switch: return "switch";
    }
    return "unknown";
}

const char* resultWord(MaterialLoad result) {
    switch (result) {
        case MaterialLoad::Ok: return "ok";
        case MaterialLoad::NotFound: return "notFound";
        case MaterialLoad::NotAMaterial: return "notAMaterial";
    }
    return "unknown";
}

MString nameOf(const MObject& node) { return MFnDependencyNode(node).name(); }

// A MEL string literal.
MString melQuote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return MString((out + "\"").c_str());
}

std::string plugString(const MPlug& plug) { return plug.asString().asUTF8(); }

// A texture value is a UE object path (/Game/...) or an image file. A file
// may be written as Maya writes texture paths (relative to the project,
// with environment variables); UE gets the full path of the file found.
std::string texturePath(const MPlug& plug) {
    const MString text = plug.asString();
    if (text.length() == 0 || text.asChar()[0] == '/') return text.asUTF8();
    MFileObject file;
    file.setRawFullName(text);
    const MString resolved = file.resolvedFullName();
    return (resolved.length() ? resolved : text).asUTF8();
}

MString& callback() {
    static MString python;
    return python;
}

// Runs the callback after the event's own work (both on idle in the GUI).
void notify() {
    if (callback().length() == 0) return;
    if (MGlobal::mayaState() == MGlobal::kInteractive) MGlobal::executePythonCommandOnIdle(callback(), false);
    else MGlobal::executePythonCommand(callback(), false, false);
}

}  // namespace

MObject createParamsAttribute(const char* longName, const char* shortName, MStatus* status) {
    MFnTypedAttribute t;
    MFnNumericAttribute n;
    MFnEnumAttribute e;
    MFnCompoundAttribute c;
    MObject name = t.create("luvName", "luvPN", MFnData::kString, MFnStringData().create(""));
    MObject kind = e.create("luvKind", "luvPK", 0);
    e.addField("Scalar", short(ParamKind::Scalar));
    e.addField("Vector", short(ParamKind::Vector));
    e.addField("Texture", short(ParamKind::Texture));
    e.addField("Switch", short(ParamKind::Switch));
    // Values can be keyed, so a parameter can change over a shot.
    MObject scalar = n.create("luvScalar", "luvPS", MFnNumericData::kFloat, 0.0);
    n.setKeyable(true);
    MObject vector = n.create("luvVector", "luvPV", MFnNumericData::k4Double);
    n.setDefault(0.0, 0.0, 0.0, 1.0);
    n.setKeyable(true);
    MObject texture = t.create("luvTexture", "luvPT", MFnData::kString, MFnStringData().create(""));
    MObject sw = n.create("luvSwitch", "luvPW", MFnNumericData::kBoolean, 0);
    n.setKeyable(true);
    MObject params = c.create(longName, shortName, status);
    if (status && !*status) return MObject();
    for (const MObject& child : {name, kind, scalar, vector, texture, sw}) c.addChild(child);
    c.setArray(true);
    c.setUsesArrayDataBuilder(true);
    return params;
}

void readParams(MPlug params, std::vector<LuvParamValue>& out) {
    out.clear();
    MIntArray indices;
    params.getExistingArrayAttributeIndices(indices);
    for (unsigned i = 0; i < indices.length(); ++i) {
        MPlug entry = params.elementByLogicalIndex(unsigned(indices[i]));
        LuvParamValue p;
        // Children in the order createParamsAttribute() added them.
        p.name = plugString(entry.child(0));
        if (p.name.empty()) continue;
        p.kind = ParamKind(entry.child(1).asShort());
        switch (p.kind) {
            case ParamKind::Scalar: p.value[0] = entry.child(2).asFloat(); break;
            case ParamKind::Vector: {
                MFnNumericData data(entry.child(3).asMObject());
                double v[4] = {0.0, 0.0, 0.0, 1.0};
                data.getData4Double(v[0], v[1], v[2], v[3]);
                for (int k = 0; k < 4; ++k) p.value[k] = float(v[k]);
                break;
            }
            case ParamKind::Texture: p.text = texturePath(entry.child(4)); break;
            case ParamKind::Switch: p.value[0] = entry.child(5).asBool() ? 1.0f : 0.0f; break;
            default: continue;
        }
        out.push_back(std::move(p));
    }
}

MObject findShadingGroup(const MString& name) {
    MSelectionList list;
    MObject node;
    if (!list.add(name) || !list.getDependNode(0, node) || !node.hasFn(MFn::kShadingEngine)) return MObject();
    return node;
}

bool has(const MObject& shadingGroup) {
    MFnDependencyNode fn(shadingGroup);
    return fn.hasAttribute(kPath) && fn.hasAttribute(kParams);
}

MStatus add(const MObject& shadingGroup) {
    MFnDependencyNode fn(shadingGroup);
    MDGModifier mod;
    MStatus status;
    if (!fn.hasAttribute(kPath)) {
        MFnTypedAttribute t;
        MObject a = t.create(kPath, "luvUM", MFnData::kString, MFnStringData().create(""), &status);
        if (!status) return status;
        mod.addAttribute(shadingGroup, a);
    }
    if (!fn.hasAttribute(kParams)) {
        MObject params = createParamsAttribute(kParams, "luvUP", &status);
        if (!status) return status;
        mod.addAttribute(shadingGroup, params);
    }
    return mod.doIt();
}

void read(const MObject& shadingGroup, LuvSlotMaterial& out) {
    out = LuvSlotMaterial{};
    if (shadingGroup.isNull()) return;
    MFnDependencyNode fn(shadingGroup);
    MStatus status;
    MPlug path = fn.findPlug(kPath, true, &status);
    if (status) out.path = plugString(path);
    MPlug params = fn.findPlug(kParams, true, &status);
    if (status) readParams(params, out.params);
}

void setPathOnIdle(const MObject& shadingGroup, const std::string& path) {
    const MString group = nameOf(shadingGroup);
    const std::string g = group.asUTF8();
    MString cmd = "liveUnrealViewport -materialAttrs " + melQuote(g) + "; setAttr -type \"string\" " +
                  melQuote(g + "." + kPath) + " " + melQuote(path) + ";";
    // Events are read while Maya draws, when the scene must not change; the
    // idle queue runs it afterwards. Without a GUI there is no draw (and no
    // idle queue), so it runs right away.
    if (MGlobal::mayaState() == MGlobal::kInteractive) MGlobal::executeCommandOnIdle(cmd, false);
    else MGlobal::executeCommand(cmd, false, true);
}

MObject shadingGroupOfSlot(uint64_t slotId) {
    for (MItDependencyNodes it(MFn::kShadingEngine); !it.isDone(); it.next()) {
        MObject node = it.thisNode();
        if (LuvGeometry::slotIdOf(node) == slotId) return node;
    }
    return MObject();
}

void onMaterialPicked(uint64_t slotId, const std::string& path) {
    MObject group = shadingGroupOfSlot(slotId);
    if (group.isNull()) {
        MGlobal::displayWarning("Live Unreal Viewport: UE picked a material for a shading group that no longer exists.");
        return;
    }
    setPathOnIdle(group, path);
    notify();
}

void onMaterialInfo(uint64_t slotId, MaterialLoad result, const std::string& path, std::vector<LuvParamValue> params) {
    SlotState& s = states()[slotId];
    s.haveInfo = true;
    s.result = result;
    s.path = path;
    s.params = std::move(params);
    if (result == MaterialLoad::Ok) s.lastError.clear();
    notify();
}

namespace {
struct MaterialList {
    bool received = false;
    std::vector<std::string> paths;
};
int listsReceived = 0;
MaterialList& materialList() {
    static MaterialList list;
    return list;
}
}  // namespace

void onMaterialList(const std::string& /*folder*/, const std::string& paths) {
    MaterialList& list = materialList();
    list.received = true;
    ++listsReceived;
    list.paths.clear();
    size_t start = 0;
    while (start < paths.size()) {
        const size_t end = paths.find('\n', start);
        const std::string line = paths.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!line.empty()) list.paths.push_back(line);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    notify();
}

MStringArray ueMaterials() {
    MStringArray out;
    for (const std::string& p : materialList().paths) out.append(MString(p.c_str()));
    return out;
}


int ueMaterialsSerial() { return materialList().received ? listsReceived : 0; }

void forgetUeMaterials() { materialList() = MaterialList{}; }

void onSlotError(uint64_t slotId, const std::string& message) {
    SlotState& s = states()[slotId];
    if (s.lastError == message) return;
    s.lastError = message;
    MObject group = shadingGroupOfSlot(slotId);
    const MString name = group.isNull() ? MString("(unknown shading group)") : nameOf(group);
    MGlobal::displayWarning("Live Unreal Viewport: UE could not use the material of " + name + ": " +
                            MString(message.c_str()));
}

MStringArray infoText(const MObject& shadingGroup) {
    MStringArray out;
    auto it = states().find(LuvGeometry::slotIdOf(shadingGroup));
    if (it == states().end() || !it->second.haveInfo) {
        out.append("result=none path=");
        return out;
    }
    const SlotState& s = it->second;
    out.append(MString("result=") + resultWord(s.result) + " path=" + MString(s.path.c_str()));
    for (const LuvParamValue& p : s.params) {
        char values[128];
        std::snprintf(values, sizeof values, "%g %g %g %g", p.value[0], p.value[1], p.value[2], p.value[3]);
        out.append(MString(p.name.c_str()) + "\t" + kindWord(p.kind) + "\t" + values + "\t" + MString(p.text.c_str()));
    }
    return out;
}

void setCallback(const MString& python) { callback() = python; }

void reset() { states().clear(); }

}  // namespace materialAttrs
}  // namespace luv

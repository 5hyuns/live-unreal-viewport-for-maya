#include "LuvNotSent.h"

#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MGlobal.h>
#include <maya/MItDag.h>
#include <maya/MObjectHandle.h>

#include <cctype>
#include <cstring>
#include <string>
#include <unordered_map>

namespace luv::notSent {

namespace {
constexpr const char* kShowOption = "luvShowNotSent";

bool containsNoCase(const std::string& text, const char* part) {
    std::string lower = text;
    for (char& c : lower) c = char(tolower((unsigned char)c));
    return lower.find(part) != std::string::npos;
}
}  // namespace

const char* categoryOf(const MObject& node) {
    if (node.hasFn(MFn::kNurbsSurface)) return "NURBS";
    if (node.hasFn(MFn::kInstancer)) return "instancer";
    if (node.hasFn(MFn::kParticle) || node.hasFn(MFn::kNParticle)) return "particles";
    if (node.hasFn(MFn::kHairSystem) || node.hasFn(MFn::kPfxHair)) return "hair";
    if (!node.hasFn(MFn::kPluginShape) && !node.hasFn(MFn::kPluginLocatorNode) && !node.hasFn(MFn::kPluginDependNode) &&
        !node.hasFn(MFn::kPluginTransformNode))
        return nullptr;
    const std::string type = MFnDependencyNode(node).typeName().asChar();
    if (type == "gpuCache") return "gpuCache";
    if (type == "bifrostGraphShape") return "Bifrost";
    if (type.compare(0, 3, "xgm") == 0 && containsNoCase(type, "description")) return "XGen";
    if (containsNoCase(type, "usd") && containsNoCase(type, "proxyshape")) return "USD";
    return nullptr;
}

std::vector<Item> collect(const std::function<void(const MDagPath&)>& candidate) {
    std::vector<Item> items;
    std::unordered_map<unsigned, std::vector<std::pair<MObjectHandle, bool>>> seen;  // hash -> node, listed
    for (MItDag it(MItDag::kDepthFirst); !it.isDone(); it.next()) {
        MObject node = it.currentItem();
        const char* category = categoryOf(node);
        if (!category) continue;
        MDagPath path;
        it.getPath(path);
        if (candidate) candidate(path);
        auto& bucket = seen[MObjectHandle(node).hashCode()];
        std::pair<MObjectHandle, bool>* entry = nullptr;
        for (auto& e : bucket)
            if (e.first == MObjectHandle(node)) entry = &e;
        if (!entry) {
            bucket.emplace_back(MObjectHandle(node), false);
            entry = &bucket.back();
        }
        if (entry->second) continue;
        if (MFnDagNode(path).isIntermediateObject() || !path.isVisible()) continue;
        entry->second = true;
        items.push_back({category, path});
    }
    return items;
}

std::vector<const char*> categories(const std::vector<Item>& items) {
    std::vector<const char*> out;
    for (const Item& item : items) {
        bool known = false;
        for (const char* c : out) known = known || std::strcmp(c, item.category) == 0;
        if (!known) out.push_back(item.category);
    }
    return out;
}

MString summary(const std::vector<Item>& items) {
    MString text;
    for (const char* category : categories(items)) {
        int count = 0;
        for (const Item& item : items) count += std::strcmp(item.category, category) == 0;
        if (text.length() > 0) text += ", ";
        text += MString(category) + " " + count;
    }
    return text;
}

MString warningText(const std::vector<Item>& items) {
    constexpr size_t kNamed = 5;
    MString text = "Live Unreal Viewport: not sent to Unreal (Maya draws them over the UE image, without UE lighting): " +
                   summary(items) + " - ";
    for (size_t i = 0; i < items.size() && i < kNamed; ++i) {
        if (i > 0) text += ", ";
        MDagPath shown = items[i].path;  // the transform, as the outliner shows it
        if (shown.length() > 1) shown.pop();
        text += shown.partialPathName();
    }
    if (items.size() > kNamed) text += MString(" and ") + int(items.size() - kNamed) + " more";
    return text;
}

bool showInViewport() {
    bool exists = false;
    const int value = MGlobal::optionVarIntValue(kShowOption, &exists);
    return !exists || value != 0;
}

void setShowInViewport(bool on) { MGlobal::setOptionVarValue(kShowOption, on ? 1 : 0); }

}  // namespace luv::notSent

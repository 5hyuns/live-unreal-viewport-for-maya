#include "LuvLights.h"

#include <maya/MColor.h>
#include <maya/MFnAttribute.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFnLight.h>
#include <maya/MFnNumericAttribute.h>
#include <maya/MFnTypedAttribute.h>
#include <maya/MMatrix.h>
#include <maya/MPlug.h>
#include <maya/MString.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace luv {

using namespace protocol;

bool LuvLightValues::operator==(const LuvLightValues& o) const {
    return type == o.type && std::memcmp(color, o.color, sizeof color) == 0 && intensity == o.intensity &&
           innerConeAngle == o.innerConeAngle && outerConeAngle == o.outerConeAngle &&
           std::memcmp(areaSize, o.areaSize, sizeof areaSize) == 0 && castShadow == o.castShadow &&
           extensions == o.extensions;
}

namespace lights {

namespace {

constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

bool plugBool(const MFnDependencyNode& fn, const char* name) {
    MStatus status;
    MPlug plug = fn.findPlug(name, true, &status);
    return status && plug.asBool();
}

float plugFloat(const MFnDependencyNode& fn, const char* name, float fallback) {
    MStatus status;
    MPlug plug = fn.findPlug(name, true, &status);
    return status ? plug.asFloat() : fallback;
}

// Reads one luvUe* attribute as a parameter. Returns false for a type that
// has no parameter kind (messages, matrices, compounds other than 3 numbers).
bool readExtension(const MPlug& plug, LuvParamValue& out) {
    const MObject attr = plug.attribute();
    if (attr.hasFn(MFn::kTypedAttribute)) {
        if (MFnTypedAttribute(attr).attrType() != MFnData::kString) return false;
        out.kind = ParamKind::Texture;  // a text value: an asset path
        out.text = plug.asString().asUTF8();
        return true;
    }
    if (plug.isCompound()) {
        if (plug.numChildren() < 2 || plug.numChildren() > 4) return false;
        out.kind = ParamKind::Vector;
        for (unsigned i = 0; i < plug.numChildren(); ++i) out.value[i] = plug.child(i).asFloat();
        if (plug.numChildren() < 4) out.value[3] = 1.0f;
        return true;
    }
    if (attr.hasFn(MFn::kNumericAttribute) && MFnNumericAttribute(attr).unitType() == MFnNumericData::kBoolean) {
        out.kind = ParamKind::Switch;
        out.value[0] = plug.asBool() ? 1.0f : 0.0f;
        return true;
    }
    if (attr.hasFn(MFn::kNumericAttribute) || attr.hasFn(MFn::kEnumAttribute) || attr.hasFn(MFn::kUnitAttribute)) {
        out.kind = ParamKind::Scalar;
        out.value[0] = plug.asFloat();
        return true;
    }
    return false;
}

void readExtensions(const MFnDependencyNode& fn, std::vector<LuvParamValue>& out) {
    out.clear();
    const MString prefix = kExtensionPrefix;
    for (unsigned i = 0; i < fn.attributeCount(); ++i) {
        const MObject attr = fn.attribute(i);
        MFnAttribute a(attr);
        if (!a.isDynamic() || !a.parent().isNull()) continue;  // own, top-level attributes only
        const MString name = a.name();
        if (name.length() <= prefix.length() || name.substring(0, prefix.length() - 1) != prefix) continue;
        LuvParamValue v;
        v.name = name.substring(prefix.length(), name.length() - 1).asUTF8();
        if (readExtension(fn.findPlug(attr, true), v)) out.push_back(std::move(v));
    }
    std::sort(out.begin(), out.end(), [](const LuvParamValue& a, const LuvParamValue& b) { return a.name < b.name; });
}

}  // namespace

bool sentType(const MObject& node, LightType& type) {
    if (node.hasFn(MFn::kDirectionalLight)) type = LightType::Directional;
    else if (node.hasFn(MFn::kSpotLight)) type = LightType::Spot;
    else if (node.hasFn(MFn::kPointLight)) type = LightType::Point;
    else if (node.hasFn(MFn::kAreaLight)) type = LightType::Area;
    else return false;
    return true;
}

bool sendToUe(const MObject& shape) {
    MStatus status;
    MPlug plug = MFnDependencyNode(shape).findPlug(kSendToUeAttr, true, &status);
    return !status || plug.asBool();
}

float typeFactor(LightType type) {
    // UE units per Maya intensity unit (lux for directional lights, candela
    // otherwise), chosen so each type lights a gray sphere about 4.1 m away
    // (Maya decay rate "none") about as brightly as Maya's viewport does.
    // Maya's viewport shows no light from area lights, so the area factor is
    // matched to a point light at the same spot instead.
    switch (type) {
        case LightType::Directional: return 4.33f;
        case LightType::Point: return 58.6f;
        case LightType::Spot: return 58.6f;
        case LightType::Area: return 29.7f;
    }
    return 1.0f;
}

bool read(const MDagPath& path, float intensityScale, LuvLightValues& out) {
    const MObject node = path.node();
    if (!sentType(node, out.type)) return false;
    MStatus status;
    MFnLight light(path, &status);
    if (!status) return false;
    MFnDependencyNode fn(node);

    const MColor color = light.color();
    out.color[0] = color.r, out.color[1] = color.g, out.color[2] = color.b;
    out.intensity = std::max(0.0f, light.intensity() * typeFactor(out.type) * intensityScale);
    out.castShadow = plugBool(fn, "useDepthMapShadows") || plugBool(fn, "useRayTraceShadows");

    out.innerConeAngle = out.outerConeAngle = 0.0f;
    if (out.type == LightType::Spot) {
        // Maya: full cone angle plus a penumbra on each side, which widens
        // the cone when positive and narrows it when negative.
        const double halfCone = plugFloat(fn, "coneAngle", 0.0f) * 0.5 * kRadToDeg;
        const double penumbra = plugFloat(fn, "penumbraAngle", 0.0f) * kRadToDeg;
        out.innerConeAngle = float(std::max(0.0, std::min(halfCone, halfCone + penumbra)));
        out.outerConeAngle = float(std::max(0.0, std::max(halfCone, halfCone + penumbra)));
    }

    out.areaSize[0] = out.areaSize[1] = 0.0f;
    if (out.type == LightType::Area) {
        // The light spans -1..1 along its local X and Y.
        const MMatrix m = path.inclusiveMatrix();
        for (int axis = 0; axis < 2; ++axis)
            out.areaSize[axis] = float(2.0 * std::sqrt(m(axis, 0) * m(axis, 0) + m(axis, 1) * m(axis, 1) +
                                                       m(axis, 2) * m(axis, 2)));
    }
    readExtensions(fn, out.extensions);
    return true;
}

}  // namespace lights
}  // namespace luv

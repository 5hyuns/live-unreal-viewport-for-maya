// LuvLights - reads a Maya light as the values of a protocol Light record.
//
// Sent types: directional, point, spot and area lights (not ambient or
// volume lights), unless the light has luvSendToUe set to off.
//
// Intensity: Maya intensity x per-type factor x lightIntensityScale, so that
// one scale matches the brightness of every light type. A dynamic attribute
// named luvUe<Property> on the light shape goes into the record's extension
// list as <Property>; UE sets that light property directly (for example
// luvUeIntensity replaces the converted intensity).
#pragma once

#include <maya/MDagPath.h>
#include <maya/MObject.h>

#include <vector>

#include "LuvMaterialAttrs.h"
#include "LuvProtocol.h"

namespace luv {

struct LuvLightValues {
    protocol::LightType type = protocol::LightType::Point;
    float color[3] = {};
    float intensity = 0.0f;
    float innerConeAngle = 0.0f;  // degrees, half angles from the axis
    float outerConeAngle = 0.0f;
    float areaSize[2] = {};  // cm
    bool castShadow = false;
    std::vector<LuvParamValue> extensions;

    bool operator==(const LuvLightValues& o) const;
};

namespace lights {

inline constexpr const char* kSendToUeAttr = "luvSendToUe";
inline constexpr const char* kExtensionPrefix = "luvUe";

// The light type UE gets for this Maya node, or false for a node that is
// not a sent light type.
bool sentType(const MObject& node, protocol::LightType& type);

// False when the shape has luvSendToUe and it is off.
bool sendToUe(const MObject& shape);

// The factor that turns a Maya intensity of this type into UE units.
float typeFactor(protocol::LightType type);

// Reads the light at path. intensityScale: the user's lightIntensityScale.
bool read(const MDagPath& path, float intensityScale, LuvLightValues& out);

}  // namespace lights
}  // namespace luv

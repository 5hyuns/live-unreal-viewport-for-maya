// LuvMaterialAttrs - the UE material of a Maya shading group.
//
// A shading group stands for a UE material when it has these attributes
// (added on demand by `liveUnrealViewport -materialAttrs <group>`):
//   luvUeMaterial  string   UE material object path, empty = UE's default
//                           material with the surface shader's base color
//   luvUeParams[]  compound parameter values set on that material:
//     luvName    string
//     luvKind    enum     Scalar, Vector, Texture, Switch
//     luvScalar  float    Scalar
//     luvVector  double4  Vector (RGBA)
//     luvTexture string   Texture (UE texture object path)
//     luvSwitch  bool     Switch
//
// The module also keeps what UE said about each slot (MaterialInfo,
// NodeError). Main thread only.
#pragma once

#include <maya/MObject.h>
#include <maya/MObjectHandle.h>
#include <maya/MPlug.h>
#include <maya/MString.h>
#include <maya/MStringArray.h>

#include <cstdint>
#include <string>
#include <vector>

#include "LuvProtocol.h"

namespace luv {

struct LuvParamValue {
    std::string name;
    protocol::ParamKind kind = protocol::ParamKind::Scalar;
    float value[4] = {};
    std::string text;
    bool operator==(const LuvParamValue& o) const;
};

// What a shading group asks of UE.
struct LuvSlotMaterial {
    std::string path;  // empty = default material
    std::vector<LuvParamValue> params;
    bool operator==(const LuvSlotMaterial& o) const { return path == o.path && params == o.params; }
};

namespace materialAttrs {

// The parameter list attribute (luvUeParams layout above) under another
// name, for nodes that carry UE values of their own (luvEngineActor props).
MObject createParamsAttribute(const char* longName, const char* shortName, MStatus* status = nullptr);

// Reads such a list. Entries without a name are skipped.
void readParams(MPlug params, std::vector<LuvParamValue>& out);

// Finds a shading group by name. Returns a null object when there is none.
MObject findShadingGroup(const MString& name);

// Adds the attributes when the group does not have them yet.
MStatus add(const MObject& shadingGroup);
bool has(const MObject& shadingGroup);

// Reads the attributes. A group without them reads as the default material
// with no parameters. Entries without a name are skipped.
void read(const MObject& shadingGroup, LuvSlotMaterial& out);

// Sets luvUeMaterial through an undoable command, adding the attributes
// first when needed. In the GUI it runs on idle (safe to call while Maya
// draws).
void setPathOnIdle(const MObject& shadingGroup, const std::string& path);

// The shading group whose slot id this is (null object when none).
MObject shadingGroupOfSlot(uint64_t slotId);

// UE events about slots.
void onMaterialPicked(uint64_t slotId, const std::string& path);
void onMaterialInfo(uint64_t slotId, protocol::MaterialLoad result, const std::string& path,
                    std::vector<LuvParamValue> params);
// UE's material list (Command ListMaterials): kept until the next one, the
// callback is run. ueMaterials(): its paths.
void onMaterialList(const std::string& folder, const std::string& paths);
MStringArray ueMaterials();
// Counts the lists received (never repeats a number); 0 while this
// connection has received none.
int ueMaterialsSerial();
// Drops the list: a new connection may be another editor.
void forgetUeMaterials();

// Shows the error once as a warning naming the group (again only when the
// message changes).
void onSlotError(uint64_t slotId, const std::string& message);

// What UE said about the group's slot, for the material window:
//   [0] "result=<ok|notFound|notAMaterial|none> path=<path>"
//   [1..] one per parameter "name\tkind\tv0 v1 v2 v3\ttext" (kind as a word)
MStringArray infoText(const MObject& shadingGroup);

// Python code run after a MaterialInfo or MaterialPicked event was handled
// (the material window refreshes itself with it). Empty: none.
void setCallback(const MString& python);

// Forgets everything (new connection, scene reset).
void reset();

}  // namespace materialAttrs
}  // namespace luv

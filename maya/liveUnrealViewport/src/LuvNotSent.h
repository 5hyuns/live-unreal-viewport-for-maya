// LuvNotSent - visible scene items that UE never receives because they are
// not polygon meshes: NURBS surfaces, USD stages, Bifrost graph shapes,
// particle instancers, particles and hair (XGen, Paint Effects hair,
// hair systems). Maya draws them over the UE image, unlit by UE, which is
// easy to mistake for UE's own picture; this list lets the viewport, the
// Live panel and a warning say so.
//
// Polygon meshes Maya does not draw shaded are not sent either and are
// listed too: templated ones ("template": the template attribute of the mesh
// or a parent, a drawing override or a display layer set to Template) and
// ones whose drawing override turns shading off ("wireframe"); rigs use them
// as cages and proxies. A display type of Reference keeps the shaded drawing,
// so such meshes are sent.
//
// Rig controls and UI (curves, locators, joints, cameras, light icons) are
// not meant for UE and are not listed. Hidden and intermediate shapes are
// left out by the same rule as meshes (MDagPath::isVisible).
#pragma once

#include <maya/MDagPath.h>
#include <maya/MString.h>

#include <functional>
#include <vector>

namespace luv::notSent {

struct Item {
    const char* category;  // "NURBS", "USD", "particles", ... (static strings)
    MDagPath path;         // the first visible path to the node
};

// The category of a DAG node UE does not get, or nullptr.
const char* categoryOf(const MObject& node);

// For a visible mesh path: "template" or "wireframe" when Maya does not draw
// it shaded (see above), nullptr when it is sent.
const char* unshadedMeshReason(const MDagPath& path);

// Every visible not-sent node, one entry per node (instances count once),
// in DAG order. `candidate`, when given, is called for every DAG path of a
// not-sent node, hidden ones too, so a caller can watch them.
std::vector<Item> collect(const std::function<void(const MDagPath&)>& candidate = nullptr);

// "NURBS 2, particles 1" in the order categories first appear; empty for none.
MString summary(const std::vector<Item>& items);

// The categories present, in that order.
std::vector<const char*> categories(const std::vector<Item>& items);

// One Script Editor line: the summary and up to five node names.
MString warningText(const std::vector<Item>& items);

// Whether the viewport shows the "Not in Unreal" line (optionVar
// luvShowNotSent, on by default).
bool showInViewport();
void setShowInViewport(bool on);

}  // namespace luv::notSent

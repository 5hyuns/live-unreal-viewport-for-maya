// LuvLevelActorNode - a Maya locator that stands for an actor already in
// UE's open level. Moving, turning or scaling its transform moves that actor
// in the level (UE groups one drag into one undo step); when the actor is
// moved in UE, the node follows.
//
// Attributes:
//   actorGuid   string   the actor's GUID (32 hex digits); binds the node
//   actorLabel  string   the actor's name in UE's outliner (shown)
//   actorPath   string   the actor's path name (for messages)
//   boundsMin   double3  the box around the actor's components, in its own
//   boundsMax   double3  space (cm); drawn as the node's wire box
#pragma once

#include <maya/MPxDrawOverride.h>
#include <maya/MPxLocatorNode.h>
#include <maya/MString.h>
#include <maya/MTypeId.h>

#include <cstdint>
#include <string>

namespace luv {

struct LuvLevelActorValues {
    std::string guid;
    std::string path;
    bool operator==(const LuvLevelActorValues& o) const { return guid == o.guid && path == o.path; }
};

class LuvLevelActorNode : public MPxLocatorNode {
public:
    static const MTypeId kId;
    static const MString kTypeName;
    static const MString kDrawClassification;
    static const MString kDrawRegistrantId;
    static MObject aActorGuid;
    static MObject aActorLabel;
    static MObject aActorPath;
    static MObject aBoundsMin;
    static MObject aBoundsMax;

    static void* creator() { return new LuvLevelActorNode(); }
    static MStatus initialize();

    // Reads a luvLevelActor shape. False when the object is not one.
    static bool read(const MObject& node, LuvLevelActorValues& out);

    bool isBounded() const override { return true; }
    MBoundingBox boundingBox() const override;
};

class LuvLevelActorDrawOverride : public MHWRender::MPxDrawOverride {
public:
    static MHWRender::MPxDrawOverride* creator(const MObject& obj) { return new LuvLevelActorDrawOverride(obj); }

    MHWRender::DrawAPI supportedDrawAPIs() const override { return MHWRender::kAllDevices; }
    bool isBounded(const MDagPath&, const MDagPath&) const override { return true; }
    MBoundingBox boundingBox(const MDagPath& objPath, const MDagPath& cameraPath) const override;
    MUserData* prepareForDraw(const MDagPath& objPath, const MDagPath& cameraPath,
                              const MHWRender::MFrameContext& frameContext, MUserData* oldData) override;
    bool hasUIDrawables() const override { return true; }
    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

private:
    explicit LuvLevelActorDrawOverride(const MObject& obj) : MHWRender::MPxDrawOverride(obj, nullptr, false) {}
};

namespace levelActors {

// Starts an import of the actors selected in UE's editor; returns its id.
uint64_t beginImport();

// UE's LevelActorInfo event: makes a luvLevelActor for the actor (or, when a
// node with that GUID exists, moves that one) at the given world matrix
// (Maya's convention, cm) and selects the nodes of the import.
void onInfo(uint64_t importId, const std::string& guid, const std::string& label, const std::string& path,
            const double world[4][4], const double boundsMin[3], const double boundsMax[3]);

// UE's LevelActorMoved event for the luvLevelActor shape at `shape`: its
// transform takes the world matrix, outside Maya's undo queue, unless the
// transform's placement is keyed, connected or locked (then a warning).
void onMoved(const MDagPath& shape, const double world[4][4]);

// The node's placement is driven (keyed, connected) rather than set by hand.
bool placementDriven(const MDagPath& transform);

}  // namespace levelActors

}  // namespace luv

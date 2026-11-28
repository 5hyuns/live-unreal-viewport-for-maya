// LuvLevelActorNode - a Maya locator that stands for an actor already in
// UE's open level. Moving, turning or scaling its transform moves that actor
// in the level (UE groups one drag into one undo step); when the actor is
// moved in UE, the node follows. While connected, the |UE_Level group holds
// one for every actor UE's outliner lists, in UE's outliner folders. The node
// draws its box only while selected; clicking the actor in the live view
// (or a drag box over it) selects the node, as UE finds the actor under the
// cursor.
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
    // A click in the live view asks UE which actor is under the cursor.
    bool wantUserSelection() const override { return true; }
    bool userSelect(const MHWRender::MSelectionInfo& selectInfo, const MHWRender::MDrawContext& context,
                    const MDagPath& objPath, const MUserData* data, MSelectionList& selectionList,
                    MPointArray& worldSpaceHitPts) override;
    void addUIDrawables(const MDagPath& objPath, MHWRender::MUIDrawManager& drawManager,
                        const MHWRender::MFrameContext& frameContext, const MUserData* data) override;

private:
    // Viewport 2.0 calls userSelect only for an override with a draw
    // callback; the box itself is drawn by addUIDrawables.
    static void noDraw(const MHWRender::MDrawContext&, const MUserData*) {}
    explicit LuvLevelActorDrawOverride(const MObject& obj) : MHWRender::MPxDrawOverride(obj, &noDraw, false) {}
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

// The level list (UE's LevelActorInfo events with pick id 0, then
// LevelActorListDone): the |UE_Level group gets a node for every listed
// actor, under transforms named after UE's outliner folders. A renamed
// actor renames its node, one in another folder moves there; actors UE no
// longer lists (LevelActorRemoved, or left out of a complete list) lose
// their node, but only nodes still inside |UE_Level. Applied when Maya is
// idle, outside Maya's undo queue.
void onListed(const std::string& guid, const std::string& label, const std::string& path, const std::string& folder,
              const double world[4][4], const double boundsMin[3], const double boundsMax[3]);
void onRemoved(const std::string& guid);
void onListDone(uint32_t count);

// The name of the group (no leading '|').
extern const char* const kGroupName;

}  // namespace levelActors

}  // namespace luv

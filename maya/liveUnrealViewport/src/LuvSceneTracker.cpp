#include "LuvSceneTracker.h"

#include "LuvLevelSave.h"
#include "LuvSettings.h"

#include <maya/MAnimControl.h>
#include <maya/MDGMessage.h>
#include <maya/MDagPathArray.h>
#include <maya/MFnAttribute.h>
#include <maya/MFnEnumAttribute.h>
#include <maya/MFnDagNode.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MFileObject.h>
#include <maya/M3dView.h>
#include <maya/MGlobal.h>
#include <maya/MItDag.h>
#include <maya/MMatrix.h>
#include <maya/MNodeClass.h>
#include <maya/MPlug.h>
#include <maya/MPlugArray.h>
#include <maya/MRenderUtil.h>
#include <maya/MSceneMessage.h>
#include <maya/MStringArray.h>
#include <maya/MTime.h>
#include <maya/MUuid.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace luv {

using namespace protocol;

LuvSceneTracker& LuvSceneTracker::get() {
    static LuvSceneTracker tracker;
    return tracker;
}

namespace {

constexpr const char* kMayaOnlyAttr = "luvMayaOnly";
constexpr const char* kCollisionAttr = "luvCollision";
// Bit mask of UE lighting channels (1 = channel 0, 2 = channel 1, 4 = channel 2).
constexpr const char* kLightingChannelsAttr = "luvLightingChannels";
constexpr const char* kGpuCacheType = "gpuCache";

// The file a gpuCache node reads, resolved as Maya resolves it (project
// folder, directory mapping), with forward slashes; the raw name when it
// does not resolve.
std::string gpuCacheFile(const MObject& node) {
    MStatus status;
    const MString raw = MFnDependencyNode(node).findPlug("cacheFileName", true, &status).asString();
    if (!status || raw.length() == 0) return {};
    MFileObject file;
    file.setRawFullName(raw);
    file.setResolveMethod(MFileObject::kInputFile);
    MString path = file.exists() ? file.resolvedFullName() : file.expandedFullName();
    if (path.length() == 0) path = raw;
    std::string out = path.asUTF8();
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

// A set of Maya nodes (hash codes can collide, so handles are compared).
class HandleSet {
public:
    bool insert(const MObject& node) {
        MObjectHandle handle(node);
        auto& bucket = buckets_[handle.hashCode()];
        for (const MObjectHandle& h : bucket)
            if (h == handle) return false;
        bucket.push_back(handle);
        return true;
    }

private:
    std::unordered_map<unsigned, std::vector<MObjectHandle>> buckets_;
};

bool isTimeSource(const MObject& node) {
    return node.hasFn(MFn::kTime) || node.hasFn(MFn::kAnimCurveTimeToAngular) ||
           node.hasFn(MFn::kAnimCurveTimeToDistance) || node.hasFn(MFn::kAnimCurveTimeToTime) ||
           node.hasFn(MFn::kAnimCurveTimeToUnitless) || node.hasFn(MFn::kExpression);
}

// Walks upstream from `start` along incoming DG connections and, for DAG
// nodes reached on the way, along their DAG parents (a joint's world matrix
// depends on its parents without a DG connection to them). The DAG parents
// of `start` itself are followed only when followStartParents is set: a
// shape's geometry does not depend on where its transform puts it.
bool dependsOnTime(const MObject& start, bool followStartParents) {
    std::vector<MObject> stack{start};
    HandleSet seen;
    seen.insert(start);
    auto push = [&](const MObject& node) {
        if (!node.isNull() && seen.insert(node)) stack.push_back(node);
    };
    while (!stack.empty()) {
        MObject node = stack.back();
        stack.pop_back();
        if (isTimeSource(node)) return true;

        MFnDependencyNode fn(node);
        MPlugArray plugs;
        fn.getConnections(plugs);
        for (unsigned i = 0; i < plugs.length(); ++i) {
            MPlugArray sources;
            plugs[i].connectedTo(sources, true, false);
            for (unsigned j = 0; j < sources.length(); ++j) push(sources[j].node());
        }
        if (node.hasFn(MFn::kDagNode) && (followStartParents || node != start)) {
            MFnDagNode dag(node);
            for (unsigned p = 0; p < dag.parentCount(); ++p) {
                MObject parent = dag.parent(p);
                if (!parent.hasFn(MFn::kWorld)) push(parent);
            }
        }
    }
    return false;
}

bool isMayaOnly(const MFnDagNode& fn) {
    MStatus status;
    MPlug plug = fn.findPlug(kMayaOnlyAttr, true, &status);
    return status && plug.asBool();
}

bool wantsCollision(const MFnDagNode& fn) {
    MStatus status;
    MPlug plug = fn.findPlug(kCollisionAttr, true, &status);
    return status && plug.asBool();
}

// NodeUpsert lighting channel flags from luvLightingChannels (0 without it).
uint32_t lightingChannelFlags(const MFnDagNode& fn) {
    MStatus status;
    MPlug plug = fn.findPlug(kLightingChannelsAttr, true, &status);
    if (!status) return 0;
    const int mask = plug.asInt();
    uint32_t flags = kNodeLightingChannels;
    if (mask & 1) flags |= kNodeLightingChannel0;
    if (mask & 2) flags |= kNodeLightingChannel1;
    if (mask & 4) flags |= kNodeLightingChannel2;
    return flags;
}

bool plugIsDriven(const MPlug& plug) {
    if (plug.isDestination()) return true;
    for (unsigned i = 0; plug.isCompound() && i < plug.numChildren(); ++i)
        if (plug.child(i).isDestination()) return true;
    return false;
}

// The shape shows its colors in place of the material's color (material
// blend "overwrite", Maya's default), rather than blended with it. Only a
// mesh that shows colors (Display Colors on, a color set) has any.
bool colorsOverwrite(const MDagPath& shape) {
    MStatus status;
    MFnMesh mesh(shape, &status);
    if (!status || mesh.numColorSets() == 0) return false;
    MFnDagNode fn(shape);
    if (!fn.findPlug("displayColors", true).asBool()) return false;
    MPlug blend = fn.findPlug("materialBlend", true, &status);
    if (!status) return false;
    MFnEnumAttribute attr(blend.attribute(), &status);
    return status && attr.fieldName(short(blend.asShort()), &status).toLowerCase() == "overwrite";
}

// A file texture's color space holds sRGB-encoded values (8-bit images
// painted for display) rather than linear ones or raw data.
bool isSrgbColorSpace(MString name) {
    name.toLowerCase();
    const std::string s = name.asChar();
    if (s.find("srgb") == std::string::npos) return false;
    for (const char* linear : {"linear", "scene-linear", "raw", "acescg"})
        if (s.find(linear) != std::string::npos && s.find("encoded") == std::string::npos) return false;
    return true;
}

LuvParamValue textParam(const char* name, const std::string& text) {
    LuvParamValue p;
    p.name = name;
    p.kind = protocol::ParamKind::Texture;
    p.text = text;
    return p;
}

LuvParamValue scalarParam(const char* name, float value) {
    LuvParamValue p;
    p.name = name;
    p.kind = protocol::ParamKind::Scalar;
    p.value[0] = value;
    return p;
}

// Base color of a shading group for UE's default material, linear RGBA:
// `color` for the lambert family, `baseColor` times `base` (standardSurface)
// or `baseWeight` (openPBR). A `file` texture connected straight to that
// color adds the default material's texture parameters to `params`: the
// image file, whether it is sRGB-encoded, and the texture's repeat and
// offset (Maya values); the file's color gain becomes the base color, which
// tints the image. Any other connection is not read and the default gray
// stands in for it.
void readBaseColor(const MObject& shadingGroup, float out[4], std::vector<LuvParamValue>* params) {
    out[0] = out[1] = out[2] = 0.5f;
    out[3] = 1.0f;
    MStatus status;
    MPlug surface = MFnDependencyNode(shadingGroup).findPlug("surfaceShader", true, &status);
    if (!status) return;
    MPlugArray sources;
    surface.connectedTo(sources, true, false);
    if (sources.length() == 0) return;
    MFnDependencyNode shader(sources[0].node());

    MPlug color = shader.findPlug("baseColor", true, &status);
    float weight = 1.0f;
    if (status) {
        for (const char* name : {"base", "baseWeight"}) {
            MPlug w = shader.findPlug(name, true, &status);
            if (status) {
                if (!plugIsDriven(w)) weight = w.asFloat();
                break;
            }
        }
    } else {
        color = shader.findPlug("color", true, &status);
        if (!status) return;
    }
    if (!color.isCompound() || color.numChildren() < 3) return;
    if (!plugIsDriven(color)) {
        for (unsigned i = 0; i < 3; ++i) out[i] = color.child(i).asFloat() * weight;
        return;
    }
    MPlugArray textures;
    color.connectedTo(textures, true, false);
    if (!params || textures.length() == 0 || !textures[0].node().hasFn(MFn::kFileTexture)) return;
    const MObject file = textures[0].node();
    const MString path = MRenderUtil::exactFileTextureName(file, &status);
    if (!status || path.length() == 0) return;
    MFnDependencyNode fileFn(file);
    MPlug gain = fileFn.findPlug("colorGain", true, &status);
    for (unsigned i = 0; i < 3; ++i) out[i] = (status ? gain.child(i).asFloat() : 1.0f) * weight;

    LuvParamValue uv;
    uv.name = "BaseColorUV";
    uv.kind = protocol::ParamKind::Vector;
    uv.value[0] = uv.value[1] = 1.0f;
    MPlug repeat = fileFn.findPlug("repeatUV", true, &status);
    if (status) uv.value[0] = repeat.child(0).asFloat(), uv.value[1] = repeat.child(1).asFloat();
    MPlug offset = fileFn.findPlug("offset", true, &status);
    if (status) uv.value[2] = offset.child(0).asFloat(), uv.value[3] = offset.child(1).asFloat();
    MPlug space = fileFn.findPlug("colorSpace", true, &status);

    params->push_back(textParam("BaseColorTexture", path.asChar()));
    params->push_back(scalarParam("BaseColorTextureSrgb", status && isSrgbColorSpace(space.asString()) ? 1.0f : 0.0f));
    params->push_back(uv);
}

}  // namespace

// ---------------------------------------------------------------------------
// Start, stop, callbacks
// ---------------------------------------------------------------------------

void LuvSceneTracker::start() {
    clearCallbacks();
    prepared_.clear();
    order_.clear();
    nodes_.clear();
    clearSlots();
    commands_.clear();
    mayaOnly_.clear();
    notSent_.clear();
    notSentSummary_.clear();
    notSentWarned_.clear();
    removed_.clear();
    dirtyShapes_.clear();
    dirtyTransforms_.clear();
    shadingChangedShapes_.clear();
    editedShapes_.clear();
    active_ = true;
    fullSync_ = true;
    structureDirty_ = true;
    timeChanged_ = true;
    registerGlobalCallbacks();
    update();
}

void LuvSceneTracker::stop() {
    clearCallbacks();
    prepared_.clear();
    order_.clear();
    nodes_.clear();
    clearSlots();
    commands_.clear();
    mayaOnly_.clear();
    notSent_.clear();
    notSentSummary_.clear();
    removed_.clear();
    setRecordFile("");
    active_ = false;
}

void LuvSceneTracker::clearCallbacks() {
    if (globalCallbacks_.length()) MMessage::removeCallbacks(globalCallbacks_);
    globalCallbacks_.clear();
    if (nodeCallbacks_.length()) MMessage::removeCallbacks(nodeCallbacks_);
    nodeCallbacks_.clear();
    tags_.clear();
}

void LuvSceneTracker::registerGlobalCallbacks() {
    MStatus status;
    auto keep = [&](MCallbackId id) {
        if (status) globalCallbacks_.append(id);
    };
    keep(MDGMessage::addTimeChangeCallback(onTimeChanged, this, &status));
    keep(MDGMessage::addNodeAddedCallback(onNodeAddedOrRemoved, "dagNode", this, &status));
    keep(MDGMessage::addNodeRemovedCallback(onNodeAddedOrRemoved, "dagNode", this, &status));
    keep(MDagMessage::addAllDagChangesCallback(onDagChanged, this, &status));
    keep(MDGMessage::addConnectionCallback(onConnection, this, &status));
    MObject everyNode;
    keep(MNodeMessage::addNameChangedCallback(everyNode, onNameChanged, this, &status));
    keep(MSceneMessage::addCallback(MSceneMessage::kAfterNew, onSceneReset, this, &status));
    keep(MSceneMessage::addCallback(MSceneMessage::kAfterOpen, onSceneReset, this, &status));
}

void LuvSceneTracker::clearSlots() {
    if (slotCallbacks_.length()) MMessage::removeCallbacks(slotCallbacks_);
    slotCallbacks_.clear();
    slots_.clear();
}

// A luv* attribute of a shading group in use changed: draw again, so the
// next request carries the slot. (Such an edit does not redraw by itself.)
void LuvSceneTracker::onSlotAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug&, void*) {
    if (!(msg & (MNodeMessage::kAttributeSet | MNodeMessage::kAttributeArrayAdded |
                 MNodeMessage::kAttributeArrayRemoved | MNodeMessage::kAttributeAdded |
                 MNodeMessage::kAttributeRemoved)))
        return;
    if (plug.partialName(false, false, false, false, false, true).substring(0, 2) != "luv") return;
    M3dView::scheduleRefreshAllViews();
}

void LuvSceneTracker::onTimeChanged(MTime&, void* clientData) {
    static_cast<LuvSceneTracker*>(clientData)->timeChanged_ = true;
}

void LuvSceneTracker::onNodeAddedOrRemoved(MObject&, void* clientData) {
    static_cast<LuvSceneTracker*>(clientData)->structureDirty_ = true;
}

void LuvSceneTracker::onDagChanged(MDagMessage::DagMessage, MDagPath&, MDagPath&, void* clientData) {
    static_cast<LuvSceneTracker*>(clientData)->structureDirty_ = true;
}

void LuvSceneTracker::onConnection(MPlug& src, MPlug& dst, bool, void* clientData) {
    auto* self = static_cast<LuvSceneTracker*>(clientData);
    self->timeDependenceDirty_ = true;
    // Assigning a shading group connects the mesh's instObjGroups; the
    // sections change, so the mesh is extracted again.
    for (const MPlug* plug : {&src, &dst}) {
        MObject node = plug->node();
        if (!node.hasFn(MFn::kMesh)) continue;
        self->dirtyShapes_.insert(MObjectHandle(node).hashCode());
        self->shadingChangedShapes_.insert(MObjectHandle(node).hashCode());
    }
}

// A shading group's slot id holds its namespace, so renaming a namespace (or
// moving a group into another one) gives the group a new id: every mesh is
// extracted again so its sections name the new ids. New nodes (no previous
// name) are not a move.
void LuvSceneTracker::onNameChanged(MObject& node, const MString& previousName, void* clientData) {
    if (!node.hasFn(MFn::kShadingEngine) || previousName.length() == 0) return;
    auto namespaceOf = [](const MString& name) {
        const int colon = name.rindexW(':');
        return colon < 0 ? MString() : name.substringW(0, colon - 1);
    };
    if (namespaceOf(previousName) == namespaceOf(MFnDependencyNode(node).name())) return;
    static_cast<LuvSceneTracker*>(clientData)->slotIdsStale_ = true;
    M3dView::scheduleRefreshAllViews();
}

void LuvSceneTracker::onSceneReset(void* clientData) {
    auto* self = static_cast<LuvSceneTracker*>(clientData);
    // The old nodes are gone; UE gets the new scene as a full sync.
    if (self->nodeCallbacks_.length()) MMessage::removeCallbacks(self->nodeCallbacks_);
    self->nodeCallbacks_.clear();
    self->tags_.clear();
    self->prepared_.clear();
    self->order_.clear();
    self->nodes_.clear();
    self->clearSlots();
    self->commands_.clear();  // they name nodes of the old scene
    self->levelSent_.clear();
    materialAttrs::reset();
    self->mayaOnly_.clear();
    self->notSent_.clear();
    self->notSentSummary_.clear();
    self->removed_.clear();
    self->dirtyShapes_.clear();
    self->dirtyTransforms_.clear();
    self->shadingChangedShapes_.clear();
    self->editedShapes_.clear();
    self->fullSync_ = true;
    self->structureDirty_ = true;
    self->timeChanged_ = true;
}

bool LuvSceneTracker::isStructuralPlug(const MPlug& plug) {
    // Visibility, and what makes Maya draw a mesh unshaded (not sent, see
    // notSent::unshadedMeshReason).
    static MObject attrs[9];
    static bool cached = false;
    if (!cached) {
        MNodeClass dag("dagNode");
        const char* names[9] = {"visibility",      "lodVisibility",      "intermediateObject",
                                "overrideEnabled", "overrideVisibility", "drawOverride",
                                "template",        "overrideDisplayType", "overrideShading"};
        for (int i = 0; i < 9; ++i) attrs[i] = dag.attribute(names[i]);
        cached = true;
    }
    const MObject attr = plug.attribute();
    for (const MObject& a : attrs)
        if (!a.isNull() && a == attr) return true;
    if (!plug.isDynamic()) return false;
    const MString name = MFnAttribute(attr).name();
    return name == kMayaOnlyAttr || name == kCollisionAttr || name == kLightingChannelsAttr ||
           name == lights::kSendToUeAttr;
}

void LuvSceneTracker::onDirtyPlug(MObject&, MPlug& plug, void* clientData) {
    auto* tag = static_cast<CallbackTag*>(clientData);
    LuvSceneTracker& self = *tag->tracker;
    if (isStructuralPlug(plug)) {
        self.structureDirty_ = true;
        return;
    }
    (tag->isShape ? self.dirtyShapes_ : self.dirtyTransforms_).insert(tag->node.hashCode());
    // A shape made dirty while no time change is pending is an edit, not
    // playback; it may also have moved faces between shading groups, which
    // the shape itself does not see (with history the face sets live upstream).
    // Maya may announce the new time after the shapes it makes dirty: a time
    // other than the one last collected is a time change too.
    if (tag->isShape && !self.timeChanged_) {
        if (MAnimControl::currentTime().as(MTime::kSeconds) != self.collectedTime_)
            self.timeChanged_ = true;
        else
            self.editedShapes_.insert(tag->node.hashCode());
    }
}

void LuvSceneTracker::onAttributeChanged(MNodeMessage::AttributeMessage msg, MPlug& plug, MPlug&, void* clientData) {
    constexpr int kRelevant = MNodeMessage::kAttributeSet | MNodeMessage::kAttributeAdded |
                              MNodeMessage::kAttributeRemoved | MNodeMessage::kConnectionMade |
                              MNodeMessage::kConnectionBroken;
    auto* tag = static_cast<CallbackTag*>(clientData);
    if (!(msg & kRelevant)) return;
    if (isStructuralPlug(plug)) {
        tag->tracker->structureDirty_ = true;
        return;
    }
    // A level actor's values (string attributes) are read again when set.
    if (tag->isShape && tag->node.isValid() &&
        MFnDependencyNode(tag->node.objectRef()).typeId() == LuvLevelActorNode::kId)
        tag->tracker->dirtyShapes_.insert(tag->node.hashCode());
}

void LuvSceneTracker::watchNode(const MObject& node, bool isShape, std::unordered_set<unsigned>& watched) {
    // A transform can sit above several shapes; one set of callbacks is enough.
    const unsigned key = MObjectHandle(node).hashCode() * 2u + (isShape ? 1u : 0u);
    if (!watched.insert(key).second) return;
    tags_.push_back(std::make_unique<CallbackTag>(CallbackTag{this, MObjectHandle(node), isShape}));
    MObject target = node;
    MStatus status;
    MCallbackId id = MNodeMessage::addNodeDirtyPlugCallback(target, onDirtyPlug, tags_.back().get(), &status);
    if (status) nodeCallbacks_.append(id);
    id = MNodeMessage::addAttributeChangedCallback(target, onAttributeChanged, tags_.back().get(), &status);
    if (status) nodeCallbacks_.append(id);
}

// ---------------------------------------------------------------------------
// Tracked set
// ---------------------------------------------------------------------------

LuvSceneTracker::Node* LuvSceneTracker::ensureNode(const MDagPath& path, NodeKind kind, uint64_t parentId) {
    Key key{MObjectHandle(path.node()), path.instanceNumber()};
    auto it = nodes_.find(key);
    if (it != nodes_.end() && it->second->kind != kind) {
        // Another node at the address of one deleted since: not the same node.
        if (it->second->delivered) removed_.emplace_back(it->second->id, it->second->depth);
        nodes_.erase(it);
        it = nodes_.end();
    }
    Node* node = nullptr;
    if (it == nodes_.end()) {
        auto created = std::make_unique<Node>();
        created->id = nextId_++;
        created->kind = kind;
        created->parentId = parentId;
        node = created.get();
        nodes_.emplace(key, std::move(created));
    } else {
        node = it->second.get();
        if (node->parentId != parentId) {
            node->parentId = parentId;
            node->upsert = true;
            node->transformDirty = true;
        }
    }
    node->path = path;
    node->depth = int(path.length());
    node->seen = true;
    return node;
}

void LuvSceneTracker::rebuild() {
    prepared_.clear();  // may point at nodes that go away below
    // Deleted nodes go first: Maya may give a node made since the address of
    // a deleted one, and the new node must not take the old one's place.
    for (auto it = nodes_.begin(); it != nodes_.end();) {
        if (it->first.node.isValid()) {
            ++it;
            continue;
        }
        if (it->second->delivered) removed_.emplace_back(it->second->id, it->second->depth);
        it = nodes_.erase(it);
    }
    for (auto& [key, node] : nodes_) node->seen = false;
    if (nodeCallbacks_.length()) MMessage::removeCallbacks(nodeCallbacks_);
    nodeCallbacks_.clear();
    tags_.clear();

    std::unordered_set<unsigned> watched;
    HandleSet shapesDone;
    mayaOnly_.clear();
    for (MItDag it(MItDag::kDepthFirst, MFn::kMesh); !it.isDone(); it.next()) {
        MObject shape = it.currentItem();
        if (!shapesDone.insert(shape)) continue;
        MDagPathArray paths;
        MDagPath::getAllPathsTo(shape, paths);
        for (unsigned p = 0; p < paths.length(); ++p) {
            const MDagPath& path = paths[p];
            std::vector<MDagPath> ancestors;  // nearest first
            for (MDagPath up = path; (up.pop(), up.length() > 0);) ancestors.push_back(up);

            // Hidden and Maya-only shapes are watched too, so that showing
            // them again is noticed.
            watchNode(shape, true, watched);
            for (const MDagPath& a : ancestors) watchNode(a.node(), false, watched);

            MFnDagNode fn(path);
            if (fn.isIntermediateObject() || !path.isVisible()) continue;
            if (notSent::unshadedMeshReason(path)) continue;  // listed by notSent::collect below
            if (isMayaOnly(fn)) {
                mayaOnly_.add(path);
                continue;
            }
            uint64_t parentId = 0;
            for (auto a = ancestors.rbegin(); a != ancestors.rend(); ++a)
                parentId = ensureNode(*a, NodeKind::Transform, parentId)->id;
            Node* mesh = ensureNode(path, NodeKind::Mesh, parentId);
            setFlags(*mesh, (wantsCollision(fn) ? uint32_t(kNodeCollision) : 0u) | lightingChannelFlags(fn));
        }
    }

    sendLights_ = LuvSettings::load().sendLights;
    for (MItDag it(MItDag::kDepthFirst, MFn::kLight); sendLights_ && !it.isDone(); it.next()) {
        MObject shape = it.currentItem();
        LightType type;
        if (!lights::sentType(shape, type) || !shapesDone.insert(shape)) continue;
        MDagPathArray paths;
        MDagPath::getAllPathsTo(shape, paths);
        for (unsigned p = 0; p < paths.length(); ++p) {
            const MDagPath& path = paths[p];
            std::vector<MDagPath> ancestors;  // nearest first
            for (MDagPath up = path; (up.pop(), up.length() > 0);) ancestors.push_back(up);
            // Watched while hidden or kept out too, so turning them on is noticed.
            watchNode(shape, true, watched);
            for (const MDagPath& a : ancestors) watchNode(a.node(), false, watched);
            if (MFnDagNode(path).isIntermediateObject() || !path.isVisible() || !lights::sendToUe(shape)) continue;
            uint64_t parentId = 0;
            for (auto a = ancestors.rbegin(); a != ancestors.rend(); ++a)
                parentId = ensureNode(*a, NodeKind::Transform, parentId)->id;
            setFlags(*ensureNode(path, NodeKind::Light, parentId), lightingChannelFlags(MFnDagNode(path)));
        }
    }

    for (MItDag it(MItDag::kDepthFirst, MFn::kPluginLocatorNode); !it.isDone(); it.next()) {
        MObject shape = it.currentItem();
        const MTypeId type = MFnDependencyNode(shape).typeId();
        const NodeKind kind = type == LuvLevelActorNode::kId ? NodeKind::LevelActor : NodeKind::EngineActor;
        if ((type != LuvEngineActorNode::kId && type != LuvLevelActorNode::kId) || !shapesDone.insert(shape)) continue;
        MDagPathArray paths;
        MDagPath::getAllPathsTo(shape, paths);
        for (unsigned p = 0; p < paths.length(); ++p) {
            const MDagPath& path = paths[p];
            std::vector<MDagPath> ancestors;  // nearest first
            for (MDagPath up = path; (up.pop(), up.length() > 0);) ancestors.push_back(up);
            watchNode(shape, true, watched);
            for (const MDagPath& a : ancestors) watchNode(a.node(), false, watched);
            if (MFnDagNode(path).isIntermediateObject() || !path.isVisible()) continue;
            uint64_t parentId = 0;
            for (auto a = ancestors.rbegin(); a != ancestors.rend(); ++a)
                parentId = ensureNode(*a, NodeKind::Transform, parentId)->id;
            ensureNode(path, kind, parentId);
        }
    }

    for (MItDag it(MItDag::kDepthFirst, MFn::kPluginShape); !it.isDone(); it.next()) {
        MObject shape = it.currentItem();
        if (MFnDependencyNode(shape).typeName() != kGpuCacheType || !shapesDone.insert(shape)) continue;
        MDagPathArray paths;
        MDagPath::getAllPathsTo(shape, paths);
        for (unsigned p = 0; p < paths.length(); ++p) {
            const MDagPath& path = paths[p];
            std::vector<MDagPath> ancestors;  // nearest first
            for (MDagPath up = path; (up.pop(), up.length() > 0);) ancestors.push_back(up);
            watchNode(shape, true, watched);
            for (const MDagPath& a : ancestors) watchNode(a.node(), false, watched);
            if (MFnDagNode(path).isIntermediateObject() || !path.isVisible()) continue;
            uint64_t parentId = 0;
            for (auto a = ancestors.rbegin(); a != ancestors.rend(); ++a)
                parentId = ensureNode(*a, NodeKind::Transform, parentId)->id;
            setFlags(*ensureNode(path, NodeKind::GpuCache, parentId), lightingChannelFlags(MFnDagNode(path)));
        }
    }

    // Not-sent items are watched too (hidden ones as well), so that showing
    // or hiding one updates the list.
    notSent_ = notSent::collect([&](const MDagPath& path) {
        watchNode(path.node(), true, watched);
        for (MDagPath up = path; (up.pop(), up.length() > 0);) watchNode(up.node(), false, watched);
    });
    notSentSummary_ = notSent::summary(notSent_);
    bool newCategory = false;
    for (const char* category : notSent::categories(notSent_)) {
        if (std::find(notSentWarned_.begin(), notSentWarned_.end(), category) != notSentWarned_.end()) continue;
        notSentWarned_.emplace_back(category);
        newCategory = true;
    }
    if (newCategory) MGlobal::displayWarning(notSent::warningText(notSent_));

    for (auto it = nodes_.begin(); it != nodes_.end();) {
        if (it->second->seen) {
            ++it;
            continue;
        }
        if (it->second->delivered) removed_.emplace_back(it->second->id, it->second->depth);
        it = nodes_.erase(it);
    }

    order_.clear();
    order_.reserve(nodes_.size());
    for (auto& [key, node] : nodes_) order_.push_back(node.get());
    std::sort(order_.begin(), order_.end(), [](const Node* a, const Node* b) {
        return a->depth != b->depth ? a->depth < b->depth : a->id < b->id;
    });
    std::unordered_map<uint64_t, int> indexById;
    indexById.reserve(order_.size());
    for (int i = 0; i < int(order_.size()); ++i) {
        Node& n = *order_[i];
        auto parent = indexById.find(n.parentId);
        n.parentIndex = parent == indexById.end() ? -1 : parent->second;
        indexById.emplace(n.id, i);
    }
}

void LuvSceneTracker::computeTimeDependence() {
    for (auto& [key, node] : nodes_)
        node->timeDependent = dependsOnTime(node->path.node(), node->kind == NodeKind::Transform);
}

void LuvSceneTracker::update() {
    if (!active_) return;
    if (LuvSettings::load().sendLights != sendLights_) structureDirty_ = true;
    if (structureDirty_) {
        structureDirty_ = false;
        rebuild();
        timeDependenceDirty_ = true;
    }
    if (timeDependenceDirty_) {
        timeDependenceDirty_ = false;
        computeTimeDependence();
    }
    if (slotIdsStale_) {
        slotIdsStale_ = false;
        for (auto& [key, node] : nodes_)
            if (node->kind == NodeKind::Mesh) node->geometryDirty = node->shadingChanged = true;
    }
    timeChangedThisDraw_ = timeChanged_;
    collectedTime_ = MAnimControl::currentTime().as(MTime::kSeconds);
    if (dirtyShapes_.empty() && dirtyTransforms_.empty() && !timeChanged_) return;
    for (auto& [key, node] : nodes_) {
        const bool isMesh = node->kind == NodeKind::Mesh;
        const unsigned hash = key.node.hashCode();
        if (isMesh && shadingChangedShapes_.count(hash)) node->shadingChanged = true;
        if (isMesh && editedShapes_.count(hash)) node->edited = true;
        if (node->kind == NodeKind::LevelActor && dirtyShapes_.count(hash)) node->levelRead = false;
        bool& flag = isMesh ? node->geometryDirty : node->transformDirty;
        if ((isMesh ? dirtyShapes_ : dirtyTransforms_).count(hash)) flag = true;
        if (timeChanged_ && node->timeDependent) flag = true;
    }
    dirtyShapes_.clear();
    dirtyTransforms_.clear();
    shadingChangedShapes_.clear();
    editedShapes_.clear();
    timeChanged_ = false;
}

bool LuvSceneTracker::effectiveTransformDirty(const Node& node) const {
    // Nodes are few enough that a walk up through a lookup table is fine.
    std::unordered_map<uint64_t, const Node*> byId;
    for (const auto& [key, n] : nodes_) byId[n->id] = n.get();
    for (const Node* n = &node; n; ) {
        if (n->transformDirty) return true;
        auto it = byId.find(n->parentId);
        n = it == byId.end() ? nullptr : it->second;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Records
// ---------------------------------------------------------------------------

void LuvSceneTracker::writeNodeRecords(RecordWriter& w) const {
    const std::vector<Node*>& all = order_;
    // Effective transform dirtiness, parents first: a node moves with its parent.
    std::vector<char> dirty(all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        const Node* n = all[i];
        dirty[i] = n->transformDirty || (n->parentIndex >= 0 && dirty[n->parentIndex]);
    }

    for (const Node* n : all) {
        if (!fullSync_ && !n->upsert) continue;
        auto* r = w.begin<NodeUpsertRecord>();
        MFnDependencyNode fn(n->path.node());
        const MString name = fn.name();
        // Appended even when the record did not fit, so requiredBytes() counts it.
        const StringRef nameRef = w.appendString(name.asUTF8());
        if (r) {
            r->id = n->id;
            r->parentId = n->parentId;
            r->kind = uint32_t(n->kind);
            r->flags = n->flags;
            r->name = nameRef;
            fn.uuid().get(r->mayaUuid);
        }
        w.end(r);
    }

    if (!fullSync_) {
        std::vector<std::pair<uint64_t, int>> removed = removed_;
        std::sort(removed.begin(), removed.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (const auto& [id, depth] : removed) {
            auto* r = w.begin<NodeRemoveRecord>();
            if (r) r->id = id;
            w.end(r);
        }
    }

    for (size_t i = 0; i < all.size(); ++i) {
        const Node* n = all[i];
        if (n->kind != NodeKind::Transform) continue;
        if (!fullSync_ && !n->upsert && !dirty[i]) continue;
        auto* r = w.begin<TransformRecord>();
        if (r) {
            r->id = n->id;
            const MMatrix world = n->path.inclusiveMatrix();
            for (int row = 0; row < 4; ++row)
                for (int col = 0; col < 4; ++col) r->world.m[row][col] = world(row, col);
            r->visible = 1;  // hidden nodes leave the tracked set instead
        }
        w.end(r);
    }
}

// ---------------------------------------------------------------------------
// Meshes and material slots
// ---------------------------------------------------------------------------

void LuvSceneTracker::prepareMeshes() {
    prepared_.clear();
    if (!active_) return;
    // A full sync (connect, new scene) also opens the scene's level in UE,
    // unless that level was just asked for.
    if (fullSync_) {
        const std::string level = LuvSettings::load().levelPath;
        const bool queued = std::any_of(commands_.begin(), commands_.end(),
                                        [](const QueuedCommand& q) { return q.kind == CommandKind::LoadLevel; });
        if (!level.empty() && level != levelSent_ && !queued) queueCommand(CommandKind::LoadLevel, 0, level);
        // A save of the scene UE did not answer is asked for again.
        const bool saveQueued = std::any_of(commands_.begin(), commands_.end(), [](const QueuedCommand& q) {
            return q.kind == CommandKind::SaveLevelActors;
        });
        if (levelSave::pending() && !saveQueued)
            queueCommand(CommandKind::SaveLevelActors, levelSave::pendingId());
    }
    // Points read from the CPU mesh would be stale while deformers run on
    // the GPU, so then every mesh is extracted.
    const unsigned evaluators = enabledEvaluators();
    const bool gpuDeformers = (evaluators & kGpuDeformers) != 0;
    const bool cachedPlayback = (evaluators & kCachedPlayback) != 0;
    for (auto& [key, node] : nodes_) {
        Node& n = *node;
        if (n.kind != NodeKind::Mesh) continue;
        if (!fullSync_ && !n.geometryDirty && !n.topologyRequested && n.topologySent) continue;
        // A mesh that could not be read is tried again after an edit, not on
        // every frame.
        if (n.readFailed && !fullSync_ && !n.edited && !n.shadingChanged && !n.topologyRequested) continue;
        PreparedMesh p;
        p.node = &n;
        const bool kept = !fullSync_ && n.topologySent && !n.topologyRequested && !n.shadingChanged;
        const bool mapPossible = kept && !gpuDeformers && n.pointMap.valid() && !n.mapIndices.empty() &&
                                 n.sentTopologyHash == n.mapTopologyHash;
        // While only the time changes, the layout of the last read lets the
        // extractor alone read the pose. Under cached playback that beats the
        // map, which asks the mesh and so evaluates its history again; without
        // it the map is cheaper, and the layout serves meshes that have none
        // (Smooth Mesh Preview, GPU deformers).
        if (kept && !n.edited && n.layout && (cachedPlayback || !mapPossible) && readWithLayout(n, p)) {
            prepared_.push_back(std::move(p));
            continue;
        }
        p = PreparedMesh{};
        p.node = &n;
        const bool mapUsable = mapPossible &&
                               LuvGeometry::pointMapHolds(
                                   n.path, n.pointMap, n.edited || n.pointMap.normalRule == LuvPointMap::NormalRule::Maya) &&
                               (!n.edited || LuvGeometry::shadingHash(n.path) == n.mapShadingHash);
        if (mapUsable && readThroughMap(n, p)) {
            p.colorsOverwrite = colorsOverwrite(n.path);
            prepared_.push_back(std::move(p));
            continue;
        }
        p = PreparedMesh{};
        p.node = &n;
        // An empty mesh sends nothing; UE keeps an empty component. It is
        // told apart before building an extractor, which costs more on it.
        MStatus status;
        MFnMesh mesh(n.path, &status);
        if (status && mesh.numPolygons() == 0) {
            n.readFailed = false;
            continue;
        }
        p.geometry = std::make_unique<LuvGeometry>(n.path);
        const LuvGeometry& g = *p.geometry;
        n.readFailed = !g.ok();
        if (!g.ok() || g.vertexCount() == 0 || g.indexCount() == 0) continue;
        const size_t v = g.vertexCount();
        p.vertexCount = g.vertexCount();
        p.uv0.resize(v * 2);
        p.indices.resize(g.indexCount());
        p.positions.resize(v * 3);
        p.normals.resize(v * 3);
        if (!g.writeUv0(p.uv0.data()) || !g.writeIndices(p.indices.data()) || !g.writePositions(p.positions.data()) ||
            !g.writeNormals(p.normals.data())) {
            n.readFailed = true;
            continue;
        }
        if (g.hasUv1()) {
            p.uv1.resize(v * 2);
            if (!g.writeUv1(p.uv1.data())) p.uv1.clear();
        }
        if (g.hasColors()) {
            p.colors.resize(v * 4);
            if (!g.writeColors(p.colors.data())) p.colors.clear();
        }
        p.topologyHash = LuvGeometry::topologyHash(g.vertexCount(), g.sections(), p.uv0.data(),
                                                   p.uv1.empty() ? nullptr : p.uv1.data(),
                                                   p.colors.empty() ? nullptr : p.colors.data());
        p.indicesHash = LuvGeometry::hashBytes(p.indices.data(), p.indices.size() * sizeof(uint32_t));
        p.sendTopology = fullSync_ || !n.topologySent || n.topologyRequested || p.topologyHash != n.sentTopologyHash;
        p.sendIndices = !p.sendTopology && p.indicesHash != n.sentIndicesHash;
        g.bounds(p.bboxMin, p.bboxMax);
        // A new map when this topology is new to the node's map and has not
        // failed to map before.
        const bool mapCurrent = n.pointMap.valid() && n.mapTopologyHash == p.topologyHash &&
                                n.mapShadingHash == g.shadingHash() &&
                                LuvGeometry::pointMapHolds(n.path, n.pointMap);
        if (!gpuDeformers && !mapCurrent && n.mapFailedTopology != p.topologyHash) {
            p.builtMap = std::make_unique<LuvPointMap>();
            if (!g.buildPointMap(p.indices.data(), p.positions.data(), p.normals.data(), *p.builtMap))
                p.builtMap.reset();
            p.mapTried = true;
        }
        p.colorsOverwrite = !p.colors.empty() && colorsOverwrite(n.path);
        prepared_.push_back(std::move(p));
    }
    std::sort(prepared_.begin(), prepared_.end(),
              [](const PreparedMesh& a, const PreparedMesh& b) { return a.node->id < b.node->id; });

    // Shading groups in use: those of the meshes just extracted, and those
    // the other meshes had at their last extraction.
    std::unordered_set<const Node*> extracted;
    std::unordered_set<uint64_t> inUse;
    for (const PreparedMesh& p : prepared_) {
        if (!p.geometry) continue;  // read through its map: same groups as last time
        extracted.insert(p.node);
        for (const LuvGeometrySection& s : p.geometry->sections()) {
            if (s.materialSlotId == 0) continue;
            inUse.insert(s.materialSlotId);
            slots_[s.materialSlotId].shadingGroup = MObjectHandle(s.shadingGroup);
        }
    }
    for (const auto& [key, node] : nodes_)
        if (node->kind == NodeKind::Mesh && !extracted.count(node.get()))
            inUse.insert(node->slotIds.begin(), node->slotIds.end());

    for (auto& [id, slot] : slots_) {
        slot.send = false;
        if (!inUse.count(id) || !slot.shadingGroup.isValid()) continue;
        const MObject group = slot.shadingGroup.objectRef();
        if (!slot.watched) {
            MStatus status;
            MObject target = group;
            MCallbackId callbackId =
                MNodeMessage::addAttributeChangedCallback(target, onSlotAttributeChanged, this, &status);
            if (status) slotCallbacks_.append(callbackId);
            slot.watched = true;
        }
        materialAttrs::read(group, slot.material);
        readBaseColor(group, slot.color, slot.material.path.empty() ? &slot.material.params : nullptr);
        slot.send = fullSync_ || !slot.delivered || std::memcmp(slot.color, slot.sentColor, sizeof slot.color) != 0 ||
                    !(slot.material == slot.sentMaterial);
    }
    prepareLights();
    prepareEngineActors();
    prepareLevelActors();
    prepareGpuCaches();
}

unsigned LuvSceneTracker::enabledEvaluators() {
    // Asked through Python: the MEL form of this query returns 0 or 1 at
    // random. An evaluator whose plugin is not loaded is not registered, and
    // asking for it by name would print a warning, so only registered ones
    // are asked.
    int bits = 0;
    MGlobal::executePythonCommand(
        "(lambda c: sum(bit for bit, name in ((1, 'deformer'), (2, 'cache')) "
        "if name in (c.evaluator(query=True, name=True) or []) "
        "and c.evaluator(name=name, query=True, enable=True)))(__import__('maya.cmds').cmds)",
        bits);
    return unsigned(bits);
}

bool LuvSceneTracker::readWithLayout(Node& n, PreparedMesh& p) {
    p.geometry = std::make_unique<LuvGeometry>(n.path, n.layout);
    const LuvGeometry& g = *p.geometry;
    if (!g.ok() || g.vertexCount() == 0 || g.indexCount() == 0) return false;
    const size_t v = g.vertexCount();
    p.vertexCount = g.vertexCount();
    p.uv0.resize(v * 2);
    p.indices.resize(g.indexCount());
    p.positions.resize(v * 3);
    p.normals.resize(v * 3);
    if (g.hasUv1()) p.uv1.resize(v * 2);
    if (g.hasColors()) p.colors.resize(v * 4);
    if (!g.writeUv0(p.uv0.data()) || !g.writeIndices(p.indices.data()) || !g.writePositions(p.positions.data()) ||
        !g.writeNormals(p.normals.data()) || (g.hasUv1() && !g.writeUv1(p.uv1.data())) ||
        (g.hasColors() && !g.writeColors(p.colors.data())))
        return false;
    p.topologyHash = LuvGeometry::topologyHash(g.vertexCount(), g.sections(), p.uv0.data(),
                                               p.uv1.empty() ? nullptr : p.uv1.data(),
                                               p.colors.empty() ? nullptr : p.colors.data());
    // A new topology goes through a full read, which also renews the map.
    if (p.topologyHash != n.sentTopologyHash) return false;
    p.indicesHash = LuvGeometry::hashBytes(p.indices.data(), p.indices.size() * sizeof(uint32_t));
    p.sendIndices = p.indicesHash != n.sentIndicesHash;
    // From the points, not the shape's bounding box, which asks the mesh.
    for (int a = 0; a < 3; ++a) p.bboxMin[a] = p.bboxMax[a] = p.positions[a];
    for (size_t i = 0; i < v; ++i)
        for (int a = 0; a < 3; ++a) {
            const float x = p.positions[3 * i + a];
            p.bboxMin[a] = std::min(p.bboxMin[a], x);
            p.bboxMax[a] = std::max(p.bboxMax[a], x);
        }
    p.colorsOverwrite = !p.colors.empty() && colorsOverwrite(n.path);
    p.fromLayout = true;
    return true;
}

bool LuvSceneTracker::readThroughMap(Node& n, PreparedMesh& p) {
    const size_t v = n.pointMap.vertexIds.size();
    p.vertexCount = uint32_t(v);
    p.throughMap = true;
    // Taken, not copied (it is large); commit() hands it back. If the request
    // is never committed, the next one finds it empty and extracts instead.
    p.indices.swap(n.mapIndices);
    p.positions.resize(v * 3);
    p.normals.resize(v * 3);
    if (!LuvGeometry::readPose(n.path, n.pointMap, p.positions.data(), p.normals.data(), p.indices.data()))
        return false;
    p.topologyHash = n.sentTopologyHash;
    p.indicesHash = LuvGeometry::hashBytes(p.indices.data(), p.indices.size() * sizeof(uint32_t));
    p.sendIndices = p.indicesHash != n.sentIndicesHash;
    LuvGeometry::bounds(n.path, p.bboxMin, p.bboxMax);
    return true;
}

void LuvSceneTracker::prepareEngineActors() {
    for (auto& [key, node] : nodes_) {
        Node& n = *node;
        if (n.kind != NodeKind::EngineActor) continue;
        n.actorSend = LuvEngineActorNode::read(n.path.node(), n.actor) &&
                      (fullSync_ || n.upsert || !n.actorSent || !(n.actor == n.sentActor));
    }
}

void LuvSceneTracker::prepareLevelActors() {
    for (auto& [key, node] : nodes_) {
        Node& n = *node;
        if (n.kind != NodeKind::LevelActor) continue;
        // Keyed placement: the transform's world matrix follows time.
        const Node* parent = n.parentIndex >= 0 ? order_[n.parentIndex] : nullptr;
        n.levelFlags = parent && parent->timeDependent ? u32(kLevelActorAnimated) : 0u;
        if (fullSync_ || n.upsert || !n.levelRead) {
            n.levelValid = LuvLevelActorNode::read(n.path.node(), n.level) && n.level.guid.size() == 32;
            n.levelRead = true;
        }
        n.levelSend = n.levelValid &&
                      (fullSync_ || n.upsert || !n.levelSent || !(n.level == n.sentLevel) ||
                       n.levelFlags != n.sentLevelFlags);
    }
}

void LuvSceneTracker::writeLevelActorRecords(RecordWriter& w) const {
    std::vector<const Node*> sending;
    for (const auto& [key, node] : nodes_)
        if (node->kind == NodeKind::LevelActor && node->levelSend) sending.push_back(node.get());
    std::sort(sending.begin(), sending.end(), [](const Node* a, const Node* b) { return a->id < b->id; });
    for (const Node* n : sending) {
        auto* r = w.begin<LevelActorRecord>();
        const StringRef guid = w.appendString(n->level.guid);
        const StringRef path = w.appendString(n->level.path);
        if (r) {
            r->id = n->id;
            r->actorGuid = guid;
            r->actorPath = path;
            r->flags = n->levelFlags;
        }
        w.end(r);
    }
}

MDagPath LuvSceneTracker::levelActorShape(uint64_t id) const {
    for (const auto& [key, node] : nodes_)
        if (node->id == id && node->kind == NodeKind::LevelActor) return node->path;
    return MDagPath();
}

void LuvSceneTracker::prepareGpuCaches() {
    for (auto& [key, node] : nodes_) {
        Node& n = *node;
        if (n.kind != NodeKind::GpuCache) continue;
        n.cacheFile = gpuCacheFile(n.path.node());
        n.cacheGeometry = MFnDependencyNode(n.path.node()).findPlug("cacheGeomPath", true).asString().asUTF8();
        n.cacheSend = !n.cacheFile.empty() && (fullSync_ || n.upsert || !n.cacheSent || n.cacheFile != n.sentCacheFile ||
                                               n.cacheGeometry != n.sentCacheGeometry);
    }
}

void LuvSceneTracker::writeGpuCacheRecords(RecordWriter& w) const {
    std::vector<const Node*> sending;
    for (const auto& [key, node] : nodes_)
        if (node->kind == NodeKind::GpuCache && node->cacheSend) sending.push_back(node.get());
    std::sort(sending.begin(), sending.end(), [](const Node* a, const Node* b) { return a->id < b->id; });
    for (const Node* n : sending) {
        auto* r = w.begin<GpuCacheRecord>();
        const StringRef file = w.appendString(n->cacheFile);
        const StringRef geometry = w.appendString(n->cacheGeometry);
        if (r) {
            r->id = n->id;
            r->filePath = file;
            r->geometryPath = geometry;
        }
        w.end(r);
    }
}

MString LuvSceneTracker::nodeName(uint64_t id) const {
    for (const auto& [key, node] : nodes_) {
        if (node->id != id) continue;
        MDagPath shown = node->path;  // the transform, as the outliner shows it
        if (node->kind != NodeKind::Transform && shown.length() > 1) shown.pop();
        return shown.partialPathName();
    }
    return MString();
}

void LuvSceneTracker::writeEngineActorRecords(RecordWriter& w) const {
    std::vector<const Node*> sending;
    for (const auto& [key, node] : nodes_)
        if (node->kind == NodeKind::EngineActor && node->actorSend) sending.push_back(node.get());
    std::sort(sending.begin(), sending.end(), [](const Node* a, const Node* b) { return a->id < b->id; });
    std::vector<Param> params;
    for (const Node* n : sending) {
        params.clear();
        for (const LuvParamValue& e : n->actor.props) {
            Param& p = params.emplace_back();
            p.name = e.name;
            p.kind = e.kind;
            std::memcpy(p.value, e.value, sizeof p.value);
            p.text = e.text;
        }
        auto* r = w.begin<EngineActorRecord>();
        const StringRef path = w.appendString(n->actor.assetPath);
        const ArrayRef props = appendParams(w, params);  // counted even when the record did not fit
        if (r) {
            r->id = n->id;
            r->assetPath = path;
            r->props = props;
        }
        w.end(r);
    }
}

void LuvSceneTracker::prepareLights() {
    const float scale = LuvSettings::load().lightIntensityScale;
    for (auto& [key, node] : nodes_) {
        Node& n = *node;
        if (n.kind != NodeKind::Light) continue;
        n.lightSend = lights::read(n.path, scale, n.light) &&
                      (fullSync_ || n.upsert || !n.lightSent || !(n.light == n.sentLight));
    }
}

void LuvSceneTracker::writeLightRecords(RecordWriter& w) const {
    std::vector<const Node*> sending;
    for (const auto& [key, node] : nodes_)
        if (node->kind == NodeKind::Light && node->lightSend) sending.push_back(node.get());
    std::sort(sending.begin(), sending.end(), [](const Node* a, const Node* b) { return a->id < b->id; });
    std::vector<Param> params;
    for (const Node* n : sending) {
        const LuvLightValues& v = n->light;
        params.clear();
        for (const LuvParamValue& e : v.extensions) {
            Param& p = params.emplace_back();
            p.name = e.name;
            p.kind = e.kind;
            std::memcpy(p.value, e.value, sizeof p.value);
            p.text = e.text;
        }
        auto* r = w.begin<LightRecord>();
        const ArrayRef extensions = appendParams(w, params);  // counted even when the record did not fit
        if (r) {
            r->id = n->id;
            r->type = u32(v.type);
            r->flags = v.castShadow ? u32(kLightCastShadow) : 0u;
            std::memcpy(r->color, v.color, sizeof r->color);
            r->intensity = v.intensity;
            r->innerConeAngle = v.innerConeAngle;
            r->outerConeAngle = v.outerConeAngle;
            std::memcpy(r->areaSize, v.areaSize, sizeof r->areaSize);
            r->extensions = extensions;
        }
        w.end(r);
    }
}

MSelectionList LuvSceneTracker::selectedStreamedShapes() const {
    MSelectionList active, out;
    MGlobal::getActiveSelectionList(active);
    if (active.isEmpty()) return out;
    // From the selection down, not from every tracked mesh up: a selection
    // is small next to a large scene, and this runs on every draw.
    MItDag it(MItDag::kDepthFirst, MFn::kMesh);
    for (unsigned i = 0; i < active.length(); ++i) {
        MDagPath selected;
        if (!active.getDagPath(i, selected)) continue;
        for (it.reset(selected, MItDag::kDepthFirst, MFn::kMesh); !it.isDone(); it.next()) {
            MDagPath mesh;
            if (!it.getPath(mesh)) continue;
            auto found = nodes_.find(Key{MObjectHandle(mesh.node()), mesh.instanceNumber()});
            if (found != nodes_.end() && found->second->kind == NodeKind::Mesh) out.add(found->second->path);
        }
    }
    return out;
}

uint64_t LuvSceneTracker::meshNodeId(const MDagPath& path) const {
    for (const auto& [key, node] : nodes_)
        if (node->kind == NodeKind::Mesh && node->path == path) return node->id;
    return 0;
}

void LuvSceneTracker::requestTopology(uint64_t id) {
    for (auto& [key, node] : nodes_)
        if (node->id == id && node->kind == NodeKind::Mesh) node->topologyRequested = true;
}

void LuvSceneTracker::writeRecords(RecordWriter& w) const {
    writeNodeRecords(w);
    writeMeshRecords(w);
    writeLightRecords(w);
    writeEngineActorRecords(w);
    writeLevelActorRecords(w);
    writeGpuCacheRecords(w);
    for (const QueuedCommand& q : commands_) {
        auto* c = w.begin<CommandRecord>();
        const StringRef argument = w.appendString(q.argument);
        if (c) {
            c->command = u32(q.kind);
            c->targetId = q.targetId;
            c->argument = argument;
        }
        w.end(c);
    }
}

void LuvSceneTracker::writeMeshRecords(RecordWriter& w) const {
    std::vector<uint64_t> slotIds;
    for (const auto& [id, slot] : slots_)
        if (slot.send) slotIds.push_back(id);
    std::sort(slotIds.begin(), slotIds.end());
    std::vector<Param> params;
    for (uint64_t id : slotIds) {
        const Slot& slot = slots_.at(id);
        params.clear();
        for (const LuvParamValue& v : slot.material.params) {
            Param& p = params.emplace_back();
            p.name = v.name;
            p.kind = v.kind;
            std::memcpy(p.value, v.value, sizeof p.value);
            p.text = v.text;
        }
        auto* r = w.begin<MaterialSlotRecord>();
        if (r) {
            r->slotId = id;
            std::memcpy(r->baseColor, slot.color, sizeof r->baseColor);
            r->materialPath = w.appendString(slot.material.path);
            r->params = appendParams(w, params);
        }
        w.end(r);
    }

    // Arrays are reserved even when their record did not fit, so that
    // requiredBytes() covers the whole request after an overflow.
    ArrayRef unused;
    for (const PreparedMesh& p : prepared_) {
        const uint32_t v = p.vertexCount, n = uint32_t(p.indices.size());
        if (p.sendTopology) {  // never read through a map
            auto* t = w.begin<MeshTopologyRecord>();
            const auto& sections = p.geometry->sections();
            auto* sec = w.reserveArray<MeshSection>(uint32_t(sections.size()), t ? t->sections : unused);
            auto* idx = w.reserveArray<uint32_t>(n, t ? t->indices : unused);
            auto* uv = w.reserveArray<float>(v * 2, t ? t->uv0 : unused);
            auto* uv1 = p.uv1.empty() ? nullptr : w.reserveArray<float>(v * 2, t ? t->uv1 : unused);
            auto* col = p.colors.empty() ? nullptr : w.reserveArray<float>(v * 4, t ? t->colors : unused);
            if (t && sec && idx && uv && (uv1 || p.uv1.empty()) && (col || p.colors.empty())) {
                t->id = p.node->id;
                t->topologyHash = p.topologyHash;
                t->vertexCount = v;
                t->indexCount = n;
                for (size_t i = 0; i < sections.size(); ++i)
                    sec[i] = {sections[i].materialSlotId, sections[i].firstIndex, sections[i].indexCount};
                std::memcpy(idx, p.indices.data(), size_t(n) * sizeof(uint32_t));
                std::memcpy(uv, p.uv0.data(), size_t(v) * 2 * sizeof(float));
                if (uv1) std::memcpy(uv1, p.uv1.data(), p.uv1.size() * sizeof(float));
                if (col) std::memcpy(col, p.colors.data(), p.colors.size() * sizeof(float));
                std::memcpy(t->bboxMin, p.bboxMin, sizeof t->bboxMin);
                std::memcpy(t->bboxMax, p.bboxMax, sizeof t->bboxMax);
            }
            w.end(t);
        }
        auto* f = w.begin<MeshFrameRecord>();
        const bool withIndices = p.sendIndices && !p.sendTopology;
        auto* pos = w.reserveArray<float>(v * 3, f ? f->positions : unused);
        auto* nrm = w.reserveArray<float>(v * 3, f ? f->normals : unused);
        auto* idx = withIndices ? w.reserveArray<uint32_t>(n, f ? f->indices : unused) : nullptr;
        if (f && pos && nrm && (idx || !withIndices)) {
            f->id = p.node->id;
            f->topologyHash = p.topologyHash;
            f->vertexCount = v;
            f->flags = (withIndices ? kMeshFrameHasIndices : 0u) | (p.colorsOverwrite ? kMeshFrameColorsOverwrite : 0u);
            std::memcpy(pos, p.positions.data(), size_t(v) * 3 * sizeof(float));
            std::memcpy(nrm, p.normals.data(), size_t(v) * 3 * sizeof(float));
            if (idx) std::memcpy(idx, p.indices.data(), size_t(n) * sizeof(uint32_t));
        }
        w.end(f);
    }
}

void LuvSceneTracker::commit() {
    fullSync_ = false;
    removed_.clear();
    for (auto& [key, node] : nodes_) {
        node->delivered = true;
        node->upsert = node->transformDirty = node->geometryDirty = node->edited = false;
        if (node->readFailed) node->shadingChanged = false;  // tried with it already
    }
    for (PreparedMesh& p : prepared_) {
        Node& n = *p.node;
        n.topologySent = true;
        n.topologyRequested = false;
        n.sentTopologyHash = p.topologyHash;
        n.sentIndicesHash = p.indicesHash;
        ++(p.throughMap ? meshFramesMapped_ : p.fromLayout ? meshFramesFromLayout_ : meshFramesExtracted_);
        if (p.geometry) {
            n.layout = p.geometry->layout();
            n.shadingChanged = false;
            n.slotIds.clear();
            for (const LuvGeometrySection& s : p.geometry->sections())
                if (s.materialSlotId) n.slotIds.push_back(s.materialSlotId);
        }
        if (p.builtMap) {
            n.pointMap = std::move(*p.builtMap);
            n.mapTopologyHash = p.topologyHash;
            n.mapShadingHash = p.geometry->shadingHash();
        } else if (p.mapTried) {
            n.pointMap = LuvPointMap{};
            n.mapFailedTopology = p.topologyHash;
        }
        if (n.pointMap.valid() && n.mapTopologyHash == p.topologyHash) n.mapIndices = std::move(p.indices);
    }
    prepared_.clear();
    for (auto& [key, node] : nodes_) {
        if (!node->lightSend) continue;
        node->lightSend = false;
        node->lightSent = true;
        node->sentLight = node->light;
    }
    for (auto& [key, node] : nodes_) {
        if (!node->actorSend) continue;
        node->actorSend = false;
        node->actorSent = true;
        node->sentActor = node->actor;
    }
    for (auto& [key, node] : nodes_) {
        if (!node->levelSend) continue;
        node->levelSend = false;
        node->levelSent = true;
        node->sentLevel = node->level;
        node->sentLevelFlags = node->levelFlags;
    }
    for (auto& [key, node] : nodes_) {
        if (!node->cacheSend) continue;
        node->cacheSend = false;
        node->cacheSent = true;
        node->sentCacheFile = node->cacheFile;
        node->sentCacheGeometry = node->cacheGeometry;
    }
    for (auto& [id, slot] : slots_) {
        if (!slot.send) continue;
        slot.send = false;
        slot.delivered = true;
        std::memcpy(slot.sentColor, slot.color, sizeof slot.color);
        slot.sentMaterial = slot.material;
    }
    for (const QueuedCommand& q : commands_) {
        if (q.kind != CommandKind::LoadLevel) continue;
        levelSent_ = q.argument;
        fullSync_ = true;  // UE dropped the replicated scene with the old level
    }
    commands_.clear();
}

void LuvSceneTracker::clearDirty() {
    for (auto& [key, node] : nodes_) node->transformDirty = node->geometryDirty = false;
}

// ---------------------------------------------------------------------------
// Draw hook and the debug recording
// ---------------------------------------------------------------------------

void LuvSceneTracker::onDraw(bool connected) {
    if (!active_) return;
    update();
    if (record_) recordDraw();
    if (!connected) clearDirty();
}

bool LuvSceneTracker::setRecordFile(const MString& path) {
    if (record_) {
        fclose(record_);
        record_ = nullptr;
    }
    recordMaps_.clear();
    if (path.length() == 0) return true;
    if (_wfopen_s(&record_, path.asWChar(), L"w") != 0 || !record_) {
        record_ = nullptr;
        return false;
    }
    fprintf(record_, "# timeDependent");
    for (const MString& name : timeDependentNames()) fprintf(record_, " %s", name.asChar());
    fprintf(record_, "\n");
    return true;
}

std::vector<MString> LuvSceneTracker::timeDependentNames() const {
    std::unordered_map<uint64_t, const Node*> byId;
    for (const auto& [key, n] : nodes_) byId[n->id] = n.get();
    std::vector<MString> names;
    for (const auto& [key, n] : nodes_) {
        if (n->kind != NodeKind::Mesh) continue;
        auto parent = byId.find(n->parentId);
        // A transform's flag already covers its ancestors.
        const bool placed = parent != byId.end() && parent->second->timeDependent;
        if (n->timeDependent || placed) names.push_back(n->path.partialPathName());
    }
    return names;
}

void LuvSceneTracker::recordDraw() {
    std::unordered_map<uint64_t, const Node*> byId;
    for (const auto& [key, n] : nodes_) byId[n->id] = n.get();
    const double frame = MAnimControl::currentTime().as(MTime::uiUnit());
    std::vector<float> positions;
    for (const auto& [key, mesh] : nodes_) {
        if (mesh->kind != NodeKind::Mesh) continue;
        uint64_t hash = 0;
        double sum = 0.0;
        positions.clear();
        const uint64_t mapHash = recordThroughMap(*mesh);
        const auto t0 = std::chrono::steady_clock::now();
        LuvGeometry geometry(mesh->path);
        if (geometry.ok()) {
            positions.resize(size_t(geometry.vertexCount()) * 3);
            if (geometry.writePositions(positions.data()))
                hash = LuvGeometry::hashBytes(positions.data(), positions.size() * sizeof(float));
        }
        const long long micros =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        if (hash) recordBuildMap(*mesh, geometry, positions);
        for (float v : positions) sum += std::fabs(v);
        auto parent = byId.find(mesh->parentId);
        const bool placed = parent != byId.end() && parent->second->timeDependent;
        const bool timeDependent = mesh->timeDependent || placed;
        fprintf(record_, "%.3f %s %d %d %d %d %016llx %.6f", frame, mesh->path.partialPathName().asChar(),
                int(mesh->geometryDirty), int(effectiveTransformDirty(*mesh)), int(timeDependent),
                int(timeChangedThisDraw_), static_cast<unsigned long long>(hash), sum);
        const MMatrix world = mesh->path.inclusiveMatrix();
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) fprintf(record_, " %.6f", world(r, c));
        fprintf(record_, " %lld %016llx\n", micros, static_cast<unsigned long long>(mapHash));
    }
    fflush(record_);
}

uint64_t LuvSceneTracker::recordThroughMap(const Node& mesh) {
    auto it = recordMaps_.find(mesh.id);
    if (it == recordMaps_.end() || !LuvGeometry::pointMapHolds(mesh.path, it->second.map)) return 0;
    const RecordMap& r = it->second;
    std::vector<float> mapped(r.map.vertexIds.size() * 3), normals(mapped.size());
    std::vector<uint32_t> indices = r.indices;
    if (!LuvGeometry::readPose(mesh.path, r.map, mapped.data(), normals.data(), indices.data())) return 0;
    return LuvGeometry::hashBytes(mapped.data(), mapped.size() * sizeof(float));
}

void LuvSceneTracker::recordBuildMap(const Node& mesh, const LuvGeometry& geometry,
                                     const std::vector<float>& positions) {
    RecordMap& r = recordMaps_[mesh.id];
    if (LuvGeometry::pointMapHolds(mesh.path, r.map)) return;
    r = RecordMap{};
    std::vector<float> normals(positions.size());
    r.indices.resize(geometry.indexCount());
    if (!geometry.writeIndices(r.indices.data()) || !geometry.writeNormals(normals.data()) ||
        !geometry.buildPointMap(r.indices.data(), positions.data(), normals.data(), r.map))
        r = RecordMap{};
}

}  // namespace luv

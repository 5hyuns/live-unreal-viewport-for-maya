#include "LuvCommand.h"

#include <maya/M3dView.h>
#include <maya/MArgDatabase.h>
#include <maya/MFnDependencyNode.h>
#include <maya/MPlug.h>
#include <maya/MGlobal.h>
#include <maya/MSelectionList.h>
#include <maya/MStringArray.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "LuvAssetPick.h"
#include "LuvCameraPull.h"
#include "LuvConnection.h"
#include "LuvGeometry.h"
#include "LuvLevelPick.h"
#include "LuvLevelSave.h"
#include "LuvMaterialAttrs.h"
#include "LuvRenderOverride.h"
#include "LuvRequestBuilder.h"
#include "LuvSceneTracker.h"
#include "LuvSettings.h"
#include "LuvSettingsNode.h"

namespace luv {

const char* LuvCommand::kName = "liveUnrealViewport";

namespace {
const char* kConnect[] = {"-c", "-connect"};
const char* kEditor[] = {"-ed", "-editor"};
const char* kListEditors[] = {"-le", "-listEditors"};
const char* kLastError[] = {"-ler", "-lastError"};
const char* kDisconnect[] = {"-dc", "-disconnect"};
const char* kStatus[] = {"-st", "-status"};
const char* kVerbose[] = {"-vb", "-verbose"};
const char* kFullSync[] = {"-fs", "-fullSync"};
const char* kBake[] = {"-bk", "-bake"};
const char* kPullCamera[] = {"-pc", "-pullCamera"};
const char* kLoadLevel[] = {"-ll", "-loadLevel"};
const char* kPickAsset[] = {"-pa", "-pickAsset"};
const char* kImportUeActors[] = {"-iua", "-importUeActors"};
const char* kPickUeActors[] = {"-pua", "-pickUeActors"};
const char* kPickCallback[] = {"-pcb", "-pickCallback"};
const char* kSettingsNode[] = {"-sn", "-settingsNode"};
const char* kRenderWarmup[] = {"-rw", "-renderWarmup"};
const char* kEngineWarmup[] = {"-ew", "-engineWarmup"};
const char* kLightIntensityScale[] = {"-lis", "-lightIntensityScale"};
const char* kSaveLevelWithScene[] = {"-slw", "-saveLevelWithScene"};
// Test-only flags, not listed in the user help.
const char* kMaterialAttrs[] = {"-ma", "-materialAttrs"};
const char* kPickMaterial[] = {"-pm", "-pickMaterial"};
const char* kMaterialInfo[] = {"-mi", "-materialInfo"};
const char* kMaterialCallback[] = {"-mcb", "-materialCallback"};
const char* kListUeMaterials[] = {"-lum", "-listUeMaterials"};
const char* kUeMaterials[] = {"-uem", "-ueMaterials"};
const char* kUeMaterialsSerial[] = {"-ums", "-ueMaterialsSerial"};
const char* kNotSent[] = {"-ns", "-notSent"};
const char* kShowNotSent[] = {"-sns", "-showNotSent"};
const char* kDebugExtract[] = {"-dex", "-debugExtract"};
const char* kFile[] = {"-f", "-file"};
const char* kDebugTrack[] = {"-dtr", "-debugTrack"};
const char* kDebugRequest[] = {"-drq", "-debugRequest"};
const char* kDebugSend[] = {"-dsd", "-debugSend"};
const char* kDebugSaveFrame[] = {"-dsf", "-debugSaveFrame"};
const char* kDebugUeLog[] = {"-dul", "-debugUeLog"};
const char* kDebugDrawLog[] = {"-ddl", "-debugDrawLog"};

// Why the last -connect failed ("" after a connect that worked).
std::string lastConnectError;

MString statusString() { return LuvConnection::get().isConnected() ? "connected" : "disconnected"; }

// The editor named by -editor: a process id, a project name (any case) or a
// .uproject path. Returns 0 and sets error when none or several match.
uint32_t findEditor(const MString& name, std::string& error) {
    const std::vector<ipc::ServerInfo> editors = LuvConnection::editors();
    const std::string text = name.asUTF8();
    if (!text.empty() && text.find_first_not_of("0123456789") == std::string::npos) {
        const unsigned long pid = std::strtoul(text.c_str(), nullptr, 10);
        for (const ipc::ServerInfo& e : editors) {
            if (e.pid == pid) return e.pid;
        }
        error = "no Unreal Editor with process id " + text + " is serving Maya";
        return 0;
    }
    auto same = [](std::string a, std::string b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            char x = a[i], y = b[i];
            if (x == '\\') x = '/';
            if (y == '\\') y = '/';
            if (std::tolower(static_cast<unsigned char>(x)) != std::tolower(static_cast<unsigned char>(y))) return false;
        }
        return true;
    };
    std::vector<uint32_t> found;
    for (const ipc::ServerInfo& e : editors) {
        if (same(e.projectName, text) || same(e.projectFile, text)) found.push_back(e.pid);
    }
    if (found.size() == 1) return found[0];
    if (found.empty()) {
        error = "no Unreal Editor with project " + text + " is serving Maya";
    } else {
        error = "several Unreal Editors have project " + text + "; use the process id (liveUnrealViewport -listEditors)";
    }
    return 0;
}

// One entry per editor: "pid<TAB>project<TAB>project file<TAB>Maya pid (0 = free)".
MStringArray editorList() {
    MStringArray list;
    for (const ipc::ServerInfo& e : LuvConnection::editors()) {
        const std::string entry = std::to_string(e.pid) + "\t" + e.projectName + "\t" + e.projectFile + "\t" +
                                  std::to_string(e.mayaPid);
        MString item;
        item.setUTF8(entry.c_str());
        list.append(item);
    }
    return list;
}

// "renderWarmup=N engineWarmup=M", as saved in the optionVars.
MString settingsString() {
    const LuvSettings s = LuvSettings::load();
    return MString("renderWarmup=") + int(s.renderWarmup) + " engineWarmup=" + int(s.engineWarmup);
}

// "screenPercentage=P outputMode=M sendLights=0|1 level=<path or ->"
MString sceneSettingsString() {
    const LuvSettings s = LuvSettings::load();
    char text[96];
    std::snprintf(text, sizeof text, "screenPercentage=%g outputMode=%u sendLights=%d level=", s.screenPercentage,
                  s.outputMode, s.sendLights ? 1 : 0);
    return MString(text) + (s.levelPath.empty() ? "-" : s.levelPath.c_str());
}

// Writes the draw-ready geometry of one shape to a file:
//   u32 magic 'LUVG', u32 vertexCount, u32 indexCount, u32 sectionCount,
//   u64 topologyHash, u64 positionsHash, u64 indicesHash,
//   sections {u64 slotId, u32 firstIndex, u32 indexCount},
//   u32 indices[indexCount], f32 uv0[2V], f32 positions[3V], f32 normals[3V].
MStatus debugExtract(const MString& shapeName, const MString& path, MString& result) {
    MSelectionList list;
    MDagPath dag;
    if (!list.add(shapeName) || !list.getDagPath(0, dag)) {
        result = "no such shape: " + shapeName;
        return MS::kFailure;
    }
    dag.extendToShape();
    LuvGeometry geometry(dag);
    if (!geometry.ok()) {
        result = geometry.error();
        return MS::kFailure;
    }
    const uint32_t v = geometry.vertexCount(), n = geometry.indexCount();
    std::vector<uint32_t> indices(n);
    std::vector<float> uv(size_t(v) * 2), positions(size_t(v) * 3), normals(size_t(v) * 3);
    if (!geometry.writeIndices(indices.data()) || !geometry.writeUv0(uv.data()) ||
        !geometry.writePositions(positions.data()) || !geometry.writeNormals(normals.data())) {
        result = "populating buffers failed";
        return MS::kFailure;
    }
    const auto& sections = geometry.sections();
    const uint64_t topo = LuvGeometry::topologyHash(v, sections, uv.data());
    const uint64_t pose = LuvGeometry::hashBytes(positions.data(), positions.size() * sizeof(float));
    const uint64_t tris = LuvGeometry::hashBytes(indices.data(), indices.size() * sizeof(uint32_t));

    FILE* f = nullptr;
    if (_wfopen_s(&f, path.asWChar(), L"wb") != 0 || !f) {
        result = "cannot write " + path;
        return MS::kFailure;
    }
    const uint32_t head[4] = {0x4756554Cu /* 'LUVG' */, v, n, uint32_t(sections.size())};
    fwrite(head, sizeof(head), 1, f);
    fwrite(&topo, sizeof(topo), 1, f);
    fwrite(&pose, sizeof(pose), 1, f);
    fwrite(&tris, sizeof(tris), 1, f);
    for (const auto& s : sections) {
        fwrite(&s.materialSlotId, sizeof(uint64_t), 1, f);
        fwrite(&s.firstIndex, sizeof(uint32_t), 1, f);
        fwrite(&s.indexCount, sizeof(uint32_t), 1, f);
    }
    fwrite(indices.data(), sizeof(uint32_t), indices.size(), f);
    fwrite(uv.data(), sizeof(float), uv.size(), f);
    fwrite(positions.data(), sizeof(float), positions.size(), f);
    fwrite(normals.data(), sizeof(float), normals.size(), f);
    fclose(f);
    result = path;
    return MS::kSuccess;
}

// Builds the request the next draw would send (without view records, since
// there may be no viewport) and writes it to a file instead of sending it.
// The changes it carries count as delivered, as after a real send.
MStatus debugRequest(const MString& path, MString& result) {
    static uint64_t seq = 0;
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    if (!tracker.active()) tracker.start();
    tracker.update();
    std::vector<std::byte> bytes;
    const uint32_t flags = tracker.fullSyncPending() ? protocol::kRequestFullSync : 0u;
    if (!buildRequest(bytes, nullptr, ++seq, flags)) {
        result = "building the request failed";
        return MS::kFailure;
    }
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.asWChar(), L"wb") != 0 || !f) {
        result = "cannot write " + path;
        return MS::kFailure;
    }
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
    tracker.commit();
    result = path;
    return MS::kSuccess;
}

// Sends the next request (without view records) through the live connection,
// after handling the UE events, and writes a copy of it to a file. Waits up
// to 5 s for UE to take the previous request.
MStatus debugSend(const MString& path, MString& result) {
    static uint64_t seq = 1ull << 40;
    static uint64_t connectionId = 0;
    LuvConnection& connection = LuvConnection::get();
    ipc::ClientSession* session = connection.session();
    if (!session) {
        result = "not connected";
        return MS::kFailure;
    }
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    if (!tracker.active()) tracker.start();
    if (connection.connectionId() != connectionId) {
        connectionId = connection.connectionId();
        tracker.requestFullSync();
    }
    if (!session->tryAcquireSend(5000)) {
        result = "UE did not take the previous request";
        return MS::kFailure;
    }
    readUeEvents(*session);
    tracker.update();
    const uint32_t flags = tracker.fullSyncPending() ? protocol::kRequestFullSync : 0u;
    if (!writeRequest(*session, nullptr, ++seq, flags)) {
        result = "writing the request failed";
        return MS::kFailure;
    }
    const auto* header = reinterpret_cast<const protocol::RequestHeader*>(session->requestData());
    std::vector<std::byte> bytes(session->requestData(), session->requestData() + header->totalBytes);
    session->submit();
    tracker.commit();
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.asWChar(), L"wb") != 0 || !f) {
        result = "cannot write " + path;
        return MS::kFailure;
    }
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
    result = path;
    return MS::kSuccess;
}
}  // namespace

MSyntax LuvCommand::newSyntax() {
    MSyntax syntax;
    syntax.addFlag(kConnect[0], kConnect[1]);
    syntax.addFlag(kEditor[0], kEditor[1], MSyntax::kString);
    syntax.addFlag(kListEditors[0], kListEditors[1]);
    syntax.addFlag(kLastError[0], kLastError[1]);
    syntax.addFlag(kDisconnect[0], kDisconnect[1]);
    syntax.addFlag(kStatus[0], kStatus[1]);
    syntax.addFlag(kVerbose[0], kVerbose[1]);
    syntax.addFlag(kFullSync[0], kFullSync[1]);
    syntax.addFlag(kBake[0], kBake[1], MSyntax::kString);
    syntax.addFlag(kPullCamera[0], kPullCamera[1], MSyntax::kString);
    syntax.addFlag(kPickAsset[0], kPickAsset[1], MSyntax::kString);
    syntax.addFlag(kImportUeActors[0], kImportUeActors[1]);
    syntax.addFlag(kPickUeActors[0], kPickUeActors[1], MSyntax::kString);
    syntax.addFlag(kPickCallback[0], kPickCallback[1], MSyntax::kString);
    syntax.addFlag(kLoadLevel[0], kLoadLevel[1], MSyntax::kString);
    syntax.addFlag(kSettingsNode[0], kSettingsNode[1]);
    syntax.addFlag(kRenderWarmup[0], kRenderWarmup[1], MSyntax::kLong);
    syntax.addFlag(kEngineWarmup[0], kEngineWarmup[1], MSyntax::kLong);
    syntax.addFlag(kLightIntensityScale[0], kLightIntensityScale[1], MSyntax::kDouble);
    syntax.addFlag(kMaterialAttrs[0], kMaterialAttrs[1], MSyntax::kString);
    syntax.addFlag(kPickMaterial[0], kPickMaterial[1], MSyntax::kString);
    syntax.addFlag(kMaterialInfo[0], kMaterialInfo[1], MSyntax::kString);
    syntax.addFlag(kMaterialCallback[0], kMaterialCallback[1], MSyntax::kString);
    syntax.addFlag(kListUeMaterials[0], kListUeMaterials[1], MSyntax::kString);
    syntax.addFlag(kUeMaterials[0], kUeMaterials[1]);
    syntax.addFlag(kUeMaterialsSerial[0], kUeMaterialsSerial[1]);
    syntax.addFlag(kNotSent[0], kNotSent[1]);
    syntax.addFlag(kShowNotSent[0], kShowNotSent[1], MSyntax::kBoolean);
    syntax.addFlag(kSaveLevelWithScene[0], kSaveLevelWithScene[1], MSyntax::kBoolean);
    syntax.addFlag(kDebugExtract[0], kDebugExtract[1], MSyntax::kString);
    syntax.addFlag(kFile[0], kFile[1], MSyntax::kString);
    syntax.addFlag(kDebugTrack[0], kDebugTrack[1], MSyntax::kString);
    syntax.addFlag(kDebugRequest[0], kDebugRequest[1], MSyntax::kString);
    syntax.addFlag(kDebugSend[0], kDebugSend[1], MSyntax::kString);
    syntax.addFlag(kDebugSaveFrame[0], kDebugSaveFrame[1], MSyntax::kString);
    syntax.addFlag(kDebugUeLog[0], kDebugUeLog[1]);
    syntax.addFlag(kDebugDrawLog[0], kDebugDrawLog[1], MSyntax::kString);
    syntax.enableQuery(false);
    syntax.enableEdit(false);
    return syntax;
}

MStatus LuvCommand::doIt(const MArgList& args) {
    MStatus status;
    MArgDatabase db(syntax(), args, &status);
    if (!status) return status;  // Maya already reported the bad flag

    LuvConnection& connection = LuvConnection::get();

    if (db.isFlagSet(kListEditors[0])) {
        setResult(editorList());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kLastError[0])) {
        MString text;
        text.setUTF8(lastConnectError.c_str());
        setResult(text);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kConnect[0])) {
        uint32_t pid = 0;
        std::string error;
        if (db.isFlagSet(kEditor[0])) {
            MString name;
            db.getFlagArgument(kEditor[0], 0, name);
            pid = findEditor(name, error);
        }
        if (error.empty()) error = connection.connect(pid);
        if (error.empty()) {
            materialAttrs::reset();  // UE answers every slot again
            materialAttrs::forgetUeMaterials();
            // UE's materials, for matching shading groups to them by name.
            // Starting the tracker clears its queue, so it starts first.
            LuvSceneTracker& tracker = LuvSceneTracker::get();
            if (!tracker.active()) tracker.start();
            tracker.queueCommand(protocol::CommandKind::ListMaterials, 0, "");
            // The Live view asks UE for its first image now, not at the next user action.
            if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::scheduleRefreshAllViews();
        }
        lastConnectError = error;
        if (!error.empty()) MGlobal::displayWarning(MString("Live Unreal Viewport: ") + error.c_str());
        setResult(statusString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kDisconnect[0])) {
        connection.disconnect();
        // Nothing is sent any more: the scene callbacks go too (a recording
        // test keeps them).
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (tracker.active() && !tracker.recording()) tracker.stop();
        setResult(statusString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kMaterialCallback[0])) {
        // Python run after UE's MaterialInfo / MaterialPicked events; "" removes it.
        MString python;
        db.getFlagArgument(kMaterialCallback[0], 0, python);
        materialAttrs::setCallback(python);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kBake[0])) {
        // UE turns the mesh's current shape into a static mesh asset and
        // places it (Command BakeToStaticMesh, sent with the next request;
        // UE answers with a Log event naming the asset). Returns the node id.
        MString name;
        db.getFlagArgument(kBake[0], 0, name);
        MSelectionList list;
        MDagPath path;
        if (!list.add(name) || !list.getDagPath(0, path)) {
            displayError("no such DAG node: " + name);
            return MS::kFailure;
        }
        path.extendToShape();
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (!tracker.active()) tracker.start();
        tracker.update();
        const uint64_t id = tracker.meshNodeId(path);
        if (!id) {
            displayError(name + " is not sent to Unreal (hidden, Maya Only or not a mesh), so there is nothing to bake");
            return MS::kFailure;
        }
        tracker.queueCommand(protocol::CommandKind::BakeToStaticMesh, id);
        M3dView::scheduleRefreshAllViews();
        setResult(MString(std::to_string(id).c_str()));
        return MS::kSuccess;
    }
    if (db.isFlagSet(kMaterialAttrs[0]) || db.isFlagSet(kPickMaterial[0]) || db.isFlagSet(kMaterialInfo[0])) {
        const char* flag = db.isFlagSet(kMaterialAttrs[0]) ? kMaterialAttrs[0]
                           : db.isFlagSet(kPickMaterial[0]) ? kPickMaterial[0]
                                                            : kMaterialInfo[0];
        MString name;
        db.getFlagArgument(flag, 0, name);
        MObject group = materialAttrs::findShadingGroup(name);
        if (group.isNull()) {
            displayError("no such shading group: " + name);
            return MS::kFailure;
        }
        if (flag == kMaterialAttrs[0]) {
            // Adds luvUeMaterial and luvUeParams when missing; returns the group.
            MStatus st = materialAttrs::add(group);
            if (!st) {
                displayError("cannot add the material attributes to " + name);
                return st;
            }
            setResult(name);
            return MS::kSuccess;
        }
        if (flag == kMaterialInfo[0]) {
            setResult(materialAttrs::infoText(group));
            return MS::kSuccess;
        }
        // -pickMaterial: UE opens its material picker for this group's slot;
        // the pick comes back as a MaterialPicked event and lands in
        // luvUeMaterial.
        ipc::ClientSession* session = connection.session();
        if (!session) {
            displayError("not connected to Unreal: press Start Live in the Live Panel first");
            return MS::kFailure;
        }
        // Maya is in front; let the editor bring its picker window forward.
        if (uint32_t pid = session->serverPid()) AllowSetForegroundWindow(pid);
        LuvSceneTracker::get().queueCommand(protocol::CommandKind::OpenMaterialPicker, LuvGeometry::slotIdOf(group));
        M3dView::scheduleRefreshAllViews();
        setResult(statusString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kDebugExtract[0])) {
        MString shape, path, result;
        db.getFlagArgument(kDebugExtract[0], 0, shape);
        if (!db.isFlagSet(kFile[0])) {
            displayError("-debugExtract needs -file");
            return MS::kFailure;
        }
        db.getFlagArgument(kFile[0], 0, path);
        MStatus st = debugExtract(shape, path, result);
        if (!st) displayError(result);
        else setResult(result);
        return st;
    }
    if (db.isFlagSet(kDebugTrack[0])) {
        // Non-empty path: (re)start tracking the scene and record every draw
        // to that file; returns the time-dependent meshes. Empty: stop.
        MString path;
        db.getFlagArgument(kDebugTrack[0], 0, path);
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (path.length() == 0) {
            tracker.stop();
            return MS::kSuccess;
        }
        tracker.start();
        if (!tracker.setRecordFile(path)) {
            displayError("cannot write " + path);
            return MS::kFailure;
        }
        MStringArray names;
        for (const MString& name : tracker.timeDependentNames()) names.append(name);
        setResult(names);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kDebugRequest[0])) {
        MString path, result;
        db.getFlagArgument(kDebugRequest[0], 0, path);
        MStatus st = debugRequest(path, result);
        if (!st) displayError(result);
        else setResult(result);
        return st;
    }
    if (db.isFlagSet(kDebugSend[0])) {
        MString path, result;
        db.getFlagArgument(kDebugSend[0], 0, path);
        MStatus st = debugSend(path, result);
        if (!st) displayError(result);
        else setResult(result);
        return st;
    }
    if (db.isFlagSet(kDebugUeLog[0])) {
        // The last UE Log messages (tests).
        MStringArray lines;
        for (const std::string& line : recentUeLog()) lines.append(line.c_str());
        setResult(lines);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kDebugSaveFrame[0])) {
        MString folder, result;
        db.getFlagArgument(kDebugSaveFrame[0], 0, folder);
        if (!debugSaveUeFrame(folder, result)) {
            displayError(result);
            return MS::kFailure;
        }
        setResult(result);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kDebugDrawLog[0])) {
        MString path;
        db.getFlagArgument(kDebugDrawLog[0], 0, path);
        if (!debugDrawLog(path)) {
            displayError("cannot write " + path);
            return MS::kFailure;
        }
        return MS::kSuccess;
    }
    if (db.isFlagSet(kRenderWarmup[0]) || db.isFlagSet(kEngineWarmup[0])) {
        // Playblast warm-up counts, saved for later sessions; used from the
        // next playblast on. Returns both saved values.
        int renderWarmup = 0, engineWarmup = 0;
        if (db.isFlagSet(kRenderWarmup[0])) db.getFlagArgument(kRenderWarmup[0], 0, renderWarmup);
        if (db.isFlagSet(kEngineWarmup[0])) db.getFlagArgument(kEngineWarmup[0], 0, engineWarmup);
        if (renderWarmup < 0 || engineWarmup < 0) {
            displayError("-renderWarmup and -engineWarmup take a count of 0 or more");
            return MS::kFailure;
        }
        if (db.isFlagSet(kRenderWarmup[0])) LuvSettings::saveRenderWarmup(uint32_t(renderWarmup));
        if (db.isFlagSet(kEngineWarmup[0])) LuvSettings::saveEngineWarmup(uint32_t(engineWarmup));
        setResult(settingsString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kLightIntensityScale[0])) {
        // Saved for later sessions; the lights are sent again with the next draw.
        double scale = 1.0;
        db.getFlagArgument(kLightIntensityScale[0], 0, scale);
        if (!(scale >= 0.0)) {
            displayError("-lightIntensityScale takes a value of 0 or more");
            return MS::kFailure;
        }
        LuvSettings::saveLightIntensityScale(float(scale));
        M3dView::scheduleRefreshAllViews();
        setResult(double(LuvSettings::load().lightIntensityScale));
        return MS::kSuccess;
    }
    if (db.isFlagSet(kFullSync[0])) {
        LuvSceneTracker::get().requestFullSync();
        setResult(statusString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kSettingsNode[0])) {
        // The scene's luvSettings node, made when missing.
        const MObject node = LuvSettingsNode::findOrCreate();
        if (node.isNull()) {
            displayError("cannot create the luvSettings node");
            return MS::kFailure;
        }
        setResult(MFnDependencyNode(node).name());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kLoadLevel[0])) {
        // Stores the level on the scene's settings node and asks UE to open
        // it with the next request (UE keeps it when it is already open).
        MString path;
        db.getFlagArgument(kLoadLevel[0], 0, path);
        const MObject node = LuvSettingsNode::findOrCreate();
        if (node.isNull()) {
            displayError("cannot create the luvSettings node");
            return MS::kFailure;
        }
        MPlug(node, LuvSettingsNode::aLevelPath).setString(path);
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (!tracker.active()) tracker.start();
        // UE may ask to save its changes first: let it come to the front.
        if (ipc::ClientSession* session = LuvConnection::get().session())
            if (uint32_t pid = session->serverPid()) AllowSetForegroundWindow(pid);
        tracker.queueCommand(protocol::CommandKind::LoadLevel, 0, path.asUTF8());
        M3dView::scheduleRefreshAllViews();
        setResult(statusString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kListUeMaterials[0])) {
        // Asks UE for the materials under a folder ("" = /Game); the answer
        // replaces -ueMaterials and runs the material callback.
        MString folder;
        db.getFlagArgument(kListUeMaterials[0], 0, folder);
        if (!LuvSceneTracker::get().active()) LuvSceneTracker::get().start();
        LuvSceneTracker::get().queueCommand(protocol::CommandKind::ListMaterials, 0, folder.asUTF8());
        if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::scheduleRefreshAllViews();
        setResult(statusString());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kUeMaterialsSerial[0])) {
        // Changes with every material list UE sends, also an unchanged one;
        // 0 until the first one of this connection.
        setResult(materialAttrs::ueMaterialsSerial());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kUeMaterials[0])) {
        // The last material list UE sent (empty before the first one).
        setResult(materialAttrs::ueMaterials());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kNotSent[0])) {
        // Visible items UE does not get, as category and DAG path pairs:
        // {"gpuCache", "|set|setShape", "NURBS", "|lid|lidShape", ...}.
        const LuvSceneTracker& tracker = LuvSceneTracker::get();
        const std::vector<notSent::Item> items = tracker.active() ? tracker.notSentItems() : notSent::collect();
        MStringArray result;
        for (const notSent::Item& item : items) {
            result.append(item.category);
            result.append(item.path.fullPathName());
        }
        setResult(result);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kSaveLevelWithScene[0])) {
        // Saving the scene also saves, in UE, the level actors Maya moved
        // (kept across sessions).
        bool on = true;
        db.getFlagArgument(kSaveLevelWithScene[0], 0, on);
        levelSave::setEnabled(on);
        setResult(levelSave::enabled());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kShowNotSent[0])) {
        // The viewport line naming them (kept across sessions).
        bool on = true;
        db.getFlagArgument(kShowNotSent[0], 0, on);
        notSent::setShowInViewport(on);
        if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::scheduleRefreshAllViews();
        setResult(notSent::showInViewport());
        return MS::kSuccess;
    }
    if (db.isFlagSet(kPickAsset[0])) {
        // Opens UE's asset picker for a level, a texture, an Engine Actor
        // asset or a material; the chosen object path is passed to the -pickCallback
        // Python callable ("import mod; mod.func" works) once UE answers.
        // Returns the pick's id.
        MString kind, python;
        db.getFlagArgument(kPickAsset[0], 0, kind);
        if (db.isFlagSet(kPickCallback[0])) db.getFlagArgument(kPickCallback[0], 0, python);
        if (!assetPick::validKind(kind.asUTF8())) {
            displayError("-pickAsset takes level, texture, engineActor or material, not \"" + kind + "\"");
            return MS::kFailure;
        }
        ipc::ClientSession* session = connection.session();
        if (!session) {
            displayError("not connected to Unreal: press Start Live in the Live Panel first");
            return MS::kFailure;
        }
        if (kind == MString(std::string(protocol::kAssetKindMaterial).c_str()) &&
            session->control()->versionMinor < 14) {
            displayError("picking a material for the selection needs the newer Live Unreal Viewport plug-in in UE");
            return MS::kFailure;
        }
        // Maya is in front; let the editor bring its picker window forward.
        if (uint32_t pid = session->serverPid()) AllowSetForegroundWindow(pid);
        const uint64_t id = assetPick::begin(kind.asUTF8(), python);
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (!tracker.active()) tracker.start();
        tracker.queueCommand(protocol::CommandKind::OpenAssetPicker, id, kind.asUTF8());
        if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::scheduleRefreshAllViews();
        setResult(int(id));
        return MS::kSuccess;
    }
    if (db.isFlagSet(kPickUeActors[0])) {
        // "x0 y0 x1 y1 s": asks UE which level actors its last image shows in
        // that rectangle (0..1 from the top-left corner; s = 1 for a click),
        // as a click in the live view does. Returns their GUIDs, then the
        // round trip in ms as the last item.
        MString rect;
        db.getFlagArgument(kPickUeActors[0], 0, rect);
        MStringArray words;
        rect.split(' ', words);
        if (!connection.session() || words.length() != 5) {
            displayError(connection.session() ? "-pickUeActors needs five numbers: x0 y0 x1 y1 single"
                                              : "not connected to Unreal: press Start Live in the Live Panel first");
            return MS::kFailure;
        }
        std::vector<levelPick::Hit> hits;
        double ms = 0.0;
        if (!levelPick::pick(words[0].asDouble(), words[1].asDouble(), words[2].asDouble(), words[3].asDouble(),
                             words[4].asInt() != 0, hits, &ms)) {
            displayError("UE did not answer the pick; check that the Unreal Editor is responding, then click again");
            return MS::kFailure;
        }
        MStringArray out;
        for (const levelPick::Hit& hit : hits) out.append(MString(hit.guid.c_str()));
        out.append(MString() + ms);
        setResult(out);
        return MS::kSuccess;
    }
    if (db.isFlagSet(kImportUeActors[0])) {
        // Brings the actors selected in UE's editor into Maya as luvLevelActor
        // nodes (Command(ImportSelectedActors); UE answers with one
        // LevelActorInfo event per actor). Returns the import's id.
        if (!connection.session()) {
            displayError("not connected to Unreal: press Start Live in the Live Panel first");
            return MS::kFailure;
        }
        const uint64_t id = levelActors::beginImport();
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (!tracker.active()) tracker.start();
        tracker.queueCommand(protocol::CommandKind::ImportSelectedActors, id);
        if (MGlobal::mayaState() == MGlobal::kInteractive) M3dView::scheduleRefreshAllViews();
        setResult(int(id));
        return MS::kSuccess;
    }
    if (db.isFlagSet(kPullCamera[0])) {
        // Moves a Maya camera to UE's viewport camera: Command(PullUeCamera)
        // goes out with the next request, UE answers with a UeCamera event.
        // "" means the camera of the active view.
        MString name;
        db.getFlagArgument(kPullCamera[0], 0, name);
        MDagPath path;
        if (name.length() == 0) {
            if (MGlobal::mayaState() != MGlobal::kInteractive ||
                M3dView::active3dView().getCamera(path) != MS::kSuccess) {
                displayError("no active view; name the camera");
                return MS::kFailure;
            }
        } else {
            MSelectionList list;
            if (!list.add(name) || !list.getDagPath(0, path)) {
                displayError("no such DAG node: " + name);
                return MS::kFailure;
            }
        }
        path.extendToShape();
        if (!path.hasFn(MFn::kCamera)) {
            displayError(path.partialPathName() + " is not a camera");
            return MS::kFailure;
        }
        if (!connection.session()) {
            displayError("not connected to Unreal: press Start Live in the Live Panel first");
            return MS::kFailure;
        }
        cameraPull::setTarget(path);
        LuvSceneTracker& tracker = LuvSceneTracker::get();
        if (!tracker.active()) tracker.start();
        tracker.queueCommand(protocol::CommandKind::PullUeCamera, 0);
        M3dView::scheduleRefreshAllViews();
        MDagPath transform = path;
        transform.pop();
        setResult(transform.partialPathName());  // the camera's transform
        return MS::kSuccess;
    }
    // -status, or no flag at all; -verbose adds the timing counters
    if (db.isFlagSet(kVerbose[0])) {
        const LuvSceneTracker& tracker = LuvSceneTracker::get();
        MString counts = MString(" meshFramesMapped=") + std::to_string(tracker.meshFramesMapped()).c_str() +
                         " meshFramesExtracted=" + std::to_string(tracker.meshFramesExtracted()).c_str() +
                         " meshFramesFromLayout=" + std::to_string(tracker.meshFramesFromLayout()).c_str() +
                         " levelSavePending=" + (levelSave::pending() ? "1" : "0");
        if (const ipc::ClientSession* session = connection.session()) {
            const uint32_t pid = session->serverPid();
            std::string project;
            for (const ipc::ServerInfo& e : LuvConnection::editors()) {
                if (e.pid == pid) project = e.projectName;
            }
            MString editor;
            editor.setUTF8((" editor=" + std::to_string(pid) + " project=" + (project.empty() ? "-" : project)).c_str());
            counts += editor;
        }
        setResult(statusString() + " " + settingsString() + " " + sceneSettingsString() + " " + verboseStatus() +
                  counts);
    } else {
        setResult(statusString());
    }
    return MS::kSuccess;
}

}  // namespace luv

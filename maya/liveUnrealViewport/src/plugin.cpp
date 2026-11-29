// Plugin entry points for liveUnrealViewport.mll.
#include <maya/MFnPlugin.h>
#include <maya/MGlobal.h>
#include <maya/MDrawRegistry.h>
#include <maya/MViewport2Renderer.h>

#include "LuvCommand.h"
#include "LuvConnection.h"
#include "LuvEngineActorNode.h"
#include "LuvIdle.h"
#include "LuvLevelActorNode.h"
#include "LuvLevelSave.h"
#include "LuvProtocol.h"
#include "LuvRenderOverride.h"
#include "LuvSceneTracker.h"
#include "LuvSettingsNode.h"

namespace {
const char* kVendor = "Live Unreal Viewport";
const char* kVersion = "0.1";
luv::LuvRenderOverride* gOverride = nullptr;
}  // namespace

MStatus initializePlugin(MObject obj) {
    MFnPlugin plugin(obj, kVendor, kVersion, "Any");
    luv::idle::unloaded() = false;
    MStatus status = plugin.registerCommand(luv::LuvCommand::kName, luv::LuvCommand::creator, luv::LuvCommand::newSyntax);
    if (!status) {
        status.perror("registerCommand liveUnrealViewport");
        return status;
    }
    status = plugin.registerNode(luv::LuvEngineActorNode::kTypeName, luv::LuvEngineActorNode::kId,
                                 luv::LuvEngineActorNode::creator, luv::LuvEngineActorNode::initialize,
                                 MPxNode::kLocatorNode, &luv::LuvEngineActorNode::kDrawClassification);
    if (!status) {
        status.perror("registerNode luvEngineActor");
        return status;
    }
    status = plugin.registerNode(luv::LuvLevelActorNode::kTypeName, luv::LuvLevelActorNode::kId,
                                 luv::LuvLevelActorNode::creator, luv::LuvLevelActorNode::initialize,
                                 MPxNode::kLocatorNode, &luv::LuvLevelActorNode::kDrawClassification);
    if (!status) {
        status.perror("registerNode luvLevelActor");
        return status;
    }
    status = plugin.registerNode(luv::LuvSettingsNode::kTypeName, luv::LuvSettingsNode::kId,
                                 luv::LuvSettingsNode::creator, luv::LuvSettingsNode::initialize);
    if (!status) {
        status.perror("registerNode luvSettings");
        return status;
    }
    status = MHWRender::MDrawRegistry::registerDrawOverrideCreator(luv::LuvEngineActorNode::kDrawClassification,
                                                                   luv::LuvEngineActorNode::kDrawRegistrantId,
                                                                   luv::LuvEngineActorDrawOverride::creator);
    if (!status) status.perror("registerDrawOverrideCreator luvEngineActor");
    status = MHWRender::MDrawRegistry::registerDrawOverrideCreator(luv::LuvLevelActorNode::kDrawClassification,
                                                                   luv::LuvLevelActorNode::kDrawRegistrantId,
                                                                   luv::LuvLevelActorDrawOverride::creator);
    if (!status) status.perror("registerDrawOverrideCreator luvLevelActor");

    // Shaders sit in a "shaders" folder next to the plug-in.
    luv::LuvRenderOverride::setShaderFolder(plugin.loadPath() + "/shaders");
    if (MHWRender::MRenderer* renderer = MHWRender::MRenderer::theRenderer()) {
        gOverride = new luv::LuvRenderOverride(luv::LuvRenderOverride::kName);
        renderer->registerOverride(gOverride);
    }
    luv::levelSave::install();
    // The "Live Unreal" menu (scripts/luv_menu.py in the Maya module).
    if (MGlobal::mayaState() == MGlobal::kInteractive)
        MGlobal::executePythonCommandOnIdle("try:\n    import luv_menu\n    luv_menu.install()\nexcept ImportError:\n    pass");
    return MS::kSuccess;
}

MStatus uninitializePlugin(MObject obj) {
    MFnPlugin plugin(obj);
    if (MGlobal::mayaState() == MGlobal::kInteractive)
        MGlobal::executePythonCommand("import sys\nif 'luv_menu' in sys.modules:\n    sys.modules['luv_menu'].remove()");
    luv::levelSave::uninstall();
    luv::LuvConnection::get().disconnect();
    luv::LuvSceneTracker::get().stop();
    if (gOverride) {
        if (MHWRender::MRenderer* renderer = MHWRender::MRenderer::theRenderer()) renderer->deregisterOverride(gOverride);
        delete gOverride;
        gOverride = nullptr;
    }
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(luv::LuvEngineActorNode::kDrawClassification,
                                                            luv::LuvEngineActorNode::kDrawRegistrantId);
    MHWRender::MDrawRegistry::deregisterDrawOverrideCreator(luv::LuvLevelActorNode::kDrawClassification,
                                                            luv::LuvLevelActorNode::kDrawRegistrantId);
    plugin.deregisterNode(luv::LuvSettingsNode::kId);
    plugin.deregisterNode(luv::LuvLevelActorNode::kId);
    MStatus status = plugin.deregisterNode(luv::LuvEngineActorNode::kId);
    if (!status) status.perror("deregisterNode luvEngineActor");
    status = plugin.deregisterCommand(luv::LuvCommand::kName);
    if (!status) status.perror("deregisterCommand liveUnrealViewport");
    // A task still waiting in Maya's idle queue would run after the unload:
    // the plug-in's code stays in memory for it, and the task does nothing.
    luv::idle::unloaded() = true;
    if (luv::idle::pendingCount() > 0) {
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&luv::idle::runTask), &self);
    }
    return status;
}

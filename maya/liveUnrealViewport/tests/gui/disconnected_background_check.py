"""Background of the Live viewport while UE is not connected, run inside interactive Maya.

Started by tools/run-maya-gui-check.ps1 -Script disconnected_background_check.py;
scored by analyze_disconnected_background.py <output folder>.
Without UE the Live panel must draw Maya's own background, as Viewport 2.0
does: the background color, or the gradient when it is on. Each background is
saved as drawn by Viewport 2.0 (vp2_*) and by the Live panel in a new scene
(live_new_*). With the gradient, the Live panel is also saved after the scene
is saved and opened again (live_reopened_gradient) and after connecting to
fake-ue and disconnecting (live_after_disconnect_gradient).

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_IPC_SUFFIX.
"""
import json
import os
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils

OVERRIDE = "liveUnrealViewportOverride"
PANEL = "modelPanel4"


def capture(out, name):
    for _ in range(10):
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.05)
    # The panel as shown on screen, read back after a draw.
    from maya.api import OpenMaya as om
    from maya.api import OpenMayaUI as omui
    view = omui.M3dView.getM3dViewFromModelPanel(PANEL)
    view.refresh(False, True)
    image = om.MImage()
    view.readColorBuffer(image, True)
    image.writeToFile(os.path.join(out, name + ".png"), "png")


def set_background(gradient):
    cmds.displayRGBColor("background", 0.631, 0.631, 0.631)
    cmds.displayRGBColor("backgroundTop", 0.535, 0.617, 0.702)
    cmds.displayRGBColor("backgroundBottom", 0.052, 0.052, 0.052)
    cmds.optionVar(intValue=("displayViewportGradient", int(gradient)))
    cmds.displayPref(displayGradient=gradient)


def both_renderers(out, tag):
    cmds.modelEditor(PANEL, edit=True, rendererOverrideName="")
    capture(out, "vp2_" + tag)
    cmds.modelEditor(PANEL, edit=True, rendererOverrideName=OVERRIDE)
    capture(out, "live_new_" + tag)


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False}
    try:
        cmds.loadPlugin("liveUnrealViewport", quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        cmds.file(new=True, force=True)
        cmds.polyCube(width=5, height=5, depth=5)
        cmds.select(clear=True)
        mel.eval('setNamedPanelLayout "Single Perspective View"')
        cmds.setFocus(PANEL)

        set_background(False)
        both_renderers(out, "color")
        set_background(True)
        both_renderers(out, "gradient")

        scene = os.path.join(out, "scene.ma").replace("\\", "/")
        cmds.file(rename=scene)
        cmds.file(save=True, type="mayaAscii", force=True)
        cmds.file(new=True, force=True)
        cmds.file(scene, open=True, force=True)
        cmds.setFocus(PANEL)
        result["reopenedRenderer"] = cmds.modelEditor(PANEL, query=True, rendererOverrideName=True)
        capture(out, "live_reopened_gradient")

        deadline = time.time() + 10
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.2)
        result["connected"] = cmds.liveUnrealViewport(status=True)
        capture(out, "live_connected")
        cmds.liveUnrealViewport(disconnect=True)
        capture(out, "live_after_disconnect_gradient")
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


maya.utils.executeDeferred(run)

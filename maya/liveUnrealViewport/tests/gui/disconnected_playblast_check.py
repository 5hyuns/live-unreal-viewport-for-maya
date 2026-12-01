"""Playblast background of the Live viewport while UE is not connected, run inside interactive Maya.

Started by tools/run-maya-gui-check.ps1 -Script disconnected_playblast_check.py;
scored by analyze_disconnected_playblast.py <output folder>.
Without UE every frame of a playblast through the Live panel must show Maya's
own background, as a Viewport 2.0 playblast does: the background color, or the
gradient when it is on, not only the first frame. Frames 1-4 of an animated
cube are playblast to PNG through Viewport 2.0 (vp2_*) and through the Live
panel (live_*) for each background; the gradient is playblast once more after
connecting to fake-ue and disconnecting (live_after_disconnect_gradient).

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


def set_background(gradient):
    cmds.displayRGBColor("background", 0.631, 0.631, 0.631)
    cmds.displayRGBColor("backgroundTop", 0.535, 0.617, 0.702)
    cmds.displayRGBColor("backgroundBottom", 0.052, 0.052, 0.052)
    cmds.optionVar(intValue=("displayViewportGradient", int(gradient)))
    cmds.displayPref(displayGradient=gradient)


def playblast(out, name, override):
    cmds.modelEditor(PANEL, edit=True, rendererOverrideName=override)
    cmds.setFocus(PANEL)
    base = os.path.join(out, name).replace("\\", "/")
    cmds.playblast(startTime=1, endTime=4, format="image", compression="png", filename=base,
                   forceOverwrite=True, viewer=False, showOrnaments=False, percent=100,
                   widthHeight=(960, 540), framePadding=4)


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False}
    try:
        cmds.loadPlugin("liveUnrealViewport", quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        cmds.file(new=True, force=True)
        cube = cmds.polyCube(width=5, height=5, depth=5)[0]
        cmds.setKeyframe(cube, attribute="rotateY", time=1, value=0)
        cmds.setKeyframe(cube, attribute="rotateY", time=4, value=45)
        cmds.select(clear=True)
        mel.eval('setNamedPanelLayout "Single Perspective View"')

        for tag, gradient in (("color", False), ("gradient", True)):
            set_background(gradient)
            playblast(out, "vp2_" + tag, "")
            playblast(out, "live_" + tag, OVERRIDE)

        deadline = time.time() + 10
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.2)
        result["connected"] = cmds.liveUnrealViewport(status=True)
        cmds.liveUnrealViewport(disconnect=True)
        playblast(out, "live_after_disconnect_gradient", OVERRIDE)
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


maya.utils.executeDeferred(run)

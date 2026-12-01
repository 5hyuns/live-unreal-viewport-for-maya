"""Manipulators of the Live viewport under camera moves, run inside interactive Maya.

Started by tools/run-maya-gui-check.ps1 -Script manipulator_view_check.py;
scored by analyze_manipulator_view.py <output folder>.
A selected cube with the move, rotate and scale tools and with pivot editing
is saved for three camera orbits, through Viewport 2.0 (vp2_*) and through
the Live panel (live_*), UE not connected. The manipulators must look the same
in both.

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
TOOLS = [("move", "moveSuperContext", False), ("rotate", "RotateSuperContext", False),
         ("scale", "scaleSuperContext", False), ("pivot", "moveSuperContext", True)]
ORBITS = [(0, 0), (40, 0), (40, 25)]


def capture(out, name):
    for _ in range(10):
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.05)
    from maya.api import OpenMaya as om
    from maya.api import OpenMayaUI as omui
    view = omui.M3dView.getM3dViewFromModelPanel(PANEL)
    view.refresh(False, True)
    image = om.MImage()
    view.readColorBuffer(image, True)
    image.writeToFile(os.path.join(out, name + ".png"), "png")


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False}
    try:
        cmds.loadPlugin("liveUnrealViewport", quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        cmds.file(new=True, force=True)
        cube = cmds.polyCube(width=5, height=5, depth=5)[0]
        mel.eval('setNamedPanelLayout "Single Perspective View"')
        cmds.setFocus(PANEL)
        for tool, context, pivot in TOOLS:
            cmds.select(cube, replace=True)
            cmds.setToolTo(context)
            if pivot:
                cmds.ctxEditMode()
            for yaw, pitch in ORBITS:
                cmds.viewSet("persp", home=True)
                cmds.camera("persp", edit=True, position=(30, 22, 30), worldCenterOfInterest=(0, 0, 0))
                cmds.viewLookAt("persp", position=(0, 0, 0))
                if yaw or pitch:
                    cmds.orbit("persp", horizontalAngle=yaw, verticalAngle=pitch)
                for renderer, override in (("vp2", ""), ("live", OVERRIDE)):
                    cmds.modelEditor(PANEL, edit=True, rendererOverrideName=override)
                    capture(out, "%s_%s_%d_%d" % (renderer, tool, yaw, pitch))
            if pivot:
                cmds.ctxEditMode()
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


maya.utils.executeDeferred(run)

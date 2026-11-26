"""Normal-map check: a tangent-space normal map lights a streamed mesh as it
lights the same plane as a UE static mesh.

Started by tools/run-e2e-check.ps1 -Script normal_map_check.py -Level /Game/LuvTests/L_NormalTest
(see analyze_normal_map.py). L_NormalTest holds four engine planes with
M_LuvTestNormalTilt (its normal leans toward +U) turned 0/90/180/270 degrees.
Maya adds four 100 cm planes with the same material whose UVs are turned
0/90/180/270 degrees, so their normals lean four different ways too. Saves UE's
image (-debugSaveFrame) and, in result.json, where each plane's centre is in it.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import traceback

import maya.api.OpenMaya as om
import maya.api.OpenMayaUI as omui
import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
MATERIAL = "/Game/LuvTests/Materials/M_LuvTestNormalTilt.M_LuvTestNormalTilt"
ANGLES = (0, 90, 180, 270)
X = (-300, -100, 100, 300)
MAYA_Z = -100   # Maya planes: UE y = -100
UE_Z = -300     # the level's planes: UE y = -300 (Maya z)


def screen_point(view, point):
    x, y, _ = view.worldToView(om.MPoint(*point))
    return [x, view.portHeight() - 1 - y]  # image rows run down


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="tiltSG")
        shader = cmds.shadingNode("lambert", asShader=True, name="tiltL")
        cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
        cmds.liveUnrealViewport(materialAttrs=group)
        cmds.setAttr(group + ".luvUeMaterial", MATERIAL, type="string")
        for x, angle in zip(X, ANGLES):
            plane = cmds.polyPlane(width=100, height=100, subdivisionsX=1, subdivisionsY=1,
                                   name="uvTurned%d" % angle)[0]
            cmds.move(x, 0, MAYA_Z, plane)
            if angle:
                cmds.polyEditUV(plane + ".map[*]", rotation=True, angle=angle, pivotU=0.5, pivotV=0.5)
            cmds.sets(plane, edit=True, forceElement=group)
        _, camera = cmds.camera(name="topCam")
        cmds.viewPlace(camera, eye=(0, 1100, 150), lookAt=(0, 0, -200))
        connect()
        _, panel = make_panel(camera, "normal map")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        refresh(6.0)
        view = omui.M3dView.getM3dViewFromModelPanel(panel)
        result["maya"] = [screen_point(view, (x, 0, MAYA_Z)) for x in X]
        result["ue"] = [screen_point(view, (x, 0, UE_Z)) for x in X]
        result["size"] = [view.portWidth(), view.portHeight()]
        folder = os.path.join(OUT, "ue")
        os.makedirs(folder, exist_ok=True)
        result["saved"] = cmds.liveUnrealViewport(debugSaveFrame=folder)
        refresh(1.0)
        result["saved"] = cmds.liveUnrealViewport(debugSaveFrame=folder)
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

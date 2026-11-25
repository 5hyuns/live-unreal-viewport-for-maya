"""Viewport compositing check, run inside interactive Maya against fake-ue.

Started by tools/run-maya-gui-check.ps1. Builds a scene where a Maya plane
sits 500 cm in front of the camera, shows the viewport through the
liveUnrealViewportOverride renderer, saves the viewport image and quits.

fake-ue draws a checkerboard whose depth rises from 100 cm (left) to 1000 cm
(right), with the top 10 % of rows at +inf. So the plane must be hidden left
of 44.4 % of the width, visible right of it, and visible everywhere in the
top band.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_IPC_SUFFIX.
"""
import json
import os
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        # LUV_GUI_COLOR_MANAGEMENT=0 shows the raw pixel values without Maya's view transform.
        if os.environ.get("LUV_GUI_COLOR_MANAGEMENT") == "0":
            cmds.colorManagementPrefs(edit=True, cmEnabled=False)
        result["colorManagement"] = cmds.colorManagementPrefs(query=True, cmEnabled=True)

        cam, cam_shape = cmds.camera(focalLength=35.0)
        cmds.xform(cam, translation=(0, 0, 0), rotation=(0, 0, 0))
        cmds.setAttr(cam_shape + ".nearClipPlane", 1.0)
        cmds.setAttr(cam_shape + ".farClipPlane", 100000.0)
        plane = cmds.polyPlane(width=6000, height=6000, axis=(0, 0, 1), subdivisionsX=1, subdivisionsY=1)[0]
        cmds.xform(plane, translation=(0, 0, -500))
        # Maya draws the plane (it checks the depth test against UE's depth).
        plane_shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
        cmds.addAttr(plane_shape, longName="luvMayaOnly", attributeType="bool")
        cmds.setAttr(plane_shape + ".luvMayaOnly", True)
        cmds.select(clear=True)

        mel.eval('setNamedPanelLayout "Single Perspective View"')
        panel = "modelPanel4"
        cmds.modelPanel(panel, edit=True, camera=cam)
        cmds.modelEditor(panel, edit=True, grid=False, displayAppearance="smoothShaded",
                         rendererOverrideName="liveUnrealViewportOverride")
        cmds.setFocus(panel)

        deadline = time.time() + 10
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.2)
        result["connected"] = cmds.liveUnrealViewport(status=True)

        for _ in range(30):
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.05)

        image = os.path.join(out, "viewport.png")
        cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
        result["image"] = image
        result["renderer"] = cmds.modelEditor(panel, query=True, rendererOverrideName=True)
        result["device"] = os.environ.get("MAYA_VP2_DEVICE_OVERRIDE", "default")
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


with open(os.path.join(os.environ["LUV_GUI_OUT"], "started.txt"), "w") as _marker:
    _marker.write("composite_check started\n")
maya.utils.executeDeferred(run)

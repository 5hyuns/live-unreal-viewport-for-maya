"""Streamed meshes in the viewport passes, run inside interactive Maya
against fake-ue.

Started by `tools/run-maya-gui-check.ps1 -Script passes_check.py`; score the
images with `python analyze_passes.py <output folder>`.

Scene: a camera at the origin looking down -Z and three 30 cm cubes 500 cm
away, all on fake-ue's depth ramp (100 cm at the left edge to 1000 cm at the
right):
  - red, streamed, right of center: UE would draw it; fake-ue draws no meshes,
    so it must not appear while connected
  - green, luvMayaOnly, right of center: in front of the fake depth, visible
  - green, luvMayaOnly, left: behind the fake depth, hidden
Shots: connected with nothing selected, with the red cube selected, after
deselecting it, and after disconnecting.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_IPC_SUFFIX.
"""
import json
import os
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils


def flat_shader(name, rgb):
    shader = cmds.shadingNode("surfaceShader", asShader=True, name=name)
    cmds.setAttr(shader + ".outColor", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    return group


def cube(name, x, group, maya_only):
    transform = cmds.polyCube(width=30, height=30, depth=30, name=name)[0]
    cmds.xform(transform, translation=(x, 0, -500))
    cmds.sets(transform, edit=True, forceElement=group)
    if maya_only:
        shape = cmds.listRelatives(transform, shapes=True, fullPath=True)[0]
        cmds.addAttr(shape, longName="luvMayaOnly", attributeType="bool")
        cmds.setAttr(shape + ".luvMayaOnly", True)
    return transform


def shoot(out, name, panel):
    for _ in range(20):
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.05)
    image = os.path.join(out, name + ".png")
    cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
    return image


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False, "shots": {}}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)

        cam, cam_shape = cmds.camera(focalLength=35.0)
        cmds.xform(cam, translation=(0, 0, 0), rotation=(0, 0, 0))
        cmds.setAttr(cam_shape + ".nearClipPlane", 1.0)
        cmds.setAttr(cam_shape + ".farClipPlane", 100000.0)
        red = flat_shader("luvRed", (1, 0, 0))
        green = flat_shader("luvGreen", (0, 1, 0))
        streamed = cube("luvStreamed", 128, red, False)
        cube("luvMayaOnlyFront", 51, green, True)
        cube("luvMayaOnlyBehind", -154, green, True)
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

        result["shots"]["none"] = shoot(out, "connected_none", panel)
        cmds.select(streamed)
        result["shots"]["selected"] = shoot(out, "connected_selected", panel)
        cmds.select(clear=True)
        result["shots"]["deselected"] = shoot(out, "connected_deselected", panel)
        cmds.liveUnrealViewport(disconnect=True)
        result["shots"]["disconnected"] = shoot(out, "disconnected", panel)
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
    _marker.write("passes_check started\n")
maya.utils.executeDeferred(run)

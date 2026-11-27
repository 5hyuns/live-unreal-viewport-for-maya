"""Check: a mesh moved by a deformer gets the same motion blur in UE as a mesh
moved by its transform.

Started by tools/run-e2e-check.ps1 -Script motion_blur_check.py -Level /Game/LuvTests/L_MeshTest.
Two 60 x 40 cm cards facing the camera (no side faces to blur the
edges when still) cross the view from left to right over frames 1-MOVE_END
(film, 24 fps) and stand still until LAST:
  rigid     above, moved by its own translateX keys
  deformed  below, its transform still, its vertices moved by a cluster with
            the same keys
The camera is still. A playblast of FIRST-LAST with the override on saves
each UE frame it showed (ue/ue_<frame>.png) through a time-change callback.
tests/gui/analyze_motion_blur.py scores how wide the moving edges smear.
Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT;
LUV_MB_SHUTTER=<degrees> turns Shutter from camera on with that shutter angle
on the camera (the blur width follows it: 360 is twice 180).
"""
import json
import os
import sys
import time
import traceback

import maya.api.OpenMaya as om
import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
FIRST, MOVE_END, LAST = 1, 30, 40
SIZE = (1280, 720)
START_X, END_X = -300.0, 300.0  # 20 cm per frame
ROWS = {"rigid": 120.0, "deformed": 40.0}  # card centre heights (Maya Y): against the bright sky near the horizon


def lambert(name, rgb):
    shader = cmds.shadingNode("lambert", asShader=True, name=name)
    cmds.setAttr(shader + ".color", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    return group


def key_x(node, attribute, start, end):
    cmds.setKeyframe(node, attribute=attribute, time=FIRST, value=start, inTangentType="linear", outTangentType="linear")
    cmds.setKeyframe(node, attribute=attribute, time=MOVE_END, value=end, inTangentType="linear", outTangentType="linear")


def build():
    cmds.file(new=True, force=True)
    cmds.currentUnit(time="film")
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST)
    rigid = cmds.polyPlane(width=60, height=40, axis=(0, 0, 1), subdivisionsX=1, subdivisionsY=1, name="luvRigidCard")[0]
    cmds.setAttr(rigid + ".translateY", ROWS["rigid"])
    cmds.sets(rigid, edit=True, forceElement=lambert("luvBlurGrey", (0.8, 0.8, 0.8)))
    key_x(rigid, "translateX", START_X, END_X)

    deformed = cmds.polyPlane(width=60, height=40, axis=(0, 0, 1), subdivisionsX=1, subdivisionsY=1, name="luvDeformedCard")[0]
    cmds.setAttr(deformed + ".translateY", ROWS["deformed"])
    cmds.sets(deformed, edit=True, forceElement="luvBlurGreySG")
    _, handle = cmds.cluster(deformed, name="luvBlurCluster")
    key_x(handle, "translateX", START_X, END_X)

    _, camera = cmds.camera(focalLength=35.0, name="luvBlurCam")
    cmds.viewPlace(camera, eye=(0, 0, 900), lookAt=(0, 0, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    shutter = os.environ.get("LUV_MB_SHUTTER")
    if shutter:
        cmds.setAttr(camera + ".shutterAngle", float(shutter))
        node = cmds.liveUnrealViewport(settingsNode=True)
        cmds.setAttr(node + ".shutterFromCamera", True)
    cmds.select(clear=True)
    return camera


def playblast_ue(panel, folder):
    os.makedirs(folder, exist_ok=True)
    saves = []

    def save_shown(*_):
        saves.append(cmds.liveUnrealViewport(debugSaveFrame=folder))

    cmds.liveUnrealViewport(debugSaveFrame=folder)  # arms the frame copy
    callback = om.MDGMessage.addTimeChangeCallback(save_shown)
    start = time.time()
    try:
        cmds.playblast(filename=os.path.join(folder, "blast", "frame"), viewer=False, percent=100, forceOverwrite=True,
                       showOrnaments=False, editorPanelName=panel, format="image", compression="png",
                       widthHeight=SIZE, startTime=FIRST, endTime=LAST)
    finally:
        om.MMessage.removeCallback(callback)
    save_shown()
    return time.time() - start, saves


def run():
    result = {"ok": False, "size": list(SIZE), "first": FIRST, "moveEnd": MOVE_END, "last": LAST}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        result["shutter"] = os.environ.get("LUV_MB_SHUTTER", "")
        if os.path.normcase(os.path.abspath(result["plugin"])) != os.path.normcase(os.path.abspath(os.environ["LUV_PLUGIN_PATH"])):
            raise RuntimeError("another liveUnrealViewport plug-in is loaded: " + result["plugin"])
        camera = build()
        _, panel = make_panel(camera, "luv check")
        result["connected"] = connect()
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        for _ in range(40):  # first UE frames: buffers and shaders
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.1)
        seconds, saves = playblast_ue(panel, os.path.join(OUT, "ue"))
        result["seconds"] = round(seconds, 2)
        result["saves"] = saves
        result["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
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


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("motion_blur_check started\n")
maya.utils.executeDeferred(run)

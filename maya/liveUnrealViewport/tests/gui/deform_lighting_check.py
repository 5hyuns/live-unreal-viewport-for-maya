"""Check: in a playblast, the lighting on a deforming character settles as on
the still scene around it, frame after frame, instead of crawling with
temporal noise.

Started by tools/run-e2e-check.ps1 -Script deform_lighting_check.py -Level /Game/LuvTests/L_MeshTest
(UE's default temporal anti-aliasing and Lumen stay on).
Scored by analyze_deform_lighting.py.

Scene: the test character of luv_character.py (skinCluster, blendShape and
lattice, keyed over FIRST-LAST) in a grey lambert, standing on a green floor
beside a low red wall, so its indirect light comes from both.
Steps:
  blast    one playblast of FIRST-LAST with the override on; a time-change
           callback saves the UE frame last shown (-debugSaveFrame) into
           blast/, so blast/ue_<frame>.png is what each frame showed.
  still    for each frame of STILL_FRAMES, a playblast of that frame alone
           (a camera cut: UE renders it after its camera-cut warm-up passes
           from a fresh history), saved into still/<frame>/. This is the
           frame as it looks settled.
Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.api.OpenMaya as om
import maya.cmds as cmds

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_character import build_character  # noqa: E402
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 48
STILL_FRAMES = (12, 24, 36, 48)
SIZE = (1280, 720)


def lambert(name, rgb):
    shader = cmds.shadingNode("lambert", asShader=True, name=name)
    cmds.setAttr(shader + ".color", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    return group


def build():
    body, camera = build_character(48, 24, FIRST, LAST)
    cmds.currentUnit(time="film")
    cmds.sets(body, edit=True, forceElement=lambert("luvLitGrey", (0.7, 0.7, 0.7)))
    floor = cmds.polyPlane(width=1200, height=1200, subdivisionsX=1, subdivisionsY=1, name="luvGreenFloor")[0]
    cmds.sets(floor, edit=True, forceElement=lambert("luvLitGreen", (0.1, 0.6, 0.1)))
    wall = cmds.polyCube(width=10, height=60, depth=1200, name="luvRedWall")[0]
    cmds.xform(wall, translation=(-150, 30, 0))
    cmds.sets(wall, edit=True, forceElement=lambert("luvLitRed", (0.7, 0.08, 0.05)))
    cmds.select(clear=True)
    return camera


def playblast_ue(panel, folder, start, end):
    os.makedirs(folder, exist_ok=True)
    saves = []

    def save_shown(*_):
        saves.append(cmds.liveUnrealViewport(debugSaveFrame=folder))

    cmds.liveUnrealViewport(debugSaveFrame=folder)  # arms the frame copy
    callback = om.MDGMessage.addTimeChangeCallback(save_shown)
    begin = time.time()
    try:
        cmds.playblast(filename=os.path.join(folder, "blast", "frame"), viewer=False, percent=100, forceOverwrite=True,
                       showOrnaments=False, editorPanelName=panel, format="image", compression="png",
                       widthHeight=SIZE, startTime=start, endTime=end)
    finally:
        om.MMessage.removeCallback(callback)
    save_shown()
    return time.time() - begin, saves


def run():
    result = {"ok": False, "size": list(SIZE), "first": FIRST, "last": LAST, "still": list(STILL_FRAMES)}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        if os.path.normcase(os.path.abspath(result["plugin"])) != os.path.normcase(os.path.abspath(os.environ["LUV_PLUGIN_PATH"])):
            raise RuntimeError("another liveUnrealViewport plug-in is loaded: " + result["plugin"])
        camera = build()
        _, panel = make_panel(camera, "luv check")
        result["connected"] = connect()
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        for _ in range(40):  # first UE frames: buffers and shaders
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.1)
        seconds, _ = playblast_ue(panel, os.path.join(OUT, "blast"), FIRST, LAST)
        result["seconds"] = round(seconds, 2)
        for frame in STILL_FRAMES:
            playblast_ue(panel, os.path.join(OUT, "still", str(frame)), frame, frame)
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
    _marker.write("deform_lighting_check started\n")
cmds.evalDeferred(run, lowestPriority=True)

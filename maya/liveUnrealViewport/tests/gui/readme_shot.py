"""Pictures of the Live view for the README.

Started by tools/run-e2e-check.ps1 -Script readme_shot.py -Level /Game/LuvTests/L_MeshTest
-UeArgs '-ExecCmds="ShowFlag.PreviewShadowsIndicator 0"' (the level's lighting is not built).
Scene: a ground plane, three boxes, the deforming character of
luv_character.py and a Maya-only curve around it; the character is selected
with the move tool, so Maya's manipulator and selection wireframe are drawn
over UE's image. Writes still.png (one frame, with the manipulator and the
status line at the top of the view; docs/images/live-view.png is this image
without its top 36 rows, so the status line stays out) and blast/frame.<n>.png
(a playblast of the animation: UE's exact frame for every Maya frame, without
the status line), the frames of a short GIF.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT, LUV_EDITOR_PID.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_character import build_character  # noqa: E402
from luv_time_scene import connect  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 48
SIZE = (960, 540)


def settle(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.02)


def shot(path):
    cmds.refresh(currentView=True, force=True, fileExtension="png", filename=path)


def lambert(name, rgb):
    shader = cmds.shadingNode("lambert", asShader=True, name=name)
    cmds.setAttr(shader + ".color", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader")
    return group


def build_scene():
    body, _ = build_character(64, 40, FIRST, LAST)
    ground = cmds.polyPlane(name="ground", width=200000, height=200000, subdivisionsX=1, subdivisionsY=1)[0]
    cmds.sets(ground, edit=True, forceElement=lambert("groundGrey", (0.45, 0.45, 0.45)))
    for i, (x, z, h, rgb) in enumerate(((-160, -120, 60, (0.8, 0.25, 0.2)), (150, -160, 110, (0.2, 0.45, 0.8)),
                                        (220, 60, 40, (0.85, 0.7, 0.2)))):
        box = cmds.polyCube(name="box%d" % i, width=60, height=h, depth=60)[0]
        cmds.move(x, h / 2.0, z, box)
        cmds.sets(box, edit=True, forceElement=lambert("boxColor%d" % i, rgb))
    ring = cmds.circle(name="mayaOnlyCurve", normal=(0, 1, 0), radius=70)[0]
    cmds.move(0, 2, 0, ring)
    camera, _ = cmds.camera(name="readmeCam", focalLength=35)
    cmds.viewPlace(camera, eye=(380, 210, 520), lookAt=(0, 70, 0))
    return body, camera


def make_panel(camera):
    window = cmds.window(title="Live view", widthHeight=SIZE)
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=camera, grid=False, headsUpDisplay=False,
                     displayAppearance="smoothShaded", rendererOverrideName="liveUnrealViewportOverride")
    cmds.showWindow(window)
    cmds.window(window, edit=True, widthHeight=SIZE)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    cmds.setFocus(panel)
    return panel


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        body, camera = build_scene()
        panel = make_panel(camera)
        result["connected"] = connect()
        cmds.select(body)
        cmds.setToolTo("moveSuperContext")
        cmds.currentTime(30)
        settle(8.0)  # shaders compile, UE's exposure adapts
        shot(os.path.join(OUT, "still.png"))
        cmds.select(clear=True)
        folder = os.path.join(OUT, "blast")
        os.makedirs(folder, exist_ok=True)
        cmds.playblast(filename=os.path.join(folder, "frame"), viewer=False, percent=100, forceOverwrite=True,
                       showOrnaments=False, editorPanelName=panel, format="image", compression="png",
                       widthHeight=SIZE, startTime=FIRST, endTime=LAST)
        result["frames"] = sorted(os.listdir(folder))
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
    _marker.write("readme_shot started\n")
maya.utils.executeDeferred(run)

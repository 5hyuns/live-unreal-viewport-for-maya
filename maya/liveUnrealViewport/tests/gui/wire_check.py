"""Selection wireframe check: how steady the selection wireframe of a
streamed mesh is over UE's image of the same surface.

Started by tools/run-e2e-check.ps1 -Script wire_check.py -Level /Game/LuvTests/L_MeshTest

The deform-check character at its last frame, camera still, override on:
  none_<n>.png      nothing selected (N_SHOTS shots)
  selected_<n>.png  the character selected (N_SHOTS shots)
Each shot follows SHOT_GAP seconds of drawing, so UE renders new frames in
between. tests/gui/analyze_wire.py scores them.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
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

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 48
SIZE = (1280, 720)
N_SHOTS = 8
SHOT_GAP = 0.5


def make_panel(camera):
    window = cmds.window(title="luv wire check", widthHeight=SIZE)
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=camera, grid=False, headsUpDisplay=False,
                     displayAppearance="smoothShaded")
    cmds.showWindow(window)
    cmds.window(window, edit=True, widthHeight=SIZE)
    cmds.setFocus(panel)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    return window, panel


def refresh(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.02)


def shots(prefix):
    for k in range(N_SHOTS):
        refresh(SHOT_GAP)
        cmds.refresh(currentView=True, force=True, fileExtension="png",
                     filename=os.path.join(OUT, "%s_%d.png" % (prefix, k)))


def run():
    result = {"ok": False, "size": list(SIZE), "shots": N_SHOTS}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        body, camera = build_character(64, 40, FIRST, LAST)
        cmds.displayPref(displayGradient=False)
        cmds.displayRGBColor("background", 0, 0, 0)
        deadline = time.time() + 30
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        result["connected"] = cmds.liveUnrealViewport(status=True)

        _, panel = make_panel(camera)
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.currentTime(LAST)
        refresh(20.0)  # UE builds the mesh and compiles the material's shaders
        cmds.select(clear=True)
        shots("none")
        cmds.select(body)
        shots("selected")
        cmds.select(clear=True)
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


if __name__ == "__main__":  # run_gui_script.mel
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("wire_check started\n")
    maya.utils.executeDeferred(run)

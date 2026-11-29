"""Camera check against the real editor.

Started by tools/run-e2e-check.ps1 -Script camera_check.py -Level /Game/LuvTests/L_AxisTest.
1. `-pullCamera pullCam`: the camera takes UE's level viewport camera. ue.log
   has "viewport camera sent: position X Y Z, horizontal FOV F"; result.json
   has the camera's position and the FOV of its lens afterwards
   (analyze_camera.py compares them: 0.1 cm, 0.01 degrees).
2. Depth of field stays UE's: the UE image with the view camera's depth of
   field off (sharp/) and on with a near focus and a wide aperture (dof/)
   must be equally sharp, since UE takes depth of field from its level.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import math
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]


def save_frame(name, settle=4.0):
    """Draws for `settle` seconds, then saves the UE image shown last."""
    folder = os.path.join(OUT, name)
    os.makedirs(folder, exist_ok=True)
    refresh(settle)
    deadline = time.time() + 10.0
    while time.time() < deadline:
        cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        if reply != "none":
            return reply
        time.sleep(0.05)
    return "none"


def lens_fov(shape):
    film_mm = cmds.getAttr(shape + ".horizontalFilmAperture") * 25.4
    return math.degrees(2.0 * math.atan(film_mm * 0.5 / cmds.getAttr(shape + ".focalLength")))


STATE = {"result": {"ok": False}}


def finish():
    result = STATE["result"]
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(result, f, indent=2)
    try:
        cmds.liveUnrealViewport(disconnect=True)
    except Exception:
        pass
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def guarded(step):
    def wrapper():
        try:
            step()
        except Exception:
            STATE["result"]["error"] = traceback.format_exc()
            finish()
    return wrapper


@guarded
def start():
    result = STATE["result"]
    cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
    cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
    cmds.file(new=True, force=True)
    view_cam, view_shape = cmds.camera(name="luvViewCam")
    cmds.viewPlace(view_cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
    result["connected"] = connect()
    _, panel = make_panel(view_cam, "luv check")
    cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
    refresh(8.0)
    pull_cam, pull_shape = cmds.camera(name="pullCam")
    STATE.update(view_shape=view_shape, pull_cam=pull_cam, pull_shape=pull_shape, waits=0)
    result["pullReply"] = cmds.liveUnrealViewport(pullCamera=pull_cam)
    refresh(2.0)  # the command goes out; the answer is queued for idle
    # The answer is applied from Maya's idle queue, which runs only after
    # this step returns and before lowest-priority deferred work.
    cmds.evalDeferred(wait_for_pull, lowestPriority=True)


@guarded
def wait_for_pull():
    pull_cam = STATE["pull_cam"]
    moved = cmds.xform(pull_cam, q=True, ws=True, t=True) != [0.0, 0.0, 0.0]
    STATE["waits"] += 1
    if not moved and STATE["waits"] < 200:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.02)
        cmds.evalDeferred(wait_for_pull, lowestPriority=True)
        return
    result = STATE["result"]
    result["pullWaits"] = STATE["waits"]
    result["pulledMatrix"] = cmds.xform(pull_cam, q=True, ws=True, m=True)
    result["pulledFov"] = lens_fov(STATE["pull_shape"])
    result["pulledFocal"] = cmds.getAttr(STATE["pull_shape"] + ".focalLength")

    view_shape = STATE["view_shape"]
    cmds.setAttr(view_shape + ".depthOfField", False)
    result["sharp"] = save_frame("sharp")
    cmds.setAttr(view_shape + ".depthOfField", True)
    cmds.setAttr(view_shape + ".fStop", 1.0)
    cmds.setAttr(view_shape + ".focusDistance", 50.0)
    result["dof"] = save_frame("dof")
    result["ok"] = True
    finish()


if __name__ == "__main__":  # run_gui_script.mel
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("camera_check started\n")
    maya.utils.executeDeferred(start)

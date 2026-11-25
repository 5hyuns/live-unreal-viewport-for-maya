"""Check: UE frame rate and image while the UE editor window is
minimized (the user works in Maya). A camera near the ground looks at the
horizon, so sky and clouds are in view; the camera moves a little on every
draw, so every draw asks UE for a new frame.

Started by tools/run-background-check.ps1. Writes result.json (UE frames per
second over 10 s, Maya draws) and the last UE image (frame/).

Environment: LUV_PLUGIN_PATH (empty: the plug-in is already loaded at
start-up), LUV_EDITOR_PID (the editor to connect to), LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import json
import math
import os
import re
import sys
import time
import traceback

import maya.cmds as cmds

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
RESULT = {"ok": False}


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def counter(name):
    m = re.search(r"\b%s=(\d+)" % name, cmds.liveUnrealViewport(status=True, verbose=True))
    return int(m.group(1)) if m else 0


def start():
    try:
        if os.environ.get("LUV_PLUGIN_PATH"):
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
    except Exception:
        RESULT["error"] = traceback.format_exc()
        finish()
        return
    cmds.evalDeferred(run, lowestPriority=True)


def run():
    try:
        cam, _ = cmds.camera(name="luvHorizonCam", horizontalFieldOfView=70)
        cmds.viewPlace(cam, eye=(0, 200, 0), lookAt=(1000, 250, 0))
        win, panel = make_panel(cam, "luv check")
        sphere = cmds.polySphere(name="luvHorizonBall", radius=150)[0]
        cmds.move(1200, 150, 0, sphere)
        deadline = time.time() + 30
        while cmds.liveUnrealViewport(connect=True, editor=os.environ["LUV_EDITOR_PID"]) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        RESULT["connected"] = cmds.liveUnrealViewport(status=True) == "connected"
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")

        def spin(seconds):
            end = time.time() + seconds
            angle = 0.0
            while time.time() < end:
                angle += 0.05
                cmds.setAttr(cam + ".rotateY", -90.0 + 3.0 * math.sin(angle))
                cmds.refresh(currentView=True, force=True)

        spin(8.0)  # first frames, shaders
        frames0, draws0, t0 = counter("ueFrames"), counter("draws"), time.time()
        spin(10.0)
        seconds = time.time() - t0
        RESULT["ueFps"] = (counter("ueFrames") - frames0) / seconds
        RESULT["drawFps"] = (counter("draws") - draws0) / seconds
        frame_dir = os.path.join(OUT, "frame")
        os.makedirs(frame_dir, exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=frame_dir)
        spin(1.0)
        RESULT["frame"] = cmds.liveUnrealViewport(debugSaveFrame=frame_dir)
        RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
        cmds.liveUnrealViewport(disconnect=True)
        RESULT["ok"] = True
    except Exception:
        RESULT["error"] = traceback.format_exc()
    finish()


start()

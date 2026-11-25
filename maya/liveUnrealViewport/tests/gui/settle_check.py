"""Check: the UE image after the camera stops. The camera turns quickly
for a few seconds (motion blur in UE), then stops; Maya goes back to its
event loop, as after a user's drag. Every 0.25 s for 8 s the script saves the
UE image Maya shows and the request/frame counters. Last, a one-frame
playblast of the same view gives the reference: UE renders it with a camera
cut and its full warm-up, so it carries no blur from the move.
tests/gui/analyze_settle.py compares the samples with it.

Started by tools/run-background-check.ps1 -Script settle_check.py. Writes
result.json, settle/NN.png and settle/reference.png.

Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT,
LUV_T71_WARMUP (optional: renderWarmup for the run; 0 sends the settle
request without warm-up passes).
"""
import json
import math
import os
import re
import shutil
import sys
import time
import traceback

import maya.cmds as cmds
from PySide6 import QtCore

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
SETTLE = os.path.join(OUT, "settle")
RESULT = {"ok": False, "samples": []}
STATE = {}


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def counters():
    text = cmds.liveUnrealViewport(status=True, verbose=True)
    out = {}
    for name in ("draws", "requests", "ueFrames"):
        m = re.search(r"\b%s=(\d+)" % name, text)
        out[name] = int(m.group(1)) if m else 0
    return out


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


def sample():
    try:
        i = len(RESULT["samples"])
        tmp = os.path.join(OUT, "tmp")
        os.makedirs(tmp, exist_ok=True)
        saved = cmds.liveUnrealViewport(debugSaveFrame=tmp)
        image = None
        for name in os.listdir(tmp):
            if name.endswith(".png"):
                image = os.path.join(SETTLE, "%02d.png" % i)
                shutil.move(os.path.join(tmp, name), image)
        entry = {"t": round(time.time() - STATE["stop"], 3), "seq": saved, "image": image}
        entry.update(counters())
        RESULT["samples"].append(entry)
        if i + 1 >= 33:
            STATE["timer"].stop()
            reference()
            RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
            cmds.liveUnrealViewport(disconnect=True)
            RESULT["ok"] = True
            finish()
    except Exception:
        STATE["timer"].stop()
        RESULT["error"] = traceback.format_exc()
        finish()


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    return int.from_bytes(head[16:20], "big"), int.from_bytes(head[20:24], "big")


def reference():
    width, height = png_size(RESULT["samples"][-1]["image"])
    tmp = os.path.join(OUT, "tmp")
    now = cmds.currentTime(query=True)
    cmds.playblast(filename=os.path.join(OUT, "blast", "frame"), viewer=False, percent=100, forceOverwrite=True,
                   showOrnaments=False, editorPanelName=STATE["panel"], format="image", compression="png",
                   widthHeight=(width, height), startTime=now, endTime=now)
    RESULT["reference"] = cmds.liveUnrealViewport(debugSaveFrame=tmp)
    for name in os.listdir(tmp):
        if name.endswith(".png"):
            shutil.move(os.path.join(tmp, name), os.path.join(SETTLE, "reference.png"))


def run():
    try:
        cam, _ = cmds.camera(name="luvHorizonCam", horizontalFieldOfView=70)
        cmds.viewPlace(cam, eye=(0, 200, 0), lookAt=(1000, 250, 0))
        win, panel = make_panel(cam, "luv check")
        STATE["panel"] = panel
        sphere = cmds.polySphere(name="luvHorizonBall", radius=150)[0]
        cmds.move(1200, 150, 0, sphere)
        deadline = time.time() + 30
        while cmds.liveUnrealViewport(connect=True, editor=os.environ["LUV_EDITOR_PID"]) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        RESULT["connected"] = cmds.liveUnrealViewport(status=True) == "connected"
        if os.environ.get("LUV_T71_WARMUP"):
            cmds.liveUnrealViewport(renderWarmup=int(os.environ["LUV_T71_WARMUP"]))
        RESULT["renderWarmup"] = os.environ.get("LUV_T71_WARMUP", "default")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        os.makedirs(SETTLE, exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, "tmp"))  # arm the frame copy

        def spin(seconds, amplitude):
            end = time.time() + seconds
            angle = 0.0
            while time.time() < end:
                angle += 0.15
                cmds.setAttr(cam + ".rotateY", -90.0 + amplitude * math.sin(angle))
                cmds.refresh(currentView=True, force=True)

        spin(8.0, 3.0)  # first frames, shaders
        # A steady quick turn, as a drag, that ends where it is.
        end = time.time() + 2.0
        while time.time() < end:
            cmds.setAttr(cam + ".rotateY", cmds.getAttr(cam + ".rotateY") + 0.4)
            cmds.refresh(currentView=True, force=True)
        STATE["stop"] = time.time()
        RESULT["atStop"] = counters()
        timer = QtCore.QTimer()
        timer.timeout.connect(sample)
        timer.start(250)
        STATE["timer"] = timer
    except Exception:
        RESULT["error"] = traceback.format_exc()
        finish()


os.makedirs(os.path.join(OUT, "tmp"), exist_ok=True)
start()

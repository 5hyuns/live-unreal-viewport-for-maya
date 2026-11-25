"""Check: the UE image after each of several camera stops, as a user
moves, stops, moves and stops again. All motion runs from a Qt timer, so Maya
draws from its own event loop as during a drag (no forced refresh). Each
cycle moves the camera forward and turns it for MOVE_SECONDS, then holds it
for HOLD_SECONDS while the script saves the UE image Maya shows at the
SAMPLE_AT times after the stop; last in each hold, a one-frame playblast of
the same view gives the reference (camera cut, full warm-up: no blur).
tests/gui/analyze_move_stop.py compares the samples with it.

Started by tools/run-background-check.ps1 -Script move_stop_check.py (on the
OpenWorld level). Writes result.json and cycles/<cycle>_<sample>.png,
cycles/<cycle>_reference.png.

Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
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
CYCLES_DIR = os.path.join(OUT, "cycles")
TMP = os.path.join(OUT, "tmp")
CYCLES = 4
WARM_SECONDS = 10.0
MOVE_SECONDS = 1.5
HOLD_SECONDS = 4.0
SAMPLE_AT = [0.25, 0.5, 1.0, 2.0, 3.5]
SPEED = 800.0  # cm per second forward
TURN = 25.0  # degrees per second
RESULT = {"ok": False, "cycles": []}
STATE = {}


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def fail():
    if STATE.get("timer"):
        STATE["timer"].stop()
    RESULT["error"] = traceback.format_exc()
    finish()


def counters():
    text = cmds.liveUnrealViewport(status=True, verbose=True)
    out = {}
    for name in ("draws", "requests", "ueFrames"):
        m = re.search(r"\b%s=(\d+)" % name, text)
        out[name] = int(m.group(1)) if m else 0
    return out


def save(name):
    saved = cmds.liveUnrealViewport(debugSaveFrame=TMP)
    image = None
    for f in os.listdir(TMP):
        if f.endswith(".png"):
            image = os.path.join(CYCLES_DIR, name + ".png")
            shutil.move(os.path.join(TMP, f), image)
        else:
            os.remove(os.path.join(TMP, f))
    return saved, image


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    return int.from_bytes(head[16:20], "big"), int.from_bytes(head[20:24], "big")


def reference(cycle, size):
    now = cmds.currentTime(query=True)
    cmds.playblast(filename=os.path.join(OUT, "blast", "c%d" % cycle), viewer=False, percent=100,
                   forceOverwrite=True, showOrnaments=False, editorPanelName=STATE["panel"], format="image",
                   compression="png", widthHeight=size, startTime=now, endTime=now)
    return save("%d_reference" % cycle)


def step(cam, dt):
    """Moves the camera forward along its view and turns it."""
    ry = cmds.getAttr(cam + ".rotateY") + TURN * dt
    yaw = math.radians(ry)
    tx, ty, tz = cmds.getAttr(cam + ".translate")[0]
    # Maya cameras look down -Z.
    cmds.setAttr(cam + ".translate", tx - math.sin(yaw) * SPEED * dt, ty, tz - math.cos(yaw) * SPEED * dt)
    cmds.setAttr(cam + ".rotateY", ry)


def tick():
    try:
        now = time.time()
        cam = STATE["cam"]
        phase = STATE["phase"]
        dt = now - STATE["last"]
        STATE["last"] = now
        if phase == "warm":
            cmds.setAttr(cam + ".rotateY", STATE["yaw0"] + 2.0 * math.sin(now * 3.0))
            if now - STATE["since"] >= WARM_SECONDS:
                cmds.setAttr(cam + ".rotateY", STATE["yaw0"])
                STATE.update(phase="move", since=now, cycle=0)
        elif phase == "move":
            step(cam, dt)
            if now - STATE["since"] >= MOVE_SECONDS:
                cycle = {"index": STATE["cycle"], "atStop": counters(), "samples": []}
                cycle["moving"] = save("%d_moving" % STATE["cycle"])[1]
                RESULT["cycles"].append(cycle)
                STATE.update(phase="hold", since=now, next_sample=0)
        elif phase == "hold":
            cycle = RESULT["cycles"][-1]
            k = STATE["next_sample"]
            if k < len(SAMPLE_AT) and now - STATE["since"] >= SAMPLE_AT[k]:
                seq, image = save("%d_%d" % (cycle["index"], k))
                entry = {"t": round(now - STATE["since"], 3), "seq": seq, "image": image}
                entry.update(counters())
                cycle["samples"].append(entry)
                STATE["next_sample"] = k + 1
            if now - STATE["since"] >= HOLD_SECONDS:
                last = cycle["samples"][-1]["image"]
                cycle["reference"] = reference(cycle["index"], png_size(last))[1]
                if cycle["index"] + 1 >= CYCLES:
                    STATE["timer"].stop()
                    RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
                    cmds.liveUnrealViewport(disconnect=True)
                    RESULT["ok"] = True
                    finish()
                    return
                STATE["last"] = time.time()
                STATE.update(phase="move", since=STATE["last"], cycle=cycle["index"] + 1)
    except Exception:
        fail()


def run():
    try:
        if os.environ.get("LUV_PLUGIN_PATH"):
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        cam, _ = cmds.camera(name="luvMoveCam", horizontalFieldOfView=70)
        cmds.viewPlace(cam, eye=(0, 300, 0), lookAt=(-1000, 280, -1000))
        cmds.setAttr(cam + ".rotateX", 0)
        win, panel = make_panel(cam, "luv check")
        STATE.update(cam=cam, panel=panel, yaw0=cmds.getAttr(cam + ".rotateY"))
        deadline = time.time() + 30
        while (cmds.liveUnrealViewport(connect=True, editor=os.environ["LUV_EDITOR_PID"]) != "connected"
               and time.time() < deadline):
            time.sleep(0.5)
        RESULT["connected"] = cmds.liveUnrealViewport(status=True) == "connected"
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        os.makedirs(CYCLES_DIR, exist_ok=True)
        os.makedirs(TMP, exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=TMP)  # arm the frame copy
        STATE.update(phase="warm", since=time.time(), last=time.time())
        timer = QtCore.QTimer()
        timer.timeout.connect(tick)
        timer.start(16)
        STATE["timer"] = timer
    except Exception:
        fail()


cmds.evalDeferred(run, lowestPriority=True)

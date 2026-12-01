"""Check: Start Live and Stop Live pressed many times in a row in the Live
panel, as a user does, keep Maya responsive. A Qt timer presses the panel's
button and moves the camera between presses, so Maya draws from its own event
loop. Some cycles stay live for a while, some press Stop right after Start,
and every other cycle playblasts the live panel (at another size) before Stop.

Each press is logged to progress.txt as it happens. When Maya stops answering
(no press for HANG_SECONDS), a watchdog thread writes the Python stacks of all
threads to hang.txt and a minidump of Maya to hang.dmp, then ends Maya.

On Direct3D 11 every connection must get UE's frames through the shared GPU
textures again (a reconnect to the same editor reuses its set).

Started by tools/run-e2e-check.ps1 -Script toggle_check.py. Writes result.json
and progress.txt.

Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import ctypes
import faulthandler
import json
import math
import os
import re
import sys
import threading
import time
import traceback

import maya.cmds as cmds
from PySide6 import QtCore

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(
    os.environ["LUV_GUI_SCRIPT"])))), "python"))
from luv_time_scene import make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
CYCLES = 40
HANG_SECONDS = 90.0
# Seconds live before Stop, per cycle (0: Stop on the next tick).
LIVE_FOR = [1.5, 0.0, 0.5, 0.0, 2.0]
# Every PLAYBLAST_EVERY-th cycle playblasts BLAST_FRAMES frames at
# BLAST_SIZE (another size than the viewport) before pressing Stop.
PLAYBLAST_EVERY = 2
BLAST_FRAMES = 6
BLAST_SIZE = (1600, 900)
OFF_FOR = [0.3, 0.0, 0.8]
RESULT = {"ok": False, "presses": []}
STATE = {"beat": time.time(), "done": False}


def log(text):
    STATE["beat"] = time.time()
    with open(os.path.join(OUT, "progress.txt"), "a") as f:
        f.write("%.3f %s\n" % (time.time(), text))


def finish():
    STATE["done"] = True
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def fail():
    if STATE.get("timer"):
        STATE["timer"].stop()
    RESULT["error"] = traceback.format_exc()
    finish()


def write_minidump(path):
    kernel32 = ctypes.windll.kernel32
    dbghelp = ctypes.windll.dbghelp
    GENERIC_WRITE, CREATE_ALWAYS = 0x40000000, 2
    kernel32.CreateFileW.restype = ctypes.c_void_p
    handle = kernel32.CreateFileW(path, GENERIC_WRITE, 0, None, CREATE_ALWAYS, 0, None)
    process = kernel32.GetCurrentProcess()
    # MiniDumpWithFullMemory would be several GB; thread stacks and module
    # data are enough to read where the main thread waits.
    kind = 0x1 | 0x4 | 0x40 | 0x800  # DataSegs | HandleData | IndirectlyReferencedMemory | ThreadInfo
    ok = dbghelp.MiniDumpWriteDump(process, os.getpid(), ctypes.c_void_p(handle), kind, None, None, None)
    kernel32.CloseHandle(ctypes.c_void_p(handle))
    return bool(ok)


def watchdog():
    while not STATE["done"]:
        time.sleep(1.0)
        if time.time() - STATE["beat"] > HANG_SECONDS and not STATE["done"]:
            with open(os.path.join(OUT, "hang.txt"), "w") as f:
                f.write("no progress for %.0f s\n" % (time.time() - STATE["beat"]))
                faulthandler.dump_traceback(file=f, all_threads=True)
            dumped = write_minidump(os.path.join(OUT, "hang.dmp"))
            with open(os.path.join(OUT, "hang.txt"), "a") as f:
                f.write("minidump written: %s\n" % dumped)
            RESULT["hang"] = True
            with open(os.path.join(OUT, "result.json"), "w") as f:
                json.dump(RESULT, f, indent=2)
            os._exit(3)


def press(w):
    before = w.live.text()
    verbose = cmds.liveUnrealViewport(status=True, verbose=True)
    counts = dict((k, int(v)) for k, v in re.findall(r"(ueFrames|gpuFrames)=(\d+)", verbose))
    t0 = time.time()
    log("press %s (cycle %d) is_live=%s panels=%s | %s" % (
        before, STATE["cycle"], w.model.is_live(), w.model.live_panels(), verbose))
    w.live.click()
    took = time.time() - t0
    entry = {"cycle": STATE["cycle"], "pressed": before, "seconds": round(took, 3), "after": w.live.text(),
             "status": cmds.liveUnrealViewport(status=True), "error": w._error,
             "ueFrames": counts.get("ueFrames", 0), "gpuFrames": counts.get("gpuFrames", 0)}
    RESULT["presses"].append(entry)
    log("  -> %s in %.3f s, %s %s" % (entry["after"], took, entry["status"], entry["error"]))


def blast(cycle):
    t0 = time.time()
    log("playblast (cycle %d)" % cycle)
    cmds.playblast(filename=os.path.join(OUT, "blast", "c%02d" % cycle), viewer=False, percent=100,
                   forceOverwrite=True, showOrnaments=False, editorPanelName=STATE["panel"], format="image",
                   compression="png", widthHeight=BLAST_SIZE, startTime=1, endTime=BLAST_FRAMES)
    RESULT.setdefault("playblasts", []).append({"cycle": cycle, "seconds": round(time.time() - t0, 3)})
    log("  playblast done in %.3f s" % (time.time() - t0))


def tick():
    try:
        now = time.time()
        w, cam = STATE["window"], STATE["cam"]
        STATE["beat"] = now
        cmds.setAttr(cam + ".rotateY", STATE["yaw0"] + 8.0 * math.sin(now * 2.0))
        if now < STATE["until"]:
            return
        c = STATE["cycle"]
        if w.live.text() == "Start Live":
            if c >= CYCLES:
                STATE["timer"].stop()
                stops = [p for p in RESULT["presses"] if p["pressed"] == "Stop Live"]
                RESULT["checks"] = {
                    "every press switches": all(p["after"] != p["pressed"] for p in RESULT["presses"]),
                    "every Stop disconnects": all(p["status"] == "disconnected" for p in stops),
                    "UE answers after every reconnect": all(
                        p["ueFrames"] > 0 for p in stops if LIVE_FOR[p["cycle"] % len(LIVE_FOR)] > 0),
                }
                if "Dx11" in os.environ.get("MAYA_VP2_DEVICE_OVERRIDE", ""):
                    # Every reconnect opens the editor's shared textures again.
                    RESULT["checks"]["shared GPU frames after every reconnect"] = all(
                        p["gpuFrames"] == p["ueFrames"] for p in stops)
                RESULT["ok"] = all(RESULT["checks"].values())
                RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
                w.close()
                finish()
                return
            press(w)
            STATE["until"] = now + LIVE_FOR[c % len(LIVE_FOR)]
        else:
            if c % PLAYBLAST_EVERY == 0:
                blast(c)
            press(w)
            STATE["cycle"] = c + 1
            STATE["until"] = now + OFF_FOR[c % len(OFF_FOR)]
    except Exception:
        fail()


def run():
    try:
        import luv_panel
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        cam, _ = cmds.camera(name="luvToggleCam")
        cmds.viewPlace(cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
        win, panel = make_panel(cam, "luv check")
        cube = cmds.polyCube(name="luvToggleCube", width=100, height=100, depth=100)[0]
        cmds.move(0, 100, 0, cube)
        w = luv_panel.show()
        w.refresh()
        w.editor.setCurrentIndex(w.editor.findData(int(os.environ["LUV_EDITOR_PID"])))
        w.viewport.setCurrentIndex(w.viewport.findData(panel))
        cmds.playbackOptions(minTime=1, maxTime=BLAST_FRAMES)
        cmds.setKeyframe(cube, attribute="rotateY", time=1, value=0)
        cmds.setKeyframe(cube, attribute="rotateY", time=BLAST_FRAMES, value=90)
        STATE.update(window=w, cam=cam, panel=panel, yaw0=cmds.getAttr(cam + ".rotateY"), cycle=0, until=time.time() + 1.0)
        threading.Thread(target=watchdog, daemon=True).start()
        log("start")
        timer = QtCore.QTimer()
        timer.timeout.connect(tick)
        timer.start(16)
        STATE["timer"] = timer
    except Exception:
        fail()


cmds.evalDeferred(run, lowestPriority=True)

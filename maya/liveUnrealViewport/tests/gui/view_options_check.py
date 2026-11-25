"""Check: the Live panel's Unreal View options reach UE's image. On the
OpenWorld level, with the panel driving everything:

  panel      screenshots of the panel (offline, live, auto exposure off)
  exposure   auto exposure off at EV100 0 and 3: the darker setting gives a
             clearly darker image; auto exposure back on restores the first
  blur       the camera turns from a Qt timer (as a drag) with motion blur
             on, then off: the image saved while moving is sharper with it
             off

Started by tools/run-background-check.ps1 -Script view_options_check.py.
Writes result.json, panel_*.png and ue_*.png; tests/gui/analyze_view_options.py
scores them.

Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import json
import os
import shutil
import sys
import time
import traceback

import maya.cmds as cmds
from PySide6 import QtCore

HERE = os.path.dirname(os.environ["LUV_GUI_SCRIPT"])
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "..", "python"))  # luv_panel from the source tree
from luv_time_scene import make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
TMP = os.path.join(OUT, "tmp")
RESULT = {"ok": False, "checks": [], "images": {}}
STATE = {}


def check(name, ok):
    RESULT["checks"].append({"name": name, "ok": bool(ok)})


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def fail():
    if STATE.get("timer"):
        STATE["timer"].stop()
    RESULT["error"] = traceback.format_exc()
    finish()


def save_ue(name):
    cmds.liveUnrealViewport(debugSaveFrame=TMP)
    for f in os.listdir(TMP):
        path = os.path.join(TMP, f)
        if f.endswith(".png"):
            dest = os.path.join(OUT, "ue_%s.png" % name)
            shutil.move(path, dest)
            RESULT["images"][name] = dest
        else:
            os.remove(path)


def grab_panel(name):
    STATE["window"].grab().save(os.path.join(OUT, "panel_%s.png" % name))


# The run is a list of steps; each waits `wait` seconds of Maya's event loop
# before the next, so UE's answers and the settle arrive as in real use.
def steps():
    w = STATE["window"]
    cam = STATE["cam"]
    yield 0.5, lambda: grab_panel("offline")

    def start():
        w.editor.setCurrentIndex(w.editor.findData(int(os.environ["LUV_EDITOR_PID"])))
        w.viewport.setCurrentIndex(w.viewport.findData(STATE["panel"]))
        w.live.click()
        check("live after Start", w.model.is_live())
        cmds.liveUnrealViewport(debugSaveFrame=TMP)  # arm the frame copy
    yield 15.0, start  # first frames, shaders
    yield 0.5, lambda: grab_panel("live")
    yield 3.0, lambda: save_ue("auto")

    def fixed(ev):
        def run():
            w.auto_exposure.setChecked(False)
            w.ev100.setValue(ev)
            w.ev100.editingFinished.emit()
        return run
    yield 3.0, fixed(0.0)
    yield 0.5, lambda: save_ue("ev0")
    yield 0.2, lambda: grab_panel("fixed")
    yield 3.0, fixed(3.0)
    yield 0.5, lambda: save_ue("ev3")

    def auto_again():
        w.auto_exposure.setChecked(True)
        node = cmds.ls(type="luvSettings")[0]
        check("auto exposure written", cmds.getAttr(node + ".autoExposure"))
        check("fixed EV100 written", cmds.getAttr(node + ".fixedEv100") == 3.0)
    yield 4.0, auto_again
    yield 0.5, lambda: save_ue("auto_again")

    for label, on in (("blur_on", True), ("blur_off", False)):
        def set_blur(on=on):
            w.effects["motionBlur"].setChecked(on)
        yield 2.0, set_blur

        def spin(label=label):
            STATE["spin_until"] = time.time() + 1.5
            STATE["spin_label"] = label
        yield 2.5, spin
    yield 0.1, lambda: check("motion blur off written", not cmds.getAttr(cmds.ls(type="luvSettings")[0] + ".motionBlur"))

    def stop():
        w.live.click()
        check("offline after Stop", not w.model.is_live())
    yield 1.0, stop


def tick():
    try:
        now = time.time()
        if STATE.get("spin_until"):
            cam = STATE["cam"]
            cmds.setAttr(cam + ".rotateY", cmds.getAttr(cam + ".rotateY") + 1.2)
            if now >= STATE["spin_until"]:
                save_ue(STATE["spin_label"])  # the image while still moving
                STATE["spin_until"] = None
            return
        if now < STATE["next"]:
            return
        try:
            wait, step = next(STATE["steps"])
        except StopIteration:
            STATE["timer"].stop()
            RESULT["ok"] = all(c["ok"] for c in RESULT["checks"])
            finish()
            return
        step()
        STATE["next"] = time.time() + wait
    except Exception:
        fail()


def run():
    try:
        if os.environ.get("LUV_PLUGIN_PATH"):
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        os.makedirs(TMP, exist_ok=True)
        cam, _ = cmds.camera(name="luvViewCam", horizontalFieldOfView=70)
        cmds.viewPlace(cam, eye=(0, 300, 0), lookAt=(-1000, 280, -1000))
        cmds.setAttr(cam + ".rotateX", 0)
        win, panel = make_panel(cam, "luv check")
        import luv_panel
        window = luv_panel.show()
        window.move(40, 40)
        STATE.update(cam=cam, panel=panel, window=window, next=time.time())
        STATE["steps"] = steps()
        timer = QtCore.QTimer()
        timer.timeout.connect(tick)
        timer.start(16)
        STATE["timer"] = timer
    except Exception:
        fail()


cmds.evalDeferred(run, lowestPriority=True)

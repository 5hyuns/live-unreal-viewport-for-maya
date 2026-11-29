"""Cache toggle check: the rig scene of rig_scene_check.py, with cached
playback turned on and off several times during playback while the Live
view is connected (or not), to catch a crash when Maya fills its cache.

Started by tools/run-maya-gui-check.ps1 -Script cache_toggle_check.py
(fake-ue is enough: the check is about Maya). Each cycle: cache off, one
playback; cache on, one playback (fills the cache), a pause, one playback.
progress.txt names the last step reached, so a crash shows where it hit.

Environment: as rig_scene_check.py (LUV_RIG_SET, LUV_RIG_GPU_DEFORMERS), and
LUV_CACHE_CONNECT (1, the default: connected with the override on the panel;
0: Maya's own Viewport 2.0, the plug-in loaded but not connected; 2: the
override on the panel, not connected),
LUV_CACHE_CYCLES (default 4), LUV_CACHE_MAYA_ONLY (1: every mesh is marked
luvMayaOnly, so nothing is read for UE), LUV_CACHE_FILL_MODE (asyncOnly,
syncOnly or syncAsync: Maya's cache fill mode for the run; default: Maya's
own setting), LUV_CACHE_REFRESH_MS (redraws the panel at that interval during
the cycles, as a stream of frames from UE would; default: no extra redraws),
LUV_CACHE_QUIT_CONNECTED (1: Maya quits still connected, so its preferences
are saved while the Live view holds the fill mode).
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
import level_click_check as L  # noqa: E402
import rig_scene_check as R  # noqa: E402
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
CONNECT_MODE = os.environ.get("LUV_CACHE_CONNECT", "1")
CONNECT = CONNECT_MODE == "1"
CYCLES = int(os.environ.get("LUV_CACHE_CYCLES", "4"))
MAYA_ONLY = os.environ.get("LUV_CACHE_MAYA_ONLY", "0") == "1"
FILL_MODE = os.environ.get("LUV_CACHE_FILL_MODE", "")
REFRESH_MS = int(os.environ.get("LUV_CACHE_REFRESH_MS", "0"))
REFRESH_TIMER = []
QUIT_CONNECTED = os.environ.get("LUV_CACHE_QUIT_CONNECTED", "0") == "1"


def set_caching(enabled):
    R.set_caching(enabled)
    if enabled and FILL_MODE:
        cmds.cacheEvaluator(cacheFillMode=FILL_MODE)


def steps(result, panel):
    R.maya_view(panel, False)
    cmds.modelEditor(panel, edit=True, allObjects=True, useDefaultMaterial=False, displayLights="default")
    cmds.evaluationManager(mode="parallel")
    R.set_caching(False)
    yield 2.0
    if CONNECT:
        result["connected"] = connect()
        R.mark("connect: " + result["connected"])
        R.maya_view(panel, True)
        cmds.currentTime(R.FIRST)
        yield 10.0
    elif CONNECT_MODE == "2":
        R.maya_view(panel, True)
        R.mark("override, not connected")
    if REFRESH_MS:
        from PySide6.QtCore import QTimer
        timer = QTimer()
        timer.timeout.connect(lambda: cmds.refresh(currentView=True, force=True))
        timer.start(REFRESH_MS)
        REFRESH_TIMER.append(timer)
        R.mark("refresh every %d ms" % REFRESH_MS)
    for cycle in range(CYCLES):
        R.set_caching(False)
        R.mark("cycle %d cache off" % cycle)
        yield from R.play_pass(False)
        set_caching(True)
        R.mark("cycle %d cache on" % cycle)
        yield from R.play_pass(False)
        yield 3.0
        R.mark("cycle %d cached play" % cycle)
        yield from R.play_pass(False)
        result["cycles"] = cycle + 1
    for timer in REFRESH_TIMER:
        timer.stop()
    R.set_caching(False)
    result["ok"] = True


def run():
    result = {"ok": False, "set": R.RIG_SET, "connect": CONNECT_MODE, "cycles": 0, "fillMode": FILL_MODE}
    try:
        cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        registered = cmds.evaluator(query=True, name=True) or []
        if R.GPU_DEFORMERS in ("0", "1") and "deformer" in registered:
            cmds.evaluator(name="deformer", enable=R.GPU_DEFORMERS == "1")
        result["evaluators"] = sorted(n for n in registered if cmds.evaluator(name=n, query=True, enable=True))
        camera, scene = R.build()
        result["scene"] = scene
        result["mayaFillMode"] = cmds.cacheEvaluator(query=True, cacheFillMode=True)
        if MAYA_ONLY:
            for shape in cmds.ls(type="mesh", long=True) or []:
                if not cmds.attributeQuery("luvMayaOnly", node=shape, exists=True):
                    cmds.addAttr(shape, longName="luvMayaOnly", attributeType="bool", defaultValue=True)
            result["mayaOnly"] = True
        R.mark("built %d triangles" % scene["triangles"])
        window, panel = make_panel(camera, "cache toggle")
        L.front(window)
    except Exception:
        result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)
        return

    def guarded():
        try:
            yield from steps(result, panel)
        except Exception:
            result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2, default=str)
        try:
            if not QUIT_CONNECTED:
                cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        if FILL_MODE and result.get("mayaFillMode"):
            # Maya keeps the fill mode in its preferences: leave the user's own.
            cmds.cacheEvaluator(cacheFillMode=result["mayaFillMode"])
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)

    L.DRIVER = L.Driver(guarded())
    L.DRIVER.start()


if __name__ == "__main__":
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("cache_toggle_check started\n")
    maya.utils.executeDeferred(run)

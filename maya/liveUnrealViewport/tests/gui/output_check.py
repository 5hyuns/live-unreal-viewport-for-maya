"""Output check: the scene settings' output mode and screen percentage
change UE's image.

Started by tools/run-e2e-check.ps1 -Script output_check.py -Level /Game/LuvTests/L_AxisTest
-UeArgs '-ExecCmds="r.AntiAliasingMethod 0"' -Tag noaa (see analyze_output.py).
Saves the UE image (-debugSaveFrame) for lit, unlit, normal, depth and lit at
25 % screen percentage into one folder each, and UE's GPU time per frame for
each; analyze_output.py compares them.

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
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
CASES = [("lit", 0, 100.0), ("unlit", 1, 100.0), ("normal", 2, 100.0), ("depth", 3, 100.0), ("lit25", 0, 25.0)]


def save_frame(name):
    folder = os.path.join(OUT, name)
    os.makedirs(folder, exist_ok=True)
    refresh(4.0)
    deadline = time.time() + 10.0
    while time.time() < deadline:
        cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        if reply != "none":
            return reply
        time.sleep(0.05)
    return "none"


def verbose_numbers():
    out = {}
    for item in cmds.liveUnrealViewport(status=True, verbose=True).split():
        key, _, value = item.partition("=")
        try:
            out[key] = float(value)
        except ValueError:
            pass
    return out


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        cam, _ = cmds.camera(name="luvOutputCam")
        cmds.viewPlace(cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
        result["connected"] = connect()
        _, panel = make_panel(cam, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        node = cmds.liveUnrealViewport(settingsNode=True)
        refresh(6.0)
        for name, mode, percent in CASES:
            cmds.setAttr(node + ".outputMode", mode)
            cmds.setAttr(node + ".screenPercentage", percent)
            result[name] = save_frame(name)
            # UE's GPU time and submit-to-publish time per frame over the next 3 s.
            before = verbose_numbers()
            refresh(3.0)
            after = verbose_numbers()
            frames = after["ueFrames"] - before["ueFrames"]
            result[name + "ReadbackMs"] = (after["ueReadbackMsTotal"] - before["ueReadbackMsTotal"]) / max(frames, 1)
            result[name + "GpuMs"] = (after["ueGpuMsTotal"] - before["ueGpuMsTotal"]) / max(frames, 1)
        cmds.setAttr(node + ".outputMode", 0)
        cmds.setAttr(node + ".screenPercentage", 100.0)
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
        _marker.write("output_check started\n")
    maya.utils.executeDeferred(run)

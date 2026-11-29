"""Deformer hold check: GPU Override (the deformer evaluator) is off while the
Live view is connected and comes back on disconnect and on plug-in unload;
one the user turns on while connected, or that was off before, is left as it
is. Started by tools/run-maya-gui-check.ps1 -Script deformer_hold_check.py
(fake-ue is enough). The deformer evaluator is registered in interactive
Maya only, so this runs in the GUI.
Results: <LUV_GUI_OUT>/result.json (ok, one entry per step).
"""
import json
import os
import sys
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]


def gpu():
    return bool(cmds.evaluator(name="deformer", query=True, enable=True))


def run():
    result = {"ok": False, "steps": []}
    before = None
    try:
        cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
        plugin = os.environ["LUV_PLUGIN_PATH"]
        cmds.loadPlugin(plugin, quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        result["registered"] = "deformer" in (cmds.evaluator(query=True, name=True) or [])
        before = gpu()
        result["optionVarBefore"] = cmds.optionVar(query="gpuOverride")

        def step(name, got, want):
            result["steps"].append({"step": name, "gpu": got, "want": want, "ok": got == want})

        cmds.evaluator(name="deformer", enable=True)
        result["connected"] = connect()
        step("connected", gpu(), False)
        cmds.liveUnrealViewport(disconnect=True)
        step("disconnected", gpu(), True)

        connect()
        cmds.evaluator(name="deformer", enable=True)
        cmds.liveUnrealViewport(disconnect=True)
        step("user turned on while connected", gpu(), True)

        cmds.evaluator(name="deformer", enable=False)
        connect()
        step("off before connect, connected", gpu(), False)
        cmds.liveUnrealViewport(disconnect=True)
        step("off before connect, disconnected", gpu(), False)

        cmds.evaluator(name="deformer", enable=True)
        connect()
        step("connected again", gpu(), False)
        cmds.unloadPlugin("liveUnrealViewport")
        step("plug-in unloaded while connected", gpu(), True)
        cmds.loadPlugin(plugin, quiet=True)

        result["optionVarAfter"] = cmds.optionVar(query="gpuOverride")
        result["ok"] = (result["registered"] and result["connected"] == "connected" and
                        all(s["ok"] for s in result["steps"]) and
                        result["optionVarAfter"] == result["optionVarBefore"])
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        if before is not None:
            cmds.evaluator(name="deformer", enable=before)
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(result, f, indent=2, default=str)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


if __name__ == "__main__":
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("deformer_hold_check started\n")
    maya.utils.executeDeferred(run)

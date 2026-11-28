"""Level save check: a UE level actor moved from Maya is saved in UE when
Maya's scene is saved.

Started by tools/run-level-save-check.ps1, once per scratch level made by
ue/LiveUnrealViewportHost/Scripts/level_save_levels.py (cubes LuvSaveMoved
and LuvSaveStill). The wrapper compares the level files before and after,
and reopens the levels in UE to read where the cubes are.

Steps:
  list      after connecting, both cubes have a node under |UE_Level
  off       "Save UE level with Maya scene" off: Maya saves (ms), UE is not asked
  nothing   on, nothing moved: Maya saves (ms), UE saves no package
  moved     on, LuvSaveMoved moved 40 cm along Maya +Z: Maya saves (ms), UE
            saves the package that holds the cube (Script Editor line)
  again     on, nothing moved since: UE saves no package
  autosave  LuvSaveMoved moved 40 cm more, then Maya's autosave: UE is not
            asked, so the level keeps the first move only

Writes result.json: per step Maya's save time, whether a save was still
waiting for UE, and the Script Editor lines of the plug-in about UE saves.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT,
LUV_EDITOR_PID.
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
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
HISTORY = os.path.join(OUT, "script_editor.txt")
MOVE_CM = 40.0
OPTION = "luvSaveLevelWithScene"  # the plug-in's preference behind -saveLevelWithScene
DRIVER = None


def pending():
    words = dict(w.split("=", 1) for w in cmds.liveUnrealViewport(status=True, verbose=True).split() if "=" in w)
    return words.get("levelSavePending") == "1"


def save_lines():
    try:
        with open(HISTORY, encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError:
        return []
    return [line.strip() for line in text.splitlines()
            if "Live Unreal Viewport: saved in UE" in line or "Live Unreal Viewport: UE save" in line
            or "Live Unreal Viewport: UE could not save" in line]


def save_scene(name):
    """Saves Maya's scene; the value is Maya's own save time in ms."""
    cmds.file(rename=os.path.join(OUT, name + ".ma"))
    start = time.perf_counter()
    cmds.file(save=True, type="mayaAscii", force=True)
    return (time.perf_counter() - start) * 1000.0


def step(name, save_name, wait_for_ue):
    before = len(save_lines())
    ms = save_scene(save_name)
    if wait_for_ue:
        # UE's answer clears the waiting save; its lines follow in the same tick.
        yield 0.5
        yield from L.until(lambda: not pending(), 15.0, 0.05)
    yield 2.0
    return {"name": name, "saveMs": round(ms, 1), "pending": pending(), "lines": save_lines()[before:]}


def steps(result):
    start = time.time()
    result["connected"] = connect()
    listed = yield from L.until(lambda: L.node_of("LuvSaveMoved") and L.node_of("LuvSaveStill"), 30.0, 0.05)
    result["list"] = {"ok": bool(listed), "seconds": round(time.time() - start, 2)}
    if not listed:
        return
    moved = L.node_of("LuvSaveMoved")
    result["movedStart"] = cmds.xform(moved, q=True, ws=True, t=True)
    yield 2.0
    rows = result["steps"]

    cmds.liveUnrealViewport(saveLevelWithScene=False)
    rows.append((yield from step("off", "off", False)))
    cmds.liveUnrealViewport(saveLevelWithScene=True)
    rows.append((yield from step("nothing", "nothing", True)))

    cmds.move(0, 0, MOVE_CM, moved, relative=True, worldSpace=True)
    yield 2.0  # the move reaches UE with the next requests
    rows.append((yield from step("moved", "moved", True)))
    result["movedSaved"] = cmds.xform(moved, q=True, ws=True, t=True)
    rows.append((yield from step("again", "again", True)))

    # Maya's autosave writes a copy; UE is not asked to save.
    cmds.move(0, 0, MOVE_CM, moved, relative=True, worldSpace=True)
    yield 2.0
    folder = os.path.join(OUT, "autosave")
    os.makedirs(folder, exist_ok=True)
    # Maya keeps these as preferences: put them back afterwards.
    kept = {"enable": cmds.autoSave(q=True, enable=True), "destination": cmds.autoSave(q=True, destination=True),
            "folder": cmds.autoSave(q=True, folder=True), "limitBackups": cmds.autoSave(q=True, limitBackups=True)}
    try:
        cmds.autoSave(enable=True, destination=1, folder=folder, limitBackups=False)
        before = len(save_lines())
        cmds.autoSave(perform=True)
        yield 5.0
    finally:
        restore = {k: v for k, v in kept.items() if v is not None and v != ""}
        cmds.autoSave(**restore)
    result["autosaveFiles"] = sorted(os.listdir(folder))
    rows.append({"name": "autosave", "pending": pending(), "lines": save_lines()[before:]})
    result["movedEnd"] = cmds.xform(moved, q=True, ws=True, t=True)
    result["ok"] = True


def guarded(result):
    try:
        yield from steps(result)
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2, default=str)
        # The plug-in's option is a Maya preference: leave it as it was.
        was = result.get("optionWas")
        if was is None:
            cmds.optionVar(remove=OPTION)
        else:
            cmds.optionVar(intValue=(OPTION, was))
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def run():
    global DRIVER
    result = {"ok": False, "steps": [], "moveCm": MOVE_CM}
    try:
        cmds.scriptEditorInfo(historyFilename=HISTORY, writeHistory=True)
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        result["optionWas"] = cmds.optionVar(q=OPTION) if cmds.optionVar(exists=OPTION) else None
        cmds.file(new=True, force=True)
        camera, _ = cmds.camera(name="luvSaveCam")
        cmds.viewPlace(camera, eye=(150, 250, 900), lookAt=(150, 0, 0))
        window, panel = make_panel(camera, "level save")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        L.front(window)
    except Exception:
        result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)
        return
    DRIVER = L.Driver(guarded(result))  # kept alive with its timer
    DRIVER.start()


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

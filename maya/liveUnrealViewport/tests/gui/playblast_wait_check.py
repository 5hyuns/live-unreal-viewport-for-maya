"""Check: playblast frames wait for their own UE frame.

Started by `tools/run-maya-gui-check.ps1 -Script playblast_wait_check.py -FakeUeArgs
'<options>' -Tag <case>` (against fake-ue with --time-color, so each UE image
is filled with a color computed from the Maya frame it answers); score with
`python analyze_playblast_wait.py <output folder> delay|busy|stall`.

A 1100x700 panel with the override shows a keyed cube. After a few
interactive draws (which fake-ue's --busy-after / --stall-after do not
count), frames 1-48 are playblast to PNG images at 1280x720. Written to
result.json: the playblast's wall time, the Maya warnings shown during it,
and the draw log (`liveUnrealViewport -debugDrawLog`).

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_IPC_SUFFIX.
"""
import glob
import json
import os
import shutil
import time
import traceback

import maya.api.OpenMaya as om
import maya.cmds as cmds
import maya.utils

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 48
PANEL_SIZE = (1100, 700)
PLAYBLAST_SIZE = (1280, 720)


WARMUP_VARS = ("luvRenderWarmup", "luvEngineWarmup")


def saved_warmup_vars():
    return {n: cmds.optionVar(query=n) for n in WARMUP_VARS if cmds.optionVar(exists=n)}


def restore_warmup_vars(saved):
    """Puts the user's warm-up settings back (optionVars outlive the session)."""
    for n in WARMUP_VARS:
        cmds.optionVar(remove=n)
    for n, value in saved.items():
        cmds.optionVar(intValue=(n, value))


def build_scene():
    cmds.file(new=True, force=True)
    cmds.currentUnit(time="film")
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST,
                         loop="once", playbackSpeed=0, maxPlaybackSpeed=0)
    cube = cmds.polyCube(width=50, height=50, depth=50, name="luvCheckCube")[0]
    cmds.setKeyframe(cube, attribute="translateX", time=FIRST, value=-100)
    cmds.setKeyframe(cube, attribute="translateX", time=LAST, value=100)
    _, shape = cmds.camera(focalLength=35.0, name="luvCheckCam")
    cmds.viewPlace(shape, eye=(0, 150, 600), lookAt=(0, 0, 0))
    return shape


def read_log(path):
    rows = []
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            p = line.split()
            rows.append({"time": float(p[0]), "width": int(p[1]), "height": int(p[2]),
                         "playblasting": p[3] == "1"})
    return rows


def run():
    result = {"ok": False, "first": FIRST, "last": LAST, "size": list(PLAYBLAST_SIZE)}
    window = None
    warnings = []
    callback = None
    warmup_vars = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        warmup_vars = saved_warmup_vars()
        result["settings"] = cmds.liveUnrealViewport(renderWarmup=4, engineWarmup=2)
        camera = build_scene()
        deadline = time.time() + 30
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        result["connected"] = cmds.liveUnrealViewport(status=True)

        window = cmds.window(title="luv check", widthHeight=PANEL_SIZE)
        cmds.paneLayout(configuration="single")
        panel = cmds.modelPanel(menuBarVisible=False)
        cmds.modelEditor(panel, edit=True, camera=camera, grid=False, displayAppearance="smoothShaded",
                         rendererOverrideName="liveUnrealViewportOverride")
        cmds.showWindow(window)
        cmds.window(window, edit=True, widthHeight=PANEL_SIZE)
        cmds.setFocus(panel)
        bar = cmds.modelPanel(panel, query=True, barLayout=True)
        if bar:
            cmds.frameLayout(bar, edit=True, collapse=True)
        cmds.currentTime(FIRST)
        end = time.time() + 3  # interactive draws before the playblast
        while time.time() < end:
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.03)

        def on_output(message, kind, _data):
            if kind == om.MCommandMessage.kWarning and "Live Unreal Viewport" in message:
                warnings.append(message.strip())

        callback = om.MCommandMessage.addCommandOutputCallback(on_output)
        target_dir = os.path.join(OUT, "frames")
        shutil.rmtree(target_dir, ignore_errors=True)
        os.makedirs(target_dir)
        log = os.path.join(OUT, "draws.txt")
        cmds.liveUnrealViewport(debugDrawLog=log)
        start = time.time()
        try:
            result["returned"] = cmds.playblast(
                filename=os.path.join(target_dir, "frame"), startTime=FIRST, endTime=LAST, viewer=False,
                percent=100, forceOverwrite=True, showOrnaments=False, editorPanelName=panel, format="image",
                compression="png", widthHeight=PLAYBLAST_SIZE)
        except Exception:
            result["playblastError"] = traceback.format_exc()
        result["seconds"] = time.time() - start
        cmds.liveUnrealViewport(debugDrawLog="")
        result["draws"] = read_log(log)
        result["files"] = sorted(os.path.basename(p) for p in glob.glob(os.path.join(target_dir, "*.png")))
        # Maya is still responsive afterwards: a few interactive draws.
        for _ in range(5):
            cmds.refresh(currentView=True, force=True)
        result["afterStatus"] = cmds.liveUnrealViewport(status=True, verbose=True)
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        if warmup_vars is not None:
            restore_warmup_vars(warmup_vars)
        if callback is not None:
            om.MMessage.removeCallback(callback)
        result["warnings"] = warnings
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("playblast_wait_check started\n")
maya.utils.executeDeferred(run)

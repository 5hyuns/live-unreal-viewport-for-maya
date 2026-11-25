"""Check: does a playblast run through the liveUnrealViewport override?

Started by `tools/run-maya-gui-check.ps1 -Script playblast_override_check.py` (against
fake-ue); score with `python analyze_playblast_override.py <output folder>`.

A 1100x700 panel with the override shows a keyed cube (frames 1-24). Each
case writes a draw log (`liveUnrealViewport -debugDrawLog`, one line per
override draw: time, output size, the "playblasting" condition, playing,
destination):
  play       interactive playback of 1-24, "play every frame" (for comparison)
  panel      playblast 1-24 to PNG images, panel size
  size       the same at -widthHeight 1280 720
  offscreen  the same with -offScreen
  movie      playblast 1-24 to a movie file (Maya's default movie format)
The images of the playblasts to images are kept, so the analyzer can check
that they carry the UE image (fake-ue's checkerboard).

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_IPC_SUFFIX.
"""
import glob
import json
import os
import time
import traceback

import maya.cmds as cmds
import maya.utils

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 24
PANEL_SIZE = (1100, 700)


def build_scene():
    cmds.file(new=True, force=True)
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
                         "playblasting": p[3] == "1", "playing": p[4] == "1", "destination": " ".join(p[5:])})
    return rows


def run():
    result = {"ok": False, "panelSize": list(PANEL_SIZE), "cases": {}}
    window = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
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
        end = time.time() + 3
        while time.time() < end:
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.03)
        result["panel"] = panel

        common = dict(startTime=FIRST, endTime=LAST, viewer=False, percent=100, forceOverwrite=True,
                      showOrnaments=False, editorPanelName=panel)
        cases = [
            ("play", None),
            ("panel", dict(format="image", compression="png")),
            ("size", dict(format="image", compression="png", widthHeight=(1280, 720))),
            ("offscreen", dict(format="image", compression="png", widthHeight=(1280, 720), offScreen=True)),
            ("movie", dict()),
        ]
        for name, options in cases:
            log = os.path.join(OUT, "draws_%s.txt" % name)
            case = {}
            cmds.currentTime(FIRST)
            cmds.refresh(currentView=True, force=True)
            cmds.liveUnrealViewport(debugDrawLog=log)
            try:
                if options is None:
                    cmds.play(forward=True, wait=True)
                else:
                    target = os.path.join(OUT, name, "frame")
                    os.makedirs(os.path.dirname(target), exist_ok=True)
                    case["returned"] = cmds.playblast(filename=target, **dict(common, **options))
                    case["files"] = sorted(os.path.basename(p) for p in glob.glob(os.path.join(OUT, name, "*")))
            except Exception:
                case["error"] = traceback.format_exc()
            cmds.liveUnrealViewport(debugDrawLog="")
            case["draws"] = read_log(log)
            result["cases"][name] = case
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


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("playblast_override_check started\n")
maya.utils.executeDeferred(run)

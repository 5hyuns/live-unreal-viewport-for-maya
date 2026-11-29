"""Check: interactive speed with a 50k-triangle deformed character.

Started by tools/run-e2e-check.ps1 -Script character_speed_check.py -Level /Game/LuvTests/L_MeshTest.

Character (luv_character.py) at 160 x 156 sides: 50,240 triangles, keyed
over frames 1-LAST. Viewport 1920x1080 with the liveUnrealViewport override,
interactive mode, "play every frame" at free speed. For each evaluation
setup the range is played once to warm up, then once more for the score;
`liveUnrealViewport -status -verbose` is read before and after that pass.

Per setup, result.json lists:
  mayaFps      frames drawn per second of playback
  ueFps        distinct UE frames shown per second (new slot seq in the override)
  gpuFrames    of those, frames that came through shared GPU textures
  mapFrames    mesh frames read through the mesh's point map (the rest
               of the requests' mesh frames were extracted)
  ms           averages: extract and write per request, UE apply, render
               and readback (copy is part of it), UE's GPU frame time, and
               Maya's texture upload per UE frame
  lagDraws     average Maya draws between sending a request and showing
               the UE frame made from it (in "play every frame" playback,
               the frames the UE image trails Maya by)
  pass         mayaFps >= 24 and ueFps >= 24
With LUV_G5_LARGE=1 the character has 512 x 488 sides (about 500k
triangles; run with -Tag large); the pass rule is the same.
With LUV_G5_REALTIME=1 playback is "play every frame" capped at real time
(24 fps, film), the way a scene is reviewed (run with -Tag realtime): it
passes when Maya and the UE image both reach 23.5 fps (24 within timing
slack).
With LUV_G5_MAYA_ONLY=1 the panel keeps Maya's own Viewport 2.0 and nothing
connects: mayaFps (frames played per second) is what Maya reaches without
the override, the reference for the override's own cost; UE fields are 0.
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
from luv_character import build_character  # noqa: E402
from luv_time_scene import editor_flag  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 360  # at least 5 s of playback at up to 70 fps
SIZE = (1920, 1080)
MIN_FPS = 24.0
REALTIME_MIN_FPS = 23.5
SETUPS = [("parallel", "parallel", False), ("parallel_cached", "parallel", True), ("dg", "off", False)]


def set_caching(enabled):
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    CachePreferences().cache_mgr.enabled = enabled


def caching_enabled():
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    return bool(CachePreferences().cache_mgr.enabled)


def counters():
    reply = cmds.liveUnrealViewport(status=True, verbose=True)
    values = {}
    for item in reply.split()[1:]:
        key, _, value = item.partition("=")
        try:
            values[key] = float(value)
        except ValueError:  # text settings such as level=-
            pass
    return values


def mark(step):
    """Progress line in progress.txt, so a run that never finishes shows where it stopped."""
    with open(os.path.join(OUT, "progress.txt"), "a") as f:
        f.write("%.1f %s\n" % (time.time(), step))


def refresh(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.02)


def play_once():
    cmds.currentTime(FIRST)
    cmds.refresh(currentView=True, force=True)
    start = time.time()
    cmds.play(forward=True, wait=True)
    return time.time() - start


def run():
    result = {"ok": False, "size": list(SIZE), "range": [FIRST, LAST], "setups": []}
    window = None
    try:
        cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
        mark("start")
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        mark("plugin loaded")
        large = os.environ.get("LUV_G5_LARGE") == "1"
        body, camera = build_character(512 if large else 160, 488 if large else 156, FIRST, LAST, progress=mark)
        result["triangles"] = cmds.polyEvaluate(body, triangle=True)
        mark("built %d triangles" % result["triangles"])
        realtime = os.environ.get("LUV_G5_REALTIME") == "1"
        result["realtime"] = realtime
        if realtime:
            cmds.currentUnit(time="film")
        cmds.playbackOptions(loop="once", playbackSpeed=0, maxPlaybackSpeed=1 if realtime else 0)

        maya_only = os.environ.get("LUV_G5_MAYA_ONLY") == "1"
        result["mayaOnly"] = maya_only
        deadline = time.time() + 30
        while not maya_only and cmds.liveUnrealViewport(connect=True, **editor_flag()) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        result["connected"] = cmds.liveUnrealViewport(status=True)
        mark("connect: " + result["connected"])

        window = cmds.window(title="luv check", widthHeight=SIZE)
        cmds.paneLayout(configuration="single")
        panel = cmds.modelPanel(menuBarVisible=False)
        cmds.modelEditor(panel, edit=True, camera=camera, grid=False, displayAppearance="smoothShaded",
                         rendererOverrideName="" if maya_only else "liveUnrealViewportOverride")
        cmds.showWindow(window)
        cmds.window(window, edit=True, widthHeight=SIZE)
        cmds.setFocus(panel)
        bar = cmds.modelPanel(panel, query=True, barLayout=True)
        if bar:
            cmds.frameLayout(bar, edit=True, collapse=True)
        # First connection: UE builds the mesh buffers and compiles shaders.
        refresh(20.0)
        mark("first draws done")

        min_fps = REALTIME_MIN_FPS if realtime else MIN_FPS
        for name, em_mode, caching in SETUPS:
            cmds.evaluationManager(mode=em_mode)
            set_caching(caching)
            mark("setup " + name)
            warmup = play_once()
            mark("warm-up pass %.1f s" % warmup)
            if caching:
                refresh(3.0)  # let the background cache fill finish
                play_once()
            before = counters()
            seconds = play_once()
            after = counters()
            d = {k: after[k] - before[k] for k in after if k.endswith("Total") or k in ("draws", "requests", "ueFrames", "gpuFrames", "meshFramesMapped")}
            ms = {
                "extract": d["extractMsTotal"] / max(d["requests"], 1),
                "write": d["writeMsTotal"] / max(d["requests"], 1),
                "ueApply": d["ueApplyMsTotal"] / max(d["ueFrames"], 1),
                "ueRender": d["ueRenderMsTotal"] / max(d["ueFrames"], 1),
                "ueReadback": d["ueReadbackMsTotal"] / max(d["ueFrames"], 1),
                "ueCopy": d["ueCopyMsTotal"] / max(d["ueFrames"], 1),
                "ueGpu": d["ueGpuMsTotal"] / max(d["ueFrames"], 1),
                "upload": d["uploadMsTotal"] / max(d["ueFrames"], 1),
            }
            maya_fps = (LAST - FIRST + 1 if maya_only else d["draws"]) / seconds
            ue_fps = d["ueFrames"] / seconds
            image = os.path.join(OUT, "hud_%s.png" % name)
            cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
            result["setups"].append({
                "name": name,
                "emMode": cmds.evaluationManager(query=True, mode=True)[0],
                "cachingOn": caching_enabled(),
                "warmupSeconds": round(warmup, 3),
                "seconds": round(seconds, 3),
                "framesPlayed": LAST - FIRST + 1,
                "draws": int(d["draws"]),
                "requests": int(d["requests"]),
                "ueFrames": int(d["ueFrames"]),
                "mayaFps": round(maya_fps, 2),
                "ueFps": round(ue_fps, 2),
                "gpuFrames": int(d.get("gpuFrames", 0)),
                "mapFrames": int(d.get("meshFramesMapped", 0)),
                "ms": {k: round(v, 3) for k, v in ms.items()},
                "lagDraws": round(d["lagDrawsTotal"] / max(d["ueFrames"], 1), 2),
                "pass": maya_fps >= min_fps and (maya_only or ue_fps >= min_fps),
            })
        result["pass"] = all(s["pass"] for s in result["setups"])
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
    _marker.write("speed_check started\n")
maya.utils.executeDeferred(run)

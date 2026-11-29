"""Check: interactive speed of a layout scene with many separate props.

Started by tools/run-e2e-check.ps1 -Script layout_speed_check.py -Level /Game/LuvTests/L_MeshTest
[-Tag n2000]. LUV_LAYOUT_N props (default 2000): each a cube with its own
transform and shape, 50 to a group; every tenth group is keyed in
translateY over frames 1-LAST (with LUV_LAYOUT_KEY_ALL=1 every prop is keyed
instead, so all N move on their own). With LUV_LAYOUT_CHARACTER=1 the 50k-triangle
deformed character (luv_character.py) stands in the middle as well.

Two phases, both from Maya's own event loop (no forced refresh):
  orbit     a Qt timer turns the camera around the scene for ORBIT_SECONDS
            at a still time
  playback  "play every frame" capped at real time (24 fps, film) over the
            range
Per phase, result.json lists mayaFps (Maya draws per second), ueFps
(distinct UE frames shown per second; for playback the frames of its
requests, also those shown just after it stops) and averages per request / per UE
frame of extract, write, UE apply, UE render, readback and GPU time.
pass: both phases reach MIN_FPS for Maya and UE. The camera stays selected,
as something usually is while a user works.
With LUV_LAYOUT_MAYA_ONLY=1 the panel keeps Maya's own Viewport 2.0 and
nothing connects (Maya's draws are counted by a HUD line): the reference for
the override's own cost. With LUV_LAYOUT_PROFILE=1 Maya's profiler records
the orbit phase into orbit_profile.txt.
The run fails when another copy of the plug-in (an installed module) is
loaded instead of LUV_PLUGIN_PATH.
Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import json
import math
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils
from PySide6 import QtCore

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import editor_flag, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
N = int(os.environ.get("LUV_LAYOUT_N", "2000"))
CHARACTER = os.environ.get("LUV_LAYOUT_CHARACTER") == "1"
MAYA_ONLY = os.environ.get("LUV_LAYOUT_MAYA_ONLY") == "1"
KEY_ALL = os.environ.get("LUV_LAYOUT_KEY_ALL") == "1"
FIRST, LAST = 1, 120
SPACING = 60.0
WARM_SECONDS = 15.0
ORBIT_SECONDS = 10.0
ORBIT_SPEED = 30.0  # degrees per second
MIN_FPS = 23.5
RESULT = {"ok": False, "n": N, "character": CHARACTER, "phases": []}
STATE = {}


def mark(step):
    with open(os.path.join(OUT, "progress.txt"), "a") as f:
        f.write("%.1f %s\n" % (time.time(), step))


def counters():
    reply = cmds.liveUnrealViewport(status=True, verbose=True)
    values = {"hudDraws": float(STATE.get("frames", 0))}
    for item in reply.split()[1:]:
        key, _, value = item.partition("=")
        try:
            values[key] = float(value)
        except ValueError:
            pass
    return values


def count_draw():
    STATE["frames"] = STATE.get("frames", 0) + 1
    return ""


def summary(name, before, after, seconds):
    d = {k: after.get(k, 0.0) - before.get(k, 0.0) for k in after}
    if MAYA_ONLY:
        d["draws"] = after.get("hudDraws", 0) - before.get("hudDraws", 0)
    req = max(d.get("requests", 0), 1)
    frames = max(d.get("ueFrames", 0), 1)
    ms = {
        "extract": d.get("extractMsTotal", 0) / req,
        "write": d.get("writeMsTotal", 0) / req,
        "ueApply": d.get("ueApplyMsTotal", 0) / frames,
        "ueRender": d.get("ueRenderMsTotal", 0) / frames,
        "ueReadback": d.get("ueReadbackMsTotal", 0) / frames,
        "ueGpu": d.get("ueGpuMsTotal", 0) / frames,
        "upload": d.get("uploadMsTotal", 0) / frames,
    }
    maya_fps = d.get("draws", 0) / seconds
    ue_fps = d.get("ueFrames", 0) / seconds
    return {
        "name": name,
        "seconds": round(seconds, 3),
        "draws": int(d.get("draws", 0)),
        "requests": int(d.get("requests", 0)),
        "ueFrames": int(d.get("ueFrames", 0)),
        "mayaFps": round(maya_fps, 2),
        "ueFps": round(ue_fps, 2),
        "ms": {k: round(v, 3) for k, v in ms.items()},
        "pass": maya_fps >= MIN_FPS and ue_fps >= MIN_FPS,
    }


def build_scene():
    if CHARACTER:
        from luv_character import build_character
        build_character(160, 156, FIRST, LAST, progress=mark)
    else:
        cmds.file(new=True, force=True)
    cmds.currentUnit(time="film")
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST,
                         loop="once", playbackSpeed=0, maxPlaybackSpeed=1, view="all")
    side = int(math.ceil(math.sqrt(N)))
    groups = []
    for g in range(int(math.ceil(N / 50.0))):
        grp = cmds.createNode("transform", name="layoutGrp%d" % g)
        groups.append(grp)
        props = []
        for i in range(min(50, N - g * 50)):
            k = g * 50 + i
            cube = cmds.polyCube(name="prop%d" % k, width=30, height=30, depth=30, constructionHistory=False)[0]
            cmds.xform(cube, translation=((k % side - side / 2.0) * SPACING, 15, (k // side - side / 2.0) * SPACING))
            props.append(cube)
        cmds.parent(props, grp)
    keyed = cmds.listRelatives(groups, children=True) if KEY_ALL else groups[::10]
    for node in keyed:
        cmds.setKeyframe(node, attribute="translateY", time=FIRST, value=0)
        cmds.setKeyframe(node, attribute="translateY", time=LAST, value=200)
    RESULT["radius"] = side * SPACING * 0.75
    cam, _ = cmds.camera(name="luvLayoutCam", horizontalFieldOfView=60)
    return cam


def place(cam, angle):
    r = RESULT["radius"]
    a = math.radians(angle)
    cmds.viewPlace(cam, eye=(math.sin(a) * r, r * 0.5, math.cos(a) * r), lookAt=(0, 0, 0))


def finish():
    if STATE.get("timer"):
        STATE["timer"].stop()
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    try:
        cmds.liveUnrealViewport(disconnect=True)
    except Exception:
        pass
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def fail():
    RESULT["error"] = traceback.format_exc()
    finish()


def start_playback():
    cmds.currentTime(FIRST)
    STATE.update(phase="play", before=counters(), since=time.time())
    cmds.play(forward=True)


def end_playback(now):
    # UE's frames of the last requests are still on their way when playback
    # stops: they are counted once the last request's image is shown.
    end = counters()
    STATE.update(phase="drain", end=end, endTime=now, drainUntil=now + 1.0)


def end_drain(now):
    end = STATE["end"]
    shown = counters()
    phase = summary("playback", STATE["before"], end, STATE["endTime"] - STATE["since"])
    frames = int(shown.get("ueFrames", 0) - STATE["before"].get("ueFrames", 0))
    phase["ueFrames"] = frames
    phase["ueFps"] = round(frames / (STATE["endTime"] - STATE["since"]), 2)
    phase["pass"] = phase["mayaFps"] >= MIN_FPS and phase["ueFps"] >= MIN_FPS
    phase["lastShownAfterStop"] = shown.get("shownSeq", 0) >= end.get("lastSentSeq", 0)
    RESULT["phases"].append(phase)
    STATE["timer"].stop()
    cmds.refresh(currentView=True, fileExtension="png", filename=os.path.join(OUT, "last.png"))
    RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
    RESULT["pass"] = all(p["pass"] for p in RESULT["phases"])
    RESULT["ok"] = True
    finish()


def tick():
    try:
        now = time.time()
        phase = STATE["phase"]
        if phase == "play":
            if not cmds.play(query=True, state=True):
                end_playback(now)
            return
        if phase == "drain":
            c = counters()
            if c.get("shownSeq", 0) >= STATE["end"].get("lastSentSeq", 0) or now >= STATE["drainUntil"]:
                end_drain(now)
            return
        STATE["angle"] += ORBIT_SPEED * (now - STATE["last"])
        STATE["last"] = now
        place(STATE["cam"], STATE["angle"])
        if phase == "warm" and now - STATE["since"] >= WARM_SECONDS:
            mark("orbit")
            if os.environ.get("LUV_LAYOUT_PROFILE") == "1":
                cmds.profiler(bufferSize=200)
                cmds.profiler(sampling=True)
            STATE.update(phase="orbit", since=now, before=counters())
        elif phase == "orbit" and now - STATE["since"] >= ORBIT_SECONDS:
            RESULT["phases"].append(summary("orbit", STATE["before"], counters(), now - STATE["since"]))
            if os.environ.get("LUV_LAYOUT_PROFILE") == "1":
                cmds.profiler(sampling=False)
                cmds.profiler(output=os.path.join(OUT, "orbit_profile.txt"))
            mark("playback")
            start_playback()
    except Exception:
        fail()


def run():
    try:
        cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        RESULT["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        # An installed module may load its own copy first; measure the build's.
        if os.path.normcase(os.path.abspath(RESULT["plugin"])) != os.path.normcase(os.path.abspath(os.environ["LUV_PLUGIN_PATH"])):
            raise RuntimeError("another liveUnrealViewport plug-in is loaded: " + RESULT["plugin"])
        t = time.time()
        cam = build_scene()
        RESULT["buildSeconds"] = round(time.time() - t, 1)
        mark("built %d props" % N)
        place(cam, 0.0)
        win, panel = make_panel(cam, "luv check")
        RESULT["mayaOnly"] = MAYA_ONLY
        deadline = time.time() + 30
        while (not MAYA_ONLY and cmds.liveUnrealViewport(connect=True, **editor_flag()) != "connected"
               and time.time() < deadline):
            time.sleep(0.5)
        RESULT["connected"] = cmds.liveUnrealViewport(status=True)
        if not MAYA_ONLY:
            cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        STATE["frames"] = 0
        if MAYA_ONLY:  # Maya's draws, counted by a HUD line that runs on each refresh
            cmds.modelEditor(panel, edit=True, headsUpDisplay=True)
            cmds.headsUpDisplay("luvLayoutDraws", section=0, block=cmds.headsUpDisplay(nextFreeBlock=0),
                                command=count_draw, attachToRefresh=True)
        mark("connect: " + RESULT["connected"])
        STATE.update(cam=cam, phase="warm", since=time.time(), last=time.time(), angle=0.0)
        timer = QtCore.QTimer()
        timer.timeout.connect(tick)
        timer.start(10)
        STATE["timer"] = timer
    except Exception:
        fail()


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("layout_speed_check started\n")
maya.utils.executeDeferred(run)

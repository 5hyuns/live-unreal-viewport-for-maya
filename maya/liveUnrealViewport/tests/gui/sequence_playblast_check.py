"""Check: a playblast of a camera sequence (several shots, motion blur, four
character rigs, 320 frames) shows every frame once, at its own time, without
history from the frame or the shot before.

Started by tools/run-e2e-check.ps1 -Script sequence_playblast_check.py -Level /Game/LuvTests/L_MeshTest
(UE's default temporal anti-aliasing stays on: its history is what could ghost).
Scored by analyze_sequence_playblast.py.

Scene: Maya's example rigs (M4Y4-B07 and three rp_* characters, see
rig_scene_check.py) keyed over the whole range, a ring of coloured boxes
around them, and three cameras with Shutter from camera (180 deg) so UE blurs
the motion. Four shots in the camera sequencer, sequence time = scene time:
  1-80     camA, dollying in
  81-160   camB, still close-up
  161-240  camC, panning
  241-320  camA again, dollying out
Steps:
  sequence    one playblast of the sequence (-sequenceTime). A time-change
              callback saves the UE frame last shown (-debugSaveFrame) and the
              panel camera, so seq/ue_<frame>.png is what each frame showed;
              the playblast images go to seq/blast.
  reference   for a set of frames (each shot's first three frames and every
              tenth frame) a separate playblast of the panel looking through
              that shot's camera: the shot's first frame alone, any other
              frame f as frames f-1, f (motion blur needs the frame before).
              A playblast starts without history, so these are the frames as
              they should look. Images go to ref/<frame>/ (a frame-list
              playblast numbers its files from 0: the last file is <frame>).
Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT,
LUV_RIG_DIR (default: the Maya install's Examples/Animation/Rigs);
LUV_SEQ_WARMUP=<n> sets the render warm-up (default 16), LUV_SEQ_END=<frame>
ends the playblasts early (default LAST).
"""
import json
import math
import os
import sys
import time
import traceback

import maya.api.OpenMaya as om
import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
RIG_DIR = os.environ.get("LUV_RIG_DIR") or os.path.join(
    os.environ.get("MAYA_LOCATION", r"C:\Program Files\Autodesk\Maya2026"), "Examples", "Animation", "Rigs")
SIZE = (960, 540)
FIRST, LAST = 1, 320
WARMUP = int(os.environ.get("LUV_SEQ_WARMUP", "16"))
END = int(os.environ.get("LUV_SEQ_END", "0")) or None
SHOTS = [("shot1", 1, 80, "camA"), ("shot2", 81, 160, "camB"), ("shot3", 161, 240, "camC"),
         ("shot4", 241, 320, "camA")]
RIGS = [("M4Y4-B07.ma", "m4y4", ["M4Y4_rig_Ctrl_LeftArm", "M4Y4_rig_Ctrl_LeftForeArm", "M4Y4_rig_Ctrl_RightArm",
                                 "M4Y4_rig_Ctrl_Spine", "M4Y4_rig_Ctrl_Neck", "M4Y4_rig_Ctrl_LeftUpLeg"])]
RIGS += [(f, ns, ["upperarm_l", "lowerarm_l", "upperarm_r", "spine_02", "neck", "upperleg_l"])
         for f, ns in [("rp_eric_rigged_HIK_arnold.ma", "eric"), ("rp_janna_rigged_HIK_arnold.ma", "janna"),
                       ("rp_kumar_rigged_HIK_arnold.ma", "kumar")]]
SPACING = 320.0


def reference_frames():
    frames = set()
    for _, start, end, _ in SHOTS:
        frames.update(f for f in (start, start + 1, start + 2) if f <= end)
        frames.update(range(start + 9, end + 1, 10))
    return sorted(f for f in frames if END is None or f <= END)


def shot_of(frame):
    return next(s for s in SHOTS if s[1] <= frame <= s[2])


# --- scene -------------------------------------------------------------------------
def reference(file_name, namespace, x):
    group = namespace + "_grp"
    try:
        cmds.file(os.path.join(RIG_DIR, file_name), reference=True, namespace=namespace, groupReference=True,
                  groupName=group, prompt=False, ignoreVersion=True)
    except RuntimeError as e:
        if not cmds.objExists(group):
            raise
        print("sequence_playblast_check: %s loaded with errors: %s" % (file_name, e))
    cmds.setAttr(group + ".translateX", x)
    return group


def animate(namespace, joints, phase):
    """Swings over the whole range: keys every 15 frames, alternating."""
    keyed = 0
    for k, j in enumerate(joints):
        node = namespace + ":" + j
        if not cmds.objExists(node):
            continue
        keyed += 1
        for attr, amount in (("rotateX", 15), ("rotateZ", 35)):
            base = cmds.getAttr(node + "." + attr)
            for i, t in enumerate(range(FIRST, LAST + 1, 15)):
                sign = 1 if (i + k + phase) % 2 else -1
                cmds.setKeyframe(node, attribute=attr, time=t, value=base + sign * amount)
    for bs in cmds.ls(namespace + ":*", type="blendShape") or []:
        for i, w in enumerate(cmds.listAttr(bs + ".w", multi=True) or []):
            for n, t in enumerate(range(FIRST, LAST + 1, 20)):
                cmds.setKeyframe(bs, attribute=w, time=t, value=1.0 if (n + i) % 3 == 0 else 0.0)
    return keyed


def lambert(name, rgb):
    shader = cmds.shadingNode("lambert", asShader=True, name=name)
    cmds.setAttr(shader + ".color", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    return group


def camera(name, keys):
    """A camera keyed through (frame, eye, lookAt) poses."""
    transform, shape = cmds.camera(focalLength=35.0, name=name)
    transform = cmds.rename(transform, name)
    shape = cmds.listRelatives(transform, shapes=True)[0]
    cmds.setAttr(shape + ".nearClipPlane", 1.0)
    cmds.setAttr(shape + ".farClipPlane", 100000.0)
    cmds.setAttr(shape + ".shutterAngle", 180.0)
    for frame, eye, look in keys:
        cmds.viewPlace(shape, eye=eye, lookAt=look)
        cmds.setKeyframe(transform, attribute=["translate", "rotate"], time=frame)
    return transform


def build():
    cmds.file(new=True, force=True)
    cmds.currentUnit(time="film")
    # Creating shots crashed Maya inside its cached playback evaluator (3 of 6
    # runs), so the cache evaluator is off while they are made.
    cams = {
        "camA": camera("camA", [(1, (0, 160, 1500), (0, 90, 0)), (80, (0, 140, 800), (0, 90, 0)),
                                (241, (300, 140, 700), (0, 90, 0)), (320, (-200, 200, 1500), (0, 90, 0))]),
        "camB": camera("camB", [(81, (-480, 150, 330), (-480, 130, 0))]),
        "camC": camera("camC", [(161, (900, 180, 900), (300, 90, 0)), (240, (-900, 180, 900), (-300, 90, 0))]),
    }
    cache_on = cmds.evaluator(name="cache", query=True, enable=True)
    cmds.evaluator(name="cache", enable=False)
    for name, start, end, cam in SHOTS:
        cmds.shot(name, startTime=start, endTime=end, sequenceStartTime=start, sequenceEndTime=end,
                  currentCamera=cams[cam])
    cmds.evaluator(name="cache", enable=cache_on)
    rigs = []
    for i, (f, ns, joints) in enumerate(RIGS):
        x = (i - (len(RIGS) - 1) / 2.0) * SPACING
        reference(f, ns, x)
        rigs.append({"file": f, "namespace": ns, "jointsKeyed": animate(ns, joints, i)})
    colours = [(0.9, 0.2, 0.2), (0.2, 0.8, 0.3), (0.2, 0.4, 0.9), (0.9, 0.8, 0.2), (0.8, 0.3, 0.8), (0.2, 0.8, 0.8)]
    groups = [lambert("luvSeq%d" % i, c) for i, c in enumerate(colours)]
    for i in range(18):  # a ring of boxes: something behind the characters from every camera
        box = cmds.polyCube(width=80, height=60 + 25 * (i % 4), depth=80, name="luvSeqBox%d" % i)[0]
        angle = math.radians(i * 20.0)
        cmds.xform(box, translation=(900 * math.cos(angle), 30, 700 * math.sin(angle) - 200))
        cmds.sets(box, edit=True, forceElement=groups[i % len(groups)])
    floor = cmds.polyPlane(width=2400, height=1800, subdivisionsX=12, subdivisionsY=9, name="luvSeqFloor")[0]
    cmds.sets(floor, edit=True, forceElement=lambert("luvSeqFloorGrey", (0.35, 0.35, 0.35)))
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST)
    node = cmds.liveUnrealViewport(settingsNode=True)
    cmds.setAttr(node + ".shutterFromCamera", True)
    cmds.displayPref(displayGradient=False)
    cmds.displayRGBColor("background", 0, 0, 0)
    cmds.select(clear=True)
    return cams, {"rigs": rigs, "meshes": len(cmds.ls(type="mesh", noIntermediate=True) or []),
                  "triangles": sum(n for n in [cmds.polyEvaluate(m, triangle=True) for m in
                                               cmds.ls(type="mesh", noIntermediate=True) or []]
                                   if isinstance(n, int))}


def make_panel(cam):
    window = cmds.window(title="luv sequence", widthHeight=SIZE)
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=cam, grid=False, headsUpDisplay=False, displayAppearance="smoothShaded",
                     allObjects=True, rendererOverrideName="liveUnrealViewportOverride")
    cmds.showWindow(window)
    cmds.window(window, edit=True, widthHeight=SIZE)
    cmds.setFocus(panel)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    return window, panel


def blast(panel, folder, **span):
    os.makedirs(folder, exist_ok=True)
    cmds.playblast(filename=os.path.join(folder, "frame"), viewer=False, percent=100, forceOverwrite=True,
                   showOrnaments=False, editorPanelName=panel, format="image", compression="png",
                   widthHeight=SIZE, **span)


def sequence_playblast(panel, folder):
    os.makedirs(folder, exist_ok=True)
    saves = []

    def save_shown(*_):
        saves.append({"save": cmds.liveUnrealViewport(debugSaveFrame=folder),
                      "camera": cmds.modelPanel(panel, query=True, camera=True)})

    cmds.liveUnrealViewport(debugSaveFrame=folder)  # arms the frame copy
    callback = om.MDGMessage.addTimeChangeCallback(save_shown)
    start = time.time()
    try:
        blast(panel, os.path.join(folder, "blast"), startTime=FIRST, endTime=END or LAST, sequenceTime=True)
    finally:
        om.MMessage.removeCallback(callback)
    save_shown()
    return time.time() - start, saves


def run():
    result = {"ok": False, "size": list(SIZE), "first": FIRST, "last": END or LAST, "warmup": WARMUP,
              "shots": [list(s) for s in SHOTS], "referenceFrames": reference_frames()}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        if os.path.normcase(os.path.abspath(result["plugin"])) != os.path.normcase(
                os.path.abspath(os.environ["LUV_PLUGIN_PATH"])):
            raise RuntimeError("another liveUnrealViewport plug-in is loaded: " + result["plugin"])
        cams, result["scene"] = build()
        result["settings"] = cmds.liveUnrealViewport(renderWarmup=WARMUP, engineWarmup=0)
        _, panel = make_panel(cams["camA"])
        result["connected"] = connect()
        cmds.currentTime(FIRST)
        for _ in range(60):  # first UE frames: buffers and shaders
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.1)
        seconds, saves = sequence_playblast(panel, os.path.join(OUT, "seq"))
        result["sequenceSeconds"] = round(seconds, 2)
        result["saves"] = saves
        start = time.time()
        for f in reference_frames():
            _, shot_start, _, cam = shot_of(f)
            cmds.modelEditor(panel, edit=True, camera=cams[cam])
            span = dict(frame=[f]) if f == shot_start else dict(frame=[f - 1, f])
            blast(panel, os.path.join(OUT, "ref", str(f)), **span)
        result["referenceSeconds"] = round(time.time() - start, 2)
        result["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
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
    _marker.write("sequence_playblast_check started\n")
maya.utils.executeDeferred(run)

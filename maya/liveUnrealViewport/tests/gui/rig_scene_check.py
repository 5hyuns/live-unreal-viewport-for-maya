"""Rig scene check: production character rigs (skinClusters, blendShapes,
other deformers, HumanIK) played back, scrubbed and compared with UE.

Started by tools/run-e2e-check.ps1 -Script rig_scene_check.py
-Level /Game/LuvTests/L_MeshTest (an empty level: every finite UE depth pixel
belongs to a streamed mesh) -UeArgs '-ExecCmds="r.AntiAliasingMethod 0"'
(temporal anti-aliasing jitters the outlines by up to half a pixel, more than
the match allows). Scored by analyze_rig_scene.py.

The rigs are Maya's example rigs (Examples/Animation/Rigs of the Maya
install, or the folder in LUV_RIG_DIR), brought in as file references:
  LUV_RIG_SET=one     M4Y4-B07 (10 skinClusters, 2 blendShapes, bend,
                      shellDeformer)
  LUV_RIG_SET=crowd   M4Y4-B07 and three rp_* characters (one skinCluster
                      each, about 16k triangles), side by side
The files hold no animation: the check keys a few joints, the blendShape
weights and the bend over FIRST-LAST (M4Y4 through its HumanIK controls).

Steps (waits go back to Maya's event loop through a Qt timer; the panel is
never refreshed by force):
  mayaOnly   playback with Maya's own Viewport 2.0, nothing connected: the
             reference fps
  playback   with the override, per evaluation setup and speed (free: every
             frame as fast as it goes; realtime: every frame at 24 fps):
             Maya fps, UE fps, frames the UE image trails Maya by (lagDraws),
             request extract/write and UE apply/render times
  scrub      jumps of the current time: milliseconds from the time change to
             the UE frame of that Maya frame on screen; and a timeline drag
             (one frame every 33 ms), the time from its last step to that
             frame on screen
  match      at a few frames: the UE frame (debugSaveFrame, depth) and Maya's
             own drawing of the same frame (default material, flat light,
             black background; shapes whose drawing override turns
             shading off stay out of UE and are hidden) for
             analyze_rig_scene.py's masks

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT, LUV_GUI_SCRIPT, LUV_EDITOR_PID,
LUV_RIG_SET, LUV_RIG_DIR, LUV_RIG_GPU_DEFORMERS (0 or 1: turns Maya's GPU
deformer evaluator off or on; unset keeps Maya's preference). The result
records which evaluators were on.
"""
import json
import math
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
RIG_DIR = os.environ.get("LUV_RIG_DIR") or os.path.join(
    os.environ.get("MAYA_LOCATION", r"C:\Program Files\Autodesk\Maya2026"), "Examples", "Animation", "Rigs")
RIG_SET = os.environ.get("LUV_RIG_SET", "one")
GPU_DEFORMERS = os.environ.get("LUV_RIG_GPU_DEFORMERS", "")
FIRST, LAST = 1, 120
MATCH_FRAMES = [1, 18, 42, 66, 90]
SCRUB_FRAMES = [60, 12, 100, 35, 80, 5, 115, 50]
SETTLE_SECONDS = 1.5
FRAME_TIMEOUT = 30.0
SETUPS = [("parallel", "parallel", False), ("parallel_cached", "parallel", True)]
SPEEDS = [("free", 0), ("realtime", 1)]

# M4Y4's joints follow its HumanIK control rig: the controls are keyed.
M4Y4 = ("M4Y4-B07.ma", "m4y4", ["M4Y4_rig_Ctrl_LeftArm", "M4Y4_rig_Ctrl_LeftForeArm", "M4Y4_rig_Ctrl_RightArm",
                                "M4Y4_rig_Ctrl_Spine", "M4Y4_rig_Ctrl_Neck", "M4Y4_rig_Ctrl_LeftUpLeg"])
RP_JOINTS = ["upperarm_l", "lowerarm_l", "upperarm_r", "spine_02", "neck", "upperleg_l"]
CROWD = [("rp_eric_rigged_HIK_arnold.ma", "eric"), ("rp_janna_rigged_HIK_arnold.ma", "janna"),
         ("rp_kumar_rigged_HIK_arnold.ma", "kumar")]


# --- scene -------------------------------------------------------------------------
def reference(file_name, namespace, x):
    """References a rig in a group moved to x. The example files ask for
    Arnold attributes; a missing renderer is reported but the rig loads."""
    group = namespace + "_grp"
    try:
        cmds.file(os.path.join(RIG_DIR, file_name), reference=True, namespace=namespace, groupReference=True,
                  groupName=group, prompt=False, ignoreVersion=True)
    except RuntimeError as e:
        if not cmds.objExists(group):
            raise
        print("rig_scene_check: %s loaded with errors: %s" % (file_name, e))
    cmds.setAttr(group + ".translateX", x)
    return group


def key_joint(node, phase):
    """A swing over FIRST-LAST: keys every 15 frames, alternating +-35 deg."""
    for attr in ("rotateX", "rotateZ"):
        base = cmds.getAttr(node + "." + attr)
        for i, t in enumerate(range(FIRST, LAST + 1, 15)):
            sign = 1 if (i + phase) % 2 else -1
            cmds.setKeyframe(node, attribute=attr, time=t, value=base + sign * (35 if attr == "rotateZ" else 15))


def animate(namespace, joints):
    keyed = 0
    for k, j in enumerate(joints):
        node = namespace + ":" + j
        if cmds.objExists(node):
            key_joint(node, k)
            keyed += 1
    for bs in cmds.ls(namespace + ":*", type="blendShape") or []:
        for i, w in enumerate(cmds.listAttr(bs + ".w", multi=True) or []):
            for n, t in enumerate(range(FIRST, LAST + 1, 20)):
                cmds.setKeyframe(bs, attribute=w, time=t, value=1.0 if (n + i) % 3 == 0 else 0.0)
    for bend in cmds.ls(namespace + ":*", type="deformBend") or []:
        for n, t in enumerate(range(FIRST, LAST + 1, 30)):
            cmds.setKeyframe(bend, attribute="curvature", time=t, value=0.6 if n % 2 else -0.6)
    return keyed


def build():
    cmds.file(new=True, force=True)
    rigs = [M4Y4] + ([(f, ns, RP_JOINTS) for f, ns in CROWD] if RIG_SET == "crowd" else [])
    spacing = 320.0
    info = []
    for i, (f, ns, joints) in enumerate(rigs):
        x = (i - (len(rigs) - 1) / 2.0) * spacing
        t = time.time()
        reference(f, ns, x)
        seconds = time.time() - t
        info.append({"file": f, "namespace": ns, "x": x, "refSeconds": round(seconds, 2),
                     "jointsKeyed": animate(ns, joints)})
    meshes = cmds.ls(type="mesh", noIntermediate=True, long=True) or []
    visible = [m for m in meshes if is_visible(m)]
    tris = 0
    for m in visible:
        n = cmds.polyEvaluate(m, triangle=True)
        tris += n if isinstance(n, int) else 0
    width = spacing * len(rigs) + 200.0
    distance = max(520.0, width * 1.05)
    camera, _ = cmds.camera(name="luvRigCam", farClipPlane=100000)
    cmds.viewPlace(camera, eye=(0, 110, distance), lookAt=(0, 90, 0))
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST)
    cmds.currentUnit(time="film")
    return camera, {"rigs": info, "meshes": len(meshes), "visibleMeshes": len(visible), "triangles": tris,
                    "skinClusters": len(cmds.ls(type="skinCluster")), "blendShapes": len(cmds.ls(type="blendShape")),
                    "joints": len(cmds.ls(type="joint"))}


def is_visible(shape):
    path = shape
    while path:
        if cmds.attributeQuery("visibility", node=path, exists=True) and not cmds.getAttr(path + ".visibility"):
            return False
        if cmds.attributeQuery("intermediateObject", node=path, exists=True) and cmds.getAttr(path + ".intermediateObject"):
            return False
        if cmds.attributeQuery("overrideEnabled", node=path, exists=True) and cmds.getAttr(path + ".overrideEnabled") \
                and not cmds.getAttr(path + ".overrideVisibility"):
            return False
        parents = cmds.listRelatives(path, parent=True, fullPath=True)
        path = parents[0] if parents else None
    return True


# --- measurements ------------------------------------------------------------------
def set_caching(enabled):
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    CachePreferences().cache_mgr.enabled = enabled


def counters():
    values = {}
    for item in cmds.liveUnrealViewport(status=True, verbose=True).split()[1:]:
        key, _, value = item.partition("=")
        try:
            values[key] = float(value)
        except ValueError:
            pass
    return values


def mark(step):
    with open(os.path.join(OUT, "progress.txt"), "a") as f:
        f.write("%.1f %s\n" % (time.time(), step))


def play_pass(realtime):
    """One playback of FIRST-LAST from Maya's own play loop; yields until it
    stops. Returns the seconds it took."""
    cmds.playbackOptions(loop="once", playbackSpeed=0, maxPlaybackSpeed=1 if realtime else 0)
    cmds.currentTime(FIRST)
    yield 0.5
    start = time.time()
    cmds.play(forward=True)
    while cmds.play(query=True, state=True):
        yield 0.01
        if time.time() - start > 120.0:
            cmds.play(state=False)
            break
    return time.time() - start


def playback_row(name, realtime, connected):
    before = counters() if connected else {}
    seconds = yield from play_pass(realtime)
    frames = LAST - FIRST + 1
    row = {"name": name, "realtime": realtime, "seconds": round(seconds, 3), "mayaFps": round(frames / seconds, 2)}
    if connected:
        after = counters()
        d = {k: after[k] - before.get(k, 0.0) for k in after if k.endswith("Total") or k in ("draws", "requests", "ueFrames", "gpuFrames", "meshFramesMapped", "meshFramesExtracted", "meshFramesFromLayout")}
        row.update({
            "draws": int(d["draws"]), "requests": int(d["requests"]), "ueFrames": int(d["ueFrames"]),
            "drawFps": round(d["draws"] / seconds, 2), "ueFps": round(d["ueFrames"] / seconds, 2),
            "lagDraws": round(d["lagDrawsTotal"] / max(d["ueFrames"], 1), 2),
            "meshFramesMapped": int(d.get("meshFramesMapped", 0)),
            "meshFramesExtracted": int(d.get("meshFramesExtracted", 0)),
            "meshFramesFromLayout": int(d.get("meshFramesFromLayout", 0)),
            "ms": {"extract": round(d["extractMsTotal"] / max(d["requests"], 1), 3),
                   "write": round(d["writeMsTotal"] / max(d["requests"], 1), 3),
                   "ueApply": round(d["ueApplyMsTotal"] / max(d["ueFrames"], 1), 3),
                   "ueRender": round(d["ueRenderMsTotal"] / max(d["ueFrames"], 1), 3),
                   "ueGpu": round(d["ueGpuMsTotal"] / max(d["ueFrames"], 1), 3),
                   "upload": round(d["uploadMsTotal"] / max(d["ueFrames"], 1), 3)},
        })
    return row


def shown_frame():
    c = counters()
    return c.get("shownFrame", -1.0), c.get("shownSeq", 0.0)


def wait_shown(frame, timeout=10.0):
    """Yields until the UE frame shown is one sent at `frame`; milliseconds,
    or None after the timeout."""
    start = time.time()
    while time.time() - start < timeout:
        if round(shown_frame()[0]) == frame:
            return (time.time() - start) * 1000.0
        yield 0.002
    return None


def scrub(result):
    jumps = []
    for f in SCRUB_FRAMES:
        t = time.time()
        cmds.currentTime(f)
        set_ms = (time.time() - t) * 1000.0
        ms = yield from wait_shown(f)
        jumps.append({"frame": f, "setTimeMs": round(set_ms, 2), "shownMs": None if ms is None else round(ms + set_ms, 2)})
        yield 0.5
    result["scrub"] = jumps

    # A timeline drag: one frame every 33 ms over 1-60, as a user dragging.
    before = counters()
    for f in range(1, 61):
        cmds.currentTime(f)
        yield 0.033
    ms = yield from wait_shown(60)
    after = counters()
    result["drag"] = {"frames": 60, "ueFramesDuring": int(after["ueFrames"] - before["ueFrames"]),
                      "draws": int(after["draws"] - before["draws"]),
                      "lastFrameShownMs": None if ms is None else round(ms, 2)}


def save_ue_frame(folder, frame):
    """Yields until UE frames of `frame` have been shown for SETTLE_SECONDS,
    then keeps the last one (folder/ue_<frame>.png/.pfm)."""
    start = time.time()
    first_match, first_seq = None, None
    while time.time() - start < FRAME_TIMEOUT:
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        if reply != "none":
            shown, seq = (float(v) for v in reply.split())
            if round(shown) == frame:
                if first_match is None:
                    first_match, first_seq = time.time(), seq
                elif time.time() - first_match >= SETTLE_SECONDS:
                    return {"seq": int(seq), "ueFramesWhileSettling": int(seq - first_seq)}
            else:
                first_match = None
        yield 0.05
    raise RuntimeError("no UE frame of Maya frame %d within %.0f s" % (frame, FRAME_TIMEOUT))


def maya_view(panel, on):
    if on:
        cmds.modelEditor(panel, edit=True, allObjects=True, useDefaultMaterial=False, displayLights="default",
                         rendererOverrideName="liveUnrealViewportOverride")
    else:
        cmds.modelEditor(panel, edit=True, rendererOverrideName="")
        cmds.modelEditor(panel, edit=True, allObjects=False, polymeshes=True, useDefaultMaterial=True,
                         displayLights="flat", displayTextures=False)


def steps(result, camera, panel, window):
    maya_view(panel, False)
    cmds.modelEditor(panel, edit=True, allObjects=True, useDefaultMaterial=False, displayLights="default")
    yield 2.0
    cmds.evaluationManager(mode="parallel")
    set_caching(False)
    mark("maya only")
    for speed, realtime in SPEEDS:
        yield from play_pass(bool(realtime))  # warm-up
        row = yield from playback_row("mayaOnly_" + speed, bool(realtime), False)
        result["playback"].append(row)

    result["connected"] = connect()
    mark("connect: " + result["connected"])
    maya_view(panel, True)
    cmds.currentTime(FIRST)
    yield 20.0  # first connection: UE builds the mesh buffers and compiles shaders
    for name, em_mode, caching in SETUPS:
        cmds.evaluationManager(mode=em_mode)
        set_caching(caching)
        mark("setup " + name)
        yield from play_pass(False)  # warm-up (fills the cache)
        if caching:
            yield 3.0
        for speed, realtime in SPEEDS:
            row = yield from playback_row(name + "_" + speed, bool(realtime), True)
            result["playback"].append(row)
            mark("%s %s maya %.1f ue %.1f" % (name, speed, row["mayaFps"], row["ueFps"]))
        image = os.path.join(OUT, "view_%s.png" % name)
        cmds.refresh(currentView=True, fileExtension="png", filename=image)

    cmds.evaluationManager(mode="parallel")
    set_caching(False)
    mark("scrub")
    yield from scrub(result)

    mark("match")
    folder = os.path.join(OUT, "match")
    os.makedirs(folder, exist_ok=True)
    shots = []
    for f in MATCH_FRAMES:
        cmds.currentTime(f)
        shot = yield from save_ue_frame(folder, f)
        shot["frame"] = f
        shots.append(shot)
    cmds.liveUnrealViewport(disconnect=True)
    cmds.displayPref(displayGradient=False)
    cmds.displayRGBColor("background", 0, 0, 0)
    maya_view(panel, False)
    # Shapes whose drawing override turns shading off (M4Y4's eye expression
    # shapes) are wireframe in Maya and stay out of UE; hidden here, so the
    # silhouette holds only what UE draws.
    for shape in cmds.ls(type="mesh") or []:
        if cmds.getAttr(shape + ".overrideEnabled") and not cmds.getAttr(shape + ".overrideShading"):
            cmds.setAttr(shape + ".overrideVisibility", False)
    for shot in shots:
        cmds.currentTime(shot["frame"])
        yield 0.5
        cmds.refresh(currentView=True, fileExtension="png",
                     filename=os.path.join(folder, "maya_%04d.png" % shot["frame"]))
    result["match"] = shots
    result["ok"] = True


def run():
    result = {"ok": False, "set": RIG_SET, "range": [FIRST, LAST], "size": [1280, 720], "playback": []}
    try:
        cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        registered = cmds.evaluator(query=True, name=True) or []
        if GPU_DEFORMERS in ("0", "1") and "deformer" in registered:
            cmds.evaluator(name="deformer", enable=GPU_DEFORMERS == "1")
        result["evaluators"] = sorted(n for n in registered if cmds.evaluator(name=n, query=True, enable=True))
        t = time.time()
        camera, scene = build()
        scene["buildSeconds"] = round(time.time() - t, 2)
        result["scene"] = scene
        mark("built %d triangles" % scene["triangles"])
        window, panel = make_panel(camera, "rig scene")
        L.front(window)
    except Exception:
        result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)
        return

    def guarded():
        try:
            yield from steps(result, camera, panel, window)
        except Exception:
            result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2, default=str)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)

    L.DRIVER = L.Driver(guarded())  # kept alive with its timer
    L.DRIVER.start()


if __name__ == "__main__":
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("rig_scene_check started\n")
    maya.utils.executeDeferred(run)

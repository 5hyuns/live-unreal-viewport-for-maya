"""Check: a deformed character streamed to the real UE editor has the
same silhouette as in Maya.

Started by tools/run-e2e-check.ps1 -Script deform_check.py -Level /Game/LuvTests/L_MeshTest
(an empty level: only sun, sky and exposure, so every finite UE depth pixel
belongs to a streamed mesh).

Character (luv_character.py): about 5k triangles, skinCluster, blendShape
and lattice, keyed over frames 1-48.

For each evaluation setup (Parallel + Cached Playback on, then DG) and each
of FRAMES:
  ue      with the liveUnrealViewport override on: set the frame, keep
          drawing until UE frames of that Maya frame have been shown for
          SETTLE_SECONDS, then save the last one with -debugSaveFrame
          (<setup>/ue_<frame>.png and .pfm)
  maya    with the override off, the same camera and viewport size: the
          character alone in flat white on black (<setup>/maya_<frame>.png)
At the last frame, two viewport shots with the character selected
(<setup>/selected_<n>.png) show the selection wireframe over UE's surface.

tests/gui/analyze_deform.py compares the two masks.
Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder).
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
FIRST, LAST = 1, 48
FRAMES = [1, 6, 11, 16, 21, 26, 31, 36, 41, 48]
SIZE = (1280, 720)
SETTLE_SECONDS = 1.5
FRAME_TIMEOUT = 30.0
SETUPS = [("parallel_cached", "parallel", True), ("dg", "off", False)]


def set_caching(enabled):
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    CachePreferences().cache_mgr.enabled = enabled


def caching_enabled():
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    return bool(CachePreferences().cache_mgr.enabled)


def make_panel(camera):
    window = cmds.window(title="luv check", widthHeight=SIZE)
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=camera, grid=False, headsUpDisplay=False,
                     displayAppearance="smoothShaded")
    cmds.showWindow(window)
    cmds.window(window, edit=True, widthHeight=SIZE)
    cmds.setFocus(panel)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    return window, panel


def use_override(panel, on):
    if on:
        cmds.modelEditor(panel, edit=True, allObjects=True, rendererOverrideName="liveUnrealViewportOverride")
    else:
        # Standard Viewport 2.0, the character alone: white surface shader,
        # no lights needed, black background.
        cmds.modelEditor(panel, edit=True, rendererOverrideName="")
        cmds.modelEditor(panel, edit=True, allObjects=False, polymeshes=True, displayLights="default")


def refresh(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.02)


def save_ue_frame(folder, frame):
    """Draws until UE frames of `frame` have been shown for SETTLE_SECONDS,
    then saves the last one. Returns (seq, UE frames shown while settling)."""
    deadline = time.time() + FRAME_TIMEOUT
    first_match, first_seq = None, None
    while time.time() < deadline:
        cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        if reply != "none":
            shown, seq = (float(v) for v in reply.split())
            if round(shown) == frame:
                if first_match is None:
                    first_match, first_seq = time.time(), seq
                elif time.time() - first_match >= SETTLE_SECONDS:
                    return int(seq), int(seq - first_seq)
            else:
                first_match = None
        time.sleep(0.02)
    raise RuntimeError("no UE frame of Maya frame %d within %.0f s" % (frame, FRAME_TIMEOUT))


def run():
    result = {"ok": False, "size": list(SIZE), "frames": FRAMES, "setups": []}
    window = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        # 64 x 40 sides: 5,248 triangles.
        body, camera = build_character(64, 40, FIRST, LAST)
        shape = cmds.listRelatives(body, shapes=True, noIntermediate=True)[0]
        result["triangles"] = cmds.polyEvaluate(body, triangle=True)
        cmds.displayPref(displayGradient=False)
        cmds.displayRGBColor("background", 0, 0, 0)

        deadline = time.time() + 30
        while cmds.liveUnrealViewport(connect=True, **editor_flag()) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        result["connected"] = cmds.liveUnrealViewport(status=True)

        window, panel = make_panel(camera)
        warmed = False
        for name, em_mode, caching in SETUPS:
            folder = os.path.join(OUT, name)
            os.makedirs(folder, exist_ok=True)
            cmds.evaluationManager(mode=em_mode)
            set_caching(caching)
            setup = {"name": name, "emMode": cmds.evaluationManager(query=True, mode=True)[0],
                     "cachingOn": caching_enabled(), "shots": []}

            use_override(panel, True)
            cmds.currentTime(FIRST)
            if not warmed:
                # First connection: UE builds the mesh buffers and compiles
                # the material's shaders.
                refresh(20.0)
                warmed = True
            for f in FRAMES:
                cmds.currentTime(f)
                seq, shown = save_ue_frame(folder, f)
                setup["shots"].append({"frame": f, "seq": seq, "ueFramesWhileSettling": shown,
                                       "ue": os.path.join(folder, "ue_%04d.png" % f)})

            # For the eye, not scored: the selection wireframe over UE's
            # surface, which lies at the same depth (two shots, to see
            # whether it flickers between draws).
            cmds.select(body)
            for k in range(2):
                refresh(1.0)
                cmds.refresh(currentView=True, force=True, fileExtension="png",
                             filename=os.path.join(folder, "selected_%d.png" % k))
            cmds.select(clear=True)

            use_override(panel, False)
            for shot in setup["shots"]:
                cmds.currentTime(shot["frame"])
                refresh(0.3)
                image = os.path.join(folder, "maya_%04d.png" % shot["frame"])
                cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
                shot["maya"] = image
            result["setups"].append(setup)
        result["shape"] = shape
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
    _marker.write("deform_check started\n")
maya.utils.executeDeferred(run)

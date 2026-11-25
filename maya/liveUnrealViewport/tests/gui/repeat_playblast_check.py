"""Check: the same playblast gives the same UE frames, and the render
warm-up default.

Started by tools/run-e2e-check.ps1 -Script repeat_playblast_check.py -Level /Game/LuvTests/L_TimeTest
(scene: luv_time_scene.py, the override on, the twin hidden).

Repeatability: frames 1-100 playblast three times with render warm-up 16:
  a, b  one after the other in one Maya session
  c     after disconnecting and connecting again
Each run keeps the UE frames it showed (<run>/ue_<frame>.png, .pfm).

Warm-up: frames 1-48 playblast with render warm-up 32 (the reference), then
0, 2, 4, 8 and 16 (warmup_<n>/ue_<frame>.png); the time of each playblast is
kept. The first frame of every playblast carries a camera cut, which UE
renders with at least luv.CameraCutWarmup passes, so these counts are the
passes of the frames after it, which build on the frames before them.

tests/gui/analyze_repeat_playblast.py compares them.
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
from luv_time_scene import (FIRST, LAST, SIZE, build_scene, connect, make_panel, playblast_ue,  # noqa: E402
                            refresh, restore_warmup_vars, saved_warmup_vars)

OUT = os.environ["LUV_GUI_OUT"]
WARMUP_FRAMES = list(range(1, 49))
WARMUPS = [32, 0, 2, 4, 8, 16]


def run():
    result = {"ok": False, "size": list(SIZE), "first": FIRST, "last": LAST, "runs": {}, "warmups": {},
              "warmupFrames": WARMUP_FRAMES}
    warmup_vars = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        warmup_vars = saved_warmup_vars()
        _, twin, camera = build_scene()
        cmds.liveUnrealViewport(renderWarmup=16, engineWarmup=0)
        result["connected"] = connect()
        window, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, allObjects=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.setAttr(twin + ".visibility", False)
        cmds.currentTime(FIRST)
        refresh(20.0)  # first connection: mesh buffers and shaders

        for name in ("a", "b", "c"):
            if name == "c":
                cmds.liveUnrealViewport(disconnect=True)
                refresh(1.0)
                result["reconnected"] = connect()
                cmds.currentTime(FIRST)
                refresh(5.0)
            seconds, saves = playblast_ue(panel, os.path.join(OUT, name))
            result["runs"][name] = {"seconds": seconds, "saves": saves}

        for n in WARMUPS:
            cmds.liveUnrealViewport(renderWarmup=n)
            cmds.currentTime(FIRST)
            refresh(1.0)
            seconds, saves = playblast_ue(panel, os.path.join(OUT, "warmup_%d" % n), WARMUP_FRAMES)
            result["warmups"][str(n)] = {"seconds": seconds, "saves": saves}
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        if warmup_vars is not None:
            restore_warmup_vars(warmup_vars)
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("repeat_playblast_check started\n")
maya.utils.executeDeferred(run)

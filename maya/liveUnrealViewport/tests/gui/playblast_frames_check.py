"""Check: in a playblast, every UE frame shows the UE world at that frame's
Maya time, and the streamed character in that frame's pose.

Started by tools/run-e2e-check.ps1 -Script playblast_frames_check.py -Level /Game/LuvTests/L_TimeTest.
The level holds a LuvTimeTestActor: an unlit green 50 cm cube that UE moves
to Origin + (100 t, 0, 30 sin 2t) cm for Maya time t (UE axes). This scene
holds its Maya twin, a green 50 cm cube driven by the same formula in Maya
axes through an expression (luvMayaOnly, so it is never streamed), and the
test character (luv_character.py, white), keyed over frames 1-100.

Two playblasts of frames 1-100 at 1280x720 from a still camera:
  ue    override on, twin hidden. A time-change callback saves the UE frame
        last shown (-debugSaveFrame) before each new frame is drawn, so
        ue/ue_<frame>.png and .pfm are exactly the UE frames the playblast
        showed. The playblast's own images go to ue/blast.
  maya  override off: Maya's own drawing of the twin (green) and the
        character (red), to maya/frame.<frame>.png.
Render warm-up 16 and engine warm-up 0 are set for the run.

tests/gui/analyze_playblast_frames.py compares them.
Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import (FIRST, LAST, ORIGIN, SIZE, build_scene, connect, make_panel, playblast,  # noqa: E402
                            playblast_ue, refresh, restore_warmup_vars, saved_warmup_vars)

OUT = os.environ["LUV_GUI_OUT"]


def run():
    result = {"ok": False, "size": list(SIZE), "first": FIRST, "last": LAST, "origin": ORIGIN}
    warmup_vars = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        warmup_vars = saved_warmup_vars()
        body, twin, camera = build_scene()
        result["triangles"] = cmds.polyEvaluate(body, triangle=True)
        result["settings"] = cmds.liveUnrealViewport(renderWarmup=16, engineWarmup=0)
        result["connected"] = connect()
        window, panel = make_panel(camera, "luv check")

        # UE: the override on, the twin hidden.
        cmds.modelEditor(panel, edit=True, allObjects=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.setAttr(twin + ".visibility", False)
        cmds.currentTime(FIRST)
        refresh(20.0)  # first connection: mesh buffers and shaders
        result["ueSeconds"], result["ueSaves"] = playblast_ue(panel, os.path.join(OUT, "ue"))

        # Maya: the override off, the twin and the character alone.
        cmds.setAttr(twin + ".visibility", True)
        cmds.setAttr("luvWhite.outColor", 1, 0, 0, type="double3")  # the character in red, apart from the background
        cmds.modelEditor(panel, edit=True, rendererOverrideName="")
        cmds.modelEditor(panel, edit=True, allObjects=False, polymeshes=True, displayLights="default")
        refresh(1.0)
        result["mayaSeconds"] = playblast(panel, os.path.join(OUT, "maya"))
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
    _marker.write("playblast_frames_check started\n")
maya.utils.executeDeferred(run)

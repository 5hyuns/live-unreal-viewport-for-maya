"""Smoke test of the package: Maya loads the plug-in and the menu from the
module in dist/maya only, UE runs the packaged plugin in a blank project on
an empty level (tools/smoke-test.ps1).

Steps, each recorded in result.json:
  menu       the Live Unreal menu exists (built from the module's scripts)
  connect    the menu's Connect to UE action connects
  image      a panel showing UE gets a UE frame (-debugSaveFrame)
  playblast  the test character (luv_character.py, deforming, keyed over
             frames 1-10) and a directional light: a 10-frame playblast with
             the override on keeps every UE frame it showed (ue/), then Maya's
             own drawing of the character in red (maya/)
tests/gui/analyze_smoke.py compares them.
Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_character import build_character  # noqa: E402
import luv_time_scene  # noqa: E402
from luv_time_scene import (SIZE, make_panel, playblast, playblast_ue, refresh, restore_warmup_vars,  # noqa: E402
                            saved_warmup_vars)

OUT = os.environ["LUV_GUI_OUT"]
FIRST, LAST = 1, 10


RESULT = {"ok": False, "first": FIRST, "last": LAST, "size": list(SIZE)}


def start():
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        RESULT["pluginPath"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
    except Exception:
        RESULT["error"] = traceback.format_exc()
    cmds.evalDeferred(run, lowestPriority=True)  # after the menu is built on idle


def run():
    result = RESULT
    warmup_vars = None
    try:
        if "error" in result:
            raise RuntimeError("plug-in not loaded")
        import luv_menu
        result["menuModule"] = luv_menu.__file__
        result["menu"] = bool(cmds.menu(luv_menu.MENU, exists=True))
        warmup_vars = saved_warmup_vars()

        cmds.file(new=True, force=True)
        body, camera = build_character(32, 20, FIRST, LAST)
        cmds.currentUnit(time="film")
        light = cmds.directionalLight(intensity=1.0)
        cmds.xform(cmds.listRelatives(light, parent=True)[0], rotation=(-45, 30, 0))
        cmds.displayPref(displayGradient=False)
        cmds.displayRGBColor("background", 0, 0, 0)
        cmds.select(clear=True)
        result["settings"] = cmds.liveUnrealViewport(renderWarmup=16, engineWarmup=0)

        result["connect"] = luv_menu.connect(os.environ.get("LUV_EDITOR_PID") or None)
        window, panel = make_panel(camera, "luv smoke")
        cmds.modelEditor(panel, edit=True, allObjects=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.currentTime(FIRST)
        refresh(20.0)  # first connection: mesh buffers and shaders
        image_dir = os.path.join(OUT, "image")
        os.makedirs(image_dir, exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=image_dir)  # arms the frame copy
        refresh(1.0)
        result["image"] = cmds.liveUnrealViewport(debugSaveFrame=image_dir)
        result["status"] = cmds.liveUnrealViewport(status=True)

        # The playblast helpers cover luv_time_scene.FIRST-LAST, numbered by frame.
        luv_time_scene.FIRST, luv_time_scene.LAST = FIRST, LAST
        result["ueSeconds"], result["ueSaves"] = playblast_ue(panel, os.path.join(OUT, "ue"))

        cmds.setAttr("luvWhite.outColor", 1, 0, 0, type="double3")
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
    _marker.write("smoke_check started\n")
maya.utils.executeDeferred(start)

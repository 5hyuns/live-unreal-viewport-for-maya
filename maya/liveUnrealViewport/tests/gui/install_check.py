"""Installer check, Maya side: Maya started with only the installed files
(MAYA_APP_DIR pointing at the folder the installer wrote, no module path,
nothing loaded by the script) loads the plug-in by itself, builds the menu,
connects to the editor that uses the installed UE plugin and gets UE frames.

Started by tools/check-installer.ps1. Writes result.json with one
true/false per check.

Environment: LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT, LUV_INSTALLED_MODULE
(the installed module folder), LUV_INSTALLED_VERSION (the version the
installer recorded), LUV_EDITOR_PID (optional: the editor to connect to;
other editors may serve too).
"""
import json
import os
import re
import sys
import time
import traceback

import maya.cmds as cmds

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
MODULE = os.path.normcase(os.path.normpath(os.environ["LUV_INSTALLED_MODULE"]))
RESULT = {"ok": False, "checks": {}}
TRIES = {"n": 0}


def check(name, value):
    RESULT["checks"][name] = bool(value)


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def wait_for_plugin():
    # The plug-in preferences load it with evalDeferred; the menu follows on idle.
    loaded = cmds.pluginInfo("liveUnrealViewport", query=True, loaded=True)
    if not loaded or not cmds.menu("luvMainMenu", exists=True):
        TRIES["n"] += 1
        if TRIES["n"] < 300:  # about 30 s
            time.sleep(0.1)
            cmds.evalDeferred(wait_for_plugin, lowestPriority=True)
            return
    run()


def run():
    try:
        check("plug-in loaded at start-up", cmds.pluginInfo("liveUnrealViewport", query=True, loaded=True))
        path = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        RESULT["pluginPath"] = path
        check("plug-in from the installed module", os.path.normcase(os.path.normpath(path)).startswith(MODULE))
        version = cmds.pluginInfo("liveUnrealViewport", query=True, version=True)
        RESULT["pluginVersion"] = version
        check("plug-in version as installed", version == os.environ.get("LUV_INSTALLED_VERSION"))
        check("menu exists", cmds.menu("luvMainMenu", exists=True))
        import luv_menu
        RESULT["menuModule"] = luv_menu.__file__
        check("menu script from the installed module",
              os.path.normcase(os.path.normpath(luv_menu.__file__)).startswith(MODULE))

        cmds.file(new=True, force=True)
        cam, _ = cmds.camera(name="luvInstallCam")
        cmds.viewPlace(cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
        win, panel = make_panel(cam, "luv install")
        cube = cmds.polyCube(name="luvInstallCube", width=100, height=100, depth=100)[0]
        cmds.move(0, 100, 0, cube)

        deadline = time.time() + 30
        while luv_menu.connect(os.environ.get("LUV_EDITOR_PID") or None) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        check("connect", cmds.liveUnrealViewport(status=True) == "connected")
        luv_menu.use_in_panel(panel)
        refresh(15.0)
        text = cmds.liveUnrealViewport(status=True, verbose=True)
        RESULT["status"] = text
        m = re.search(r"\bueFrames=(\d+)", text)
        check("UE frames", m and int(m.group(1)) > 0)
        luv_menu.disconnect()
        RESULT["ok"] = all(RESULT["checks"].values())
    except Exception:
        RESULT["error"] = traceback.format_exc()
    finish()


cmds.evalDeferred(wait_for_plugin, lowestPriority=True)

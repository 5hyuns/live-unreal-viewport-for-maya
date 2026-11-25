"""Menu check: the "Live Unreal" menu appears with the plug-in and goes
with it, and each of its actions does its job against the real editor.

Started by tools/run-e2e-check.ps1 -UseModule -Script menu_check.py
(the menu's script comes from the Maya module). Writes result.json with one
true/false per check; analyze_menu.py prints them.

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
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
RESULT = {"ok": False, "checks": {}}


def check(name, value):
    RESULT["checks"][name] = bool(value)


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def start():
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
    except Exception:
        RESULT["error"] = traceback.format_exc()
        finish()
        return
    cmds.evalDeferred(run, lowestPriority=True)  # after the menu is built on idle


def run():
    try:
        import luv_menu
        check("menu exists", cmds.menu(luv_menu.MENU, exists=True))
        labels = [cmds.menuItem(i, query=True, label=True) for i in cmds.menu(luv_menu.MENU, query=True, itemArray=True)
                  if not cmds.menuItem(i, query=True, divider=True)]
        RESULT["labels"] = labels
        check("one item per action", labels == [item[0] for item in luv_menu.ITEMS if item])

        cam, _ = cmds.camera(name="luvMenuCam")
        cmds.viewPlace(cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
        win, panel = make_panel(cam, "luv check")
        cube = cmds.polyCube(name="luvMenuCube", width=100, height=100, depth=100)[0]
        cmds.move(0, 100, 0, cube)

        RESULT["connect"] = luv_menu.connect(os.environ.get("LUV_EDITOR_PID") or None)
        connect()
        check("connect", cmds.liveUnrealViewport(status=True) == "connected")
        check("panel uses UE", luv_menu.use_in_panel(panel, on=True) == panel
              and cmds.modelEditor(panel, query=True, rendererOverrideName=True) == luv_menu.RENDERER)
        refresh(3.0)
        check("status", "connected" in luv_menu.status())

        settings = luv_menu.settings_node()
        check("settings node", cmds.nodeType(settings) == "luvSettings")
        actor = luv_menu.create_engine_actor()
        check("engine actor", cmds.nodeType(actor) == "luvEngineActor")
        cmds.delete(cmds.listRelatives(actor, parent=True) or actor)

        cmds.select(cube)
        shape = cmds.listRelatives(cube, shapes=True)[0]
        luv_menu.set_mesh_flag("luvCollision", True)
        check("collision on", cmds.getAttr(shape + ".luvCollision"))
        luv_menu.set_mesh_flag("luvCollision", False)
        check("collision off", not cmds.getAttr(shape + ".luvCollision"))
        luv_menu.set_mesh_flag("luvMayaOnly", True)
        check("maya only on", cmds.getAttr(shape + ".luvMayaOnly"))
        luv_menu.set_mesh_flag("luvMayaOnly", False)
        check("maya only off", not cmds.getAttr(shape + ".luvMayaOnly"))
        refresh(2.0)

        cmds.select(cube)
        ids = luv_menu.bake_selection()
        RESULT["bakeIds"] = ids
        check("bake", len(ids) == 1 and ids[0])
        refresh(3.0)

        cmds.setFocus(panel)
        RESULT["pull"] = luv_menu.pull_camera(cam)
        check("pull camera", RESULT["pull"] is not None)

        window = luv_menu.material_window()
        check("material window", window is not None)
        try:
            window.close()
        except Exception:
            pass

        check("back to Viewport 2.0", luv_menu.use_in_panel(panel, on=False) == panel
              and cmds.modelEditor(panel, query=True, rendererOverrideName=True) in ("", None))
        luv_menu.disconnect()
        check("disconnect", cmds.liveUnrealViewport(status=True) != "connected")

        cmds.deleteUI(win, window=True)
        cmds.file(new=True, force=True)
        cmds.unloadPlugin("liveUnrealViewport")
        check("menu gone after unload", not cmds.menu(luv_menu.MENU, exists=True))
        RESULT["ok"] = True
    except Exception:
        RESULT["error"] = traceback.format_exc()
    finish()


if __name__ == "__main__":  # run_gui_script.mel
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("menu_check started\n")
    maya.utils.executeDeferred(start)

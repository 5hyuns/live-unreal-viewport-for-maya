"""Level check: `liveUnrealViewport -loadLevel` from Maya opens that level
in UE, and Maya's scene comes back in it with the full sync that follows.

Started by tools/run-e2e-check.ps1 -Script level_check.py -Level /Game/LuvTests/L_MeshTest.
UE starts on L_MeshTest; Maya asks for L_AxisTest. Writes before/ and after/
(-debugSaveFrame of the UE image) and result.json; ue.log has the
"opened level" line.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
LEVEL = "/Game/LuvTests/L_AxisTest"


def save_frame(name):
    folder = os.path.join(OUT, name)
    os.makedirs(folder, exist_ok=True)
    cmds.refresh(currentView=True, force=True)
    return cmds.liveUnrealViewport(debugSaveFrame=folder)


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        sphere = cmds.polySphere(radius=50, name="luvLevelSphere")[0]
        cmds.move(0, 60, 0, sphere)
        _, camera = cmds.camera(name="luvLevelCam")
        cmds.viewPlace(camera, eye=(0, 60, 600), lookAt=(0, 60, 0))
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        refresh(10.0)  # the sphere reaches UE in L_MeshTest
        result["before"] = save_frame("before")
        result["loadLevel"] = cmds.liveUnrealViewport(loadLevel=LEVEL)
        refresh(15.0)  # the command goes out, UE opens the level, the full sync follows
        result["after"] = save_frame("after")
        result["settings"] = cmds.liveUnrealViewport(status=True, verbose=True)
        # The level is kept in the scene: asking again is answered "already open".
        result["loadAgain"] = cmds.liveUnrealViewport(loadLevel=LEVEL)
        refresh(3.0)
        result["levelAttr"] = cmds.getAttr(cmds.liveUnrealViewport(settingsNode=True) + ".levelPath")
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


if __name__ == "__main__":  # run_gui_script.mel
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("level_check started\n")
    maya.utils.executeDeferred(run)

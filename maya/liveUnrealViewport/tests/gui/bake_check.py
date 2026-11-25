"""Bake check: `liveUnrealViewport -bake` from Maya makes UE save a static
mesh asset of the streamed mesh and place it.

Started by tools/run-e2e-check.ps1 -Script bake_check.py -Level /Game/LuvTests/L_MeshTest.
Afterwards the asset is <project>/Content/LiveUnrealViewport/Baked/luvBakeSphereShape*.uasset
(the check script deletes it again). result.json lists what Maya got back.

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


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        sphere = cmds.polySphere(radius=50, name="luvBakeSphere")[0]
        cmds.move(0, 60, 0, sphere)
        _, camera = cmds.camera(name="luvBakeCam")
        cmds.viewPlace(camera, eye=(0, 60, 600), lookAt=(0, 60, 0))
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        refresh(15.0)  # the mesh reaches UE
        result["bakeId"] = cmds.liveUnrealViewport(bake="luvBakeSphereShape")
        refresh(5.0)   # the command goes out with the next draw; UE bakes and saves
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


if __name__ == "__main__":  # run_gui_script.mel
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("bake_check started\n")
    maya.utils.executeDeferred(run)

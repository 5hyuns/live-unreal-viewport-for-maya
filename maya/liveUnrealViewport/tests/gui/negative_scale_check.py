"""Negative scale check: a mesh whose scale turns negative while connected keeps its
front faces in UE.

Started by tools/run-e2e-check.ps1 -Script negative_scale_check.py. A 100 cm cube at
the origin is seen from 500 cm along +Z, so UE's depth at the image centre is
450 cm (the near face) when faces are culled the right way, and 550 cm (the far
face) when the winding is the wrong way round. The cube is moved, mirrored
(scale X -1), moved while mirrored and mirrored back; after each step the
shown UE frame is saved and its centre depth read. result.json: depth per step;
ok when every step is within 5 cm of 450.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import struct
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
NEAR_FACE = 450.0
TOLERANCE = 5.0


def save_frame(name, settle=3.0):
    """Draws for `settle` seconds, then saves the UE image shown last."""
    folder = os.path.join(OUT, name)
    os.makedirs(folder, exist_ok=True)
    refresh(settle)
    deadline = time.time() + 10.0
    while time.time() < deadline:
        cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        if reply != "none":
            return folder
        time.sleep(0.05)
    return None


def centre_depth(folder):
    """Linear depth (cm) at the centre of the one .pfm in folder."""
    name = [f for f in os.listdir(folder) if f.endswith(".pfm")][0]
    with open(os.path.join(folder, name), "rb") as f:
        data = f.read()
    lines, pos = [], 0
    while len(lines) < 3:
        end = data.index(b"\n", pos)
        lines.append(data[pos:end].decode())
        pos = end + 1
    width, height = (int(v) for v in lines[1].split())
    endian = "<" if float(lines[2]) < 0 else ">"
    index = (height // 2) * width + width // 2
    return struct.unpack_from(endian + "f", data, pos + index * 4)[0]


STATE = {"result": {"ok": False, "steps": {}}}


def finish():
    result = STATE["result"]
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(result, f, indent=2)
    try:
        cmds.liveUnrealViewport(disconnect=True)
    except Exception:
        pass
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def guarded(step):
    def wrapper():
        try:
            step()
        except Exception:
            STATE["result"]["error"] = traceback.format_exc()
            finish()
    return wrapper


@guarded
def start():
    result = STATE["result"]
    cmds.scriptEditorInfo(historyFilename=os.path.join(OUT, "script_editor.txt"), writeHistory=True)
    cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
    cmds.file(new=True, force=True)
    cube = cmds.polyCube(width=100, height=100, depth=100, name="luvMirrorCube")[0]
    view_cam, _ = cmds.camera(name="luvViewCam")
    cmds.viewPlace(view_cam, eye=(0, 0, 500), lookAt=(0, 0, 0))
    result["connected"] = connect()
    _, panel = make_panel(view_cam, "luv check")
    cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
    refresh(8.0)

    steps = [
        ("plain", (0, 0, 0), 1.0),
        ("moved", (0, 10, 0), 1.0),
        ("mirrored", (0, 10, 0), -1.0),
        ("mirroredMoved", (0, -10, 0), -1.0),
        ("back", (0, 0, 0), 1.0),
    ]
    ok = result["connected"]
    for name, translate, scale_x in steps:
        cmds.setAttr(cube + ".translate", *translate)
        cmds.setAttr(cube + ".scaleX", scale_x)
        folder = save_frame(name)
        depth = centre_depth(folder) if folder else None
        result["steps"][name] = depth
        ok = ok and depth is not None and abs(depth - NEAR_FACE) <= TOLERANCE
    result["ok"] = bool(ok)
    finish()


if __name__ == "__main__":  # run_gui_script.mel
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("negative_scale_check started\n")
    maya.utils.executeDeferred(start)

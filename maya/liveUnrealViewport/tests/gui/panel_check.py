"""Check: the Live panel in Maya's GUI against a real UE editor. The
panel lists the editor this run started; choosing it and a viewport, one
press of the main button connects and shows UE in that viewport, option
changes reach the scene's luvSettings node and UE keeps answering, and a
second press puts the viewport back to Viewport 2.0 and disconnects.

Started by tools/run-e2e-check.ps1 -Script panel_check.py. Writes result.json
with one true/false per check.

Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import json
import os
import re
import sys
import traceback

import maya.cmds as cmds

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
# The plug-in's Python UI, also when the plug-in loads from the build tree.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(
    os.environ["LUV_GUI_SCRIPT"])))), "python"))
from luv_time_scene import make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
RESULT = {"ok": False, "checks": {}}


def check(name, value):
    RESULT["checks"][name] = bool(value)


def finish():
    RESULT["ok"] = "error" not in RESULT and all(RESULT["checks"].values())
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def ue_frames():
    m = re.search(r"\bueFrames=(\d+)", cmds.liveUnrealViewport(status=True, verbose=True))
    return int(m.group(1)) if m else 0


def start():
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
    except Exception:
        RESULT["error"] = traceback.format_exc()
        finish()
        return
    cmds.evalDeferred(run, lowestPriority=True)


def run():
    try:
        import luv_panel
        pid = int(os.environ["LUV_EDITOR_PID"])
        cam, _ = cmds.camera(name="luvPanelCam")
        cmds.viewPlace(cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
        win, panel = make_panel(cam, "luv check")
        cube = cmds.polyCube(name="luvPanelCube", width=100, height=100, depth=100)[0]
        cmds.move(0, 100, 0, cube)

        w = luv_panel.show()
        w.refresh()
        editors = [w.editor.itemData(i) for i in range(w.editor.count())]
        RESULT["editors"] = [w.editor.itemText(i) for i in range(w.editor.count())]
        check("lists the editor", pid in editors)
        check("lists the viewport", w.viewport.findData(panel) >= 0)
        check("starts as Start Live", w.live.text() == "Start Live")

        w.editor.setCurrentIndex(w.editor.findData(pid))
        w.viewport.setCurrentIndex(w.viewport.findData(panel))
        w.live.click()
        RESULT["statusAfterStart"] = w.status.text()
        check("connected", cmds.liveUnrealViewport(status=True) == "connected")
        check("to the chosen editor", w.model.connected_editor() == pid)
        check("viewport shows UE",
              cmds.modelEditor(panel, query=True, rendererOverrideName=True) == luv_panel.RENDERER)
        check("button says Stop Live", w.live.text() == "Stop Live")
        check("choices locked while live", not w.editor.isEnabled() and not w.viewport.isEnabled())
        refresh(3.0)
        frames = ue_frames()
        check("UE frames", frames > 0)

        w.screen.setValue(50)
        w.screen.editingFinished.emit()
        w.output.setCurrentIndex(1)
        node = (cmds.ls(type="luvSettings") or [None])[0]
        check("settings node", node is not None)
        check("screen percentage written", node and cmds.getAttr(node + ".screenPercentage") == 50.0)
        check("output mode written", node and cmds.getAttr(node + ".outputMode") == 1)
        cmds.setAttr(cube + ".rotateY", 30)
        refresh(2.0)
        check("UE answers after the changes", ue_frames() > frames)
        RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)

        w.live.click()
        check("disconnected", cmds.liveUnrealViewport(status=True) == "disconnected")
        check("viewport back to Viewport 2.0", cmds.modelEditor(panel, query=True, rendererOverrideName=True) == "")
        check("button says Start Live", w.live.text() == "Start Live")
        w.close()
    except Exception:
        RESULT["error"] = traceback.format_exc()
    finish()


start()

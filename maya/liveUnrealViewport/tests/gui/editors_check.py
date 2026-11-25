"""Check: two UE editors serve Maya at once; Maya lists them, refuses to
guess between them, connects to the one it is told and switches to the other.

Started by tools/run-multi-editor-check.ps1, which opens the host project
and a second project (LuvSecond) without windows. Writes result.json with
one true/false per check; the runner prints them.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import re
import sys
import traceback

import maya.cmds as cmds

HERE = os.path.dirname(os.environ["LUV_GUI_SCRIPT"])
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "..", "python"))  # luv_menu from the source tree
from luv_time_scene import make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
RESULT = {"ok": False, "checks": {}}
HOST, SECOND = "LiveUnrealViewportHost", "LuvSecond"


def check(name, value):
    RESULT["checks"][name] = bool(value)


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def verbose():
    return cmds.liveUnrealViewport(status=True, verbose=True)


def field(text, name):
    m = re.search(r"\b%s=(\S+)" % name, text)
    return m.group(1) if m else None


def ue_frames():
    return int(field(verbose(), "ueFrames") or 0)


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
        import luv_menu
        maya_pid = os.getpid()
        editors = luv_menu.editors()
        RESULT["editors"] = editors
        by_name = {e["project"]: e for e in editors}
        check("two editors listed", len(editors) == 2 and set(by_name) == {HOST, SECOND})
        check("both free", all(e["mayaPid"] == 0 for e in editors))
        check("project files listed",
              all(e["projectFile"].lower().endswith(e["project"].lower() + ".uproject") for e in editors))

        check("no guess between two", cmds.liveUnrealViewport(connect=True) == "disconnected")

        cam, _ = cmds.camera(name="luvEditorsCam")
        cmds.viewPlace(cam, eye=(0, 150, 700), lookAt=(0, 100, 0))
        win, panel = make_panel(cam, "luv check")
        cube = cmds.polyCube(name="luvEditorsCube", width=100, height=100, depth=100)[0]
        cmds.move(0, 100, 0, cube)
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")

        # By project name.
        RESULT["connectSecond"] = luv_menu.connect(SECOND)
        text = verbose()
        RESULT["statusSecond"] = text
        check("connected by name", text.startswith("connected"))
        check("status names the second editor",
              field(text, "project") == SECOND and field(text, "editor") == str(by_name[SECOND]["pid"]))
        refresh(1.0)  # the counters start over with the first draw of a connection
        before = ue_frames()
        refresh(10.0)
        frames_second = ue_frames() - before
        RESULT["framesSecond"] = frames_second
        check("frames from the second editor", frames_second > 0)
        listed = {e["project"]: e for e in luv_menu.editors()}
        check("second listed as in use", listed[SECOND]["mayaPid"] == maya_pid and listed[HOST]["mayaPid"] == 0)

        # By process id: switches editors.
        RESULT["connectHost"] = luv_menu.connect(by_name[HOST]["pid"])
        text = verbose()
        RESULT["statusHost"] = text
        check("switched by pid", text.startswith("connected") and field(text, "project") == HOST)
        refresh(1.0)  # the counters start over with the first draw of a connection
        before = ue_frames()
        refresh(10.0)
        frames_host = ue_frames() - before
        RESULT["framesHost"] = frames_host
        check("frames from the host editor", frames_host > 0)
        listed = {e["project"]: e for e in luv_menu.editors()}
        check("second free again", listed[SECOND]["mayaPid"] == 0 and listed[HOST]["mayaPid"] == maya_pid)

        # A name no editor has leaves the connection as it is.
        cmds.liveUnrealViewport(connect=True, editor="NoSuchProject")
        check("unknown name keeps the connection", field(verbose(), "project") == HOST)

        luv_menu.disconnect()
        check("disconnect", cmds.liveUnrealViewport(status=True) == "disconnected")
        RESULT["ok"] = all(RESULT["checks"].values())
    except Exception:
        RESULT["error"] = traceback.format_exc()
    finish()


start()

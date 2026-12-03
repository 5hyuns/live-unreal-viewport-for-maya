"""Live panel in interactive Maya against fake-ue, in every supported Maya
(Qt 6 / PySide6 in Maya 2025 and later, Qt 5 / PySide2 before).

Started by tools/run-maya-gui-check.ps1 -Script live_panel_check.py; the
saved viewport is scored by analyze_composite.py <output folder> live.png.

The scene is composite_check.py's: a Maya-only plane 500 cm in front of the
camera, in front of fake-ue's checkerboard on the right of 44.4 % of the
width and behind it on the left. Steps, run from a Qt timer so Maya draws
and runs its idle queue in between, as for a user:
  1 the Live panel opens (luv_panel.show()) and lists fake-ue and the
    viewport;
  2 Start Live, pressed in the panel, connects and shows UE in the viewport:
    the panel says LIVE, and the viewport is saved as live.png;
  3 Stop Live puts the viewport back to Viewport 2.0 and disconnects.
The viewport's color-managed viewing is recorded at each step. Maya 2024
and later keep it on (UE's colors pass Maya's view transform unchanged);
before 2024 it is off while the viewport shows UE and on again after Stop.
Writes result.json ("ok" when every check passes).

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT, LUV_IPC_SUFFIX.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(
    os.environ["LUV_GUI_SCRIPT"])))), "python"))

OUT = os.environ["LUV_GUI_OUT"]
PANEL = "modelPanel4"
RENDERER = "liveUnrealViewportOverride"
RESULT = {"ok": False, "checks": {}, "steps": []}
KEEPS_COLOR_MANAGEMENT = int(cmds.about(apiVersion=True)) >= 20240000


def check(name, value):
    RESULT["checks"][name] = bool(value)


def note(step, **values):
    values["step"] = step
    values["cmEnabled"] = cmds.modelEditor(PANEL, query=True, cmEnabled=True)
    values["renderer"] = cmds.modelEditor(PANEL, query=True, rendererOverrideName=True)
    values["status"] = cmds.liveUnrealViewport(status=True)
    RESULT["steps"].append(values)
    return values


class Driver(object):
    """Runs the steps (a generator yielding seconds to wait) from a Qt timer."""

    def __init__(self, gen):
        from PySide6 import QtCore
        self.gen = gen
        self.timer = QtCore.QTimer()
        self.timer.setSingleShot(True)
        self.timer.timeout.connect(self.tick)

    def start(self):
        self.timer.start(0)

    def tick(self):
        try:
            wait = next(self.gen)
        except StopIteration:
            return
        except Exception:
            RESULT["error"] = traceback.format_exc()
            finish()
            return
        self.timer.start(max(1, int(float(wait) * 1000.0)))


def ue_frames():
    text = cmds.liveUnrealViewport(status=True, verbose=True) or ""
    fields = dict(f.split("=", 1) for f in text.split() if "=" in f)
    return int(fields.get("ueFrames") or 0)


def make_scene():
    cmds.file(new=True, force=True)
    cam, cam_shape = cmds.camera(focalLength=35.0)
    cmds.xform(cam, translation=(0, 0, 0), rotation=(0, 0, 0))
    cmds.setAttr(cam_shape + ".nearClipPlane", 1.0)
    cmds.setAttr(cam_shape + ".farClipPlane", 100000.0)
    plane = cmds.polyPlane(width=6000, height=6000, axis=(0, 0, 1), subdivisionsX=1, subdivisionsY=1)[0]
    cmds.xform(plane, translation=(0, 0, -500))
    plane_shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
    cmds.addAttr(plane_shape, longName="luvMayaOnly", attributeType="bool")
    cmds.setAttr(plane_shape + ".luvMayaOnly", True)
    cmds.select(clear=True)
    mel.eval('setNamedPanelLayout "Single Perspective View"')
    cmds.modelPanel(PANEL, edit=True, camera=cam)
    cmds.modelEditor(PANEL, edit=True, grid=False, displayAppearance="smoothShaded", cmEnabled=True)
    cmds.setFocus(PANEL)


def steps():
    from PySide6 import QtCore
    import luv_panel

    RESULT["qt"] = QtCore.__name__.split(".")[0]
    RESULT["maya"] = cmds.about(version=True)
    RESULT["colorManagement"] = cmds.colorManagementPrefs(query=True, cmEnabled=True)
    check("color-managed viewing on in the viewport before Start", note("before")["cmEnabled"])

    window = luv_panel.show()
    yield 0.5
    editors = [window.editor.itemText(i) for i in range(window.editor.count())]
    viewports = [window.viewport.itemData(i) for i in range(window.viewport.count())]
    note("opened", editors=editors, viewports=viewports, pill=window.pill.text(), button=window.live.text())
    check("panel window shown", window.isVisible())
    check("fake-ue listed", any("FakeUe" in e for e in editors) and window.editor.currentData() is not None)
    check("viewport listed", PANEL in viewports)
    check("button says Start Live", window.live.text() == "Start Live")

    window.viewport.setCurrentIndex(window.viewport.findData(PANEL))
    window.live.click()
    end = time.time() + 15
    while ue_frames() < 3 and time.time() < end:
        cmds.refresh(currentView=True, force=True)
        yield 0.05
    for _ in range(20):  # the idle queue runs between the draws
        cmds.refresh(currentView=True, force=True)
        yield 0.05
    window.update_state()
    live = note("live", pill=window.pill.text(), button=window.live.text(), ueFrames=ue_frames())
    check("connected", live["status"] == "connected")
    check("viewport shows UE", live["renderer"] == RENDERER)
    check("panel says LIVE", window.pill.text() == "LIVE" and window.live.text() == "Stop Live")
    check("UE frames arrive", live["ueFrames"] >= 3)
    check("color-managed viewing while live as expected for this Maya",
          live["cmEnabled"] == KEEPS_COLOR_MANAGEMENT)
    cmds.setFocus(PANEL)
    image = os.path.join(OUT, "live.png")
    cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
    RESULT["image"] = image

    window.live.click()
    for _ in range(10):
        cmds.refresh(currentView=True, force=True)
        yield 0.05
    window.update_state()
    stopped = note("stopped", pill=window.pill.text(), button=window.live.text())
    check("Stop Live disconnects", stopped["status"] != "connected")
    check("viewport back to Viewport 2.0", stopped["renderer"] == "")
    check("color-managed viewing on again after Stop", stopped["cmEnabled"])
    check("button says Start Live again", window.live.text() == "Start Live")
    luv_panel.close()
    finish()


def finish():
    RESULT["ok"] = "error" not in RESULT and bool(RESULT["checks"]) and all(RESULT["checks"].values())
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    try:
        cmds.liveUnrealViewport(disconnect=True)
    except Exception:
        pass
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


_driver = []


def run():
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        make_scene()
    except Exception:
        RESULT["error"] = traceback.format_exc()
        finish()
        return
    # The plug-in builds its UI on idle; the steps start after it.
    cmds.evalDeferred(start, lowestPriority=True)


def start():
    _driver.append(Driver(steps()))
    _driver[0].start()


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("live_panel_check started\n")
maya.utils.executeDeferred(run)

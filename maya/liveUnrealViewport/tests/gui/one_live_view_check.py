"""Live panel check: with the override on in two panels at once, UE's image
appears in one panel only, and never with the other panel's camera.

Started by tools/run-e2e-check.ps1 -Script one_live_view_check.py (see
analyze_one_live_view.py). Panel A looks at a red sphere, panel B at a blue cube;
both windows have the same size. Grabs from the screen (what the user sees):
  a_alone       A live on its own
  both_NN_A/B   both on, while the time changes (as in playback)
  still_N_A/B   both on, nothing changing
  blast/        a playblast of B while A is live (B's frames must be UE's)
  b_after       after A is set back to Maya's renderer: B is live
Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils
import maya.OpenMayaUI as omui
from PySide6 import QtCore, QtGui, QtWidgets
from shiboken6 import wrapInstance

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
W, H = 640, 400
OVERRIDE = "liveUnrealViewportOverride"


def pump(seconds):
    end = time.time() + seconds
    while time.time() < end:
        QtWidgets.QApplication.processEvents()
        time.sleep(0.01)


def settle(count=60):
    for _ in range(count):
        cmds.refresh(force=True)
        pump(0.05)


def make_window(camera, title, left):
    window = cmds.window(title=title, widthHeight=(W, H))
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=camera, grid=False, headsUpDisplay=False,
                     displayAppearance="smoothShaded")
    cmds.showWindow(window)
    top = wrapInstance(int(omui.MQtUtil.findWindow(window)), QtWidgets.QWidget)
    top.setWindowFlags(top.windowFlags() | QtCore.Qt.WindowStaysOnTopHint)  # nothing may cover the grab
    top.show()
    cmds.window(window, edit=True, widthHeight=(W, H))
    top.move(left, 60)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    cmds.modelEditor(panel, edit=True, rendererOverrideName=OVERRIDE)
    return window, panel


def grab(panel, name):
    QtWidgets.QApplication.processEvents()
    widget = wrapInstance(int(omui.MQtUtil.findControl(panel)), QtWidgets.QWidget)
    pos = widget.mapToGlobal(widget.rect().topLeft())
    screen = QtGui.QGuiApplication.screenAt(pos) or QtGui.QGuiApplication.primaryScreen()
    geo = screen.geometry()
    screen.grabWindow(0, pos.x() - geo.x(), pos.y() - geo.y(), widget.width(), widget.height()).save(
        os.path.join(OUT, name + ".png"))
    return [widget.width(), widget.height()]


def flat(obj, rgb, name):
    shader = cmds.shadingNode("lambert", asShader=True, name=name + "L")
    cmds.setAttr(shader + ".color", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name)
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    cmds.sets(obj, edit=True, forceElement=group)


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        sphere = cmds.polySphere(radius=60, name="redSphere")[0]
        cmds.move(-400, 80, 0, sphere)
        cube = cmds.polyCube(width=120, height=120, depth=120, name="blueCube")[0]
        cmds.move(400, 80, 0, cube)
        flat(sphere, (1, 0, 0), "redSG")
        flat(cube, (0, 0, 1), "blueSG")
        for obj, angle in ((sphere, 90), (cube, 45)):
            cmds.setKeyframe(obj, attribute="rotateY", time=1, value=0)
            cmds.setKeyframe(obj, attribute="rotateY", time=20, value=angle)
        _, cam_a = cmds.camera(name="camA")
        cmds.viewPlace(cam_a, eye=(-400, 80, 300), lookAt=(-400, 80, 0))
        _, cam_b = cmds.camera(name="camB")
        cmds.viewPlace(cam_b, eye=(400, 80, 300), lookAt=(400, 80, 0))
        connect()

        _, panel_a = make_window(cam_a, "live A", 60)
        settle(100)
        result["a_alone"] = grab(panel_a, "a_alone")
        result["sizes"] = []
        _, panel_b = make_window(cam_b, "live B", 60 + W + 40)
        settle(60)
        result["sizes"] = [grab(panel_a, "both_start_A"), grab(panel_b, "both_start_B")]
        for i in range(30):
            cmds.currentTime(1 + i % 20)  # redraws every panel
            pump(0.08)
            grab(panel_a, "both_%02d_A" % i)
            grab(panel_b, "both_%02d_B" % i)
        for i in range(6):
            pump(0.5)
            grab(panel_a, "still_%d_A" % i)
            grab(panel_b, "still_%d_B" % i)
        folder = os.path.join(OUT, "blast")
        os.makedirs(folder, exist_ok=True)
        cmds.playblast(filename=os.path.join(folder, "frame"), viewer=False, percent=100, forceOverwrite=True,
                       showOrnaments=False, editorPanelName=panel_b, format="image", compression="png",
                       widthHeight=(W, H), frame=[3, 4, 5])
        cmds.modelEditor(panel_a, edit=True, rendererOverrideName="")
        settle(100)
        result["b_after"] = grab(panel_b, "b_after")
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


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

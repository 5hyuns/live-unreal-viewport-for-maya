"""Depth scale check: Maya items stay hidden behind UE meshes at every screen
percentage.

Started by tools/run-e2e-check.ps1 -Script depth_scale_check.py (see
analyze_depth_scale.py). A UE-drawn sphere stands in front of a thick yellow
Maya curve that runs through it. The panel is grabbed from the screen (what the
user sees) at 100, 50 and 25 % screen percentage, into screen_sp<N>.png.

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
from PySide6 import QtGui, QtWidgets
from shiboken6 import wrapInstance

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
PERCENTAGES = (100.0, 50.0, 25.0)


def pump(seconds):
    end = time.time() + seconds
    while time.time() < end:
        QtWidgets.QApplication.processEvents()
        time.sleep(0.01)


def grab(panel, name):
    widget = wrapInstance(int(omui.MQtUtil.findControl(panel)), QtWidgets.QWidget)
    pos = widget.mapToGlobal(widget.rect().topLeft())
    screen = QtGui.QGuiApplication.screenAt(pos) or QtGui.QGuiApplication.primaryScreen()
    geo = screen.geometry()
    screen.grabWindow(0, pos.x() - geo.x(), pos.y() - geo.y(), widget.width(), widget.height()).save(
        os.path.join(OUT, name + ".png"))
    return [widget.width(), widget.height()]


def keep_on_top(window):
    """Other applications (another Maya) must not cover the panel being grabbed."""
    from PySide6 import QtCore
    top = wrapInstance(int(omui.MQtUtil.findWindow(window)), QtWidgets.QWidget)
    top.setWindowFlags(top.windowFlags() | QtCore.Qt.WindowStaysOnTopHint)
    top.show()
    top.move(60, 60)
    top.raise_()
    top.activateWindow()


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        ball = cmds.polySphere(radius=100, name="ball")[0]
        cmds.move(0, 80, 0, ball)
        line = cmds.curve(degree=1, point=[(-400, 80, -60), (400, 80, -60)], name="line")
        shape = cmds.listRelatives(line, shapes=True)[0]
        cmds.setAttr(shape + ".overrideEnabled", 1)
        cmds.setAttr(shape + ".overrideRGBColors", 1)
        cmds.setAttr(shape + ".overrideColorRGB", 1, 1, 0)
        cmds.setAttr(shape + ".lineWidth", 6)
        _, camera = cmds.camera(name="depthCam")
        cmds.viewPlace(camera, eye=(0, 80, 700), lookAt=(0, 80, 0))
        connect()
        window, panel = make_panel(camera, "depth scale")
        keep_on_top(window)
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        node = cmds.liveUnrealViewport(settingsNode=True)
        for pct in PERCENTAGES:
            cmds.setAttr(node + ".screenPercentage", pct)
            for _ in range(80):
                cmds.refresh(force=True)
                pump(0.05)
            result["sp%d" % pct] = grab(panel, "screen_sp%d" % pct)
        cmds.setAttr(node + ".screenPercentage", 100.0)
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

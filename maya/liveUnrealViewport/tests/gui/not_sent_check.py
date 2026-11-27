"""Check: the live viewport names what UE does not get, in an orange line
at its top left.

Started by tools/run-maya-gui-check.ps1 -Script not_sent_check.py (fake-ue
is enough: the line is Maya's own). Score with:
  python maya/liveUnrealViewport/tests/gui/analyze_not_sent.py <output folder>
Driven by a Qt timer, so Maya's event loop runs between draws as in a user's
session. Grabs from the screen (what the user sees):
  none.png     only a polygon cube: no line
  on.png       a NURBS sphere and particles added: the line shows
  off.png      liveUnrealViewport -showNotSent off: the line goes away
  blast/       a playblast with ornaments, line on: no line in the frames
result.json holds the -notSent answer and the Script Editor warnings that
named the items (one is expected for all the redraws of the run).
Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.api.OpenMaya as om
import maya.cmds as cmds
import maya.OpenMayaUI as omui
import maya.utils
from PySide6 import QtCore, QtGui, QtWidgets
from shiboken6 import wrapInstance

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
W, H = 960, 540
OVERRIDE = "liveUnrealViewportOverride"
OPTION = "luvShowNotSent"


def make_window(camera):
    window = cmds.window(title="not sent", widthHeight=(W, H))
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=camera, grid=False, headsUpDisplay=True,
                     displayAppearance="smoothShaded")
    cmds.showWindow(window)
    top = wrapInstance(int(omui.MQtUtil.findWindow(window)), QtWidgets.QWidget)
    top.setWindowFlags(top.windowFlags() | QtCore.Qt.WindowStaysOnTopHint)  # nothing may cover the grab
    top.show()
    cmds.window(window, edit=True, widthHeight=(W, H))
    top.move(80, 60)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    cmds.modelEditor(panel, edit=True, rendererOverrideName=OVERRIDE)
    return panel


def grab(panel, name):
    QtWidgets.QApplication.processEvents()
    widget = wrapInstance(int(omui.MQtUtil.findControl(panel)), QtWidgets.QWidget)
    pos = widget.mapToGlobal(widget.rect().topLeft())
    screen = QtGui.QGuiApplication.screenAt(pos) or QtGui.QGuiApplication.primaryScreen()
    geo = screen.geometry()
    screen.grabWindow(0, pos.x() - geo.x(), pos.y() - geo.y(), widget.width(), widget.height()).save(
        os.path.join(OUT, name + ".png"))
    return [widget.width(), widget.height()]


class Check(object):
    # phase, seconds of redraws before its grab
    PHASES = (("none", 4.0), ("on", 3.0), ("off", 2.0), ("blast", 1.0))

    def __init__(self):
        self.result = {"ok": False, "warnings": [], "draws": 0}
        self.saved = cmds.optionVar(query=OPTION) if cmds.optionVar(exists=OPTION) else None
        self.timer = QtCore.QTimer()
        self.timer.setInterval(40)
        self.timer.timeout.connect(self.tick)
        self.index = 0
        self.callback = None

    def on_output(self, message, kind, *_):
        if kind == om.MCommandMessage.kWarning and "not sent to Unreal" in message:
            self.result["warnings"].append(message)

    def start(self):
        try:
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
            cmds.file(new=True, force=True)
            cmds.optionVar(intValue=(OPTION, 1))
            self.callback = om.MCommandMessage.addCommandOutputCallback(self.on_output)
            cmds.polyCube(width=100, height=100, depth=100, name="box")
            _, camera = cmds.camera(name="shotCam")
            cmds.viewPlace(camera, eye=(0, 150, 500), lookAt=(0, 0, 0))
            cmds.displayPref(displayGradient=False)
            cmds.displayRGBColor("background", 0, 0, 0)
            cmds.select(clear=True)
            connect()
            self.panel = make_window(camera)
            self.phase_start = time.time()
            self.timer.start()
        except Exception:
            self.result["error"] = traceback.format_exc()
            self.finish()

    def tick(self):
        try:
            cmds.refresh(currentView=True, force=True)
            self.result["draws"] += 1
            name, seconds = self.PHASES[self.index]
            if time.time() - self.phase_start < seconds:
                return
            self.result[name] = self.capture(name)
            self.index += 1
            if self.index == len(self.PHASES):
                self.timer.stop()
                self.finish()
                return
            self.enter(self.PHASES[self.index][0])
            self.phase_start = time.time()
        except Exception:
            self.timer.stop()
            self.result["error"] = traceback.format_exc()
            self.finish()

    def enter(self, name):
        if name == "on":
            cmds.sphere(name="lid", radius=40, constructionHistory=False)
            cmds.move(150, 0, 0, "lid")
            cmds.particle(position=[(-150, 0, 0), (-140, 10, 0), (-160, 20, 0)], name="dust")
            cmds.select(clear=True)
        elif name == "off":
            cmds.liveUnrealViewport(showNotSent=False)
        elif name == "blast":
            cmds.liveUnrealViewport(showNotSent=True)

    def capture(self, name):
        if name != "blast":
            size = grab(self.panel, name)
            if name == "on":
                self.result["not_sent"] = cmds.liveUnrealViewport(notSent=True) or []
            return size
        folder = os.path.join(OUT, "blast")
        os.makedirs(folder, exist_ok=True)
        cmds.playblast(filename=os.path.join(folder, "frame"), viewer=False, percent=100, forceOverwrite=True,
                       showOrnaments=True, editorPanelName=self.panel, format="image", compression="png",
                       widthHeight=(W, H), frame=[1, 2])
        # The line is back in the viewport after the playblast.
        for _ in range(10):
            cmds.refresh(currentView=True, force=True)
            QtWidgets.QApplication.processEvents()
            time.sleep(0.04)
        return grab(self.panel, "after_blast")

    def finish(self):
        try:
            self.result["status"] = cmds.liveUnrealViewport(status=True)
            self.result["ok"] = "error" not in self.result
        finally:
            if self.callback is not None:
                om.MMessage.removeCallback(self.callback)
            cmds.optionVar(remove=OPTION)
            if self.saved is not None:
                cmds.optionVar(intValue=(OPTION, self.saved))
            with open(os.path.join(OUT, "result.json"), "w") as f:
                json.dump(self.result, f, indent=2)
            try:
                cmds.liveUnrealViewport(disconnect=True)
            except Exception:
                pass
            cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


_check = None


def run():
    global _check
    _check = Check()
    _check.start()


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

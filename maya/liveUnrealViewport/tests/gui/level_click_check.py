"""Level click check: UE's level actors listed in Maya's outliner and
selected by clicking them in the live view, with real Windows mouse input.

Started by tools/run-e2e-check.ps1 -Script level_click_check.py
-Level /Game/LuvTests/L_AxisTest (a 100 cm cube LuvCube100 at the origin, a
sphere LuvAxis_MayaX at Maya (300, 0, 0), a large floor). Scored by
analyze_level_click.py.

Steps, each a real mouse action on the live panel (SendInput):
  list     after connecting, the |UE_Level group holds the level's actors
  cube     a click on the cube selects its node (time from the click to the
           selection; the node's box shows: picture before and after)
  empty    a click on the sky clears the selection
  shift    Shift + click on the sphere adds its node
  front    a Maya cube between the camera and LuvCube100: a click there
           selects the Maya cube, not the UE actor behind it
  box      a drag box over the cube and the sphere selects both nodes
  move     moving the cube's node moves the actor in UE (ue.log line)
and the pick round trip alone, -pickUeActors, ten times.

The mouse is taken over for a few seconds. Waits go back to Maya's event
loop (a yield in steps(), resumed by a Qt timer); the panel is never
refreshed by force.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT,
LUV_EDITOR_PID.
"""
import ctypes
import ctypes.wintypes as wt
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
user32 = ctypes.windll.user32

INPUT_MOUSE, INPUT_KEYBOARD = 0, 1
KEYEVENTF_KEYUP = 0x2
MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP = 0x2, 0x4
VK_SHIFT = 0x10


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("mouseData", wt.DWORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ctypes.c_size_t)]


class _U(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("pad", ctypes.c_byte * 32)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", wt.DWORD), ("u", _U)]


def _send(*inputs):
    array = (INPUT * len(inputs))(*inputs)
    if user32.SendInput(len(inputs), array, ctypes.sizeof(INPUT)) != len(inputs):
        raise RuntimeError("SendInput failed")


def _mouse(flags):
    i = INPUT(type=INPUT_MOUSE)
    i.u.mi = MOUSEINPUT(0, 0, 0, flags, 0, 0)
    return i


def _key(vk, flags=0):
    i = INPUT(type=INPUT_KEYBOARD)
    i.u.ki = KEYBDINPUT(vk, 0, flags, 0, 0)
    return i


# --- the live panel on screen ---------------------------------------------------
class Screen(object):
    """Maya world points to physical screen pixels for the panel's view."""

    def __init__(self, panel):
        import maya.OpenMayaUI as omui
        from PySide6 import QtWidgets
        from shiboken6 import wrapInstance
        self.view = omui.M3dView()
        omui.M3dView.getM3dViewFromModelPanel(panel, self.view)
        self.widget = wrapInstance(int(self.view.widget()), QtWidgets.QWidget)

    def ratio(self):
        return self.widget.devicePixelRatioF()

    def port_to_screen(self, x, y):
        """Viewport pixel (from the bottom left) to a physical screen pixel."""
        from PySide6 import QtCore
        r = self.ratio()
        local = QtCore.QPoint(int(x / r), int((self.view.portHeight() - y) / r))
        g = self.widget.mapToGlobal(local)
        return int(g.x() * r), int(g.y() * r)

    def world(self, x, y, z):
        import maya.OpenMaya as om1
        su, sv = om1.MScriptUtil(), om1.MScriptUtil()
        su.createFromInt(0)
        sv.createFromInt(0)
        pu, pv = su.asShortPtr(), sv.asShortPtr()
        self.view.worldToView(om1.MPoint(x, y, z), pu, pv)
        return self.port_to_screen(om1.MScriptUtil.getShort(pu), om1.MScriptUtil.getShort(pv))

    def fraction(self, fx, fy):
        """A point of the view, 0..1 from the top left."""
        return self.port_to_screen(fx * self.view.portWidth(), (1.0 - fy) * self.view.portHeight())

    def grab(self, path):
        """What the screen shows of the view (the widget itself renders black)."""
        from PySide6 import QtGui, QtWidgets
        QtWidgets.QApplication.processEvents()
        pos = self.widget.mapToGlobal(self.widget.rect().topLeft())
        screen = QtGui.QGuiApplication.screenAt(pos) or QtGui.QGuiApplication.primaryScreen()
        geo = screen.geometry()
        screen.grabWindow(0, pos.x() - geo.x(), pos.y() - geo.y(), self.widget.width(),
                          self.widget.height()).save(path)


def front(panel_window):
    from PySide6 import QtWidgets
    import maya.OpenMayaUI as omui
    from shiboken6 import wrapInstance
    w = wrapInstance(int(omui.MQtUtil.findWindow(panel_window)), QtWidgets.QWidget)
    w.raise_()
    w.activateWindow()
    user32.SetForegroundWindow(int(w.winId()))


def selection():
    return sorted(cmds.ls(selection=True, long=True) or [])


def node_of(label):
    for shape in cmds.ls(type="luvLevelActor", long=True) or []:
        if cmds.getAttr(shape + ".actorLabel") == label:
            return cmds.listRelatives(shape, parent=True, fullPath=True)[0]
    return None


# --- waiting: generators resumed by a Qt timer -----------------------------------
def until(test, timeout, step=0.01):
    end = time.time() + timeout
    while not test() and time.time() < end:
        yield step
    return test()


def click_and_wait(point, changed, shift=False, timeout=3.0):
    """Clicks at a screen point; the value is (ms from the click to changed(), ok)."""
    user32.SetCursorPos(*point)
    yield 0.25
    if shift:
        _send(_key(VK_SHIFT))
    start = time.time()
    _send(_mouse(MOUSEEVENTF_LEFTDOWN), _mouse(MOUSEEVENTF_LEFTUP))
    ok = yield from until(changed, timeout)
    ms = (time.time() - start) * 1000.0
    if shift:
        _send(_key(VK_SHIFT, KEYEVENTF_KEYUP))
    yield 0.3
    return ms, ok


def drag_and_wait(a, b, changed, timeout=3.0):
    user32.SetCursorPos(*a)
    yield 0.25
    _send(_mouse(MOUSEEVENTF_LEFTDOWN))
    for i in range(1, 11):
        user32.SetCursorPos(a[0] + (b[0] - a[0]) * i // 10, a[1] + (b[1] - a[1]) * i // 10)
        yield 0.03
    start = time.time()
    _send(_mouse(MOUSEEVENTF_LEFTUP))
    ok = yield from until(changed, timeout)
    ms = (time.time() - start) * 1000.0
    yield 0.3
    return ms, ok


class Driver(object):
    """Runs the steps from a Qt timer, so Maya's idle queue stays free for
    the plug-in (its redraws on UE frames, the level list)."""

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
        self.timer.start(max(1, int(float(wait) * 1000.0)))


def steps(result, panel, window):
    start = time.time()
    result["connected"] = connect()
    # The list arrives with the first full sync.
    listed = yield from until(lambda: node_of("LuvCube100") and node_of("LuvAxis_MayaX"), 20.0, 0.05)
    result["list"] = {"ok": bool(listed), "seconds": time.time() - start,
                      "nodes": sorted(cmds.ls(type="luvLevelActor", long=True) or []),
                      "group": cmds.objExists("|UE_Level")}
    cube, sphere = node_of("LuvCube100"), node_of("LuvAxis_MayaX")
    result["cube_node"], result["sphere_node"] = cube, sphere
    yield 3.0  # UE's image settles
    cmds.select(clear=True)
    cmds.setToolTo("selectSuperContext")
    front(window)
    yield 0.5
    screen = Screen(panel)
    screen.grab(os.path.join(OUT, "before.png"))

    ms, ok = yield from click_and_wait(screen.world(0, 0, 50), lambda: selection() == [cube])
    result["cube"] = {"ms": ms, "ok": ok, "selection": selection()}
    yield 0.5
    screen.grab(os.path.join(OUT, "cube_selected.png"))

    ms, ok = yield from click_and_wait(screen.fraction(0.5, 0.04), lambda: selection() == [])
    result["empty"] = {"ms": ms, "ok": ok, "selection": selection()}

    yield from click_and_wait(screen.world(0, 0, 50), lambda: selection() == [cube])
    ms, ok = yield from click_and_wait(screen.world(300, 0, 0), lambda: selection() == sorted([cube, sphere]), shift=True)
    result["shift"] = {"ms": ms, "ok": ok, "selection": selection()}

    cmds.select(clear=True)
    yield from until(lambda: selection() == [], 1.0)
    a, b = screen.world(-120, 120, 0), screen.world(380, -40, 0)
    ms, ok = yield from drag_and_wait(a, b, lambda: cube in selection() and sphere in selection())
    result["box"] = {"ms": ms, "ok": ok, "selection": selection(), "from": a, "to": b}

    # A Maya cube in front of LuvCube100 wins the click.
    cmds.select(clear=True)
    maya_cube = cmds.polyCube(name="luvFrontCube", width=60, height=60, depth=60)[0]
    # Halfway between the camera (150, 250, 900) and LuvCube100's point: the
    # same pixel, nothing else of the level in between.
    cmds.move(75, 125, 475, maya_cube)
    maya_cube = cmds.ls(maya_cube, long=True)[0]
    cmds.select(clear=True)
    yield 2.0  # streamed to UE and drawn there
    ms, ok = yield from click_and_wait(screen.world(0, 0, 50), lambda: selection() == [maya_cube])
    result["front"] = {"ms": ms, "ok": ok, "selection": selection()}
    cmds.delete(maya_cube)
    yield 1.0

    # The pick alone, as a click does it.
    times = []
    for _ in range(10):
        reply = cmds.liveUnrealViewport(pickUeActors="0.499 0.499 0.501 0.501 1")
        times.append(float(reply[-1]))
        yield 0.1
    result["pick_ms"] = times

    # Moving the node moves the actor.
    cmds.select(cube, replace=True)
    cmds.move(0, 0, 40, cube, relative=True, worldSpace=True)
    yield 2.0
    result["moved_to"] = cmds.xform(cube, q=True, ws=True, t=True)
    result["ok"] = True


def guarded(result, panel, window):
    try:
        yield from steps(result, panel, window)
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2, default=str)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def run():
    global DRIVER
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        cmds.file(new=True, force=True)
        camera, _ = cmds.camera(name="luvClickCam")
        cmds.viewPlace(camera, eye=(150, 250, 900), lookAt=(150, 0, 0))
        window, panel = make_panel(camera, "level click")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
    except Exception:
        result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)
        return
    DRIVER = Driver(guarded(result, panel, window))  # kept alive with its timer
    DRIVER.start()


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

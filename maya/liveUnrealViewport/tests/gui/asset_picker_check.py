"""Asset picker check: UE's asset picker opened from each of Maya's four
entry points and used with real Windows input.

Started by tools/run-e2e-check.ps1 -Windowed -Script asset_picker_check.py
-Level /Game/LuvTests/L_MaterialTest (the picker is one of UE's own windows,
so the editor runs with its windows on screen). Scored by
analyze_asset_picker.py.

Each entry is pressed the way a user presses it in Maya (the Qt button or
menu action). In UE's picker window the script types a filter with the
keyboard (Windows SendInput), selects the first match with the Down key and
picks it a different way per entry:
  level         Live panel "Pick in UE"             -> mouse click on "Use"
  texture       Material Window texture row "UE..." -> Enter
  engineActor   menu "Pick Engine Actor Asset in UE..." -> mouse double click
                on the selected tile
  material      menu "Assign UE Material to Selection..." (faces selected)
                -> Enter
and records where the pick landed in Maya (the opened level, the texture
parameter, the Engine Actor's assetPath) and a picture of the picker.

The mouse and keyboard are taken over for a few seconds per entry.

The steps wait by going back to Maya's event loop (each wait is a yield in
steps(), resumed from the idle queue), so the plug-in's pick callback and
UE's material answers, which Maya runs on idle, arrive while the check
waits.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT,
LUV_EDITOR_PID; LUV_PICKER_PROBE=1 only opens the level picker, filters it
and saves its picture (for working out the window's layout).
"""
import ctypes
import ctypes.wintypes as wt
import json
import os
import re
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(
    os.environ["LUV_GUI_SCRIPT"])))), "python"))
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
PARAMS_MATERIAL = "/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams"
# What each entry types into the picker's search box, and the asset it expects.
LEVEL = ("L_LightTest", "/Game/LuvTests/L_LightTest.L_LightTest")
TEXTURE = ("Cone_64x", "/Engine/Editor/Slate/Icons/AssetIcons/Cone_64x.Cone_64x")
ENGINE_ACTOR = ("Cone", "/Engine/BasicShapes/Cone.Cone")
MATERIAL = ("M_LuvTestRed", "/Game/LuvTests/Materials/M_LuvTestRed.M_LuvTestRed")

user32 = ctypes.windll.user32

# --- Windows input -----------------------------------------------------------
INPUT_MOUSE, INPUT_KEYBOARD = 0, 1
KEYEVENTF_KEYUP, KEYEVENTF_UNICODE = 0x2, 0x4
MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP = 0x2, 0x4
VK_DOWN, VK_RETURN = 0x28, 0x0D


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
    sent = user32.SendInput(len(inputs), array, ctypes.sizeof(INPUT))
    if sent != len(inputs):
        raise RuntimeError("SendInput sent %d of %d events" % (sent, len(inputs)))


def _key(vk=0, scan=0, flags=0):
    i = INPUT(type=INPUT_KEYBOARD)
    i.u.ki = KEYBDINPUT(vk, scan, flags, 0, 0)
    return i


def type_text(text):
    for ch in text:
        _send(_key(scan=ord(ch), flags=KEYEVENTF_UNICODE), _key(scan=ord(ch), flags=KEYEVENTF_UNICODE | KEYEVENTF_KEYUP))
        time.sleep(0.03)


def press(vk):
    _send(_key(vk), _key(vk, flags=KEYEVENTF_KEYUP))


def click(x, y, double=False):
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.15)
    for _ in range(2 if double else 1):
        down, up = INPUT(type=INPUT_MOUSE), INPUT(type=INPUT_MOUSE)
        down.u.mi = MOUSEINPUT(0, 0, 0, MOUSEEVENTF_LEFTDOWN, 0, 0)
        up.u.mi = MOUSEINPUT(0, 0, 0, MOUSEEVENTF_LEFTUP, 0, 0)
        _send(down, up)
        time.sleep(0.05)


# --- UE's picker window --------------------------------------------------------
def picker_window():
    """(hwnd, title) of the visible 'Pick ... for Maya [version]' window, or (None, None)."""
    found = []
    proc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def each(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            buf = ctypes.create_unicode_buffer(256)
            user32.GetWindowTextW(hwnd, buf, 256)
            if re.match(r"Pick .+ for Maya( [0-9.]+)?$", buf.value):
                found.append((hwnd, buf.value))
        return True

    user32.EnumWindows(proc(each), 0)
    return found[0] if found else (None, None)


def window_rect(hwnd):
    r = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(r))
    return r.left, r.top, r.right, r.bottom


def bring_front(hwnd):
    """Makes the picker the foreground window. Windows lets only the
    foreground process hand the foreground on, so when another application
    has it (Maya started by the check is not always in front), a click into
    the picker's search box (the picker is topmost) gives it the foreground."""
    user32.ShowWindow(hwnd, 5)
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.3)
    if user32.GetForegroundWindow() != hwnd:
        left, top, right, bottom = window_rect(hwnd)
        click((left + right) / 2, top + (bottom - top) * 63 // 750)
        time.sleep(0.3)
    return user32.GetForegroundWindow() == hwnd


def in_front(hwnd):
    """Keys go to the foreground window: never send them to another
    application."""
    return user32.GetForegroundWindow() == hwnd


def grab_screen(rect, path):
    from PySide6 import QtGui
    screen = QtGui.QGuiApplication.primaryScreen()
    ratio = screen.devicePixelRatio()
    left, top, right, bottom = rect
    image = screen.grabWindow(0, int(left / ratio), int(top / ratio), int((right - left) / ratio),
                              int((bottom - top) / ratio)).toImage()
    image.save(path)
    return image


# --- waiting: generators resumed from Maya's idle queue ------------------------
def until(test, timeout):
    """Waits until test() is true or the timeout passes; the value is test()."""
    end = time.time() + timeout
    while not test() and time.time() < end:
        yield 0.2
    return test()


def wait_picker(timeout=20.0):
    yield from until(lambda: picker_window()[0] is not None, timeout)
    hwnd, title = picker_window()
    if hwnd:
        yield 1.5  # the asset view fills in
    return hwnd, title


def wait_closed(timeout=10.0):
    return (yield from until(lambda: picker_window()[0] is None, timeout))


class Driver(object):
    """Runs a generator of steps: each yielded number is a wait in seconds,
    spent in Maya's event loop (idle callbacks run, the live panel redraws)."""

    def __init__(self, gen, panel):
        self.gen, self.panel, self.resume = gen, panel, 0.0

    def start(self):
        cmds.evalDeferred(self.tick, lowestPriority=True)

    def tick(self):
        if time.time() < self.resume:
            if self.panel:
                cmds.refresh(currentView=True, force=True)
            time.sleep(0.02)
            cmds.evalDeferred(self.tick, lowestPriority=True)
            return
        try:
            wait = next(self.gen)
        except StopIteration:
            return
        self.resume = time.time() + float(wait)
        cmds.evalDeferred(self.tick, lowestPriority=True)


def button(widget, text):
    from PySide6 import QtWidgets
    for b in widget.findChildren(QtWidgets.QPushButton):
        if b.text() == text and b.isVisible():
            return b
    raise RuntimeError("no visible button '%s'" % text)


def menu_action(text, menu="luvMainMenu"):
    """The Qt action of the Live Unreal menu item with that label."""
    import maya.OpenMayaUI as omui
    from PySide6 import QtGui
    from shiboken6 import wrapInstance
    for item in cmds.menu(menu, query=True, itemArray=True) or []:
        if cmds.menuItem(item, query=True, label=True) == text:
            ptr = omui.MQtUtil.findMenuItem(item)
            if ptr:
                return wrapInstance(int(ptr), QtGui.QAction)
    raise RuntimeError("no menu item '%s'" % text)


def use_picker(name, filter_text, how):
    """Types the filter in the open picker, selects the first match and picks
    it by `how` (use, enter, double). The value is a record of what happened."""
    rec = {"how": how}
    hwnd, title = yield from wait_picker()
    rec["title"] = title
    if not hwnd:
        rec["error"] = "no picker window"
        return rec
    rec["foreground"] = bring_front(hwnd)
    rect = window_rect(hwnd)
    rec["rect"] = rect
    if not in_front(hwnd):
        rec["error"] = "the picker is not the foreground window: no keys sent"
        user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE
        yield from wait_closed()
        return rec
    type_text(filter_text)
    yield 1.0
    if not in_front(hwnd):
        rec["error"] = "the picker lost the foreground: no more keys sent"
        user32.PostMessageW(hwnd, 0x0010, 0, 0)
        yield from wait_closed()
        return rec
    press(VK_DOWN)
    yield 0.8
    image = grab_screen(rect, os.path.join(OUT, name + "_picker.png"))
    if how == "enter":
        if not in_front(hwnd):
            rec["error"] = "the picker lost the foreground: Enter not sent"
            user32.PostMessageW(hwnd, 0x0010, 0, 0)
            yield from wait_closed()
            return rec
        press(VK_RETURN)
    elif how == "use":
        x, y = find_use_button(image, rect)
        rec["use_at"] = [x, y]
        click(x, y)
    elif how == "double":
        x, y = find_selected_tile(image, rect)
        rec["tile_at"] = [x, y]
        click(x, y, double=True)
    rec["closed"] = yield from wait_closed()
    return rec


def _to_screen(image, rect, x, y):
    left, top, right, bottom = rect
    return left + x * (right - left) / image.width(), top + y * (bottom - top) / image.height()


def _gray(image, x, y):
    c = image.pixelColor(x, y)
    return (c.red() + c.green() + c.blue()) // 3


def find_use_button(image, rect):
    """Screen point in the middle of "Use": the bottom row holds two buttons
    (Use, Cancel) lighter than the window, at the right."""
    w, h = image.width(), image.height()
    y = h - 23 * h // 750 if h > 100 else h // 2
    runs, start = [], None
    for x in range(w // 2, w):
        bright = _gray(image, x, y) >= 45
        if bright and start is None:
            start = x
        if not bright and start is not None:
            if x - start >= 30:
                runs.append((start, x - 1))
            start = None
    if len(runs) < 2:
        raise RuntimeError("Use button not found (runs %s)" % runs)
    a, b = runs[0]
    return _to_screen(image, rect, (a + b) / 2.0, y)


def find_selected_tile(image, rect):
    """Screen point in the middle of the selected (blue) tile."""
    xs, ys = [], []
    for y in range(0, image.height(), 2):
        for x in range(0, image.width(), 2):
            c = image.pixelColor(x, y)
            if c.blue() > 200 and 80 < c.green() < 150 and c.red() < 40:
                xs.append(x)
                ys.append(y)
    if len(xs) < 50:
        raise RuntimeError("no selected tile")
    return _to_screen(image, rect, (min(xs) + max(xs)) / 2.0, (min(ys) + max(ys)) / 2.0)


def same_asset(value, expected):
    # A level may be kept as its package path (/Game/Maps/L) or object path (/Game/Maps/L.L).
    value = value or ""
    return value == expected or value == expected.split(".")[0]


def steps(result):
    import luv_materials
    import luv_menu
    import luv_panel
    from PySide6 import QtWidgets

    result["connected"] = connect()
    yield 3.0

    # Level: Live panel "Pick in UE", click "Use".
    live = luv_panel.show()
    yield 1.0
    for toggle in live.findChildren(QtWidgets.QToolButton, "luvSection"):
        if "Scene" in toggle.text() and not toggle.isChecked():
            toggle.click()  # the level row is in the folded Scene section
    yield 0.5
    button(live, "Pick in UE").click()
    if os.environ.get("LUV_PICKER_PROBE"):
        hwnd, title = yield from wait_picker()
        result["probe"] = {"title": title}
        if hwnd:
            result["probe"]["foreground"] = bring_front(hwnd)
            rect = window_rect(hwnd)
            result["probe"]["rect"] = rect
            grab_screen(rect, os.path.join(OUT, "probe_open.png"))
            if not in_front(hwnd):
                user32.PostMessageW(hwnd, 0x0010, 0, 0)
                result["probe"]["closed"] = yield from wait_closed()
                return
            type_text(LEVEL[0])
            yield 1.0
            press(VK_DOWN)
            yield 0.8
            grab_screen(rect, os.path.join(OUT, "probe_selected.png"))
            user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE
            result["probe"]["closed"] = yield from wait_closed()
        result["ok"] = True
        return

    def level():
        return cmds.getAttr(luv_menu.settings_node() + ".levelPath")

    rec = yield from use_picker("level", LEVEL[0], "use")
    rec["landed"] = yield from until(lambda: same_asset(level(), LEVEL[1]), 30.0)
    rec["value"] = level()
    result["level"] = rec
    live.close()

    # Texture: Material Window, texture parameter row "UE...", Enter.
    box = cmds.polyCube(name="pickBox", width=50, height=50, depth=50)[0]
    shader = cmds.shadingNode("lambert", asShader=True, name="pickMat")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="pickMatSG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets(box, edit=True, forceElement=sg)
    cmds.liveUnrealViewport(materialAttrs=sg)
    cmds.setAttr(sg + ".luvUeMaterial", PARAMS_MATERIAL, type="string")
    cmds.select(clear=True)
    window = luv_materials.show()
    yield 1.0

    def ue_button():
        for i in range(window.groups.topLevelItemCount()):
            item = window.groups.topLevelItem(i)
            if item.text(0) == sg and not item.isSelected():
                item.setSelected(True)
        return any(b.text() == "UE..." and b.isVisible() for b in window.findChildren(QtWidgets.QPushButton))

    result["texture_row"] = yield from until(ue_button, 20.0)
    button(window, "UE...").click()
    rec = yield from use_picker("texture", TEXTURE[0], "enter")
    model = luv_materials.MaterialModel()

    def picked():
        return any(e[3] == TEXTURE[1] for e in model._entries(sg))

    rec["landed"] = yield from until(picked, 20.0)
    rec["value"] = [list(e) for e in model._entries(sg)]
    result["texture"] = rec
    window.close()

    # Engine Actor: menu "Pick Engine Actor Asset in UE...", double click.
    actor = luv_menu.create_engine_actor()
    menu_action("Pick Engine Actor Asset in UE...").trigger()
    rec = yield from use_picker("engineActor", ENGINE_ACTOR[0], "double")

    def asset():
        return cmds.getAttr(actor + ".assetPath") or ""

    rec["landed"] = yield from until(lambda: asset() == ENGINE_ACTOR[1], 20.0)
    rec["value"] = asset()
    result["engineActor"] = rec

    # Material: faces selected, menu "Assign UE Material to Selection...", Enter.
    target = cmds.polyCube(name="assignBox", width=50, height=50, depth=50)[0]
    cmds.move(80, 0, 0, target)
    cmds.select(target + ".f[0:2]")
    menu_action("Assign UE Material to Selection...").trigger()
    cmds.select(clear=True)  # the pick goes to what was selected when it was asked for
    rec = yield from use_picker("material", MATERIAL[0], "enter")

    def assigned():
        return [g for g in cmds.ls(type="shadingEngine")
                if cmds.attributeQuery("luvUeMaterial", node=g, exists=True) and
                cmds.getAttr(g + ".luvUeMaterial") == MATERIAL[1] and
                cmds.sets(g, query=True) == [target + ".f[0:2]"]]

    rec["landed"] = yield from until(lambda: bool(assigned()), 20.0)
    rec["value"] = assigned()
    result["material"] = rec
    result["ok"] = True


def guarded(result):
    try:
        yield from steps(result)
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2, default=str)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        camera, _ = cmds.camera(name="luvPickCam")
        cmds.viewPlace(camera, eye=(0, 300, 600), lookAt=(0, 0, 0))
        _, panel = make_panel(camera, "asset picker")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
    except Exception:
        result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)
        return
    Driver(guarded(result), panel).start()


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

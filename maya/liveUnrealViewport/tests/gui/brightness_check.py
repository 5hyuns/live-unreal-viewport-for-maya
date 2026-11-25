"""Check: brightness of the live view against UE's own editor viewport.
Pulls the editor viewport's camera onto a Maya camera, shows UE in a Maya
panel, lets the view run and settle, then saves:

  ue_settled.png   the live image after the view stopped
  ue_cut.png       a one-frame playblast (camera cut: exposure at its target)
  editor.png       the UE editor window (PrintWindow), for its viewport

Started by tools/run-background-check.ps1 -NoMinimize -Script brightness_check.py.
Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import ctypes
import ctypes.wintypes as wt
import json
import os
import shutil
import sys
import time
import traceback

import maya.cmds as cmds
from PySide6 import QtCore, QtGui

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
TMP = os.path.join(OUT, "tmp")
RESULT = {"ok": False}
STATE = {}


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(RESULT, f, indent=2)
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def save_ue(name):
    cmds.liveUnrealViewport(debugSaveFrame=TMP)
    for f in os.listdir(TMP):
        path = os.path.join(TMP, f)
        if f.endswith(".png"):
            shutil.move(path, os.path.join(OUT, "ue_%s.png" % name))
        else:
            os.remove(path)


def editor_window(pid):
    user32 = ctypes.windll.user32
    found = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def each(hwnd, _):
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            rect = wt.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            found.append(((rect.right - rect.left) * (rect.bottom - rect.top), hwnd, rect))
        return True

    user32.EnumWindows(each, 0)
    return max(found, key=lambda f: f[0]) if found else None


def grab_editor(path):
    """PrintWindow of the editor's largest window into a PNG."""
    user32, gdi32 = ctypes.windll.user32, ctypes.windll.gdi32
    win = editor_window(int(os.environ["LUV_EDITOR_PID"]))
    if not win:
        return False
    _, hwnd, rect = win
    w, h = rect.right - rect.left, rect.bottom - rect.top
    hdc = user32.GetWindowDC(hwnd)
    mem = gdi32.CreateCompatibleDC(hdc)
    bmp = gdi32.CreateCompatibleBitmap(hdc, w, h)
    gdi32.SelectObject(mem, bmp)
    user32.PrintWindow(hwnd, mem, 2)  # PW_RENDERFULLCONTENT
    buf = ctypes.create_string_buffer(w * h * 4)

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                    ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                    ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                    ("biClrImportant", wt.DWORD)]

    info = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    gdi32.GetDIBits(mem, bmp, 0, h, buf, ctypes.byref(info), 0)
    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mem)
    user32.ReleaseDC(hwnd, hdc)
    QtGui.QImage(buf.raw, w, h, w * 4, QtGui.QImage.Format_RGB32).save(path)
    return True


def steps():
    cam = STATE["cam"]
    yield 0.5, lambda: None

    def start():
        while cmds.liveUnrealViewport(connect=True, editor=os.environ["LUV_EDITOR_PID"]) != "connected":
            time.sleep(0.5)
        RESULT["pulled"] = cmds.liveUnrealViewport(pullCamera=cam)
        cmds.modelEditor(STATE["panel"], edit=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.liveUnrealViewport(debugSaveFrame=TMP)
        STATE["wiggle_until"] = time.time() + 12.0  # shaders, then exposure while frames run
    yield 13.0, start
    yield 3.0, lambda: None  # settle
    yield 0.5, lambda: save_ue("settled")

    def cut():
        width, height = 1280, 720
        cmds.playblast(filename=os.path.join(OUT, "blast", "f"), viewer=False, percent=100, forceOverwrite=True,
                       showOrnaments=False, editorPanelName=STATE["panel"], format="image", compression="png",
                       widthHeight=(width, height), startTime=1, endTime=1)
        save_ue("cut")
    yield 1.0, cut
    yield 0.5, lambda: RESULT.update(editorGrab=grab_editor(os.path.join(OUT, "editor.png")))


def tick():
    try:
        now = time.time()
        if STATE.get("wiggle_until"):
            if now < STATE["wiggle_until"]:
                # A tiny sway keeps frames coming, as a user looking around.
                cam = STATE["cam"]
                cmds.setAttr(cam + ".rotateY", STATE["ry"] + 0.05 * ((int(now * 10) % 2) * 2 - 1))
            else:
                cmds.setAttr(STATE["cam"] + ".rotateY", STATE["ry"])
                STATE["wiggle_until"] = None
        if now < STATE["next"]:
            return
        try:
            wait, step = next(STATE["steps"])
        except StopIteration:
            STATE["timer"].stop()
            RESULT["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
            cmds.liveUnrealViewport(disconnect=True)
            RESULT["ok"] = True
            finish()
            return
        step()
        if STATE.get("ry") is None and RESULT.get("pulled"):
            STATE["ry"] = cmds.getAttr(STATE["cam"] + ".rotateY")
        STATE["next"] = time.time() + wait
    except Exception:
        STATE["timer"].stop()
        RESULT["error"] = traceback.format_exc()
        finish()


def run():
    try:
        if os.environ.get("LUV_PLUGIN_PATH"):
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        os.makedirs(TMP, exist_ok=True)
        cam, _ = cmds.camera(name="luvCompareCam")
        win, panel = make_panel(cam, "luv check")
        STATE.update(cam=cam, panel=panel, next=time.time(), ry=None)
        STATE["steps"] = steps()
        timer = QtCore.QTimer()
        timer.timeout.connect(tick)
        timer.start(16)
        STATE["timer"] = timer
    except Exception:
        RESULT["error"] = traceback.format_exc()
        finish()


cmds.evalDeferred(run, lowestPriority=True)

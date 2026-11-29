"""Material window in interactive Maya against fake-ue.

Started by `tools/run-maya-gui-check.ps1 -Script material_window_check.py
-FakeUeArgs '--picked-path /Game/Picked/M_Picked.M_Picked'`.

Scene: a cube with two shading groups, one standing for a UE material with
a scalar parameter. The script opens the window and presses each button once
the way a user would (through the widgets), and records what the scene and
the window show after each step. Steps run from a Qt timer so Maya's idle
queue (the plug-in's redraws and material callback) keeps running.
fake-ue echoes every MaterialSlot as MaterialInfo and answers the picker
command with --picked-path.
Writes result.json and a picture of the window after each step.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_IPC_SUFFIX.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils

PICKED = "/Game/Picked/M_Picked.M_Picked"


class Driver(object):
    """Runs the steps from a Qt timer, so Maya's idle queue stays free for
    the plug-in (its redraws on UE frames, the material callback)."""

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


def until(test, timeout=10.0, step=0.05):
    end = time.time() + timeout
    while not test() and time.time() < end:
        yield step
    return test()


def button(window, text):
    from PySide6 import QtWidgets
    for b in window.findChildren(QtWidgets.QPushButton):
        if b.text() == text:
            return b
    raise RuntimeError("no button " + text)


def rows(window):
    out = []
    for i in range(window.groups.topLevelItemCount()):
        item = window.groups.topLevelItem(i)
        out.append([item.text(0), item.text(1), item.text(2)])
    return out


def select_row(window, name):
    for i in range(window.groups.topLevelItemCount()):
        item = window.groups.topLevelItem(i)
        item.setSelected(item.text(0) == name)


def grab(window, out, name):
    path = os.path.join(out, name + ".png")
    window.grab().save(path)
    return path


def setup():
    """Scene, Live view and connection; returns the shading group and shape."""
    cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
    cmds.file(new=True, force=True)
    box = cmds.polyCube(name="box", width=100, height=100, depth=100)[0]
    shape = cmds.listRelatives(box, shapes=True, fullPath=True)[0]
    shader = cmds.shadingNode("lambert", asShader=True, name="paramMat")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="paramMatSG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets(shape + ".f[0:2]", edit=True, forceElement=sg)
    cmds.liveUnrealViewport(materialAttrs=sg)
    cmds.setAttr(sg + ".luvUeMaterial", "/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams",
                 type="string")
    import luv_materials
    luv_materials.MaterialModel().set_parameter(sg, "Rough", luv_materials.SCALAR, 0.5)
    cmds.select(clear=True)

    mel.eval('setNamedPanelLayout "Single Perspective View"')
    panel = "modelPanel4"
    cmds.modelEditor(panel, edit=True, displayAppearance="smoothShaded",
                     rendererOverrideName="liveUnrealViewportOverride")
    cmds.setFocus(panel)
    return sg, shape


def maya_settled(quiet=5.0, timeout=60.0):
    """Waits until Maya's idle queue has run every task within 0.3 s for
    `quiet` seconds: after start-up Maya's own idle work holds it for several
    seconds, and the plug-in's callbacks would wait behind it."""
    end = time.time() + timeout
    since = time.time()
    while time.time() < end:
        ran = []
        queued = time.time()
        maya.utils.executeDeferred(lambda: ran.append(time.time()))
        while not ran and time.time() < end:
            yield 0.05
        if not ran or ran[0] - queued >= 0.3:
            since = time.time()
        elif time.time() - since >= quiet:
            return True
        yield 0.2
    return False


def steps(result, out, sg, shape):
    import luv_materials
    result["maya_settled"] = yield from maya_settled()
    deadline = time.time() + 10
    while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
        yield 0.2
    result["connected"] = cmds.liveUnrealViewport(status=True)

    window = luv_materials.show()
    result["window"] = window
    steps = result["steps"]

    # 1. Open: both groups listed; UE's answer (fake-ue's echo) shows up
    #    through the material callback.
    ok = yield from until(lambda: any(r[0] == sg and r[2] == "ok" for r in rows(window)))
    steps["open"] = {"rows": rows(window), "info_arrived": ok, "image": grab(window, out, "1_open")}

    # 2. Select the group: its parameter shows; edit it through the widget.
    select_row(window, sg)
    yield 0.2
    table = window.params
    names = [table.item(r, 0).text() for r in range(table.rowCount())]
    spin = table.cellWidget(names.index("Rough"), 2)
    spin.setValue(0.8)
    spin.editingFinished.emit()
    yield 0.5
    steps["edit"] = {"params": names, "value": cmds.getAttr(sg + ".luvUeParams[0].luvScalar"),
                     "image": grab(window, out, "2_edit")}

    # 3. Pick in UE: fake-ue answers with PICKED, which lands in the group.
    button(window, "Pick in UE").click()
    ok = yield from until(lambda: cmds.getAttr(sg + ".luvUeMaterial") == PICKED)
    yield 0.5
    steps["pick"] = {"material": cmds.getAttr(sg + ".luvUeMaterial"), "landed": ok, "rows": rows(window),
                     "status": window.status.text(), "image": grab(window, out, "3_pick")}

    # 4. Assign to selection: two faces get a new group.
    cmds.select(shape + ".f[4:5]")
    before = set(cmds.ls(type="shadingEngine"))
    button(window, "Assign to selection").click()
    yield 0.5
    new = sorted(set(cmds.ls(type="shadingEngine")) - before)
    steps["assign"] = {"new_groups": new, "members": cmds.sets(new[0], query=True) if new else [],
                       "rows": rows(window), "image": grab(window, out, "4_assign")}

    # 5. Clear the first group: back to the default material.
    select_row(window, sg)
    yield 0.2
    button(window, "Clear").click()
    yield 0.5
    steps["clear"] = {"material": cmds.getAttr(sg + ".luvUeMaterial"),
                      "params": cmds.getAttr(sg + ".luvUeParams", multiIndices=True) or [],
                      "rows": rows(window), "image": grab(window, out, "5_clear")}

    s = steps
    result["pass"] = bool(
        s["open"]["info_arrived"]
        and s["edit"]["params"] == ["Rough"] and abs(s["edit"]["value"] - 0.8) < 1e-6
        and s["pick"]["landed"] and any(r[0] == sg and r[1] == PICKED for r in s["pick"]["rows"])
        and len(s["assign"]["new_groups"]) == 1 and s["assign"]["members"] == ["box.f[4:5]"]
        and s["clear"]["material"] == "" and s["clear"]["params"] == [])
    result["ok"] = True


def guarded(result, out, sg, shape):
    try:
        yield from steps(result, out, sg, shape)
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        finish(result, out)


def finish(result, out):
    window = result.pop("window", None)
    with open(os.path.join(out, "result.json"), "w") as f:
        json.dump(result, f, indent=2)
    try:
        if window is not None:
            window.close()
        cmds.liveUnrealViewport(disconnect=True)
    except Exception:
        pass
    cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


def run():
    global DRIVER
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False, "steps": {}}
    try:
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(
            os.environ["LUV_GUI_SCRIPT"])))), "python"))
        sg, shape = setup()
    except Exception:
        result["error"] = traceback.format_exc()
        finish(result, out)
        return
    DRIVER = Driver(guarded(result, out, sg, shape))  # kept alive with its timer
    DRIVER.start()


with open(os.path.join(os.environ["LUV_GUI_OUT"], "started.txt"), "w") as _marker:
    _marker.write("material_window_check started\n")
maya.utils.executeDeferred(run)

"""Material window in interactive Maya against fake-ue.

Started by `tools/run-maya-gui-check.ps1 -Script material_window_check.py
-FakeUeArgs '--picked-path /Game/Picked/M_Picked.M_Picked'`.

Scene: a cube with two shading groups, one standing for a UE material with
a scalar parameter. The script opens the window and presses each button once
the way a user would (through the widgets), and records what the scene and
the window show after each step. fake-ue echoes every MaterialSlot as
MaterialInfo and answers the picker command with --picked-path.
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


def pump(seconds=1.0):
    """Draws (requests go out, events come in) and lets idle work run."""
    from PySide6 import QtWidgets
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(force=True)
        maya.utils.processIdleEvents()
        QtWidgets.QApplication.processEvents()
        time.sleep(0.05)


def wait_for(predicate, seconds=10.0):
    end = time.time() + seconds
    while time.time() < end:
        if predicate():
            return True
        pump(0.2)
    return predicate()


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
    pump(0.2)


def grab(window, out, name):
    path = os.path.join(out, name + ".png")
    window.grab().save(path)
    return path


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False, "steps": {}}
    window = None
    try:
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(
            os.environ["LUV_GUI_SCRIPT"])))), "python"))
        import luv_materials
        from PySide6 import QtWidgets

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
        luv_materials.MaterialModel().set_parameter(sg, "Rough", luv_materials.SCALAR, 0.5)
        cmds.select(clear=True)

        mel.eval('setNamedPanelLayout "Single Perspective View"')
        panel = "modelPanel4"
        cmds.modelEditor(panel, edit=True, displayAppearance="smoothShaded",
                         rendererOverrideName="liveUnrealViewportOverride")
        cmds.setFocus(panel)
        deadline = time.time() + 10
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.2)
        result["connected"] = cmds.liveUnrealViewport(status=True)

        window = luv_materials.show()
        steps = result["steps"]

        # 1. Open: both groups listed; UE's answer (fake-ue's echo) shows up
        #    through the material callback.
        ok = wait_for(lambda: any(r[0] == sg and r[2] == "ok" for r in rows(window)))
        steps["open"] = {"rows": rows(window), "info_arrived": ok, "image": grab(window, out, "1_open")}

        # 2. Select the group: its parameter shows; edit it through the widget.
        select_row(window, sg)
        table = window.params
        names = [table.item(r, 0).text() for r in range(table.rowCount())]
        spin = table.cellWidget(names.index("Rough"), 2)
        spin.setValue(0.8)
        spin.editingFinished.emit()
        pump(0.5)
        steps["edit"] = {"params": names, "value": cmds.getAttr(sg + ".luvUeParams[0].luvScalar"),
                         "image": grab(window, out, "2_edit")}

        # 3. Pick in UE: fake-ue answers with PICKED, which lands in the group.
        button(window, "Pick in UE").click()
        ok = wait_for(lambda: cmds.getAttr(sg + ".luvUeMaterial") == PICKED)
        pump(0.5)
        steps["pick"] = {"material": cmds.getAttr(sg + ".luvUeMaterial"), "landed": ok, "rows": rows(window),
                         "status": window.status.text(), "image": grab(window, out, "3_pick")}

        # 4. Assign to selection: two faces get a new group.
        cmds.select(shape + ".f[4:5]")
        before = set(cmds.ls(type="shadingEngine"))
        button(window, "Assign to selection").click()
        pump(0.5)
        new = sorted(set(cmds.ls(type="shadingEngine")) - before)
        steps["assign"] = {"new_groups": new, "members": cmds.sets(new[0], query=True) if new else [],
                           "rows": rows(window), "image": grab(window, out, "4_assign")}

        # 5. Clear the first group: back to the default material.
        select_row(window, sg)
        button(window, "Clear").click()
        pump(0.5)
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
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            if window is not None:
                window.close()
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


with open(os.path.join(os.environ["LUV_GUI_OUT"], "started.txt"), "w") as _marker:
    _marker.write("material_window_check started\n")
maya.utils.executeDeferred(run)

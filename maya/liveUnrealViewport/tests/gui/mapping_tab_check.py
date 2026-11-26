"""Mapping tab of the material window in interactive Maya against fake-ue.

Started by `tools/run-maya-gui-check.ps1 -Script mapping_tab_check.py
-FakeUeArgs '--material-list /Game/Chars/MI_Skin.MI_Skin,/Game/Chars/M_Skin.M_Skin,/Game/Props/M_Chair.M_Chair,/Game/Env/M_Ground.M_Ground'`.

Scene: four cubes with the shading groups skin_SG, chair_SG, ground_SG and
oddName_SG (no UE material has that name). The script opens the window on
the Mapping tab and works it through the widgets: Auto-match all, the
search box, Unmatched only, dropping a UE material from the list onto the
unmatched group, Clear selected and Back to automatic. It records the tree and the
groups' attributes after each step, and a picture of the window.

Pass (result.json "pass"): skin_SG -> MI_Skin (two candidates, the instance
wins), chair_SG and ground_SG matched, oddName_SG none; the search "chair"
leaves one row; Unmatched only leaves oddName_SG and skin_SG (ambiguous);
the drop gives oddName_SG M_Ground as a manual choice; Auto-match all keeps
it; Clear selected empties chair_SG and Auto-match leaves it so; Back to automatic
matches it again.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils

SKIN, CHAIR, GROUND = "/Game/Chars/MI_Skin.MI_Skin", "/Game/Props/M_Chair.M_Chair", "/Game/Env/M_Ground.M_Ground"


def pump(seconds=1.0):
    from PySide6 import QtWidgets
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(force=True)
        maya.utils.processIdleEvents()
        QtWidgets.QApplication.processEvents()
        time.sleep(0.05)


def button(window, text):
    from PySide6 import QtWidgets
    for b in window.findChildren(QtWidgets.QPushButton):
        if b.text() == text:
            return b
    raise RuntimeError("no button " + text)


def tree_rows(window):
    """[[reference, group, shader, material, state]] as the tree shows them."""
    out = []
    tree = window.map_tree
    for i in range(tree.topLevelItemCount()):
        parent = tree.topLevelItem(i)
        for j in range(parent.childCount()):
            item = parent.child(j)
            out.append([parent.text(0)] + [item.text(c) for c in range(4)])
    return out


def item_of(window, group):
    tree = window.map_tree
    for i in range(tree.topLevelItemCount()):
        parent = tree.topLevelItem(i)
        for j in range(parent.childCount()):
            if parent.child(j).text(0) == group:
                return parent.child(j)
    raise RuntimeError("no row " + group)


def select_rows(window, groups):
    window.map_tree.clearSelection()
    for g in groups:
        item_of(window, g).setSelected(True)
    pump(0.2)


def drop_on(window, group, path):
    """Drops a UE material path onto a group row as a drag from the UE list would."""
    from PySide6 import QtCore, QtGui
    tree = window.map_tree
    item = item_of(window, group)
    tree.scrollToItem(item)
    pos = tree.visualItemRect(item).center()
    mime = QtCore.QMimeData()
    mime.setText(path)
    event = QtGui.QDropEvent(QtCore.QPointF(pos), QtCore.Qt.CopyAction, mime, QtCore.Qt.LeftButton,
                             QtCore.Qt.NoModifier)
    tree.dropEvent(event)
    pump(0.3)


def material(sg):
    return cmds.getAttr(sg + ".luvUeMaterial") if cmds.attributeQuery("luvUeMaterial", node=sg, exists=True) else ""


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

        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        for i, name in enumerate(("skin", "chair", "ground", "oddName")):
            cube = cmds.polyCube(name=name + "Box")[0]
            cmds.move(i * 2, 0, 0, cube)
            shader = cmds.shadingNode("lambert", asShader=True, name=name + "Lambert")
            sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "_SG")
            cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
            cmds.sets(cube, edit=True, forceElement=sg)
        cmds.optionVar(intValue=("luvAutoMaterials", 0))  # the buttons do the matching here
        mel.eval('setNamedPanelLayout "Single Perspective View"')
        cmds.modelEditor("modelPanel4", edit=True, displayAppearance="smoothShaded",
                         rendererOverrideName="liveUnrealViewportOverride")
        deadline = time.time() + 10
        while cmds.liveUnrealViewport(connect=True) != "connected" and time.time() < deadline:
            time.sleep(0.2)
        deadline = time.time() + 10
        while not cmds.liveUnrealViewport(ueMaterials=True) and time.time() < deadline:
            pump(0.2)
        result["ue_list"] = cmds.liveUnrealViewport(ueMaterials=True)

        window = luv_materials.show()
        window.resize(1100, 520)
        window.tabs.setCurrentIndex(1)
        pump(0.5)
        steps = result["steps"]
        steps["open"] = {"rows": tree_rows(window), "ue_list": window.ue_list.count(),
                         "image": grab(window, out, "1_open")}

        button(window, "Auto-match all").click()
        pump(0.3)
        steps["auto"] = {"rows": tree_rows(window), "materials": {g: material(g) for g in
                                                                  ("skin_SG", "chair_SG", "ground_SG", "oddName_SG")},
                         "image": grab(window, out, "2_auto")}

        window.map_search.setText("chair")
        pump(0.3)
        steps["search"] = {"rows": tree_rows(window), "image": grab(window, out, "3_search")}
        window.map_search.setText("")
        window.map_unmatched.setChecked(True)
        pump(0.3)
        steps["unmatched"] = {"rows": tree_rows(window), "image": grab(window, out, "4_unmatched")}
        window.map_unmatched.setChecked(False)
        pump(0.3)

        drop_on(window, "oddName_SG", GROUND)
        button(window, "Auto-match all").click()
        pump(0.3)
        steps["drop"] = {"material": material("oddName_SG"), "rows": tree_rows(window),
                         "image": grab(window, out, "5_drop")}

        select_rows(window, ["chair_SG"])
        button(window, "Clear selected").click()
        button(window, "Auto-match all").click()
        pump(0.3)
        steps["clear"] = {"material": material("chair_SG"), "rows": tree_rows(window),
                          "image": grab(window, out, "6_clear")}

        select_rows(window, ["chair_SG"])
        button(window, "Back to automatic").click()
        pump(0.3)
        steps["release"] = {"material": material("chair_SG"), "rows": tree_rows(window),
                            "image": grab(window, out, "7_release")}

        s = steps
        state = {r[1]: r[4] for r in s["auto"]["rows"]}
        result["pass"] = bool(
            s["open"]["ue_list"] == 4 and len(s["open"]["rows"]) == 4
            and s["auto"]["materials"] == {"skin_SG": SKIN, "chair_SG": CHAIR, "ground_SG": GROUND, "oddName_SG": ""}
            and state["skin_SG"].startswith("auto-ambiguous") and state["oddName_SG"] == "none"
            and [r[1] for r in s["search"]["rows"]] == ["chair_SG"]
            and sorted(r[1] for r in s["unmatched"]["rows"]) == ["oddName_SG", "skin_SG"]
            and s["drop"]["material"] == GROUND
            and any(r[1] == "oddName_SG" and r[4] == "manual" for r in s["drop"]["rows"])
            and s["clear"]["material"] == ""
            and s["release"]["material"] == CHAIR)
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        try:
            cmds.optionVar(remove="luvAutoMaterials")
        except Exception:
            pass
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
    _marker.write("mapping_tab_check started\n")
maya.utils.executeDeferred(run)

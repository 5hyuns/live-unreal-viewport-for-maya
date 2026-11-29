"""Check: a character file with several materials, referenced twice, gets
its UE materials by name with nothing set by hand; a third reference, a
reloaded reference and a hand-picked material behave as a user expects.

The character (character.ma, written by the check) is a plane split into
four faces, each with its own shading group, named as artists name them:
  red     group blinn1SG,        shader M_LuvTestRed      (the shader's name)
  green   group LuvTestGreen_SG, shader phong1            (the group's name)
  blue    group blinn2SG,        shader luvtestblue1      (case and Maya's number)
  none    group skin_SG,         shader skin_MAT          (no UE material: stays the default)
UE has M_LuvTestRed / Green / Blue under /Game/LuvTests/Materials.

Phases, each saving UE's frame to <out>/<phase>/:
  auto     references heroA (top row) and heroB (middle row), then connects
  added    references heroC (bottom row) while connected
  reload   unloads and loads heroB's reference
  manual   picks M_LuvTestBlue by hand for heroA's red group, then runs the
           automatic match again (the pick stays)
  ueEdit   (with LUV_UE_TRIGGER) M_LuvTestRed's colour is changed to yellow in
           UE by Scripts/material_edit_watch.py while Maya does nothing: no
           redraw is forced, the frame kept is the one the panel shows. Its
           red faces must turn yellow without the user touching Maya.
  ueEditDrawn  the same after Maya draws again
With LUV_MATERIAL_SYNC=off the automatic match is off for the run (the
"before" image: every face shows the default material).

Started by tools/run-e2e-check.ps1 -Script character_materials_check.py -Level /Game/LuvTests/L_MaterialTest.
For the UE edit phases add -UeArgs '-ExecCmds="py <repo>/ue/LiveUnrealViewportHost/Scripts/material_edit_watch.py"'
with LUV_UE_TRIGGER set to a file path in the environment (UE and Maya both read it).
Score with: python maya/liveUnrealViewport/tests/gui/analyze_character_materials.py <output folder>

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT, LUV_UE_TRIGGER.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils
from PySide6 import QtCore

HERE = os.path.dirname(os.environ["LUV_GUI_SCRIPT"])
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "..", "python"))
from luv_time_scene import SIZE, connect, make_panel  # noqa: E402

import luv_material_sync as sync  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
SYNC_ON = os.environ.get("LUV_MATERIAL_SYNC", "on") != "off"
MATERIALS = "/Game/LuvTests/Materials/"
# (column, group, shader, UE material the automatic match should give)
FACES = (
    ("red", "blinn1SG", "M_LuvTestRed", MATERIALS + "M_LuvTestRed.M_LuvTestRed"),
    ("green", "LuvTestGreen_SG", "phong1", MATERIALS + "M_LuvTestGreen.M_LuvTestGreen"),
    ("blue", "blinn2SG", "luvtestblue1", MATERIALS + "M_LuvTestBlue.M_LuvTestBlue"),
    ("none", "skin_SG", "skin_MAT", ""),
)
COLUMNS_X = (-112.5, -37.5, 37.5, 112.5)  # face centres of a 300 cm plane in four faces
ROWS = {"heroA": 130.0, "heroB": 0.0, "heroC": -130.0}
DISTANCE = 800.0
SETTLE = 6.0  # seconds after a change before the frame is kept (shaders may compile)
TIMEOUT = 20.0
TRIGGER = os.environ.get("LUV_UE_TRIGGER", "")
EDITED = "yellow"  # the colour M_LuvTestRed gets in UE in the edit phases


def pixel_of(x, y):
    # Horizontal aperture 36 mm, focal length 35 mm, fit horizontal.
    half_width = DISTANCE * 18.0 / 35.0
    scale = SIZE[0] / 2 / half_width
    return [round(SIZE[0] / 2 + x * scale), round(SIZE[1] / 2 - y * scale)]


def write_character(path):
    cmds.file(new=True, force=True)
    plane = cmds.polyPlane(width=300, height=100, subdivisionsX=4, subdivisionsY=1, name="body")[0]
    cmds.setAttr(plane + ".rotateX", 90)  # faces +Z, toward the camera
    root = cmds.group(plane, name="character")
    shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
    for face in range(4):
        bbox = cmds.xform("%s.f[%d]" % (plane, face), query=True, boundingBox=True, worldSpace=True)
        centre = (bbox[0] + bbox[3]) / 2
        column = min(range(4), key=lambda i: abs(COLUMNS_X[i] - centre))
        _name, group, shader_name, _ue = FACES[column]
        shader = cmds.shadingNode("blinn" if "blinn" in group else "phong", asShader=True, name=shader_name)
        cmds.setAttr(shader + ".color", 0.5, 0.5, 0.5, type="double3")
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=group)
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.sets("%s.f[%d]" % (shape, face), edit=True, forceElement=sg)
    assert cmds.objExists(root)
    cmds.file(rename=path)
    cmds.file(save=True, type="mayaAscii", force=True)
    cmds.file(new=True, force=True)


def reference(path, namespace):
    cmds.file(path, reference=True, namespace=namespace)
    cmds.move(0, ROWS[namespace], 0, namespace + ":character", absolute=True)


def material_of(group):
    return cmds.getAttr(group + ".luvUeMaterial") if cmds.attributeQuery("luvUeMaterial", node=group, exists=True) else ""


class Check(object):
    """Draws from a Qt timer, so Maya's event loop (and the idle queue the
    material callback and the scene callbacks run from) runs between draws."""

    def __init__(self):
        self.result = {"ok": False, "sync": SYNC_ON, "size": list(SIZE), "phases": {}}
        self.option = sync.OPTION
        self.saved = cmds.optionVar(query=self.option) if cmds.optionVar(exists=self.option) else None
        self.timer = QtCore.QTimer()
        self.timer.setInterval(50)
        self.timer.timeout.connect(self.tick)
        self.asset = os.path.join(OUT, "character.ma").replace("\\", "/")
        self.rows = ["heroA", "heroB"]
        self.plan = ["auto", "added", "reload", "manual"] + (["ueEdit", "ueEditDrawn"] if TRIGGER else [])

    def start(self):
        try:
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
            cmds.optionVar(intValue=(self.option, 1 if SYNC_ON else 0))
            write_character(self.asset)
            sync.install()
            for ns in self.rows:
                reference(self.asset, ns)
            _, camera = cmds.camera(focalLength=35.0, name="luvCharacterCam")
            cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
            cmds.setAttr(camera + ".nearClipPlane", 1.0)
            cmds.setAttr(camera + ".farClipPlane", 100000.0)
            cmds.setAttr(camera + ".filmFit", 1)  # horizontal
            cmds.displayPref(displayGradient=False)
            cmds.displayRGBColor("background", 0, 0, 0)
            cmds.select(clear=True)
            self.t0 = time.time()
            connect()
            _, self.panel = make_panel(camera, "character materials")
            cmds.modelEditor(self.panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
            self.begin(self.plan.pop(0))
            self.timer.start()
        except Exception:
            self.result["error"] = traceback.format_exc()
            self.finish()

    # A phase: its change is made, then the check waits until every row's
    # groups hold what is expected (or TIMEOUT), lets UE settle, saves.
    def begin(self, phase):
        self.phase, self.phase_start, self.ready_at = phase, time.time(), None
        if phase == "added":
            reference(self.asset, "heroC")
            self.rows.append("heroC")
        elif phase == "reload":
            node = cmds.referenceQuery("heroB:character", referenceNode=True)
            cmds.file(unloadReference=node)
            cmds.file(loadReference=node)
        elif phase == "manual":
            sync.set_manual("heroA:blinn1SG", MATERIALS + "M_LuvTestBlue.M_LuvTestBlue")
            if SYNC_ON:
                sync.auto_match()
        elif phase == "ueEdit":
            for leftover in (TRIGGER, TRIGGER + ".done"):
                if os.path.exists(leftover):
                    os.remove(leftover)
            self.status_before = cmds.liveUnrealViewport(status=True)
            with open(TRIGGER, "w") as f:
                f.write("1 1 0")
        os.makedirs(os.path.join(OUT, phase), exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, phase))  # arms the copy

    def expected(self, ns, column):
        _name, _group, _shader, ue = FACES[column]
        if self.phase in ("manual", "ueEdit", "ueEditDrawn") and ns == "heroA" and column == 0:
            return MATERIALS + "M_LuvTestBlue.M_LuvTestBlue"
        return ue if SYNC_ON else ""

    def groups_ready(self):
        if self.phase == "ueEdit":
            return os.path.exists(TRIGGER + ".done")  # UE took the edit
        return all(material_of("%s:%s" % (ns, FACES[c][1])) == self.expected(ns, c)
                   for ns in self.rows for c in range(4))

    def tick(self):
        try:
            if self.phase != "ueEdit":  # the edit phase leaves Maya alone
                cmds.refresh(currentView=True, force=True)
            now = time.time()
            if self.ready_at is None and (self.groups_ready() or now - self.phase_start > TIMEOUT):
                self.ready_at = now
                self.result["phases"][self.phase] = {"ready_after_s": round(now - self.phase_start, 2),
                                                     "groups_ready": self.groups_ready()}
            if self.ready_at is not None and now - self.ready_at > SETTLE:
                self.record()
                if self.plan:
                    self.begin(self.plan.pop(0))
                else:
                    self.timer.stop()
                    self.result["ok"] = True
                    self.finish()
        except Exception:
            self.timer.stop()
            self.result["error"] = traceback.format_exc()
            self.finish()

    def record(self):
        entry = self.result["phases"][self.phase]
        entry["rows"] = {}
        for ns in self.rows:
            entry["rows"][ns] = [{"pixel": pixel_of(COLUMNS_X[c], ROWS[ns]),
                                  "group": "%s:%s" % (ns, FACES[c][1]),
                                  "material": material_of("%s:%s" % (ns, FACES[c][1])),
                                  "expected": self.expected(ns, c),
                                  "state": sync.state("%s:%s" % (ns, FACES[c][1]))} for c in range(4)]
        folder = os.path.join(OUT, self.phase)
        if self.phase in ("ueEdit", "ueEditDrawn"):
            entry["recolour"] = {"M_LuvTestRed": EDITED}
        if self.phase == "ueEdit":
            entry["status_before"] = self.status_before
            entry["status_after"] = cmds.liveUnrealViewport(status=True)
        else:
            cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        entry["saved"] = reply
        if reply != "none":
            entry["frame"] = os.path.join(folder, "ue_%04d.png" % round(float(reply.split()[0])))
        entry["ue_list_size"] = len(cmds.liveUnrealViewport(ueMaterials=True) or [])

    def finish(self):
        if self.saved is None:
            cmds.optionVar(remove=self.option)
        else:
            cmds.optionVar(intValue=(self.option, self.saved))
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(self.result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


CHECK = []


def run():
    CHECK.append(Check())
    CHECK[0].start()


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

"""Check: a texture parameter that names an image file on disk shows that
image in UE, and an edit of the file shows without touching Maya.

Scene: a 300 x 100 cm plane facing the camera with one shading group on
M_LuvTestParams (/Game/LuvTests/Materials): UseTint on, Tint white, Albedo
= sourceimages/luv_texture_check.png, written relative to the Maya project
(the check makes the project in its output folder). The image is split in
two halves along U, so the left and right halves of the plane show them.

Phases, each saving UE's frame to <out>/<phase>/:
  asset    Albedo is a UE texture asset (the engine's white square): the
           "before" image, both halves the same
  file     Albedo is the image file: left red, right blue
  edited   the file is written again (left green, right red) while Maya
           only redraws; UE notices the change on disk

Started by tools/run-e2e-check.ps1 -Script texture_file_check.py -Level /Game/LuvTests/L_MaterialTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_texture_file.py <output folder>

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils
from PySide6 import QtCore, QtGui

HERE = os.path.dirname(os.environ["LUV_GUI_SCRIPT"])
sys.path.insert(0, HERE)
from luv_time_scene import SIZE, connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
PROJECT = os.path.join(OUT, "project")
IMAGE = "sourceimages/luv_texture_check.png"
MATERIAL = "/Game/LuvTests/Materials/M_LuvTestParams.M_LuvTestParams"
WHITE = "/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"
SCALAR, VECTOR, TEXTURE, SWITCH = 0, 1, 2, 3
HALVES_X = (-75.0, 75.0)  # centres of the plane's halves, cm
DISTANCE = 600.0
SETTLE = 6.0  # seconds after a change before the frame is kept (shaders, texture build)


def pixel_of(x, y):
    # Horizontal aperture 36 mm, focal length 35 mm, fit horizontal.
    half_width = DISTANCE * 18.0 / 35.0
    scale = SIZE[0] / 2 / half_width
    return [round(SIZE[0] / 2 + x * scale), round(SIZE[1] / 2 - y * scale)]


def write_image(left, right):
    path = os.path.join(PROJECT, IMAGE)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    image = QtGui.QImage(256, 128, QtGui.QImage.Format_RGB32)
    painter = QtGui.QPainter(image)
    painter.fillRect(0, 0, 128, 128, QtGui.QColor(*left))
    painter.fillRect(128, 0, 128, 128, QtGui.QColor(*right))
    painter.end()
    assert image.save(path, "PNG"), path
    return path


def set_param(sg, index, name, kind, value):
    plug = "%s.luvUeParams[%d]" % (sg, index)
    cmds.setAttr(plug + ".luvName", name, type="string")
    cmds.setAttr(plug + ".luvKind", kind)
    if kind == VECTOR:
        cmds.setAttr(plug + ".luvVector", *value, type="double4")
    elif kind == TEXTURE:
        cmds.setAttr(plug + ".luvTexture", value, type="string")
    elif kind == SWITCH:
        cmds.setAttr(plug + ".luvSwitch", value)


class Check(object):
    """Draws from a Qt timer, so Maya's event loop runs between draws."""

    def __init__(self):
        self.result = {"ok": False, "size": list(SIZE), "phases": {},
                       "pixels": [pixel_of(x, 0.0) for x in HALVES_X]}
        self.timer = QtCore.QTimer()
        self.timer.setInterval(50)
        self.timer.timeout.connect(self.tick)
        self.plan = ["asset", "file", "edited"]

    def start(self):
        try:
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
            cmds.file(new=True, force=True)
            os.makedirs(PROJECT, exist_ok=True)
            cmds.workspace(PROJECT, openWorkspace=True)
            write_image((255, 0, 0), (0, 0, 255))
            plane = cmds.polyPlane(width=300, height=100, subdivisionsX=1, subdivisionsY=1, name="texPlane")[0]
            cmds.setAttr(plane + ".rotateX", 90)  # faces +Z, toward the camera
            shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
            shader = cmds.shadingNode("lambert", asShader=True, name="texShader")
            self.sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="texSG")
            cmds.connectAttr(shader + ".outColor", self.sg + ".surfaceShader")
            cmds.sets(shape, edit=True, forceElement=self.sg)
            cmds.liveUnrealViewport(materialAttrs=self.sg)
            cmds.setAttr(self.sg + ".luvUeMaterial", MATERIAL, type="string")
            set_param(self.sg, 0, "UseTint", SWITCH, True)
            set_param(self.sg, 1, "Tint", VECTOR, (1.0, 1.0, 1.0, 1.0))
            set_param(self.sg, 2, "Albedo", TEXTURE, WHITE)
            _, camera = cmds.camera(focalLength=35.0, name="luvTextureCam")
            cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
            cmds.setAttr(camera + ".nearClipPlane", 1.0)
            cmds.setAttr(camera + ".farClipPlane", 100000.0)
            cmds.setAttr(camera + ".filmFit", 1)  # horizontal
            cmds.displayPref(displayGradient=False)
            cmds.displayRGBColor("background", 0, 0, 0)
            cmds.select(clear=True)
            connect()
            _, self.panel = make_panel(camera, "texture file")
            cmds.modelEditor(self.panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
            self.begin(self.plan.pop(0))
            self.timer.start()
        except Exception:
            self.result["error"] = traceback.format_exc()
            self.finish()

    def begin(self, phase):
        self.phase, self.phase_start = phase, time.time()
        if phase == "file":
            cmds.setAttr(self.sg + ".luvUeParams[2].luvTexture", IMAGE, type="string")
        elif phase == "edited":
            time.sleep(1.1)  # a new time stamp on file systems with coarse ones
            write_image((0, 255, 0), (255, 0, 0))
        self.result["phases"][phase] = {"albedo": cmds.getAttr(self.sg + ".luvUeParams[2].luvTexture")}
        os.makedirs(os.path.join(OUT, phase), exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, phase))  # arms the copy

    def tick(self):
        try:
            cmds.refresh(currentView=True, force=True)
            if time.time() - self.phase_start > SETTLE:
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
        folder = os.path.join(OUT, self.phase)
        cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        entry["saved"] = reply
        if reply != "none":
            entry["frame"] = os.path.join(folder, "ue_%04d.png" % round(float(reply.split()[0])))

    def finish(self):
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

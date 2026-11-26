"""Check: shading groups named after UE materials get those materials by name,
with no material set by hand. A referenced asset holds a plane split into
three faces with the shading groups LuvTestRed_SG / LuvTestGreen_SG /
LuvTestBlue_SG; after connecting, UE's material list arrives, the groups are
matched to M_LuvTestRed / Green / Blue (/Game/LuvTests/Materials) and UE
draws the three colors.

Started by tools/run-e2e-check.ps1 -Script material_sync_check.py -Level /Game/LuvTests/L_MaterialTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_material_sync.py <output folder>
With LUV_MATERIAL_SYNC=off in the environment the automatic match is turned
off (optionVar luvAutoMaterials 0) for the run, which shows the plane
without UE materials (the shader's base color, alike in all three regions);
the option is restored afterwards.

Scene and camera as materials_check.py: the face centers land at x = 433,
640 and 847 px, y = 360 px of the 1280 x 720 image (result.json lists them).

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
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
REGIONS = (("Left", "LuvTestRed_SG", -100.0), ("Middle", "LuvTestGreen_SG", 0.0), ("Right", "LuvTestBlue_SG", 100.0))
DISTANCE = 600.0


def pixel_of(x):
    # Horizontal aperture 36 mm, focal length 35 mm, fit horizontal.
    half_width = DISTANCE * 18.0 / 35.0
    return [round(SIZE[0] / 2 + x / half_width * SIZE[0] / 2), SIZE[1] // 2]


def write_asset(path):
    """The asset file: the plane and its three groups, no UE material set."""
    cmds.file(new=True, force=True)
    plane = cmds.polyPlane(width=300, height=100, subdivisionsX=3, subdivisionsY=1, name="plane")[0]
    cmds.setAttr(plane + ".rotateX", 90)  # faces +Z, toward the camera
    shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
    for face in range(3):
        bbox = cmds.xform("%s.f[%d]" % (plane, face), query=True, boundingBox=True, worldSpace=True)
        center = (bbox[0] + bbox[3]) / 2
        _label, group, _x = min(REGIONS, key=lambda r: abs(r[2] - center))
        shader = cmds.shadingNode("lambert", asShader=True, name=group.replace("_SG", "_lambert"))
        cmds.setAttr(shader + ".color", 0.5, 0.5, 0.5, type="double3")
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=group)
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.sets("%s.f[%d]" % (shape, face), edit=True, forceElement=sg)
    cmds.file(rename=path)
    cmds.file(save=True, type="mayaAscii", force=True)
    cmds.file(new=True, force=True)


class Check(object):
    """Draws from a Qt timer, so Maya's event loop (and its idle queue, from
    which the plug-in runs the material callback) runs between draws, as in
    a user's session."""

    def __init__(self):
        self.result = {"ok": False, "sync": SYNC_ON, "size": list(SIZE), "regions": {}, "materials": {}}
        self.option = sync.OPTION
        self.saved = cmds.optionVar(query=self.option) if cmds.optionVar(exists=self.option) else None
        self.groups = ["prop:" + group for _label, group, _x in REGIONS]
        self.timer = QtCore.QTimer()
        self.timer.setInterval(50)
        self.timer.timeout.connect(self.tick)
        self.phase = "match"

    def start(self):
        try:
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
            cmds.optionVar(intValue=(self.option, 1 if SYNC_ON else 0))
            asset = os.path.join(OUT, "asset.ma").replace("\\", "/")
            write_asset(asset)
            sync.install()
            cmds.file(asset, reference=True, namespace="prop")
            _, camera = cmds.camera(focalLength=35.0, name="luvMaterialCam")
            cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
            cmds.setAttr(camera + ".nearClipPlane", 1.0)
            cmds.setAttr(camera + ".farClipPlane", 100000.0)
            cmds.setAttr(camera + ".filmFit", 1)  # horizontal
            cmds.displayPref(displayGradient=False)
            cmds.displayRGBColor("background", 0, 0, 0)
            cmds.select(clear=True)
            self.t0 = time.time()
            connect()
            _, self.panel = make_panel(camera, "material sync")
            cmds.modelEditor(self.panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
            self.phase_start = time.time()
            self.timer.start()
        except Exception:
            self.result["error"] = traceback.format_exc()
            self.finish()

    def matched(self):
        return all(cmds.attributeQuery("luvUeMaterial", node=g, exists=True) and
                   cmds.getAttr(g + ".luvUeMaterial") for g in self.groups)

    def tick(self):
        try:
            cmds.refresh(currentView=True, force=True)
            now = time.time()
            if self.phase == "match":
                done = self.matched() if SYNC_ON else now - self.phase_start > 4.0
                if done or now - self.phase_start > 20.0:
                    self.result["matched_after_s"] = round(now - self.t0, 2)
                    self.phase, self.phase_start = "settle", now
                    # The first call arms the copy of the frames shown next.
                    os.makedirs(os.path.join(OUT, "ue"), exist_ok=True)
                    cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, "ue"))
            elif self.phase == "settle" and now - self.phase_start > 8.0:  # shaders may compile
                self.timer.stop()
                self.record()
                self.finish()
        except Exception:
            self.timer.stop()
            self.result["error"] = traceback.format_exc()
            self.finish()

    def record(self):
        for label, group, x in REGIONS:
            self.result["regions"][label] = pixel_of(x)
            g = "prop:" + group
            has = cmds.attributeQuery("luvUeMaterial", node=g, exists=True)
            self.result["materials"][label] = cmds.getAttr(g + ".luvUeMaterial") if has else ""
        self.result["ue_list"] = cmds.liveUnrealViewport(ueMaterials=True) or []
        self.result["ue_list_size"] = len(self.result["ue_list"])
        folder = os.path.join(OUT, "ue")
        os.makedirs(folder, exist_ok=True)
        cmds.refresh(currentView=True, force=True)
        reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
        self.result["saved"] = reply
        if reply != "none":
            frame = reply.split()[0]
            self.result["frame"] = os.path.join(folder, "ue_%04d.png" % round(float(frame)))
        self.result["ok"] = True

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

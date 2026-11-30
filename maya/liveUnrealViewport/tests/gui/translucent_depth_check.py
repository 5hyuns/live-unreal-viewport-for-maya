"""Check: a translucent UE material hides the Maya items behind it only when
its "Output Depth and Velocity" option is on.

Started by tools/run-e2e-check.ps1 -Script translucent_depth_check.py -Level /Game/LuvTests/L_MeshTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_translucent_depth.py <output folder>

Scene: two streamed 150 x 150 cm planes facing the camera, the left one on
M_LuvTestGlassDepth (option on), the right one on M_LuvTestGlass (option
off); both are translucent green at opacity 0.5 (/Game/LuvTests/Materials,
Scripts/make_test_materials.py). 100 cm behind each plane stands an 80 cm
magenta cube that only Maya draws. The camera looks down -Z from 600 cm, so
the left plane and cube fall in the left half of the 1280 x 720 image and the
right ones in the right half.

Shots (the composited Maya viewport):
  open   planes hidden: both cubes show, the magenta pixel count to expect
  glass  planes shown: the left cube is hidden by the plane's depth, the
         right one still shows

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import SIZE, connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
MATERIALS = "/Game/LuvTests/Materials/"
SIDES = (("Left", "M_LuvTestGlassDepth", -110.0), ("Right", "M_LuvTestGlass", 110.0))
DISTANCE = 600.0
WARMUP_SECONDS = 25.0
SHOT_SECONDS = 3.0


def path_of(name):
    return MATERIALS + name + "." + name


def build_scene():
    magenta = cmds.shadingNode("surfaceShader", asShader=True, name="luvMagenta")
    cmds.setAttr(magenta + ".outColor", 1, 0, 1, type="double3")
    magenta_sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvMagentaSG")
    cmds.connectAttr(magenta + ".outColor", magenta_sg + ".surfaceShader")

    planes, groups = [], {}
    for label, material, x in SIDES:
        plane = cmds.polyPlane(width=150, height=150, subdivisionsX=1, subdivisionsY=1, name="luvGlass" + label)[0]
        cmds.setAttr(plane + ".rotateX", 90)  # faces +Z, toward the camera
        cmds.setAttr(plane + ".translateX", x)
        shader = cmds.shadingNode("lambert", asShader=True, name="luvGlass%sShader" % label)
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvGlass%sSG" % label)
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.sets(plane, edit=True, forceElement=sg)
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", path_of(material), type="string")
        planes.append(plane)
        groups[label] = sg

        cube = cmds.polyCube(width=80, height=80, depth=80, name="luvBehind" + label)[0]
        cmds.xform(cube, translation=(x, 0, -100))
        cmds.sets(cube, edit=True, forceElement=magenta_sg)
        shape = cmds.listRelatives(cube, shapes=True, fullPath=True)[0]
        cmds.addAttr(shape, longName="luvMayaOnly", attributeType="bool")
        cmds.setAttr(shape + ".luvMayaOnly", True)

    _, camera = cmds.camera(focalLength=35.0, name="luvGlassCam")
    cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.setAttr(camera + ".filmFit", 1)  # horizontal
    cmds.select(clear=True)
    return planes, groups, camera


def settle(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.03)


def shot(name):
    image = os.path.join(OUT, name + ".png")
    cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
    return image


def run():
    result = {"ok": False, "size": list(SIZE), "shots": {}, "materials": {}}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        planes, groups, camera = build_scene()
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")

        # Glass first, so the materials load and compile during the warm-up.
        settle(WARMUP_SECONDS)
        result["shots"]["glass"] = shot("glass")
        for label, sg in groups.items():
            result["materials"][label] = cmds.liveUnrealViewport(materialInfo=sg)

        cmds.hide(planes)
        settle(SHOT_SECONDS)
        result["shots"]["open"] = shot("open")
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("translucent_depth_check started\n")
maya.utils.executeDeferred(run)

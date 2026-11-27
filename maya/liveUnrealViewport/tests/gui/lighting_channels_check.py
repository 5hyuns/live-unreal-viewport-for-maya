"""Check: UE lighting channels set from Maya (luvLightingChannels) decide
which streamed lights light which streamed meshes.

Started by tools/run-e2e-check.ps1 -Script lighting_channels_check.py -Level /Game/LuvTests/L_LightTest
(no light but Maya's). Score with
  python maya/liveUnrealViewport/tests/gui/analyze_lighting_channels.py <output folder>

Scene: two gray spheres (radius 50 cm) at x = -120 ("left") and x = 120
("right"), the camera 600 cm away down -Z (35 mm, horizontal fit,
1280 x 720). Two point lights in front: a white one and a red one.
  channels  left sphere and white light in channel 0, right sphere and red
            light in channel 1: the left sphere is lit white only, the
            right one red only
  default   the attributes removed again: both lights light both spheres
One UE frame is saved per phase (<phase>/ue_*.png); result.json lists the
sphere centers in pixels.
Environment: LUV_PLUGIN_PATH, LUV_EDITOR_PID, LUV_GUI_OUT, LUV_GUI_SCRIPT.
"""
import json
import math
import os
import sys
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from lights_check import ue_frame_after_change  # noqa: E402
from luv_time_scene import SIZE, connect, make_panel, refresh  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))),
                                "python"))
import luv_menu  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
DISTANCE = 600.0
RADIUS = 50.0
SPHERES = {"left": -120.0, "right": 120.0}


def pixel_x(x):
    half_width = DISTANCE * 18.0 / 35.0  # horizontal aperture 36 mm, focal length 35 mm
    return SIZE[0] / 2 + x / half_width * SIZE[0] / 2


def build():
    cmds.file(new=True, force=True)
    shader = cmds.shadingNode("lambert", asShader=True, name="luvChannelGray")
    cmds.setAttr(shader + ".color", 0.5, 0.5, 0.5, type="double3")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvChannelGraySG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    shapes = {}
    for name, x in SPHERES.items():
        sphere = cmds.polySphere(radius=RADIUS, subdivisionsX=48, subdivisionsY=32, name="luvChannel_" + name)[0]
        cmds.move(x, 0, 0, sphere)
        cmds.sets(sphere, edit=True, forceElement=sg)
        shapes[name] = cmds.listRelatives(sphere, shapes=True, fullPath=True)[0]
    lights = {}
    for name, rgb, x in (("white", (1, 1, 1), -60.0), ("red", (1, 0, 0), 60.0)):
        shape = cmds.pointLight(name="luvChannel_" + name)
        transform = cmds.listRelatives(shape, parent=True, fullPath=True)[0]
        cmds.setAttr(shape + ".color", *rgb, type="double3")
        cmds.setAttr(shape + ".intensity", 0.5)
        cmds.setAttr(shape + ".useRayTraceShadows", False)
        cmds.xform(transform, worldSpace=True, translation=(x, 100.0, 250.0))
        lights[name] = cmds.ls(shape, long=True)[0]
    _, camera = cmds.camera(focalLength=35.0, name="luvChannelCam")
    cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.setAttr(camera + ".filmFit", 1)  # horizontal
    cmds.select(clear=True)
    return shapes, lights, camera


def run():
    radius = math.tan(math.asin(RADIUS / DISTANCE)) * DISTANCE / (DISTANCE * 18.0 / 35.0) * SIZE[0] / 2
    result = {"ok": False, "size": list(SIZE), "radius": radius,
              "centers": {n: [pixel_x(x), SIZE[1] / 2] for n, x in SPHERES.items()}, "phases": {}}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        if os.path.normcase(os.path.abspath(result["plugin"])) != os.path.normcase(
                os.path.abspath(os.environ["LUV_PLUGIN_PATH"])):
            raise RuntimeError("another liveUnrealViewport plug-in is loaded: " + result["plugin"])
        shapes, lights, camera = build()
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        os.makedirs(os.path.join(OUT, "warmup"), exist_ok=True)
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, "warmup"))  # arms the frame copy
        refresh(20.0)  # first UE frames: buffers and shaders

        luv_menu.set_lighting_channels([0], [shapes["left"], lights["white"]])
        luv_menu.set_lighting_channels([1], [shapes["right"], lights["red"]])
        result["phases"]["channels"] = ue_frame_after_change(os.path.join(OUT, "channels"))
        luv_menu.set_lighting_channels(None, list(shapes.values()) + list(lights.values()))
        result["phases"]["default"] = ue_frame_after_change(os.path.join(OUT, "default"))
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
    _marker.write("lighting_channels_check started\n")
maya.utils.executeDeferred(run)

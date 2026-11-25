"""Light check: how bright each Maya light type makes a gray sphere in
Maya's own viewport, and in UE over a sweep of lightIntensityScale, so the
per-type factors (LuvLights.cpp) can be set to match and then checked.

Started by tools/run-e2e-check.ps1 -Script lights_check.py -Level /Game/LuvTests/L_LightTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_lights.py <output folder>

Scene: a gray lambert sphere (radius 50 cm, color 0.5, diffuse 1) at the
origin; the camera looks down -Z from 600 cm (35 mm lens, horizontal fit,
1280 x 720), so the sphere is a disc of about 104 px radius at the image
center (result.json lists it). One light of each type sits at LIGHT_POS
(about 412 cm away) aimed at the origin, with Maya's default decay (none);
the area light is scaled to 40 x 40 cm, the spot cone is 60 degrees. Only
one light is visible at a time (hidden lights leave UE). Maya's viewport
does not light the sphere with the area light, so analyze_lights.py compares
UE's rect light with Maya's point light reference.

Steps, per light type:
  1. maya   VP2 with "all lights", no override: one playblast frame
  2. ue     the override on; for each scale in SCALES (rising, starting
            from the lowest, since UE needs many frames to settle after a
            large drop in light), set it, draw until a UE frame answers a
            request sent after the change, draw a few more (temporal
            effects settle), save that UE frame

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import math
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import SIZE, connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
DISTANCE = 600.0
RADIUS = 50.0
LIGHT_POS = (200.0, 200.0, 300.0)
TYPES = ("directional", "point", "spot", "area")
SCALES = [2.0 ** (k / 2.0) for k in range(-8, 17)]  # 1/16 .. 256 in half stops
SETTLE_DRAWS = 20


def sphere_pixels():
    half_width = DISTANCE * 18.0 / 35.0  # horizontal aperture 36 mm, focal length 35 mm
    # The silhouette of a sphere seen from distance D has angular radius asin(R / D).
    angle = math.asin(RADIUS / DISTANCE)
    radius = math.tan(angle) * DISTANCE / half_width * SIZE[0] / 2
    return [SIZE[0] // 2, SIZE[1] // 2], radius


def aim(transform):
    cmds.xform(transform, worldSpace=True, translation=LIGHT_POS)
    target = cmds.spaceLocator()[0]  # at the origin
    constraint = cmds.aimConstraint(target, transform, aimVector=(0, 0, -1), upVector=(0, 1, 0),
                                    worldUpType="vector", worldUpVector=(0, 1, 0))
    rotation = cmds.xform(transform, query=True, worldSpace=True, rotation=True)
    cmds.delete(constraint, target)
    cmds.xform(transform, worldSpace=True, rotation=rotation)


def shape_and_transform(node):
    if cmds.nodeType(node) == "transform":
        return cmds.listRelatives(node, shapes=True, fullPath=True)[0], node
    return node, cmds.listRelatives(node, parent=True, fullPath=True)[0]


def build_scene():
    sphere = cmds.polySphere(radius=RADIUS, subdivisionsX=64, subdivisionsY=48, name="luvLightSphere")[0]
    shader = cmds.shadingNode("lambert", asShader=True, name="luvLightGray")
    cmds.setAttr(shader + ".color", 0.5, 0.5, 0.5, type="double3")
    cmds.setAttr(shader + ".diffuse", 1.0)
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvLightGraySG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets(sphere, edit=True, forceElement=sg)

    lights = {}
    makers = {
        "directional": lambda: cmds.directionalLight(name="luvDir"),
        "point": lambda: cmds.pointLight(name="luvPoint"),
        "spot": lambda: cmds.spotLight(name="luvSpot", coneAngle=60.0),
        "area": lambda: cmds.shadingNode("areaLight", asLight=True, name="luvArea"),
    }
    for kind in TYPES:
        shape, transform = shape_and_transform(makers[kind]())
        cmds.setAttr(shape + ".intensity", 1.0)
        cmds.setAttr(shape + ".color", 1.0, 1.0, 1.0, type="double3")
        cmds.setAttr(shape + ".useRayTraceShadows", False)
        if kind == "area":
            cmds.setAttr(transform + ".scale", 20.0, 20.0, 1.0)
        aim(transform)
        cmds.setAttr(transform + ".visibility", False)
        lights[kind] = transform

    _, camera = cmds.camera(focalLength=35.0, name="luvLightCam")
    cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.setAttr(camera + ".filmFit", 1)  # horizontal
    cmds.displayPref(displayGradient=False)
    cmds.displayRGBColor("background", 0, 0, 0)
    cmds.select(clear=True)
    return lights, camera


def last_sent_seq():
    for field in cmds.liveUnrealViewport(status=True, verbose=True).split():
        if field.startswith("lastSentSeq="):
            return int(field.split("=")[1])
    raise RuntimeError("no lastSentSeq in -status -verbose")


def draw_and_save(folder):
    os.makedirs(folder, exist_ok=True)
    cmds.refresh(currentView=True, force=True)
    reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
    if reply == "none":
        return None, 0
    frame, seq = reply.split()
    return os.path.join(folder, "ue_%04d.png" % round(float(frame))), int(float(seq))


def ue_frame_after_change(folder):
    """Draws until a UE frame answers a request sent after the last change,
    then a few more; returns the last saved frame."""
    cmds.refresh(currentView=True, force=True)
    wanted = last_sent_seq()
    image = None
    for _ in range(200):
        image, seq = draw_and_save(folder)
        if seq >= wanted:
            break
        time.sleep(0.01)
    for _ in range(SETTLE_DRAWS):
        image, seq = draw_and_save(folder)
    return image


def maya_reference(panel, folder):
    os.makedirs(folder, exist_ok=True)
    cmds.modelEditor(panel, edit=True, rendererName="vp2Renderer", rendererOverrideName="", displayLights="all")
    refresh(0.5)
    cmds.playblast(filename=os.path.join(folder, "frame"), viewer=False, percent=100, forceOverwrite=True,
                   showOrnaments=False, editorPanelName=panel, format="image", compression="png", widthHeight=SIZE,
                   frame=[1])
    files = sorted(f for f in os.listdir(folder) if f.endswith(".png"))
    return os.path.join(folder, files[-1]) if files else None


def run():
    center, radius = sphere_pixels()
    result = {"ok": False, "size": list(SIZE), "sphereCenter": center, "sphereRadius": radius,
              "lightPosition": list(LIGHT_POS), "scales": SCALES, "types": {}}
    saved_scale = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        saved_scale = cmds.optionVar(query="luvLightIntensityScale") if cmds.optionVar(
            exists="luvLightIntensityScale") else None
        cmds.currentUnit(time="film")
        cmds.currentTime(1)
        lights, camera = build_scene()
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")

        # The first connection may compile shaders; light the sphere and wait.
        cmds.setAttr(lights["point"] + ".visibility", True)
        cmds.liveUnrealViewport(lightIntensityScale=1.0)
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, "warmup"))  # arms the frame copy
        refresh(30.0)
        cmds.setAttr(lights["point"] + ".visibility", False)

        for kind in TYPES:
            for other in TYPES:
                cmds.setAttr(lights[other] + ".visibility", other == kind)
            entry = {"maya": maya_reference(panel, os.path.join(OUT, kind, "maya")), "ue": []}
            cmds.liveUnrealViewport(lightIntensityScale=SCALES[0])
            cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
            refresh(2.0)
            for i, scale in enumerate(SCALES):
                cmds.liveUnrealViewport(lightIntensityScale=scale)
                image = ue_frame_after_change(os.path.join(OUT, kind, "ue", "%02d" % i))
                entry["ue"].append({"scale": scale, "image": image})
            result["types"][kind] = entry
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        try:
            cmds.liveUnrealViewport(lightIntensityScale=saved_scale if saved_scale is not None else 1.0)
        except Exception:
            pass
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


if __name__ == "__main__":  # run_gui_script.mel; importing only takes the helpers
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("lights_check started\n")
    maya.utils.executeDeferred(run)

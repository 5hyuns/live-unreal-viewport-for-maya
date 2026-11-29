"""Maya <-> UE alignment check, run inside interactive Maya against the UE
editor showing /Game/LuvTests/L_AxisTest.

Started by tools/run-e2e-check.ps1. Builds the Maya twin of the UE test level
(a 100 cm cube at the origin, 20 cm spheres on +X/+Y/+Z) with a flat magenta
material, then for each camera and viewport size saves three images:

  big    Maya objects scaled by 1.01: the Maya silhouettes, drawn over UE
  small  the cube scaled by 0.99 and the spheres by 0.95: if the two worlds
         line up, UE geometry hides them completely; magenta that shows is
         misalignment (the spheres get a wider margin because UE's sphere
         mesh is faceted)
  ue     Maya objects hidden: the UE image alone

tests/gui/analyze_alignment.py turns these into numbers.
Start UE with -UeArgs '-ExecCmds="r.AntiAliasingMethod 0"': temporal
anti-aliasing shifts each UE frame, depth included, by up to half a pixel,
and on the slanted faces of the cube half a pixel is more than the 1 % margin.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_EDITOR_PID (optional:
the editor to connect to).
"""
import json
import os
import time
import traceback

import maya.cmds as cmds
import maya.utils

OUT = os.environ["LUV_GUI_OUT"]
SIZES = [(1920, 1080), (1100, 1000)]
WARMUP_SECONDS = 20.0
SHOT_SECONDS = 2.5


def build_scene():
    cmds.file(new=True, force=True)
    shader = cmds.shadingNode("surfaceShader", asShader=True, name="luvMagenta")
    cmds.setAttr(shader + ".outColor", 1, 0, 1, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvMagentaSG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)

    objects = [cmds.polyCube(width=100, height=100, depth=100, name="luvCube100")[0]]
    for name, pos in (("luvAxisX", (300, 0, 0)), ("luvAxisY", (0, 300, 0)), ("luvAxisZ", (0, 0, 300))):
        sphere = cmds.polySphere(radius=20, subdivisionsX=96, subdivisionsY=48, name=name)[0]
        cmds.xform(sphere, translation=pos)
        objects.append(sphere)
    cmds.sets(objects, edit=True, forceElement=group)
    # Maya draws these (they check how Maya objects sit in the UE image), so
    # they are kept out of the streamed set.
    for o in objects:
        shape = cmds.listRelatives(o, shapes=True, fullPath=True)[0]
        cmds.addAttr(shape, longName="luvMayaOnly", attributeType="bool")
        cmds.setAttr(shape + ".luvMayaOnly", True)

    cameras = []
    persp = cmds.camera(focalLength=35.0, name="luvPersp")
    cameras.append(persp)
    offset = cmds.camera(focalLength=50.0, horizontalFilmOffset=0.3, verticalFilmOffset=-0.15, name="luvOffset")
    cameras.append(offset)
    ortho = cmds.camera(orthographic=True, orthographicWidth=1200.0, name="luvOrtho")
    cameras.append(ortho)
    for cam, shape in cameras:
        cmds.viewPlace(shape, eye=(700, 500, 900), lookAt=(100, 60, 100))
        cmds.setAttr(shape + ".nearClipPlane", 1.0)
        cmds.setAttr(shape + ".farClipPlane", 100000.0)
    cmds.select(clear=True)
    return objects, [shape for _, shape in cameras]


def set_scale(objects, cube_scale, sphere_scale):
    for o in objects:
        s = cube_scale if o == objects[0] else sphere_scale
        cmds.setAttr(o + ".scale", s, s, s)
    cmds.showHidden(objects)


def settle(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.03)


def run():
    result = {"ok": False, "shots": []}
    window = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        objects, cameras = build_scene()
        result["colorManagement"] = cmds.colorManagementPrefs(query=True, cmEnabled=True)
        result["viewTransform"] = cmds.colorManagementPrefs(query=True, viewTransformName=True)

        deadline = time.time() + 30
        # The editor this run started, when named: other editors may serve too.
        target = {"editor": os.environ["LUV_EDITOR_PID"]} if os.environ.get("LUV_EDITOR_PID") else {}
        while cmds.liveUnrealViewport(connect=True, **target) != "connected" and time.time() < deadline:
            time.sleep(0.5)
        result["connected"] = cmds.liveUnrealViewport(status=True)

        warmed = False
        for width, height in SIZES:
            if window:
                cmds.deleteUI(window)
            window = cmds.window(title="luv e2e", widthHeight=(width, height))
            cmds.paneLayout(configuration="single")
            panel = cmds.modelPanel(menuBarVisible=False)
            cmds.modelEditor(panel, edit=True, grid=False, headsUpDisplay=False, displayAppearance="smoothShaded",
                             rendererOverrideName="liveUnrealViewportOverride")
            cmds.showWindow(window)
            cmds.window(window, edit=True, widthHeight=(width, height))
            cmds.setFocus(panel)
            bar = cmds.modelPanel(panel, query=True, barLayout=True)
            if bar:
                cmds.frameLayout(bar, edit=True, collapse=True)

            for cam in cameras:
                cmds.modelPanel(panel, edit=True, camera=cam)
                for mode, scales in (("big", (1.01, 1.01)), ("small", (0.99, 0.95)), ("ue", None)):
                    if scales is None:
                        cmds.hide(objects)
                    else:
                        set_scale(objects, *scales)
                    settle(WARMUP_SECONDS if not warmed else SHOT_SECONDS)
                    warmed = True
                    name = "%s_%dx%d_%s.png" % (cam.replace("Shape", ""), width, height, mode)
                    image = os.path.join(OUT, name)
                    cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
                    result["shots"].append({"camera": cam, "size": [width, height], "mode": mode, "image": image})

        # Manipulator depth: a Maya-only locator 150 cm behind the UE cube on the camera's
        # line of sight, selected with the move tool. The manipulator's middle
        # lies behind the cube and must be hidden; its arms reach past the
        # cube's outline and must show there.
        cam = cameras[0]
        cmds.modelPanel(panel, edit=True, camera=cam)
        cmds.hide(objects)
        eye = cmds.xform(cmds.listRelatives(cam, parent=True)[0], query=True, worldSpace=True, translation=True)
        length = sum(c * c for c in eye) ** 0.5
        behind = [-c / length * 150.0 for c in eye]
        locator = cmds.spaceLocator(name="luvBehindCube")[0]
        cmds.xform(locator, translation=behind)
        cmds.select(locator)
        cmds.setToolTo("moveSuperContext")
        settle(SHOT_SECONDS)
        image = os.path.join(OUT, "manipulator.png")
        cmds.refresh(currentView=True, force=True, fileExtension="png", filename=image)
        result["manipulator"] = {"image": image, "locator": behind}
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
    _marker.write("alignment_check started\n")
maya.utils.executeDeferred(run)

"""Check: three shading groups on one streamed plane, each standing for a
different UE material, render in UE with those materials; a parameter change
shows on the first UE frame after it, interactively and in a playblast; a
material path that does not exist falls back to UE's default material and
Maya shows UE's error once.

Started by tools/run-e2e-check.ps1 -Script materials_check.py -Level /Game/LuvTests/L_MaterialTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_materials.py <output folder>

Scene: a 300 x 100 cm plane facing the camera, split into three faces (left
to right) with the shading groups luvRegionLeft / Middle / Right, pointing
at the unlit test materials M_LuvTestRed / Green / Blue (/Game/LuvTests/
Materials, parameter "Color"). The camera looks down -Z from 600 cm, so the
face centers land at x = 433, 640 and 847 px, y = 360 px of the 1280 x 720
image (result.json lists them).

Steps (UE frames saved with -debugSaveFrame, which also tells the request
seq each one answered):
  1. colors     draw until the three regions show their colors (shaders may
                compile on the first run), save the frame
  2. change     set the middle group's Color to yellow; the first UE frame
                answering a request sent after the change is saved together
                with the frames before it
  3. playblast  Color keyed green on frames 1-4 and yellow on 5-10 (stepped);
                a playblast of frames 1-10 keeps every UE frame it showed
  4. missing    point the left group at a material that does not exist;
                count Maya's warnings about it while drawing for 3 s

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import sys
import time
import traceback

import maya.api.OpenMaya as om
import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import (SIZE, connect, make_panel, playblast_ue, restore_warmup_vars,  # noqa: E402
                            saved_warmup_vars)

OUT = os.environ["LUV_GUI_OUT"]
MATERIALS = "/Game/LuvTests/Materials/"
REGIONS = (("Left", "M_LuvTestRed", -100.0), ("Middle", "M_LuvTestGreen", 0.0), ("Right", "M_LuvTestBlue", 100.0))
MISSING = MATERIALS + "M_LuvDoesNotExist.M_LuvDoesNotExist"
DISTANCE = 600.0


def path_of(name):
    return MATERIALS + name + "." + name


def pixel_of(x):
    # Horizontal aperture 36 mm, focal length 35 mm, fit horizontal.
    half_width = DISTANCE * 18.0 / 35.0
    return [round(SIZE[0] / 2 + x / half_width * SIZE[0] / 2), SIZE[1] // 2]


def build_scene():
    plane = cmds.polyPlane(width=300, height=100, subdivisionsX=3, subdivisionsY=1, name="luvMaterialPlane")[0]
    cmds.setAttr(plane + ".rotateX", 90)  # faces +Z, toward the camera
    shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
    groups = {}
    for face in range(3):
        bbox = cmds.xform("%s.f[%d]" % (plane, face), query=True, boundingBox=True, worldSpace=True)
        center = (bbox[0] + bbox[3]) / 2
        label, material, x = min(REGIONS, key=lambda r: abs(r[2] - center))
        shader = cmds.shadingNode("lambert", asShader=True, name="luvRegion" + label)
        cmds.setAttr(shader + ".color", 0.5, 0.5, 0.5, type="double3")
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvRegion%sSG" % label)
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.sets("%s.f[%d]" % (shape, face), edit=True, forceElement=sg)
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", path_of(material), type="string")
        groups[label] = sg
    _, camera = cmds.camera(focalLength=35.0, name="luvMaterialCam")
    cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.setAttr(camera + ".filmFit", 1)  # horizontal
    cmds.displayPref(displayGradient=False)
    cmds.displayRGBColor("background", 0, 0, 0)
    cmds.select(clear=True)
    return groups, camera


def set_color(sg, rgba):
    plug = sg + ".luvUeParams[0]"
    cmds.setAttr(plug + ".luvName", "Color", type="string")
    cmds.setAttr(plug + ".luvKind", 1)
    cmds.setAttr(plug + ".luvVector", *rgba, type="double4")


def last_sent_seq():
    for field in cmds.liveUnrealViewport(status=True, verbose=True).split():
        if field.startswith("lastSentSeq="):
            return int(field.split("=")[1])
    raise RuntimeError("no lastSentSeq in -status -verbose")


def draw_and_save(folder):
    """One draw, then the UE frame Maya showed in it: (path, answered seq)."""
    os.makedirs(folder, exist_ok=True)
    cmds.refresh(currentView=True, force=True)
    reply = cmds.liveUnrealViewport(debugSaveFrame=folder)
    if reply == "none":
        return None, 0
    frame, seq = reply.split()
    return os.path.join(folder, "ue_%04d.png" % round(float(frame))), int(float(seq))


def run():
    result = {"ok": False, "size": list(SIZE), "regions": {}, "materials": {}}
    warmup_vars = None
    warnings = []
    callback = None
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        warmup_vars = saved_warmup_vars()
        cmds.currentUnit(time="film")
        cmds.playbackOptions(minTime=1, maxTime=10)
        cmds.currentTime(1)
        groups, camera = build_scene()
        for label, material, x in REGIONS:
            result["regions"][label] = pixel_of(x)
            result["materials"][label] = path_of(material)
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")

        # 1. Colors: the first connection loads the materials and may compile
        #    shaders; draw for a while, then keep the last frame.
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, "colors"))  # arms the frame copy
        end = time.time() + 30.0
        while time.time() < end:
            cmds.refresh(currentView=True, force=True)
            time.sleep(0.02)
        image, seq = draw_and_save(os.path.join(OUT, "colors"))
        result["colors"] = {"image": image, "seq": seq,
                            "info": {k: cmds.liveUnrealViewport(materialInfo=sg) for k, sg in groups.items()}}

        # 2. Interactive change: the first UE frame answering a request sent
        #    after the change must show it.
        middle = groups["Middle"]
        before_seq = last_sent_seq()
        set_color(middle, (1.0, 1.0, 0.0, 1.0))
        frames = []
        first_after = None
        for i in range(60):
            image, seq = draw_and_save(os.path.join(OUT, "change", "%02d" % i))
            if i == 0:
                change_seq = last_sent_seq()  # the first request carrying the change
            frames.append({"image": image, "seq": seq})
            if seq >= change_seq:
                first_after = len(frames) - 1
                break
        result["change"] = {"seqBefore": before_seq, "changeSeq": change_seq, "frames": frames,
                            "firstAfter": first_after}

        # 3. Playblast: Color keyed green on 1-4, yellow on 5-10.
        plug = middle + ".luvUeParams[0].luvVector"
        for frame, red in ((1, 0.0), (4, 0.0), (5, 1.0), (10, 1.0)):
            cmds.setKeyframe(plug + "0", time=frame, value=red, outTangentType="step")
        for child, value in (("1", 1.0), ("2", 0.0), ("3", 1.0)):
            cmds.setKeyframe(plug + child, time=1, value=value)
        cmds.currentTime(1)
        cmds.refresh(currentView=True, force=True)
        result["settings"] = cmds.liveUnrealViewport(renderWarmup=16, engineWarmup=0)
        result["playblastSeconds"], result["playblastSaves"] = playblast_ue(
            panel, os.path.join(OUT, "playblast"), frames=range(1, 11))

        # 4. A material that does not exist: the default material, and UE's
        #    error shown once.
        def on_output(message, kind, *_):
            if "could not use the material" in message:
                warnings.append(message.strip())
        callback = om.MCommandMessage.addCommandOutputCallback(on_output)
        cmds.setAttr(groups["Left"] + ".luvUeMaterial", MISSING, type="string")
        end = time.time() + 3.0
        while time.time() < end:
            cmds.refresh(currentView=True, force=True)
            maya.utils.processIdleEvents()
            time.sleep(0.02)
        image, seq = draw_and_save(os.path.join(OUT, "missing"))
        result["missing"] = {"image": image, "seq": seq, "warnings": list(warnings),
                             "info": cmds.liveUnrealViewport(materialInfo=groups["Left"])}
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        if callback is not None:
            om.MMessage.removeCallback(callback)
        if warmup_vars is not None:
            restore_warmup_vars(warmup_vars)
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


with open(os.path.join(OUT, "started.txt"), "w") as _marker:
    _marker.write("materials_check started\n")
maya.utils.executeDeferred(run)

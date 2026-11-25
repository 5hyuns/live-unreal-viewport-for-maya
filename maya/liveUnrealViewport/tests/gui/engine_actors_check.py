"""Engine actor check: luvEngineActor nodes in Maya place UE actors that
show up in the UE image and follow their Maya transforms.

Started by tools/run-e2e-check.ps1 -Script engine_actors_check.py -Level /Game/LuvTests/L_MeshTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_engine_actors.py <output folder>

Scene: a camera at z 600 looking down -Z (35 mm lens, horizontal fit,
1280 x 720) and three luvEngineActor nodes at x -180, 0 and 180 cm: a static
mesh cube, a skeletal mesh cube and a Niagara system. Nothing else of Maya's
reaches UE, so any change in the image comes from the actors.

UE frames saved (each after a request sent after the change answered):
  empty    actors hidden
  shown    actors visible
  moved    the static mesh actor's transform 120 cm up
  swapped  the static mesh actor's asset changed to a cone, back in place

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
from luv_time_scene import SIZE, connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
DISTANCE = 600.0
ACTORS = (
    ("luvStatic", "/Engine/BasicShapes/Cube.Cube", -180.0),
    ("luvSkeletal", "/Engine/EngineMeshes/SkeletalCube.SkeletalCube", 0.0),
    ("luvNiagara", "/Niagara/DefaultAssets/Templates/Systems/RadialBurst.RadialBurst", 180.0),
)
CONE = "/Engine/BasicShapes/Cone.Cone"
SETTLE_DRAWS = 20


def to_pixel(x, y):
    """Image position of the Maya point (x, y, 0) seen from the camera."""
    half_width = DISTANCE * 18.0 / 35.0  # horizontal aperture 36 mm, focal length 35 mm
    scale = SIZE[0] / 2 / half_width
    return [SIZE[0] / 2 + x * scale, SIZE[1] / 2 - y * scale], scale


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


def build_scene():
    transforms = {}
    for name, asset, x in ACTORS:
        shape = cmds.createNode("luvEngineActor", name=name + "Shape")
        transform = cmds.listRelatives(shape, parent=True, fullPath=True)[0]
        transform = cmds.rename(transform, name)
        shape = cmds.listRelatives(transform, shapes=True, fullPath=True)[0]
        cmds.setAttr(shape + ".assetPath", asset, type="string")
        cmds.xform(transform, worldSpace=True, translation=(x, 0.0, 0.0))
        cmds.setAttr(transform + ".visibility", False)
        transforms[name] = (transform, shape)
    _, camera = cmds.camera(focalLength=35.0, name="luvActorCam")
    cmds.viewPlace(camera, eye=(0, 0, DISTANCE), lookAt=(0, 0, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.setAttr(camera + ".filmFit", 1)  # horizontal
    cmds.select(clear=True)
    return transforms, camera


def run():
    result = {"ok": False, "size": list(SIZE), "actors": {}, "frames": {}}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        transforms, camera = build_scene()
        for name, asset, x in ACTORS:
            center, scale = to_pixel(x, 0.0)
            result["actors"][name] = {"asset": asset, "center": center, "pixelsPerCm": scale}
        result["movedCenter"] = to_pixel(ACTORS[0][2], 120.0)[0]
        result["connected"] = connect()
        _, panel = make_panel(camera, "luv check")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        cmds.liveUnrealViewport(debugSaveFrame=os.path.join(OUT, "warmup"))  # arms the frame copy
        refresh(20.0)

        result["frames"]["empty"] = ue_frame_after_change(os.path.join(OUT, "empty"))
        for transform, _ in transforms.values():
            cmds.setAttr(transform + ".visibility", True)
        refresh(3.0)  # assets load and Niagara starts
        result["frames"]["shown"] = ue_frame_after_change(os.path.join(OUT, "shown"))

        static_transform, static_shape = transforms["luvStatic"]
        cmds.setAttr(static_transform + ".translateY", 120.0)
        result["frames"]["moved"] = ue_frame_after_change(os.path.join(OUT, "moved"))

        cmds.setAttr(static_transform + ".translateY", 0.0)
        cmds.setAttr(static_shape + ".assetPath", CONE, type="string")
        refresh(1.0)
        result["frames"]["swapped"] = ue_frame_after_change(os.path.join(OUT, "swapped"))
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


if __name__ == "__main__":  # run_gui_script.mel; importing only takes the helpers
    with open(os.path.join(OUT, "started.txt"), "w") as _marker:
        _marker.write("engine_actors_check started\n")
    maya.utils.executeDeferred(run)

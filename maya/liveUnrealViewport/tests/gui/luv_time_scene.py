"""The scene and playblast helpers of the time checks (playblast frames, repeated playblast), for the level
/Game/LuvTests/L_TimeTest.

The level holds a LuvTimeTestActor: an unlit green 50 cm cube that UE moves to
Origin + (100 t, 0, 30 sin 2t) cm for Maya time t (UE axes). build_scene()
makes the test character (luv_character.py, keyed over FIRST-LAST), a Maya
twin of the actor (green, driven by the same formula in Maya axes through an
expression, luvMayaOnly so it is never streamed) and a still camera that sees
both the character and the actor's whole path.
"""
import os
import time

import maya.api.OpenMaya as om
import maya.cmds as cmds

from luv_character import build_character

FIRST, LAST = 1, 100
SIZE = (1280, 720)
# The UE actor's origin, in Maya axes (UE (150, -150, 60) with Maya Y up).
ORIGIN = (150.0, 60.0, -150.0)
WARMUP_VARS = ("luvRenderWarmup", "luvEngineWarmup")


def saved_warmup_vars():
    return {n: cmds.optionVar(query=n) for n in WARMUP_VARS if cmds.optionVar(exists=n)}


def restore_warmup_vars(saved):
    """Puts the user's warm-up settings back (optionVars outlive the session)."""
    for n in WARMUP_VARS:
        cmds.optionVar(remove=n)
    for n, value in saved.items():
        cmds.optionVar(intValue=(n, value))


def flat_shader(name, rgb):
    shader = cmds.shadingNode("surfaceShader", asShader=True, name=name)
    cmds.setAttr(shader + ".outColor", *rgb, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    return group


def build_scene():
    """Returns (character transform, twin transform, camera shape)."""
    body, _ = build_character(64, 40, FIRST, LAST)
    cmds.currentUnit(time="film")

    twin = cmds.polyCube(width=50, height=50, depth=50, name="luvTimeTwin")[0]
    shape = cmds.listRelatives(twin, shapes=True)[0]
    cmds.addAttr(shape, longName="luvMayaOnly", attributeType="bool")
    cmds.setAttr(shape + ".luvMayaOnly", True)
    cmds.sets(twin, edit=True, forceElement=flat_shader("luvGreen", (0, 1, 0)))
    # UE (100 t, 0, 30 sin 2t) in Maya axes is (100 t, 30 sin 2t, 0).
    cmds.expression(name="luvTimeTwinMotion", string=(
        "{0}.translateX = {1} + 100 * time;\n"
        "{0}.translateY = {2} + 30 * sin(2 * time);\n"
        "{0}.translateZ = {3};").format(twin, *ORIGIN))

    _, camera = cmds.camera(focalLength=35.0, name="luvTimeCam")
    cmds.viewPlace(camera, eye=(230, 120, 700), lookAt=(230, 80, -60))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.displayPref(displayGradient=False)
    cmds.displayRGBColor("background", 0, 0, 0)
    cmds.select(clear=True)
    return body, twin, camera


def make_panel(camera, title):
    window = cmds.window(title=title, widthHeight=SIZE)
    cmds.paneLayout(configuration="single")
    panel = cmds.modelPanel(menuBarVisible=False)
    cmds.modelEditor(panel, edit=True, camera=camera, grid=False, headsUpDisplay=False,
                     displayAppearance="smoothShaded")
    cmds.showWindow(window)
    cmds.window(window, edit=True, widthHeight=SIZE)
    cmds.setFocus(panel)
    bar = cmds.modelPanel(panel, query=True, barLayout=True)
    if bar:
        cmds.frameLayout(bar, edit=True, collapse=True)
    return window, panel


def refresh(seconds):
    end = time.time() + seconds
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.02)


def editor_flag():
    """connect flags for the editor the run started (LUV_EDITOR_PID), when
    set: other editors with the installed plug-in may serve Maya too."""
    pid = os.environ.get("LUV_EDITOR_PID")
    return {"editor": pid} if pid else {}


def connect(timeout=30.0):
    deadline = time.time() + timeout
    while cmds.liveUnrealViewport(connect=True, **editor_flag()) != "connected" and time.time() < deadline:
        time.sleep(0.5)
    return cmds.liveUnrealViewport(status=True)


def playblast(panel, folder, frames=None):
    """Playblasts FIRST-LAST (or the listed frames) to folder/frame.####.png;
    returns the time it took in seconds."""
    os.makedirs(folder, exist_ok=True)
    span = dict(frame=list(frames)) if frames else dict(startTime=FIRST, endTime=LAST)
    start = time.time()
    cmds.playblast(filename=os.path.join(folder, "frame"), viewer=False, percent=100, forceOverwrite=True,
                   showOrnaments=False, editorPanelName=panel, format="image", compression="png", widthHeight=SIZE,
                   **span)
    return time.time() - start


def playblast_ue(panel, folder, frames=None):
    """A playblast with the override on that also keeps every UE frame it
    showed: a time-change callback saves the UE frame last shown
    (-debugSaveFrame) before the next frame is drawn, so folder/ue_<frame>.png
    and .pfm are exactly the UE frames of the playblast. The playblast's own
    images go to folder/blast. Returns (seconds, the -debugSaveFrame replies)."""
    os.makedirs(folder, exist_ok=True)
    saves = []

    def save_shown(*_):
        saves.append(cmds.liveUnrealViewport(debugSaveFrame=folder))

    cmds.liveUnrealViewport(debugSaveFrame=folder)  # arms the frame copy
    callback = om.MDGMessage.addTimeChangeCallback(save_shown)
    try:
        seconds = playblast(panel, os.path.join(folder, "blast"), frames)
    finally:
        om.MMessage.removeCallback(callback)
    save_shown()
    return seconds, saves

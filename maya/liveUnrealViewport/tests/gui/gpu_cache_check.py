"""Check: a Maya GPU cache shows in UE, at Maya's time, where Maya puts it.

Two boxes of 20 x 40 x 60 cm rise from y = 0 at frame 1 to y = 90 at frame
10 (24 fps): on the left a polygon cube keyed in Maya (x = -100), on the
right a gpuCache of the same motion (ue/LiveUnrealViewportHost/TestData/
luv_box.abc, x = +100). UE's image of each frame must show both boxes at
the same height.

Started by tools/run-e2e-check.ps1 -Script gpu_cache_check.py -Level /Game/LuvTests/L_MeshTest.
Score with: python maya/liveUnrealViewport/tests/gui/analyze_gpu_cache.py <output folder>
Saves UE's color and linear depth (ue/ue_NNNN.png, .pfm) of frames 1, 5 and 10.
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
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
FIXTURE = os.path.normpath(os.path.join(HERE, "..", "..", "..", "..", "ue", "LiveUnrealViewportHost", "TestData",
                                        "luv_box.abc")).replace("\\", "/")
FRAMES = (1, 5, 10)


def build_scene():
    cmds.file(new=True, force=True)
    cmds.currentUnit(time="film")
    cmds.playbackOptions(minTime=1, maxTime=10)
    cube = cmds.polyCube(name="mayaBox", width=20, height=40, depth=60, constructionHistory=False)[0]
    cmds.setAttr(cube + ".translateX", -100)
    for frame, y in ((1, 0), (10, 90)):
        cmds.setKeyframe(cube, attribute="translateY", time=frame, value=y, inTangentType="linear",
                         outTangentType="linear")
    cmds.loadPlugin("gpuCache", quiet=True)
    transform = cmds.createNode("transform", name="cacheBox")
    shape = cmds.createNode("gpuCache", name="cacheBoxShape", parent=transform)
    cmds.setAttr(shape + ".cacheFileName", FIXTURE, type="string")
    _, camera = cmds.camera(focalLength=35.0, name="luvCacheCam")
    cmds.viewPlace(camera, eye=(0, 50, 600), lookAt=(0, 50, 0))
    cmds.setAttr(camera + ".nearClipPlane", 1.0)
    cmds.setAttr(camera + ".farClipPlane", 100000.0)
    cmds.setAttr(camera + ".filmFit", 1)  # horizontal
    cmds.displayPref(displayGradient=False)
    cmds.displayRGBColor("background", 0, 0, 0)
    cmds.select(clear=True)
    return camera


class Check(object):
    """Driven by a Qt timer, so Maya's event loop runs between draws."""

    def __init__(self):
        self.result = {"ok": False, "fixture": FIXTURE, "frames": {}, "warnings": []}
        self.timer = QtCore.QTimer()
        self.timer.setInterval(50)
        self.timer.timeout.connect(self.tick)
        self.index = 0
        self.folder = os.path.join(OUT, "ue")
        os.makedirs(self.folder, exist_ok=True)

    def start(self):
        try:
            cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
            camera = build_scene()
            cmds.currentTime(FRAMES[0])
            connect()
            _, self.panel = make_panel(camera, "gpu cache")
            cmds.modelEditor(self.panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
            cmds.liveUnrealViewport(debugSaveFrame=self.folder)  # arms the copy of the frames shown next
            self.phase_start = time.time()
            self.timer.start()
        except Exception:
            self.result["error"] = traceback.format_exc()
            self.finish()

    def tick(self):
        try:
            cmds.refresh(currentView=True, force=True)
            # The first frame waits for the level and shaders.
            if time.time() - self.phase_start < (10.0 if self.index == 0 else 3.0):
                return
            frame = FRAMES[self.index]
            reply = cmds.liveUnrealViewport(debugSaveFrame=self.folder)
            self.result["frames"][str(frame)] = {"saved": reply,
                                                 "maya_box_y": cmds.getAttr("mayaBox.translateY")}
            self.index += 1
            if self.index == len(FRAMES):
                self.timer.stop()
                self.result["ok"] = True
                self.finish()
                return
            cmds.currentTime(FRAMES[self.index])
            self.phase_start = time.time()
        except Exception:
            self.timer.stop()
            self.result["error"] = traceback.format_exc()
            self.finish()

    def finish(self):
        try:
            self.result["status"] = cmds.liveUnrealViewport(status=True, verbose=True)
        except Exception:
            pass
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

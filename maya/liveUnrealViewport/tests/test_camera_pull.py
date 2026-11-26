"""Pulling UE's camera into Maya, Maya standalone against fake-ue.

`liveUnrealViewport -pullCamera <camera>` queues Command(PullUeCamera);
fake-ue --ue-camera answers with a UeCamera event (camera world matrix in
Maya's convention and the horizontal field of view), and the camera takes
that matrix and the focal length for that field of view.
"""
import math
import os
import subprocess
import unittest
import uuid

import maya.cmds as cmds

from test_materials import commands as all_commands
from test_meshes import FAKE_UE, PLUGIN, through_file, wait_until

PULL_UE_CAMERA = 2
LIST_MATERIALS = 4
FOV_DEGREES = 60.0


def commands(r):
    """Commands of a request, without the material list asked for on connect."""
    return [c for c in all_commands(r) if c[0] != LIST_MATERIALS]


def ue_camera_matrix():
    """A camera turned 30 degrees about Y and 10 about X, at (100, 200, 300)."""
    ry, rx = math.radians(30.0), math.radians(10.0)
    cy, sy, cx, sx = math.cos(ry), math.sin(ry), math.cos(rx), math.sin(rx)
    # rows: x, y, z axes and the origin (Maya row-vector convention), R = Rx * Ry
    x = (cy, 0.0, -sy)
    y = (sy * sx, cx, cy * sx)
    z = (sy * cx, -sx, cy * cx)
    return list(x) + [0.0] + list(y) + [0.0] + list(z) + [0.0] + [100.0, 200.0, 300.0, 1.0]


class CameraPull(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue and self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def start(self, *extra):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"]] + list(extra),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def test_errors(self):
        with self.assertRaises(RuntimeError):  # not connected
            cmds.liveUnrealViewport(pullCamera="persp")
        self.start()
        with self.assertRaises(RuntimeError):  # no active view without a GUI
            cmds.liveUnrealViewport(pullCamera="")
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pullCamera="noSuchCamera")
        cube = cmds.polyCube()[0]
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pullCamera=cube)

    def test_camera_takes_ue_view(self):
        matrix = ue_camera_matrix()
        self.start("--ue-camera", ",".join("%.17g" % v for v in matrix + [FOV_DEGREES]))
        cam, shape = cmds.camera(name="pullCam")
        cmds.move(5, 6, 7, cam)
        self.assertEqual(cmds.liveUnrealViewport(pullCamera=cam), cam)
        sent = [through_file(debugSend=True)]
        self.assertEqual(commands(sent[0]), [(PULL_UE_CAMERA, 0, 0)])

        def landed():
            sent.append(through_file(debugSend=True))
            return abs(cmds.getAttr(cam + ".translateX") - 100.0) < 1e-9
        self.assertTrue(wait_until(landed, 5.0), cmds.xform(cam, q=True, ws=True, m=True))
        self.assertEqual(sum(len(commands(r)) for r in sent), 1)  # the command went out once

        got = cmds.xform(cam, q=True, ws=True, m=True)
        for g, w in zip(got, matrix):
            self.assertAlmostEqual(g, w, places=6)
        film_mm = cmds.getAttr(shape + ".horizontalFilmAperture") * 25.4
        fov = math.degrees(2.0 * math.atan(film_mm * 0.5 / cmds.getAttr(shape + ".focalLength")))
        self.assertAlmostEqual(fov, FOV_DEGREES, places=6)

        # One undo puts the camera back.
        cmds.undo()
        self.assertAlmostEqual(cmds.getAttr(cam + ".translateX"), 5.0, places=6)

    def test_camera_under_a_parent(self):
        matrix = ue_camera_matrix()
        self.start("--ue-camera", ",".join("%.17g" % v for v in matrix + [FOV_DEGREES]))
        cam, _ = cmds.camera(name="childCam")
        group = cmds.group(empty=True, name="rig")
        cmds.parent(cam, group)
        cmds.move(-50, 0, 20, group)
        cmds.rotate(0, 45, 0, group)
        cmds.liveUnrealViewport(pullCamera=cam)
        cam = cmds.ls(cam, long=True)[0]
        self.assertTrue(wait_until(lambda: through_file(debugSend=True) is not None and
                                   abs(cmds.xform(cam, q=True, ws=True, t=True)[0] - 100.0) < 1e-6, 5.0))
        for g, w in zip(cmds.xform(cam, q=True, ws=True, m=True), matrix):
            self.assertAlmostEqual(g, w, places=6)


if __name__ == "__main__":
    unittest.main()

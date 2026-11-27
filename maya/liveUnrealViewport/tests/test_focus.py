"""Focus Camera on Selection (luv_menu.focus_on_selection), Maya standalone."""
import os
import sys
import unittest

import maya.cmds as cmds

from test_meshes import PLUGIN

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
import luv_menu  # noqa: E402


class Focus(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.transform, self.camera = cmds.camera(name="focusCam")
        cmds.setAttr(self.camera + ".depthOfField", True)

    def test_depth_along_the_view_axis(self):
        cmds.viewPlace(self.camera, eye=(0, 0, 1000), lookAt=(0, 0, 0))
        cube = cmds.polyCube(width=50, height=50, depth=50)[0]
        cmds.move(300, 0, 0, cube)  # off to the side: depth stays 1000, not the distance
        self.assertAlmostEqual(luv_menu.focus_on_selection(self.transform, [cube]), 1000.0, places=3)
        self.assertAlmostEqual(cmds.getAttr(self.camera + ".focusDistance"), 1000.0, places=3)

    def test_turned_camera_and_selection(self):
        cmds.viewPlace(self.camera, eye=(400, 100, 0), lookAt=(0, 100, 0))
        cube = cmds.polyCube()[0]
        cmds.move(-100, 100, 0, cube)
        cmds.select(cube)
        self.assertAlmostEqual(luv_menu.focus_on_selection(self.camera), 500.0, places=3)

    def test_behind_or_nothing_keeps_the_focus(self):
        cmds.viewPlace(self.camera, eye=(0, 0, 1000), lookAt=(0, 0, 0))
        cmds.setAttr(self.camera + ".focusDistance", 123.0)
        behind = cmds.polyCube()[0]
        cmds.move(0, 0, 2000, behind)
        self.assertIsNone(luv_menu.focus_on_selection(self.transform, [behind]))
        cmds.select(clear=True)
        self.assertIsNone(luv_menu.focus_on_selection(self.transform))
        self.assertIsNone(luv_menu.focus_on_selection(behind, [behind]))  # not a camera
        self.assertAlmostEqual(cmds.getAttr(self.camera + ".focusDistance"), 123.0, places=3)


if __name__ == "__main__":
    unittest.main()

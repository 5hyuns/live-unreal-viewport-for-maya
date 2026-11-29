"""Live panel model, Maya standalone, no widgets.

luv_panel.LiveModel reads and writes the scene's render options (the
luvSettings node, or the optionVars the plug-in falls back to) and turns the
live view on and off; the window only shows it.
"""
import os
import sys
import unittest

import maya.cmds as cmds

from test_meshes import PLUGIN

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
from luv_panel import SETTINGS, LiveModel  # noqa: E402

OPTION_VARS = ("luvRenderWarmup", "luvEngineWarmup", "luvLightIntensityScale")


class Model(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.saved = {v: cmds.optionVar(query=v) for v in OPTION_VARS if cmds.optionVar(exists=v)}
        for v in OPTION_VARS:
            cmds.optionVar(remove=v)
        self.model = LiveModel()

    def tearDown(self):
        for v in OPTION_VARS:
            cmds.optionVar(remove=v)
        for v, value in self.saved.items():
            if isinstance(value, float):
                cmds.optionVar(floatValue=(v, value))
            else:
                cmds.optionVar(intValue=(v, value))

    def test_defaults_without_node(self):
        m = self.model
        self.assertEqual({n: m.setting(n) for n, _, _, _ in SETTINGS}, {
            "screenPercentage": 100.0, "outputMode": 0, "sendLights": True,
            "lightIntensityScale": 1.0, "renderWarmup": 16, "engineWarmup": 0})
        self.assertEqual(cmds.ls(type="luvSettings"), [])
        self.assertEqual(m.level(), "")

    def test_option_vars_shown_without_node(self):
        cmds.liveUnrealViewport(renderWarmup=4)
        cmds.liveUnrealViewport(lightIntensityScale=2.5)
        self.assertEqual(self.model.setting("renderWarmup"), 4)
        self.assertEqual(self.model.setting("lightIntensityScale"), 2.5)

    def test_first_change_makes_node_with_values_in_use(self):
        cmds.liveUnrealViewport(renderWarmup=4)
        cmds.liveUnrealViewport(engineWarmup=3)
        node = self.model.set_setting("screenPercentage", 50)
        self.assertEqual(cmds.nodeType(node), "luvSettings")
        self.assertEqual(cmds.getAttr(node + ".screenPercentage"), 50.0)
        # The optionVar values the plug-in used until now carry over.
        self.assertEqual(cmds.getAttr(node + ".renderWarmup"), 4)
        self.assertEqual(cmds.getAttr(node + ".engineWarmup"), 3)
        self.assertEqual(cmds.ls(selection=True), [])

    def test_changes_write_the_node(self):
        m = self.model
        m.set_setting("outputMode", 2)
        m.set_setting("sendLights", False)
        m.set_setting("renderWarmup", 8)
        node = cmds.ls(type="luvSettings")[0]
        self.assertEqual(cmds.getAttr(node + ".outputMode"), 2)
        self.assertFalse(cmds.getAttr(node + ".sendLights"))
        self.assertEqual(m.setting("renderWarmup"), 8)
        self.assertEqual(len(cmds.ls(type="luvSettings")), 1)

    def test_node_defaults_match_the_panel(self):
        node = cmds.liveUnrealViewport(settingsNode=True)
        for name, kind, default, option in SETTINGS:
            if option is None:
                self.assertEqual(kind(cmds.getAttr(node + "." + name)), default, name)

    def test_saved_view_options_are_ignored(self):
        # A scene saved when the panel turned UE effects off still sets these
        # attributes; they load without errors and change nothing UE gets.
        node = cmds.liveUnrealViewport(settingsNode=True)
        for name in ("motionBlur", "autoExposure", "bloom", "lensFlares", "vignette", "fog", "ambientOcclusion",
                     "filmGrain", "shutterFromCamera"):
            cmds.setAttr(node + "." + name, not cmds.getAttr(node + "." + name))
            self.assertTrue(cmds.attributeQuery(name, node=node, hidden=True), name)
        cmds.setAttr(node + ".fixedEv100", 12.5)
        cmds.setAttr(node + ".exposureCompensation", -1.5)
        text = cmds.liveUnrealViewport(status=True, verbose=True)
        fields = dict(f.split("=", 1) for f in text.split() if "=" in f)
        for name in ("viewFlags", "fixedEv100", "exposureCompensation", "shutterFromCamera"):
            self.assertNotIn(name, fields)
        self.assertNotIn("motionBlur", [n for n, _, _, _ in SETTINGS])

    def test_not_live_without_connection(self):
        m = self.model
        self.assertFalse(m.connected())
        self.assertFalse(m.is_live())
        self.assertIsNone(m.connected_editor())
        self.assertEqual(m.status_text(), "Not connected")
        self.assertEqual(m.stop(), [])

    def test_start_needs_a_viewport(self):
        with self.assertRaises(RuntimeError):
            self.model.start(None, None)
        with self.assertRaises(RuntimeError):
            self.model.start(None, "noSuchPanel")


if __name__ == "__main__":
    unittest.main()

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
            "lightIntensityScale": 1.0, "renderWarmup": 16, "engineWarmup": 0,
            "motionBlur": True, "autoExposure": True, "exposureCompensation": 0.0, "fixedEv100": 1.0,
            "bloom": True, "lensFlares": True, "vignette": True, "fog": True, "ambientOcclusion": True,
            "filmGrain": True, "shutterFromCamera": False})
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

    def test_view_options_reach_the_request(self):
        def fields():
            text = cmds.liveUnrealViewport(status=True, verbose=True)
            return dict(f.split("=", 1) for f in text.split() if "=" in f)

        m = self.model
        self.assertEqual(fields()["viewFlags"], "0")  # the level's own look
        m.set_setting("motionBlur", False)  # kViewNoMotionBlur
        m.set_setting("autoExposure", False)  # kViewFixedExposure
        m.set_setting("fog", False)  # kViewNoFog
        m.set_setting("fixedEv100", 12.5)
        m.set_setting("exposureCompensation", -1.5)
        f = fields()
        self.assertEqual(int(f["viewFlags"]), 1 | 2 | 32)
        self.assertEqual(float(f["fixedEv100"]), 12.5)
        self.assertEqual(float(f["exposureCompensation"]), -1.5)
        self.assertEqual(f["shutterFromCamera"], "0")  # the level's motion blur amount
        m.set_setting("shutterFromCamera", True)
        self.assertEqual(fields()["shutterFromCamera"], "1")

    def test_reset_view_restores_the_level_look(self):
        m = self.model
        for name in ("motionBlur", "bloom", "autoExposure"):
            m.set_setting(name, False)
        m.set_setting("shutterFromCamera", True)
        m.set_setting("exposureCompensation", 2.0)
        m.set_setting("screenPercentage", 50)
        m.reset_view()
        self.assertTrue(all(m.setting(n) for n in ("motionBlur", "bloom", "autoExposure")))
        self.assertFalse(m.setting("shutterFromCamera"))
        self.assertEqual(m.setting("exposureCompensation"), 0.0)
        self.assertEqual(m.setting("screenPercentage"), 50.0)  # not a view option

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

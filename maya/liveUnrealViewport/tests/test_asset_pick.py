"""UE's asset picker for levels, textures, Engine Actor assets and
materials, Maya
standalone, against fake-ue.

`liveUnrealViewport -pickAsset <kind> -pickCallback <python>` sends
Command(OpenAssetPicker); fake-ue answers every pick with AssetPicked
(--picked-path, followed by "#" and the kind), and the callable gets the path.
"""
import __main__
import os
import subprocess
import sys
import unittest
import uuid

import maya.cmds as cmds
import maya.utils

from test_materials import TEXTURE, red_group
from test_meshes import FAKE_UE, PLUGIN, make_cube, through_file, wait_until

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
import luv_materials  # noqa: E402
import luv_menu  # noqa: E402
import luv_panel  # noqa: E402

CALLBACK = "import __main__; __main__.luv_test_picks.append"


class AssetPick(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        __main__.luv_test_picks = []
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue and self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def start(self, picked):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--picked-path", picked],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def sends_until(self, done):
        def check():
            through_file(debugSend=True)
            maya.utils.processIdleEvents()
            return done()
        return wait_until(check, 5.0)

    def picks_after_sends(self, count):
        def arrived():
            through_file(debugSend=True)
            maya.utils.processIdleEvents()
            return len(__main__.luv_test_picks) >= count
        self.assertTrue(wait_until(arrived, 5.0), __main__.luv_test_picks)
        return __main__.luv_test_picks

    def test_unknown_kind(self):
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pickAsset="mesh", pickCallback=CALLBACK)

    def test_needs_a_connection(self):
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pickAsset="level", pickCallback=CALLBACK)

    def test_each_kind_reaches_its_callback(self):
        self.start("/Game/Maps/L_Set.L_Set")
        first = cmds.liveUnrealViewport(pickAsset="level", pickCallback=CALLBACK)
        second = cmds.liveUnrealViewport(pickAsset="texture", pickCallback=CALLBACK)
        third = cmds.liveUnrealViewport(pickAsset="engineActor", pickCallback=CALLBACK)
        fourth = cmds.liveUnrealViewport(pickAsset="material", pickCallback=CALLBACK)
        self.assertEqual(len({first, second, third, fourth}), 4)
        picks = self.picks_after_sends(4)
        self.assertEqual(sorted(picks), ["/Game/Maps/L_Set.L_Set#engineActor", "/Game/Maps/L_Set.L_Set#level",
                                         "/Game/Maps/L_Set.L_Set#material", "/Game/Maps/L_Set.L_Set#texture"])
        # One answer per pick: more requests call nothing again.
        for _ in range(3):
            through_file(debugSend=True)
        maya.utils.processIdleEvents()
        self.assertEqual(len(__main__.luv_test_picks), 4)

    def test_path_reaches_python_as_it_is(self):
        odd = "/Game/It's \"odd\"\\x.T"
        self.start(odd)
        cmds.liveUnrealViewport(pickAsset="texture", pickCallback=CALLBACK)
        self.assertEqual(self.picks_after_sends(1), [odd + "#texture"])

    def test_live_panel_opens_the_picked_level(self):
        self.start("/Game/Maps/L_Set.L_Set")
        luv_panel.LiveModel().pick_level()
        self.assertTrue(self.sends_until(lambda: luv_panel.LiveModel().level() == "/Game/Maps/L_Set.L_Set#level"),
                        luv_panel.LiveModel().level())

    def test_material_window_sets_the_texture_parameter(self):
        _, shape = make_cube()
        sg = red_group(shape)
        self.start("/Game/T/T_Wood.T_Wood")
        model = luv_materials.MaterialModel()
        model.pick_texture(sg, "Albedo")

        def value():
            return [v for _, n, k, v in model._entries(sg) if n == "Albedo" and k == TEXTURE]
        self.assertTrue(self.sends_until(lambda: value() == ["/Game/T/T_Wood.T_Wood#texture"]), value())

    def test_menu_sets_the_engine_actor_asset(self):
        node = cmds.createNode("luvEngineActor")
        other = cmds.createNode("luvEngineActor")
        self.start("/Game/FX/NS_Fire.NS_Fire")
        cmds.select(node)
        self.assertIsNone(luv_menu.pick_engine_actor_asset([]))
        luv_menu.pick_engine_actor_asset()
        self.assertTrue(self.sends_until(lambda: cmds.getAttr(node + ".assetPath") == "/Game/FX/NS_Fire.NS_Fire#engineActor"),
                        cmds.getAttr(node + ".assetPath"))
        self.assertEqual(cmds.getAttr(other + ".assetPath"), "")

    def test_menu_assigns_the_picked_material_to_the_selection(self):
        box, shape = make_cube()
        other, _ = make_cube()
        self.start("/Game/M/M_Wood.M_Wood")
        cmds.select(clear=True)
        luv_menu.assign_ue_material()  # nothing selected: a warning, no pick
        cmds.select(shape + ".f[0:1]")
        luv_menu.assign_ue_material()
        cmds.select(other)  # the pick goes to what was selected when it was asked for

        def assigned():
            return [sg for sg in cmds.ls(type="shadingEngine")
                    if cmds.attributeQuery("luvUeMaterial", node=sg, exists=True) and
                    cmds.getAttr(sg + ".luvUeMaterial") == "/Game/M/M_Wood.M_Wood#material"]
        self.assertTrue(self.sends_until(lambda: len(assigned()) == 1), assigned())
        self.assertEqual(cmds.sets(assigned()[0], query=True), [box + ".f[0:1]"])
        self.assertEqual(len(__main__.luv_test_picks), 0)


if __name__ == "__main__":
    unittest.main()

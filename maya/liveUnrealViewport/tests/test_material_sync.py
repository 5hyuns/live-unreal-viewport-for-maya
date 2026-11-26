"""Automatic UE materials by name (luv_material_sync), Maya standalone.

fake-ue answers Command(ListMaterials) with its --material-list; the plug-in
asks for the list when it connects and runs the material callback when it
arrives. References are made from a small scene file written by the test.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import uuid

import maya.cmds as cmds

from test_meshes import FAKE_UE, PLUGIN, make_cube, through_file, wait_until
from test_materials import slots

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
import luv_material_match as match  # noqa: E402
import luv_material_sync as sync  # noqa: E402

UE = ["/Game/Chars/Hero/MI_Skin.MI_Skin", "/Game/Chars/Hero/M_Skin.M_Skin", "/Game/Props/M_Chair.M_Chair",
      "/Game/Env/M_Ground.M_Ground"]


def lambert_group(name, members):
    shader = cmds.shadingNode("lambert", asShader=True, name=name.replace("SG", "") + "L")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name)
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets(members, edit=True, forceElement=sg)
    return sg


class AutoMatch(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_empty_groups_get_their_match_and_manual_ones_stay(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        chair = lambert_group("Chair_MAT", make_cube()[0])
        other = lambert_group("lambert9SG", make_cube()[0])
        mine = lambert_group("ground_SG", make_cube()[0])
        cmds.liveUnrealViewport(materialAttrs=mine)
        cmds.setAttr(mine + ".luvUeMaterial", "/Game/Mine/M_Special.M_Special", type="string")

        self.assertEqual(sync.auto_match(UE), 2)
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")
        self.assertEqual(cmds.getAttr(chair + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
        self.assertEqual(sync.state(other), match.NONE)
        self.assertEqual(cmds.getAttr(mine + ".luvUeMaterial"), "/Game/Mine/M_Special.M_Special")
        states = {r["group"]: r["state"] for r in sync.rows(UE)}
        self.assertEqual(states, {skin: match.AMBIGUOUS, chair: match.AUTO, other: match.NONE, mine: match.MANUAL})
        # Nothing new: a second pass changes nothing.
        self.assertEqual(sync.auto_match(UE), 0)

    def test_cleared_group_stays_on_the_default_material(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        sync.auto_match(UE)
        sync.set_manual(skin, "")
        self.assertEqual(sync.auto_match(UE), 0)
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "")
        self.assertEqual(sync.state(skin), match.MANUAL)
        sync.release(skin)
        self.assertEqual(sync.auto_match(UE), 1)

    def test_auto_follows_a_changed_list(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        sync.auto_match(UE)
        sync.auto_match(["/Game/New/M_Skin.M_Skin"])
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/New/M_Skin.M_Skin")
        sync.auto_match([])
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "")

    def test_folder_hint(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        sync.set_folder_hint("", "/Game/Chars/Hero")
        paths = ["/Game/A/MI_Skin.MI_Skin", "/Game/Chars/Hero/M_Skin.M_Skin"]
        sync.auto_match(paths)
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Hero/M_Skin.M_Skin")


class Filters(unittest.TestCase):
    """The Mapping tab's search box and Unmatched only switch."""

    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_search_and_unmatched_only(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        chair = lambert_group("Chair_MAT", make_cube()[0])
        other = lambert_group("lambert9SG", make_cube()[0])
        sync.auto_match(UE)
        table = sync.rows(UE)
        self.assertEqual([r["group"] for r in sync.filter_rows(table, "  CHAIR ")], [chair])
        self.assertEqual([r["group"] for r in sync.filter_rows(table, "mi_skin")], [skin])  # the UE material column
        self.assertEqual([r["group"] for r in sync.filter_rows(table, "lambert9")], [other])
        self.assertEqual(sorted(r["group"] for r in sync.filter_rows(table, unmatched_only=True)), sorted([skin, other]))
        self.assertEqual(sync.filter_rows(table, "chair", unmatched_only=True), [])
        self.assertEqual(len(sync.filter_rows(table)), 3)

    def test_ue_list_search(self):
        self.assertEqual(sync.filter_paths(UE, "SKIN"), UE[:2])
        self.assertEqual(sync.filter_paths(UE, "/props/"), ["/Game/Props/M_Chair.M_Chair"])
        self.assertEqual(sync.filter_paths(UE, ""), UE)


class References(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        lambert_group("skin_SG", make_cube()[0])
        lambert_group("chair_SG", make_cube()[0])
        self.asset = os.path.join(self.folder, "hero.ma")
        cmds.file(rename=self.asset)
        cmds.file(save=True, type="mayaAscii", force=True)
        cmds.file(new=True, force=True)

    def tearDown(self):
        sync.uninstall()
        cmds.file(new=True, force=True)
        shutil.rmtree(self.folder, ignore_errors=True)

    def test_two_namespaces_saved_and_reloaded(self):
        ref_a = cmds.file(self.asset, reference=True, namespace="heroA", returnNewNodes=False)
        cmds.file(self.asset, reference=True, namespace="heroB")
        sync.auto_match(UE)
        for ns in ("heroA", "heroB"):
            self.assertEqual(cmds.getAttr(ns + ":skin_SG.luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")
            self.assertEqual(cmds.getAttr(ns + ":chair_SG.luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
        sync.set_manual("heroA:chair_SG", "/Game/Mine/M_Gold.M_Gold")
        shot = os.path.join(self.folder, "shot.ma")
        cmds.file(rename=shot)
        cmds.file(save=True, type="mayaAscii", force=True)

        cmds.file(shot, open=True, force=True)
        self.assertEqual(cmds.getAttr("heroA:chair_SG.luvUeMaterial"), "/Game/Mine/M_Gold.M_Gold")
        self.assertEqual(sync.state("heroA:chair_SG"), match.MANUAL)
        self.assertEqual(sync.state("heroB:chair_SG"), match.AUTO)

        ref_node = cmds.referenceQuery(ref_a, referenceNode=True)
        cmds.file(unloadReference=ref_node)
        cmds.file(loadReference=ref_node)
        self.assertEqual(cmds.getAttr("heroA:chair_SG.luvUeMaterial"), "/Game/Mine/M_Gold.M_Gold")
        self.assertEqual(cmds.getAttr("heroA:skin_SG.luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")
        # The asset file itself is unchanged.
        with open(self.asset) as f:
            self.assertNotIn("luvUeMaterial", f.read())

    def test_new_reference_is_matched_by_the_scene_callback(self):
        sync.install()
        sync._list_seen[0] = None
        # Without UE the list is empty, so give the callback one to use.
        original = sync.cmds.liveUnrealViewport

        def fake(*args, **kwargs):
            if kwargs.get("ueMaterials"):
                return list(UE)
            return original(*args, **kwargs)

        sync.cmds.liveUnrealViewport = fake
        try:
            cmds.file(self.asset, reference=True, namespace="heroC")
        finally:
            sync.cmds.liveUnrealViewport = original
        self.assertEqual(cmds.getAttr("heroC:skin_SG.luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")


class FromUe(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        cmds.liveUnrealViewport(materialCallback="")
        if self.ue and self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def test_list_arrives_after_connect_and_groups_follow(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        cmds.liveUnrealViewport(materialCallback=sync.CALLBACK)
        sync._list_seen[0] = None
        listed = ",".join(UE + ["/Other/M_Skin.M_Skin"])
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--material-list", listed],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

        # UE's events are handled before a request is written, so the request
        # in which the list arrives already carries the matched slot.
        sent = []

        def arrived():
            sent.append(through_file(debugSend=True))
            return bool(cmds.liveUnrealViewport(ueMaterials=True))

        self.assertTrue(wait_until(arrived, 5.0))
        self.assertEqual(cmds.liveUnrealViewport(ueMaterials=True), UE)  # /Other is outside /Game
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")
        self.assertIn("/Game/Chars/Hero/MI_Skin.MI_Skin", [s[0] for s in slots(sent[-1]).values()])

        cmds.liveUnrealViewport(listUeMaterials="/Game/Props")
        self.assertTrue(wait_until(lambda: (through_file(debugSend=True) and False) or
                                   cmds.liveUnrealViewport(ueMaterials=True) == ["/Game/Props/M_Chair.M_Chair"], 5.0))


if __name__ == "__main__":
    unittest.main()

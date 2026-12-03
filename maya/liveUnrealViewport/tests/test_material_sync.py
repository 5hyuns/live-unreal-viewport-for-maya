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

from test_meshes import FAKE_UE, PLUGIN, make_cube, request, through_file, wait_until
from test_materials import slots
from test_shader_look import enum_index, file_texture, write_png

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
import luv_material_match as match  # noqa: E402
import luv_material_sync as sync  # noqa: E402

UE = ["/Game/Chars/Hero/MI_Skin.MI_Skin", "/Game/Chars/Hero/M_Skin.M_Skin", "/Game/Props/M_Chair.M_Chair",
      "/Game/Env/M_Ground.M_Ground"]


class FakeList(object):
    """Stands in for the list UE sent (-ueMaterials, -ueMaterialsSerial):
    send() is one more list from UE, gone() a new connection without one."""

    def __init__(self, paths=None):
        self.paths, self.serial, self.count = [], 0, 0
        self.original = sync.cmds.liveUnrealViewport
        if paths is not None:
            self.send(paths)

    def send(self, paths):
        self.count += 1  # never repeats, as the plug-in's
        self.paths, self.serial = list(paths), self.count

    def gone(self):
        self.paths, self.serial = [], 0

    def _call(self, *args, **kwargs):
        if kwargs.get("ueMaterials"):
            return list(self.paths)
        if kwargs.get("ueMaterialsSerial"):
            return self.serial
        return self.original(*args, **kwargs)

    def __enter__(self):
        sync._list_seen[0] = 0
        sync.cmds.liveUnrealViewport = self._call
        return self

    def __exit__(self, *_):
        sync.cmds.liveUnrealViewport = self.original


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

    def test_empty_list_from_ue_clears_automatic_groups(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        chair = lambert_group("chair_SG", make_cube()[0])
        sync.set_manual(chair, "/Game/Props/M_Chair.M_Chair")
        with FakeList(UE) as ue:
            sync.on_material_event()
            self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")
            ue.send([])  # every material deleted in UE
            sync.on_material_event()
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "")
        self.assertEqual(cmds.getAttr(chair + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")

    def test_shader_name_first_and_maya_numbers(self):
        def group(sg_name, shader_name):
            shader = cmds.shadingNode("blinn", asShader=True, name=shader_name)
            sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=sg_name)
            cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
            cmds.sets(make_cube()[0], edit=True, forceElement=sg)
            return sg, shader

        paths = ["/Game/Chars/Hero/M_Skin.M_Skin", "/Game/Props/M_Chair.M_Chair", "/Game/Env/M_Ground.M_Ground"]
        by_shader, _ = group("blinn1SG", "M_Skin")             # generic group, named shader
        both, _ = group("ground_SG", "Chair_MAT")               # the shader's name wins
        _, second = group("blinn2SG", "M_Skin")                 # Maya names the copy M_Skin1
        self.assertEqual(second, "M_Skin1")
        numbered = cmds.listConnections(second + ".outColor", type="shadingEngine")[0]
        sync.auto_match(paths)
        self.assertEqual(cmds.getAttr(by_shader + ".luvUeMaterial"), "/Game/Chars/Hero/M_Skin.M_Skin")
        self.assertEqual(cmds.getAttr(both + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
        self.assertEqual(cmds.getAttr(numbered + ".luvUeMaterial"), "/Game/Chars/Hero/M_Skin.M_Skin")
        row = [r for r in sync.rows(paths) if r["group"] == both][0]
        self.assertEqual(row["state"], match.AMBIGUOUS)  # the group's name finds M_Ground too
        self.assertEqual(row["candidates"][-1], "/Game/Env/M_Ground.M_Ground")

    def test_folder_hint(self):
        skin = lambert_group("skin_SG", make_cube()[0])
        sync.set_folder_hint("", "/Game/Chars/Hero")
        paths = ["/Game/A/MI_Skin.MI_Skin", "/Game/Chars/Hero/M_Skin.M_Skin"]
        sync.auto_match(paths)
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Hero/M_Skin.M_Skin")


class FollowsMayaEdits(unittest.TestCase):
    """Groups are matched again when they or their shaders are made, renamed
    or given members in Maya, when a scene is made new, and for every list
    UE sends, also an unchanged one."""

    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        sync.install()

    def tearDown(self):
        sync.uninstall()
        cmds.file(new=True, force=True)

    def test_new_group_and_new_members(self):
        with FakeList(UE):
            chair = lambert_group("Chair_MAT", make_cube()[0])
            self.assertEqual(cmds.getAttr(chair + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
            shader = cmds.shadingNode("lambert", asShader=True, name="Ground_SHD")
            sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="lambert7SG")
            cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
            self.assertFalse(cmds.attributeQuery("luvUeMaterial", node=sg, exists=True))  # no members yet
            cmds.sets(make_cube()[0], edit=True, forceElement=sg)
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Env/M_Ground.M_Ground")

    def test_renamed_shader_and_group(self):
        with FakeList(UE):
            sg = lambert_group("lambert5SG", make_cube()[0])
            shader = sync.shader_of(sg)
            self.assertEqual(sync.state(sg), match.NONE)
            cmds.rename(shader, "M_Chair")
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
            cmds.rename("M_Chair", "plain")
            sg = cmds.rename(sg, "ground_SG")
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Env/M_Ground.M_Ground")

    def test_chosen_groups_stay(self):
        with FakeList(UE):
            sg = lambert_group("lambert5SG", make_cube()[0])
            sync.set_manual(sg, "/Game/Mine/M_Gold.M_Gold")
            cmds.rename(sync.shader_of(sg), "Chair_MAT")
            cmds.sets(make_cube()[0], edit=True, forceElement=sg)
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Mine/M_Gold.M_Gold")

    def test_nothing_changes_before_a_list_of_this_connection(self):
        with FakeList() as ue:
            sg = lambert_group("Chair_MAT", make_cube()[0])
            self.assertFalse(cmds.attributeQuery("luvUeMaterial", node=sg, exists=True))
            ue.send(UE)
            sync.on_material_event()
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")

    def test_same_list_again_matches_groups_changed_meanwhile(self):
        """A reconnect or Refresh brings the same list: groups changed while
        UE was away get their match."""
        with FakeList(UE) as ue:
            sync.on_material_event()
            ue.gone()  # disconnected
            sg = lambert_group("Chair_MAT", make_cube()[0])
            self.assertFalse(cmds.attributeQuery("luvUeMaterial", node=sg, exists=True))
            ue.send(UE)
            sync.on_material_event()
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")

    def test_new_scene_runs_the_match(self):
        with FakeList(UE):
            calls = []
            original = sync.auto_match
            sync.auto_match = lambda *a, **k: calls.append(1) or 0
            try:
                cmds.file(new=True, force=True)
            finally:
                sync.auto_match = original
            self.assertTrue(calls)

    def test_undo_takes_back_the_assignment(self):
        with FakeList(UE):
            cmds.undoInfo(state=True)
            box = make_cube()[0]
            shader = cmds.shadingNode("lambert", asShader=True, name="Chair_MAT")
            sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="lambert3SG")
            cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
            cmds.sets(box, edit=True, forceElement=sg)
            self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
            cmds.undo()
            self.assertFalse(cmds.sets(sg, query=True))
            self.assertTrue(cmds.undoInfo(query=True, stateWithoutFlush=True))


class Paths(unittest.TestCase):
    def test_what_ue_copies_or_drags(self):
        want = "/Game/M/MI_Wood.MI_Wood"
        for text in ("/Script/Engine.MaterialInstanceConstant'/Game/M/MI_Wood.MI_Wood'",
                     "MaterialInstanceConstant'/Game/M/MI_Wood.MI_Wood'",
                     '"/Game/M/MI_Wood.MI_Wood"', "/Game/M/MI_Wood", "  /Game/M/MI_Wood.MI_Wood \n",
                     "\n/Game/M/MI_Wood.MI_Wood\n/Game/M/M_Other.M_Other"):
            self.assertEqual(sync.normalize_path(text), want, text)
        self.assertEqual(sync.normalize_path(""), "")
        self.assertEqual(sync.normalize_path("not a path"), "")

    def test_set_manual_keeps_the_object_path(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        sg = lambert_group("skin_SG", make_cube()[0])
        sync.set_manual(sg, "/Script/Engine.Material'/Game/M/M_Wood.M_Wood'")
        self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/M/M_Wood.M_Wood")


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

    def test_each_reference_is_its_own_slot(self):
        """Copies of one referenced file share node UUIDs; their groups are
        still separate slots, so each can hold its own UE material."""
        cmds.file(self.asset, reference=True, namespace="heroA")
        cmds.file(self.asset, reference=True, namespace="heroB")
        sync.auto_match(UE)
        sync.set_manual("heroA:chair_SG", "/Game/Mine/M_Gold.M_Gold")
        paths = sorted(s[0] for s in slots(request()).values())
        self.assertEqual(paths, sorted(["/Game/Mine/M_Gold.M_Gold", "/Game/Props/M_Chair.M_Chair"] +
                                       ["/Game/Chars/Hero/MI_Skin.MI_Skin"] * 2))

    def test_renamed_namespace_sends_sections_with_the_new_slots(self):
        cmds.file(self.asset, reference=True, namespace="heroA")
        cmds.file(self.asset, reference=True, namespace="heroB")
        sync.auto_match(UE)
        sync.set_manual("heroA:chair_SG", "/Game/Mine/M_Gold.M_Gold")
        request()
        node = cmds.referenceQuery("heroA:chair_SG", referenceNode=True)
        cmds.file(cmds.referenceQuery(node, filename=True), edit=True, namespace="heroX")
        self.assertTrue(cmds.objExists("heroX:chair_SG"))
        r = request()
        sent = slots(r)
        self.assertEqual(len(r.topologies), 2)  # heroX's two meshes, with the new slot ids
        for topology in r.topologies.values():
            for slot_id, _first, _count in topology["sections"]:
                self.assertIn(slot_id, sent)
        self.assertIn("/Game/Mine/M_Gold.M_Gold", [s[0] for s in sent.values()])

    def test_new_reference_is_matched_by_the_scene_callback(self):
        sync.install()
        # Without UE there is no list, so give the callback one to use.
        with FakeList(UE):
            cmds.file(self.asset, reference=True, namespace="heroC")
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
        sync._list_seen[0] = 0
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

    def test_list_ue_sends_again_moves_auto_groups_only(self):
        """Materials made, moved or deleted in UE while connected: UE sends its
        list again unasked; automatic groups follow, chosen ones stay."""
        skin = lambert_group("skin_SG", make_cube()[0])
        rock = lambert_group("rock_SG", make_cube()[0])
        chair = lambert_group("chair_SG", make_cube()[0])
        sync.set_manual(chair, "/Game/Props/M_Chair.M_Chair")
        cmds.liveUnrealViewport(materialCallback=sync.CALLBACK)
        sync._list_seen[0] = 0
        changed = ["/Game/Chars/Moved/MI_Skin.MI_Skin", "/Game/Env/M_Rock.M_Rock"]
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--material-list", ",".join(UE),
                                    "--material-list-change-after", "8", "--material-list-changed", ",".join(changed)],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))
        self.assertTrue(wait_until(lambda: (through_file(debugSend=True) and False) or
                                   cmds.liveUnrealViewport(ueMaterials=True) == UE, 5.0))
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Hero/MI_Skin.MI_Skin")
        self.assertEqual(cmds.getAttr(rock + ".luvUeMaterial") if cmds.attributeQuery(
            "luvUeMaterial", node=rock, exists=True) else "", "")

        self.assertTrue(wait_until(lambda: (through_file(debugSend=True) and False) or
                                   cmds.liveUnrealViewport(ueMaterials=True) == changed, 5.0))
        self.assertEqual(cmds.getAttr(skin + ".luvUeMaterial"), "/Game/Chars/Moved/MI_Skin.MI_Skin")
        self.assertEqual(cmds.getAttr(rock + ".luvUeMaterial"), "/Game/Env/M_Rock.M_Rock")
        self.assertEqual(cmds.getAttr(chair + ".luvUeMaterial"), "/Game/Props/M_Chair.M_Chair")
        self.assertEqual(sync.state(chair), match.MANUAL)


class Priority(unittest.TestCase):
    """What a group shows in UE, first that applies: a material chosen by
    hand, a material matched by name, the Maya file texture, the Maya color.
    Checked in what the plug-in sends and in the Mapping tab's rows."""

    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        fd, self.png = tempfile.mkstemp(suffix=".png")
        os.close(fd)
        write_png(self.png)

    def tearDown(self):
        cmds.file(new=True, force=True)
        os.remove(self.png)

    def sent(self):
        (slot,) = slots(request()).values()
        path, params, color = slot
        return path, sorted(p[0] for p in params), color

    def shows(self, sg):
        (row,) = [r for r in sync.rows(UE) if r["group"] == sg]
        return row["shows"]

    def test_chosen_then_by_name_then_texture(self):
        sg = lambert_group("skin_SG", make_cube()[0])
        shader = sync.shader_of(sg)
        file_texture(self.png, shader + ".color")
        textured = ["BaseColorTexture", "BaseColorTextureSrgb", "BaseColorUV"]

        # No UE list yet: the Maya texture.
        self.assertEqual(self.sent()[:2], ("", textured))
        self.assertEqual(self.shows(sg), sync.SHOWS_TEXTURE)

        # A UE material with the group's name wins over the texture.
        sync.auto_match(UE)
        self.assertEqual(self.sent()[:2], ("/Game/Chars/Hero/MI_Skin.MI_Skin", []))
        self.assertEqual(self.shows(sg), sync.SHOWS_BY_NAME)

        # A material chosen by hand wins over the name, and stays.
        sync.set_manual(sg, "/Game/Props/M_Chair.M_Chair")
        sync.auto_match(UE)
        self.assertEqual(self.sent()[:2], ("/Game/Props/M_Chair.M_Chair", []))
        self.assertEqual(self.shows(sg), sync.SHOWS_CHOSEN)

        # Cleared by hand: no UE material, so the Maya texture again, and
        # the name match does not come back.
        sync.set_manual(sg, "")
        sync.auto_match(UE)
        self.assertEqual(self.sent()[:2], ("", textured))
        self.assertEqual(self.shows(sg), sync.SHOWS_TEXTURE)

        # Back to automatic: the name match again.
        sync.release(sg)
        sync.auto_match(UE)
        self.assertEqual(self.sent()[0], "/Game/Chars/Hero/MI_Skin.MI_Skin")

    def test_colour_without_texture_or_match(self):
        sg = lambert_group("lambert9SG", make_cube()[0])
        cmds.setAttr(sync.shader_of(sg) + ".color", 0.2, 0.4, 0.6, type="double3")
        sync.auto_match(UE)
        path, params, color = self.sent()
        self.assertEqual((path, params), ("", []))
        self.assertEqual([round(c, 3) for c in color], [0.2, 0.4, 0.6, 1.0])
        self.assertEqual(self.shows(sg), sync.SHOWS_COLOR)

        # Another node on the colour: UE's default gray, shown as the colour.
        ramp = cmds.shadingNode("ramp", asTexture=True)
        cmds.connectAttr(ramp + ".outColor", sync.shader_of(sg) + ".color")
        self.assertEqual(self.sent()[2], (0.5, 0.5, 0.5, 1.0))
        self.assertEqual(self.shows(sg), sync.SHOWS_COLOR)

    def test_vertex_colours_named_on_the_default_material_only(self):
        box, shape = make_cube()
        sg = lambert_group("lambert9SG", box)
        cmds.polyColorPerVertex(box, rgb=(0.0, 1.0, 0.0), colorDisplayOption=True)
        cmds.setAttr(shape + ".displayColors", 1)
        cmds.setAttr(shape + ".materialBlend", enum_index(shape, "materialBlend", "Multiply"))
        self.assertEqual(self.shows(sg), sync.SHOWS_COLOR + ", vertex colors (multiply)")
        cmds.setAttr(shape + ".materialBlend", enum_index(shape, "materialBlend", "Overwrite"))
        self.assertEqual(self.shows(sg), sync.SHOWS_COLOR + ", vertex colors (overwrite)")
        cmds.setAttr(shape + ".displayColors", 0)
        self.assertEqual(self.shows(sg), sync.SHOWS_COLOR)

        cmds.setAttr(shape + ".displayColors", 1)
        sync.set_manual(sg, "/Game/Props/M_Chair.M_Chair")
        self.assertEqual(self.shows(sg), sync.SHOWS_CHOSEN)


if __name__ == "__main__":
    unittest.main()

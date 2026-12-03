"""The level list and picks: Maya standalone against fake-ue.

While connected, every full sync asks UE for its level list
(Command ListLevelActors); fake-ue --level-actors answers with a
LevelActorInfo event (pick id 0) per actor, then LevelActorListDone, and
Maya keeps a luvLevelActor node per actor in the |UE_Level group, inside
transforms named after UE's outliner folders. `-pickUeActors` asks which
level actors UE's image shows in a rectangle, as a click in the live view
does; fake-ue answers with the actors --pick-actors names.
"""
import os
import subprocess
import unittest
import uuid

import maya.cmds as cmds

from test_meshes import FAKE_UE, PLUGIN, through_file, wait_until

CHAIR = "0123456789ABCDEF0123456789ABCDEF"
TABLE = "FEDCBA9876543210FEDCBA9876543210"
LAMP = "00112233445566778899AABBCCDDEEFF"
ACTORS = "%s:Chair_3:100:0:-50:Props/Chairs;%s:Table:0:20:300:Props;%s:Lamp:5:5:5" % (CHAIR, TABLE, LAMP)


class LevelList(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue:
            if self.ue.poll() is None:
                self.ue.kill()
            self.ue.communicate()

    def start(self, *extra):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--quiet",
                                    "--level-actors", ACTORS] + list(extra),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def send_until(self, predicate, seconds=5.0):
        return wait_until(lambda: through_file(debugSend=True) is not None and predicate(), seconds)

    def node_of(self, guid):
        for shape in cmds.ls(type="luvLevelActor", long=True) or []:
            if cmds.getAttr(shape + ".actorGuid") == guid:
                return cmds.listRelatives(shape, parent=True, fullPath=True)[0]
        return None

    def listed(self):
        self.start()
        def in_group():
            return [s for s in cmds.ls(type="luvLevelActor", long=True) or [] if s.startswith("|UE_Level|")]
        self.assertTrue(self.send_until(lambda: len(in_group()) == 3), in_group())

    def test_list_follows_the_outliner_folders(self):
        self.listed()
        self.assertEqual(self.node_of(CHAIR), "|UE_Level|Props|Chairs|Chair_3")
        self.assertEqual(self.node_of(TABLE), "|UE_Level|Props|Table")
        self.assertEqual(self.node_of(LAMP), "|UE_Level|Lamp")
        for got, want in zip(cmds.xform(self.node_of(CHAIR), q=True, ws=True, t=True), (100.0, 0.0, -50.0)):
            self.assertAlmostEqual(got, want, places=9)
        shape = cmds.listRelatives(self.node_of(TABLE), shapes=True, fullPath=True)[0]
        self.assertEqual(cmds.getAttr(shape + ".actorLabel"), "Table")
        self.assertEqual(cmds.ls(selection=True), [])  # listing selects nothing
        self.assertFalse(cmds.undoInfo(q=True, undoName=True).startswith("createNode"))

    def test_list_again_makes_no_new_nodes(self):
        self.listed()
        before = sorted(cmds.ls(type="luvLevelActor", long=True))
        cmds.liveUnrealViewport(disconnect=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))
        for _ in range(5):
            through_file(debugSend=True)
        self.assertEqual(sorted(cmds.ls(type="luvLevelActor", long=True)), before)

    def test_rename_in_ue_renames_the_node(self):
        self.start("--level-change", "6:%s:Sofa" % CHAIR)
        self.assertTrue(self.send_until(lambda: self.node_of(CHAIR) == "|UE_Level|Props|Chairs|Sofa"),
                        self.node_of(CHAIR))
        shape = cmds.listRelatives(self.node_of(CHAIR), shapes=True, fullPath=True)[0]
        self.assertEqual(cmds.getAttr(shape + ".actorLabel"), "Sofa")

    def test_deleted_in_ue_removes_the_node(self):
        self.start("--level-change", "6:%s" % TABLE)
        self.assertTrue(self.send_until(lambda: self.node_of(TABLE) is None and self.node_of(CHAIR) is not None))

    def test_new_objects_after_actors_go_are_sent(self):
        # Nodes made after level actor nodes are deleted may take their memory;
        # they must be sent as new objects.
        self.start("--level-change", "6:%s" % TABLE)
        self.assertTrue(self.send_until(lambda: self.node_of(TABLE) is None))
        for i in range(8):
            box = cmds.polyCube(name="afterBox%d" % i)[0]
            shader = cmds.shadingNode("lambert", asShader=True, name="afterMat%d" % i)
            sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="afterMat%dSG" % i)
            cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
            cmds.sets(box, edit=True, forceElement=sg)
            self.assertIsNotNone(through_file(debugSend=True))
        cmds.delete(self.node_of(CHAIR))
        cmds.polySphere(name="afterBall")
        for _ in range(3):
            self.assertIsNotNone(through_file(debugSend=True))
        self.assertIsNotNone(self.node_of(LAMP))

    def test_complete_list_drops_nodes_of_actors_gone(self):
        # Nodes of actors UE no longer has: inside the group they go, outside they stay.
        group = cmds.createNode("transform", name="UE_Level")
        inside = cmds.createNode("luvLevelActor", parent=cmds.createNode("transform", name="Old", parent=group))
        cmds.setAttr(inside + ".actorGuid", "A" * 32, type="string")
        outside = cmds.createNode("luvLevelActor", parent=cmds.createNode("transform", name="Kept"))
        cmds.setAttr(outside + ".actorGuid", "B" * 32, type="string")
        self.listed()
        self.assertIsNone(self.node_of("A" * 32))
        self.assertEqual(self.node_of("B" * 32), "|Kept")

    def test_pick_returns_the_actors_ue_finds(self):
        self.start("--pick-actors", "Table")
        through_file(debugSend=True)
        result = cmds.liveUnrealViewport(pickUeActors="0.4 0.4 0.6 0.6 1")
        self.assertEqual(result[:-1], [TABLE])
        self.assertGreaterEqual(float(result[-1]), 0.0)

    def test_pick_of_nothing(self):
        self.start("--pick-actors", "-")
        through_file(debugSend=True)
        self.assertEqual(len(cmds.liveUnrealViewport(pickUeActors="0 0 1 1 0")), 1)  # only the time

    def test_pick_needs_a_connection_and_five_numbers(self):
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pickUeActors="0 0 1 1 0")
        self.start()
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pickUeActors="0 0 1 1")


if __name__ == "__main__":
    unittest.main()

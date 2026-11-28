"""Level actors: actors of UE's open level moved from Maya, Maya standalone
against fake-ue.

`liveUnrealViewport -importUeActors` queues Command(ImportSelectedActors);
fake-ue --level-actors answers with a LevelActorInfo event per actor and
Maya makes a luvLevelActor node for each. The node's transform moves the
actor (fake-ue prints "level actor GUID at x y z"); when bound, and when
the actor is moved in UE, a LevelActorMoved event places the node.
"""
import os
import subprocess
import unittest
import uuid

import maya.cmds as cmds

from test_meshes import FAKE_UE, PLUGIN, through_file, wait_until

CHAIR = "0123456789ABCDEF0123456789ABCDEF"
TABLE = "FEDCBA9876543210FEDCBA9876543210"
ACTORS = "%s:Chair_3:100:0:-50;%s:Table:0:20:300" % (CHAIR, TABLE)


class LevelActors(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        self.stop()

    def start(self, *extra):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--quiet",
                                    "--level-actors", ACTORS] + list(extra),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def stop(self):
        """Stops fake-ue; the value is the actor moves it printed, (guid, x, y, z)."""
        if not self.ue:
            return []
        if self.ue.poll() is None:
            self.ue.kill()
        out, _ = self.ue.communicate()
        self.ue = None
        moves = []
        for line in out.splitlines():
            if line.startswith("level actor "):
                _l, _a, guid, _at, x, y, z = line.split()
                moves.append((guid, float(x), float(y), float(z)))
        return moves

    def send_until(self, predicate, seconds=5.0):
        return wait_until(lambda: through_file(debugSend=True) is not None and predicate(), seconds)

    def proxies(self):
        return sorted(cmds.ls(type="luvLevelActor", long=True) or [])

    def transform_of(self, guid):
        for shape in self.proxies():
            if cmds.getAttr(shape + ".actorGuid") == guid:
                return cmds.listRelatives(shape, parent=True, fullPath=True)[0]
        return None

    def imported(self):
        self.assertTrue(cmds.liveUnrealViewport(importUeActors=True) > 0)
        self.assertTrue(self.send_until(lambda: len(self.proxies()) == 2), self.proxies())
        chair = self.transform_of(CHAIR)
        self.assertTrue(self.send_until(lambda: abs(cmds.xform(chair, q=True, ws=True, t=True)[0] - 100.0) < 1e-9))
        return chair

    def test_not_connected(self):
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(importUeActors=True)

    def test_import_makes_selected_proxies(self):
        self.start()
        chair = self.imported()
        table = self.transform_of(TABLE)
        shape = cmds.listRelatives(chair, shapes=True, fullPath=True)[0]
        self.assertEqual(cmds.getAttr(shape + ".actorLabel"), "Chair_3")
        self.assertEqual(cmds.getAttr(shape + ".actorPath"), "/Game/Fake/L_Fake.L_Fake:PersistentLevel.Chair_3")
        self.assertEqual(cmds.getAttr(shape + ".boundsMin")[0], (-50.0, -50.0, -50.0))
        self.assertEqual(cmds.getAttr(shape + ".boundsMax")[0], (50.0, 50.0, 50.0))
        for got, want in zip(cmds.xform(chair, q=True, ws=True, t=True), (100.0, 0.0, -50.0)):
            self.assertAlmostEqual(got, want, places=9)
        for got, want in zip(cmds.xform(table, q=True, ws=True, t=True), (0.0, 20.0, 300.0)):
            self.assertAlmostEqual(got, want, places=9)
        self.assertEqual(sorted(cmds.ls(selection=True, long=True)), sorted([chair, table]))
        self.assertEqual(cmds.ls(chair)[0], "Chair_3")

        # A second import finds the same actors: no new nodes.
        cmds.liveUnrealViewport(importUeActors=True)
        for _ in range(5):
            through_file(debugSend=True)
        self.assertEqual(len(self.proxies()), 2)

    def test_moving_the_proxy_moves_the_actor(self):
        self.start()
        chair = self.imported()
        cmds.move(10, 20, 30, chair, absolute=True, worldSpace=True)
        through_file(debugSend=True)
        cmds.rotate(0, 90, 0, chair)
        for _ in range(3):
            through_file(debugSend=True)
        moves = [m for m in self.stop() if m[0] == CHAIR]
        self.assertTrue(moves, "no move reached fake-ue")
        self.assertEqual(moves[-1][1:], (10.0, 20.0, 30.0))

    def test_proxy_in_a_moved_group(self):
        self.start()
        chair = self.imported()
        group = cmds.group(empty=True, name="set")
        chair = cmds.parent(chair, group)[0]
        cmds.move(0, 0, 500, group)
        for _ in range(3):
            through_file(debugSend=True)
        self.assertEqual([m for m in self.stop() if m[0] == CHAIR][-1][1:], (100.0, 0.0, 450.0))

    def test_level_place_wins_when_bound(self):
        # A saved scene's node, away from the actor: binding brings it to the actor.
        node = cmds.createNode("transform", name="savedChair")
        shape = cmds.createNode("luvLevelActor", parent=node)
        cmds.setAttr(shape + ".actorGuid", CHAIR, type="string")
        cmds.move(-999, 0, 0, node)
        self.start()
        self.assertTrue(self.send_until(lambda: abs(cmds.getAttr(node + ".translateX") - 100.0) < 1e-9))
        for _ in range(3):
            through_file(debugSend=True)
        moves = [m for m in self.stop() if m[0] == CHAIR]
        self.assertNotIn(-999.0, [m[1] for m in moves])  # the level actor never went to the old place

    def test_moved_in_ue_follows_outside_undo(self):
        self.start("--move-level-actor", "12:%s:7:8:9" % CHAIR)
        chair = self.imported()
        cmds.move(1, 2, 3, chair, absolute=True, worldSpace=True)  # an undoable Maya edit
        self.assertTrue(self.send_until(lambda: cmds.xform(chair, q=True, ws=True, t=True) == [7.0, 8.0, 9.0], 10.0),
                        cmds.xform(chair, q=True, ws=True, t=True))
        cmds.undo()  # takes back Maya's own move, not UE's
        self.assertEqual(cmds.xform(chair, q=True, ws=True, t=True), [100.0, 0.0, -50.0])

    def test_keyed_proxy_is_not_moved_either_way(self):
        self.start("--move-level-actor", "14:%s:7:8:9" % CHAIR)
        chair = self.imported()
        cmds.setKeyframe(chair, attribute="translateX", time=1, value=100.0)
        cmds.setKeyframe(chair, attribute="translateX", time=10, value=200.0)
        cmds.currentTime(5)
        for _ in range(20):
            through_file(debugSend=True)
        # UE's move does not touch the keyed node, and the keyed node does not move the actor.
        self.assertNotEqual(cmds.xform(chair, q=True, ws=True, t=True)[1], 8.0)
        moves = [m for m in self.stop() if m[0] == CHAIR]
        self.assertFalse(any(m[1] > 100.0 for m in moves), moves)

    def test_guid_set_while_connected_binds(self):
        # A node without a GUID sends nothing; setting one later binds it.
        node = cmds.createNode("transform", name="laterChair")
        shape = cmds.createNode("luvLevelActor", parent=node)
        cmds.move(-999, 0, 0, node)
        self.start()
        for _ in range(3):
            through_file(debugSend=True)
        self.assertEqual(cmds.getAttr(node + ".translateX"), -999.0)
        cmds.setAttr(shape + ".actorGuid", CHAIR, type="string")
        self.assertTrue(self.send_until(lambda: abs(cmds.getAttr(node + ".translateX") - 100.0) < 1e-9))

    def test_deleting_the_proxy_unbinds(self):
        self.start()
        chair = self.imported()
        cmds.delete(chair)
        for _ in range(3):
            through_file(debugSend=True)
        self.assertEqual(len(self.proxies()), 1)


if __name__ == "__main__":
    unittest.main()

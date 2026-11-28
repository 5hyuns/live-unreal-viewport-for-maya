"""Saving Maya's scene saves, in UE, the level actors Maya moved; Maya
standalone against fake-ue.

After a save of the scene file the next request carries
Command(SaveLevelActors); fake-ue answers with LevelActorsSaved (one package
per actor moved from Maya since its last save, or every one failed with
--save-fails) and prints "save N saved M failed K". A save UE did not
answer is asked for again on the next connection.
"""
import os
import shutil
import subprocess
import tempfile
import unittest
import uuid

import maya.cmds as cmds

from test_meshes import FAKE_UE, PLUGIN, through_file, wait_until
from test_level_actors import ACTORS, CHAIR


def save_pending():
    words = dict(w.split("=", 1) for w in cmds.liveUnrealViewport(status=True, verbose=True).split() if "=" in w)
    return words["levelSavePending"] == "1"


class LevelSave(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.folder = tempfile.mkdtemp()
        self.ue = None
        self.was_on = cmds.liveUnrealViewport(saveLevelWithScene=True)

    def tearDown(self):
        cmds.liveUnrealViewport(saveLevelWithScene=self.was_on)
        cmds.liveUnrealViewport(disconnect=True)
        self.stop()
        cmds.file(new=True, force=True)
        shutil.rmtree(self.folder, ignore_errors=True)

    def start(self, *extra):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--quiet",
                                    "--level-actors", ACTORS] + list(extra),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def stop(self):
        """Stops fake-ue; the value is its save lines, (saved, failed)."""
        if not self.ue:
            return []
        if self.ue.poll() is None:
            self.ue.kill()
        out, _ = self.ue.communicate()
        self.ue = None
        saves = []
        for line in out.splitlines():
            if line.startswith("save "):
                _s, save_id, _a, saved, _b, failed = line.split()
                saves.append((int(saved), int(failed)))
        return saves

    def send_until(self, predicate, seconds=5.0):
        return wait_until(lambda: through_file(debugSend=True) is not None and predicate(), seconds)

    def moved_chair(self):
        """Imports the actors and moves the chair from Maya."""
        self.assertTrue(cmds.liveUnrealViewport(importUeActors=True) > 0)
        self.assertTrue(self.send_until(lambda: len(cmds.ls(type="luvLevelActor")) == 2))
        chair = [cmds.listRelatives(s, parent=True, fullPath=True)[0] for s in cmds.ls(type="luvLevelActor", long=True)
                 if cmds.getAttr(s + ".actorGuid") == CHAIR][0]
        self.assertTrue(self.send_until(lambda: abs(cmds.xform(chair, q=True, ws=True, t=True)[0] - 100.0) < 1e-9))
        cmds.move(10, 20, 30, chair, absolute=True, worldSpace=True)
        for _ in range(3):
            through_file(debugSend=True)
        return chair

    def save_scene(self, name="shot.ma"):
        cmds.file(rename=os.path.join(self.folder, name))
        cmds.file(save=True, type="mayaAscii")

    def test_scene_save_saves_the_moved_actors(self):
        self.start()
        self.moved_chair()
        self.assertFalse(save_pending())
        self.save_scene()
        self.assertTrue(save_pending())
        self.assertTrue(self.send_until(lambda: not save_pending()), "UE's answer did not arrive")
        # Saving again with nothing moved since: asked, nothing saved.
        self.save_scene("shot_v2.ma")
        self.assertTrue(self.send_until(lambda: not save_pending()))
        self.assertEqual(self.stop(), [(1, 0), (0, 0)])

    def test_option_off_asks_nothing(self):
        self.start()
        self.moved_chair()
        self.assertFalse(cmds.liveUnrealViewport(saveLevelWithScene=False))
        self.save_scene()
        self.assertFalse(save_pending())
        for _ in range(3):
            through_file(debugSend=True)
        self.assertEqual(self.stop(), [])

    def test_scene_without_level_actors_asks_nothing(self):
        self.start()
        cmds.polyCube()
        self.save_scene()
        self.assertFalse(save_pending())
        for _ in range(3):
            through_file(debugSend=True)
        self.assertEqual(self.stop(), [])

    def test_failed_save_is_answered(self):
        self.start("--save-fails")
        self.moved_chair()
        self.save_scene()
        self.assertTrue(self.send_until(lambda: not save_pending()))
        self.assertEqual(self.stop(), [(0, 1)])

    def test_save_while_disconnected_is_asked_on_the_next_connection(self):
        self.start()
        self.moved_chair()
        cmds.liveUnrealViewport(disconnect=True)
        self.save_scene()  # Maya's save goes on
        self.assertTrue(os.path.exists(os.path.join(self.folder, "shot.ma")))
        self.assertTrue(save_pending())
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))
        self.assertTrue(self.send_until(lambda: not save_pending()), "the save was not asked for again")
        self.assertEqual(self.stop(), [(1, 0)])


if __name__ == "__main__":
    unittest.main()

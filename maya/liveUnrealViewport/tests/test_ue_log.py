"""UE's Log events reach Maya's Script Editor, standalone against fake-ue.

fake-ue answers a Light it was not told to expect (--expect-lights) with an
error Log event; Maya shows it and keeps it for -debugUeLog.
"""
import os
import subprocess
import unittest
import uuid

import maya.cmds as cmds

from test_meshes import FAKE_UE, PLUGIN, through_file, wait_until


class UeLog(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--quiet",
                                    "--expect-lights", "999=point;1,1,1;1"],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def test_error_log_is_shown_and_kept(self):
        cmds.pointLight()
        cmds.liveUnrealViewport(fullSync=True)

        def logged():
            through_file(debugSend=True)
            return any(line.startswith("error: ") and "unexpected" in line
                       for line in cmds.liveUnrealViewport(debugUeLog=True) or [])
        self.assertTrue(wait_until(logged, 5.0), cmds.liveUnrealViewport(debugUeLog=True))


if __name__ == "__main__":
    unittest.main()

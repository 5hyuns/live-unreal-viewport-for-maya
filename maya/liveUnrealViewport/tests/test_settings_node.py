"""luvSettings node and -loadLevel, Maya standalone.

Reads the request that `liveUnrealViewport -debugRequest <path>` writes.
Layouts: shared/protocol/LuvProtocol.h.
"""
import os
import struct
import tempfile
import unittest

import maya.cmds as cmds

PLUGIN = os.environ["LUV_PLUGIN_PATH"]

REQUEST_MAGIC = 0x5156554C  # 'LUVQ'
LIGHT, COMMAND = 0x40, 0x60
LOAD_LEVEL = 1


def request():
    """(flags, [(command, target, argument)], light count) of the next request."""
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
        with open(path, "rb") as f:
            data = f.read()
    finally:
        os.remove(path)
    magic, total, _seq, flags, count, off = struct.unpack_from("<IIQIII", data, 0)
    assert magic == REQUEST_MAGIC, hex(magic)
    commands, lights = [], 0
    for _ in range(count):
        rtype, _rflags, size = struct.unpack_from("<HHI", data, off)
        if rtype == COMMAND:
            command, _pad, target, a_off, a_len = struct.unpack_from("<IIQII", data, off + 8)
            commands.append((command, target, data[a_off:a_off + a_len].decode("utf-8")))
        elif rtype == LIGHT:
            lights += 1
        off += size
    assert off == total, (off, total)
    return flags, commands, lights


def verbose():
    return dict(f.split("=", 1) for f in cmds.liveUnrealViewport(status=True, verbose=True).split() if "=" in f)


class SettingsNode(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.saved = (cmds.liveUnrealViewport(renderWarmup=16, engineWarmup=0), cmds.liveUnrealViewport(lightIntensityScale=1.0))

    def tearDown(self):
        cmds.file(new=True, force=True)
        cmds.liveUnrealViewport(renderWarmup=16, engineWarmup=0)
        cmds.liveUnrealViewport(lightIntensityScale=1.0)

    def test_created_on_demand_with_defaults(self):
        self.assertEqual(cmds.ls(type="luvSettings"), [])
        node = cmds.liveUnrealViewport(settingsNode=True)
        self.assertEqual(cmds.ls(type="luvSettings"), [node])
        self.assertEqual(cmds.liveUnrealViewport(settingsNode=True), node)  # one per scene
        self.assertEqual(cmds.getAttr(node + ".levelPath"), "")
        self.assertAlmostEqual(cmds.getAttr(node + ".screenPercentage"), 100.0)
        self.assertEqual(cmds.getAttr(node + ".renderWarmup"), 16)
        self.assertEqual(cmds.getAttr(node + ".engineWarmup"), 0)
        self.assertTrue(cmds.getAttr(node + ".sendLights"))
        self.assertAlmostEqual(cmds.getAttr(node + ".lightIntensityScale"), 1.0)
        self.assertEqual(cmds.getAttr(node + ".outputMode"), 0)

    def test_node_values_win_and_flags_write_the_node(self):
        cmds.liveUnrealViewport(renderWarmup=7)  # optionVar, no node yet
        self.assertEqual(verbose()["renderWarmup"], "7")
        node = cmds.liveUnrealViewport(settingsNode=True)
        cmds.setAttr(node + ".renderWarmup", 30)
        cmds.setAttr(node + ".screenPercentage", 50.0)
        cmds.setAttr(node + ".outputMode", 1)
        v = verbose()
        self.assertEqual(v["renderWarmup"], "30")
        self.assertEqual(v["screenPercentage"], "50")
        self.assertEqual(v["outputMode"], "1")
        cmds.liveUnrealViewport(engineWarmup=4)
        self.assertEqual(cmds.getAttr(node + ".engineWarmup"), 4)
        cmds.liveUnrealViewport(lightIntensityScale=2.5)
        self.assertAlmostEqual(cmds.getAttr(node + ".lightIntensityScale"), 2.5)

    def test_values_travel_with_the_scene(self):
        node = cmds.liveUnrealViewport(settingsNode=True)
        cmds.setAttr(node + ".levelPath", "/Game/Maps/Stage", type="string")
        cmds.setAttr(node + ".renderWarmup", 24)
        path = os.path.join(tempfile.mkdtemp(), "luv_settings.ma")
        cmds.file(rename=path)
        cmds.file(save=True, type="mayaAscii", force=True)
        cmds.file(new=True, force=True)
        self.assertEqual(verbose()["renderWarmup"], "16")  # back to the optionVar
        cmds.file(path, open=True, force=True)
        self.assertEqual(verbose()["renderWarmup"], "24")
        self.assertEqual(verbose()["level"], "/Game/Maps/Stage")
        os.remove(path)

    def test_load_level_stores_and_sends_once_then_full_sync(self):
        request()
        cmds.liveUnrealViewport(loadLevel="/Game/LuvTests/L_MeshTest")
        node = cmds.ls(type="luvSettings")[0]
        self.assertEqual(cmds.getAttr(node + ".levelPath"), "/Game/LuvTests/L_MeshTest")
        _, commands, _ = request()
        self.assertEqual(commands, [(LOAD_LEVEL, 0, "/Game/LuvTests/L_MeshTest")])
        flags, commands, _ = request()
        self.assertEqual(commands, [])
        self.assertTrue(flags & 1, "the request after a level load is a full sync")

    def test_full_sync_sends_the_stored_level(self):
        node = cmds.liveUnrealViewport(settingsNode=True)
        cmds.setAttr(node + ".levelPath", "/Game/Maps/Stage", type="string")
        cmds.liveUnrealViewport(fullSync=True)
        flags, commands, _ = request()
        self.assertTrue(flags & 1)
        self.assertEqual(commands, [(LOAD_LEVEL, 0, "/Game/Maps/Stage")])

    def test_send_lights_off_removes_lights(self):
        cmds.pointLight(name="bulb")
        self.assertEqual(request()[2], 1)
        node = cmds.liveUnrealViewport(settingsNode=True)
        cmds.setAttr(node + ".sendLights", False)
        request()
        cmds.setAttr("bulbShape.intensity", 3.0)
        self.assertEqual(request()[2], 0)
        cmds.setAttr(node + ".sendLights", True)
        self.assertEqual(request()[2], 1)


if __name__ == "__main__":
    unittest.main()

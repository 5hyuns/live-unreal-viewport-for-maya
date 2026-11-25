"""liveUnrealViewport -bake <shape> -> Command(BakeToStaticMesh), Maya standalone.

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
NODE_UPSERT, COMMAND = 0x10, 0x60
BAKE_TO_STATIC_MESH = 0


def request():
    """(name -> node id, [(command, target id)]) of the next request."""
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
        with open(path, "rb") as f:
            data = f.read()
    finally:
        os.remove(path)
    magic, total, _seq, _flags, count, off = struct.unpack_from("<IIQIII", data, 0)
    assert magic == REQUEST_MAGIC, hex(magic)
    ids, commands = {}, []
    for _ in range(count):
        rtype, _rflags, size = struct.unpack_from("<HHI", data, off)
        if rtype == NODE_UPSERT:
            node_id, _parent, _kind, _nflags, name_off, name_len = struct.unpack_from("<QQIIII", data, off + 8)
            ids[data[name_off:name_off + name_len].decode("utf-8")] = node_id
        elif rtype == COMMAND:
            command, _pad, target = struct.unpack_from("<IIQ", data, off + 8)
            commands.append((command, target))
        off += size
    assert off == total, (off, total)
    return ids, commands


class BakeCommand(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_bake_queues_one_command_for_the_shape(self):
        cmds.polyCube(name="box")
        ids, _ = request()
        result = cmds.liveUnrealViewport(bake="boxShape")
        self.assertEqual(int(result), ids["boxShape"])
        _, commands = request()
        self.assertEqual(commands, [(BAKE_TO_STATIC_MESH, ids["boxShape"])])
        self.assertEqual(request()[1], [])  # sent once

    def test_bake_by_transform_name_uses_its_mesh(self):
        cmds.polyCube(name="box")
        ids, _ = request()
        self.assertEqual(int(cmds.liveUnrealViewport(bake="box")), ids["boxShape"])

    def test_bake_of_something_not_streamed_fails(self):
        cmds.spaceLocator(name="loc")
        cmds.polyCube(name="kept")
        cmds.addAttr("keptShape", longName="luvMayaOnly", attributeType="bool", defaultValue=True)
        for name in ("loc", "keptShape", "nothingHere"):
            with self.assertRaises(RuntimeError, msg=name):
                cmds.liveUnrealViewport(bake=name)
        self.assertEqual(request()[1], [])


if __name__ == "__main__":
    unittest.main()

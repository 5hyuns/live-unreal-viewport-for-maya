"""luvCollision on mesh shapes -> NodeUpsert collision flag, Maya standalone.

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
NODE_UPSERT = 0x10
NODE_COLLISION = 1


def upsert_flags():
    """node name -> flags of every NodeUpsert in the next request."""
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
    out = {}
    for _ in range(count):
        rtype, _rflags, size = struct.unpack_from("<HHI", data, off)
        if rtype == NODE_UPSERT:
            _id, _parent, _kind, flags, name_off, name_len = struct.unpack_from("<QQIIII", data, off + 8)
            out[data[name_off:name_off + name_len].decode("utf-8")] = flags
        off += size
    assert off == total, (off, total)
    return out


class CollisionFlag(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_flag_follows_the_attribute(self):
        ground = cmds.polyPlane(name="ground")[0]
        cmds.polyCube(name="box")
        shape = cmds.listRelatives(ground, shapes=True, fullPath=True)[0]
        cmds.addAttr(shape, longName="luvCollision", attributeType="bool", defaultValue=True)
        first = upsert_flags()
        self.assertEqual(first["groundShape"], NODE_COLLISION)
        self.assertEqual(first["boxShape"], 0)  # no attribute: no collision
        self.assertEqual(first["ground"], 0)    # transforms carry none

        self.assertEqual(upsert_flags(), {})    # nothing changed
        cmds.setAttr(shape + ".luvCollision", False)
        self.assertEqual(upsert_flags(), {"groundShape": 0})
        cmds.setAttr(shape + ".luvCollision", True)
        self.assertEqual(upsert_flags(), {"groundShape": NODE_COLLISION})


if __name__ == "__main__":
    unittest.main()

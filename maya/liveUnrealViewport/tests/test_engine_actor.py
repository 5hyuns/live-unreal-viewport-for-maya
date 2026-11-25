"""luvEngineActor nodes and EngineActor records, Maya standalone.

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
NODE_UPSERT, NODE_REMOVE, ENGINE_ACTOR = 0x10, 0x11, 0x50
KIND_ENGINE_ACTOR = 4
PARAM_SCALAR, PARAM_VECTOR, PARAM_TEXTURE, PARAM_SWITCH = 0, 1, 2, 3


class Request:
    def __init__(self, data):
        magic, total, _seq, self.flags, count, first = struct.unpack_from("<IIQIII", data, 0)
        assert magic == REQUEST_MAGIC, hex(magic)
        self.names = {}    # id -> node name
        self.kinds = {}    # id -> node kind
        self.upserts = []
        self.removed = []
        self.actors = {}   # id -> {"path": str, "props": {name: (kind, value, text)}}
        off = first
        for _ in range(count):
            rtype, _flags, size = struct.unpack_from("<HHI", data, off)
            body = off + 8
            if rtype == NODE_UPSERT:
                node_id, _parent, kind, _pad, name_off, name_len = struct.unpack_from("<QQIIII", data, body)
                self.names[node_id] = data[name_off:name_off + name_len].decode("utf-8")
                self.kinds[node_id] = kind
                self.upserts.append(node_id)
            elif rtype == NODE_REMOVE:
                self.removed.append(struct.unpack_from("<Q", data, body)[0])
            elif rtype == ENGINE_ACTOR:
                assert size >= 32, size
                node_id, p_off, p_len, a_off, a_count = struct.unpack_from("<QIIII", data, body)
                props = {}
                for i in range(a_count):
                    p = a_off + 40 * i
                    assert off < p and p + 40 <= off + size
                    n_off, n_len, kind, _pad = struct.unpack_from("<IIII", data, p)
                    value = struct.unpack_from("<4f", data, p + 16)
                    t_off, t_len = struct.unpack_from("<II", data, p + 32)
                    props[data[n_off:n_off + n_len].decode("utf-8")] = (
                        kind, value, data[t_off:t_off + t_len].decode("utf-8"))
                assert off < p_off and p_off + p_len <= off + size
                self.actors[node_id] = {"path": data[p_off:p_off + p_len].decode("utf-8"), "props": props}
            off += size
        assert off == total, (off, total)

    def id_of(self, name):
        ids = [i for i, n in self.names.items() if n == name]
        assert len(ids) == 1, (name, self.names)
        return ids[0]


def request():
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
        with open(path, "rb") as f:
            return Request(f.read())
    finally:
        os.remove(path)


def make_actor(name="actor", asset="/Game/Props/SM_Chair.SM_Chair"):
    shape = cmds.createNode("luvEngineActor", name=name + "Shape")
    transform = cmds.listRelatives(shape, parent=True, fullPath=True)[0]
    cmds.setAttr(shape + ".assetPath", asset, type="string")
    return transform, shape


class EngineActorRecords(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_node_has_its_attributes(self):
        _, shape = make_actor()
        self.assertEqual(cmds.nodeType(shape), "luvEngineActor")
        self.assertEqual(cmds.getAttr(shape + ".assetPath"), "/Game/Props/SM_Chair.SM_Chair")
        for child in ("luvName", "luvKind", "luvScalar", "luvVector", "luvTexture", "luvSwitch"):
            self.assertTrue(cmds.attributeQuery(child, node=shape, exists=True), child)

    def test_record_carries_path_and_props(self):
        _, shape = make_actor()
        cmds.setAttr(shape + ".props[0].luvName", "Speed", type="string")
        cmds.setAttr(shape + ".props[0].luvKind", PARAM_SCALAR)
        cmds.setAttr(shape + ".props[0].luvScalar", 2.5)
        cmds.setAttr(shape + ".props[3].luvName", "Tint", type="string")
        cmds.setAttr(shape + ".props[3].luvKind", PARAM_VECTOR)
        cmds.setAttr(shape + ".props[3].luvVector", 0.25, 0.5, 0.75, 1.0, type="double4")
        cmds.setAttr(shape + ".props[4].luvKind", PARAM_SWITCH)  # no name: skipped

        r = request()
        actor_id = r.id_of("actorShape")
        self.assertEqual(r.kinds[actor_id], KIND_ENGINE_ACTOR)
        actor = r.actors[actor_id]
        self.assertEqual(actor["path"], "/Game/Props/SM_Chair.SM_Chair")
        self.assertEqual(sorted(actor["props"]), ["Speed", "Tint"])
        self.assertEqual(actor["props"]["Speed"][0], PARAM_SCALAR)
        self.assertAlmostEqual(actor["props"]["Speed"][1][0], 2.5, places=5)
        self.assertEqual(actor["props"]["Tint"][0], PARAM_VECTOR)
        for got, want in zip(actor["props"]["Tint"][1], (0.25, 0.5, 0.75, 1.0)):
            self.assertAlmostEqual(got, want, places=5)

    def test_path_change_resends_only_that_record(self):
        _, shape = make_actor()
        make_actor("other", "/Game/Props/SM_Table.SM_Table")
        first = request()
        actor_id = first.id_of("actorShape")
        self.assertEqual(len(first.actors), 2)
        self.assertEqual(request().actors, {})  # nothing changed

        cmds.setAttr(shape + ".assetPath", "/Game/FX/NS_Smoke.NS_Smoke", type="string")
        r = request()
        self.assertEqual(r.upserts, [])
        self.assertEqual(list(r.actors), [actor_id])
        self.assertEqual(r.actors[actor_id]["path"], "/Game/FX/NS_Smoke.NS_Smoke")

    def test_prop_change_resends(self):
        _, shape = make_actor()
        cmds.setAttr(shape + ".props[0].luvName", "Speed", type="string")
        actor_id = request().id_of("actorShape")
        cmds.setAttr(shape + ".props[0].luvScalar", 4.0)
        r = request()
        self.assertEqual(list(r.actors), [actor_id])
        self.assertAlmostEqual(r.actors[actor_id]["props"]["Speed"][1][0], 4.0, places=5)

    def test_moving_the_transform_sends_no_actor_record(self):
        transform, _ = make_actor()
        request()
        cmds.setAttr(transform + ".translateX", 100.0)
        self.assertEqual(request().actors, {})

    def test_delete_sends_node_remove(self):
        transform, _ = make_actor()
        actor_id = request().id_of("actorShape")
        cmds.delete(transform)
        r = request()
        self.assertIn(actor_id, r.removed)
        self.assertEqual(r.actors, {})

    def test_hidden_actor_is_removed(self):
        transform, _ = make_actor()
        actor_id = request().id_of("actorShape")
        cmds.setAttr(transform + ".visibility", False)
        self.assertIn(actor_id, request().removed)
        cmds.setAttr(transform + ".visibility", True)
        self.assertEqual(len(request().actors), 1)


if __name__ == "__main__":
    unittest.main()

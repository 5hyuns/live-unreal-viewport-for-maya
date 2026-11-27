"""GPU caches, Maya standalone.

A visible gpuCache node is sent as a GpuCache node (NodeUpsert kind 5) and a
GpuCache record naming its Alembic file (resolved to a full path) and its
geometry path. The record goes out again only when either changes; UE reads
the geometry at Maya's time itself. Read from the request that
`liveUnrealViewport -debugRequest <path>` writes.
"""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import uuid

import maya.api.OpenMaya as om
import maya.cmds as cmds

from test_meshes import FAKE_UE, PLUGIN, through_file, wait_until

REQUEST_MAGIC = 0x5156554C  # 'LUVQ'
NODE_UPSERT, GPU_CACHE = 0x10, 0x51
KIND_GPU_CACHE = 5
FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "ue", "LiveUnrealViewportHost",
                       "TestData", "luv_box.abc")


def request():
    """Kinds of the upserted nodes by name, and the GpuCache records as
    {id: (file, geometry)}."""
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
        with open(path, "rb") as f:
            data = f.read()
    finally:
        os.remove(path)
    magic, total, _seq, _flags, count, first = struct.unpack_from("<IIQIII", data, 0)
    assert magic == REQUEST_MAGIC and total == len(data)

    def string(offset, length):
        return data[offset:offset + length].decode("utf-8")

    upserts, caches = {}, {}
    off = first
    for _ in range(count):
        rtype, _rflags, size = struct.unpack_from("<HHI", data, off)
        body = off + 8
        if rtype == NODE_UPSERT:
            node_id, _parent, kind, _f, name_off, name_len = struct.unpack_from("<QQIIII", data, body)
            upserts[string(name_off, name_len)] = (node_id, kind)
        elif rtype == GPU_CACHE:
            node_id, file_off, file_len, geo_off, geo_len = struct.unpack_from("<QIIII", data, body)
            caches[node_id] = (string(file_off, file_len), string(geo_off, geo_len))
        off += size
    return upserts, caches


class GpuCache(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        try:
            cmds.loadPlugin("gpuCache", quiet=True)
        except RuntimeError:
            self.skipTest("Maya's gpuCache plug-in is not available")
        cmds.liveUnrealViewport(debugTrack="")
        self.fixture = os.path.abspath(FIXTURE).replace("\\", "/")
        self.assertTrue(os.path.exists(self.fixture), self.fixture)

    def tearDown(self):
        cmds.liveUnrealViewport(debugTrack="")

    def cache(self, name, file_name):
        transform = cmds.createNode("transform", name=name)
        shape = cmds.createNode("gpuCache", name=name + "Shape", parent=transform)
        cmds.setAttr(shape + ".cacheFileName", file_name, type="string")
        return transform, shape

    def test_sent_with_its_file(self):
        self.cache("set", self.fixture)
        upserts, caches = request()
        node_id, kind = upserts["setShape"]
        self.assertEqual(kind, KIND_GPU_CACHE)
        self.assertIn("set", upserts)  # its transform
        self.assertEqual(caches[node_id][0].lower(), self.fixture.lower())

    def test_record_only_when_the_file_changes(self):
        _, shape = self.cache("set", self.fixture)
        upserts, _ = request()
        node_id = upserts["setShape"][0]
        self.assertEqual(request()[1], {})
        copy = os.path.join(tempfile.mkdtemp(), "other.abc").replace("\\", "/")
        shutil.copy(self.fixture, copy)
        cmds.setAttr(shape + ".cacheFileName", copy, type="string")
        self.assertEqual(request()[1][node_id][0].lower(), copy.lower())
        cmds.setAttr(shape + ".cacheGeomPath", "|rig|box", type="string")
        self.assertEqual(request()[1][node_id], (copy, "|rig|box"))

    def test_project_relative_name_resolves(self):
        root = tempfile.mkdtemp().replace("\\", "/")
        os.makedirs(os.path.join(root, "cache", "alembic"))
        shutil.copy(self.fixture, os.path.join(root, "cache", "alembic", "box.abc"))
        saved = cmds.workspace(query=True, rootDirectory=True)
        try:
            cmds.workspace(root, openWorkspace=True)
            self.cache("set", "cache/alembic/box.abc")
            upserts, caches = request()
            got = caches[upserts["setShape"][0]][0]
            self.assertEqual(got.lower(), (root + "/cache/alembic/box.abc").lower())
        finally:
            cmds.workspace(saved, openWorkspace=True)

    def test_hidden_or_empty_is_not_sent(self):
        transform, _ = self.cache("hidden", self.fixture)
        cmds.setAttr(transform + ".visibility", 0)
        self.cache("empty", "")
        upserts, caches = request()
        self.assertNotIn("hiddenShape", upserts)
        self.assertEqual(list(caches), [])  # "empty" is a node without a file record
        cmds.setAttr(transform + ".visibility", 1)
        upserts, caches = request()
        self.assertIn(upserts["hiddenShape"][0], caches)

    def test_instances_are_separate_nodes(self):
        transform, _ = self.cache("set", self.fixture)
        cmds.instance(transform, name="set2")
        upserts, caches = request()
        self.assertEqual(len(caches), 2)
        self.assertEqual(len({f for f, _ in caches.values()}), 1)

    def test_full_sync_sends_again(self):
        self.cache("set", self.fixture)
        request()
        cmds.liveUnrealViewport(fullSync=True)
        self.assertEqual(len(request()[1]), 1)


class AgainstFakeUe(unittest.TestCase):
    """A file UE cannot read comes back as a node error: one Script Editor
    warning naming the cache's transform."""

    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        try:
            cmds.loadPlugin("gpuCache", quiet=True)
        except RuntimeError:
            self.skipTest("Maya's gpuCache plug-in is not available")
        self.warnings = []

        def on_output(message, kind, *_):
            if kind == om.MCommandMessage.kWarning and "GPU cache" in message:
                self.warnings.append(message)

        self.callback = om.MCommandMessage.addCommandOutputCallback(on_output)
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--quiet"],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def tearDown(self):
        om.MMessage.removeCallback(self.callback)
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def test_missing_file_is_named_once(self):
        transform = cmds.createNode("transform", name="lostSet")
        shape = cmds.createNode("gpuCache", name="lostSetShape", parent=transform)
        cmds.setAttr(shape + ".cacheFileName", "C:/no/such/folder/set.abc", type="string")
        cmds.liveUnrealViewport(fullSync=True)

        def warned():
            through_file(debugSend=True)
            return bool(self.warnings)
        self.assertTrue(wait_until(warned, 5.0))
        for _ in range(5):
            cmds.liveUnrealViewport(fullSync=True)  # the record goes out again; the answer is the same
            through_file(debugSend=True)
        self.assertEqual(len(self.warnings), 1, self.warnings)
        self.assertIn("lostSet:", self.warnings[0])
        self.assertIn("no such file", self.warnings[0])


if __name__ == "__main__":
    unittest.main()

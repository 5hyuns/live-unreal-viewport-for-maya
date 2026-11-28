"""Scene tracker and node record tests, Maya standalone.

They read the request that `liveUnrealViewport -debugRequest <path>` writes
instead of sending it (layout: shared/protocol/LuvProtocol.h). That request
has no view records, since standalone Maya has no viewport.
"""
import os
import struct
import tempfile
import unittest
import uuid

import maya.cmds as cmds

PLUGIN = os.environ["LUV_PLUGIN_PATH"]

REQUEST_MAGIC = 0x5156554C  # 'LUVQ'
FULL_SYNC = 1
NODE_UPSERT, NODE_REMOVE, TRANSFORM = 0x10, 0x11, 0x12
KIND_TRANSFORM, KIND_MESH = 0, 1


class Request:
    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        magic, total, self.seq, self.flags, count, first = struct.unpack_from("<IIQIII", data, 0)
        assert magic == REQUEST_MAGIC, hex(magic)
        assert total == len(data), (total, len(data))
        self.types = []
        self.upserts = {}     # id -> (parent id, kind, name, uuid string)
        self.removes = []     # ids, in order
        self.transforms = {}  # id -> 4x4 rows
        off = first
        for _ in range(count):
            rtype, _flags, size = struct.unpack_from("<HHI", data, off)
            self.types.append(rtype)
            body = off + 8
            if rtype == NODE_UPSERT:
                node_id, parent, kind, _pad, name_off, name_len = struct.unpack_from("<QQIIII", data, body)
                raw_uuid = data[body + 32:body + 48]
                name = data[name_off:name_off + name_len].decode("utf-8")
                self.upserts[node_id] = (parent, kind, name, str(uuid.UUID(bytes=raw_uuid)).upper())
            elif rtype == NODE_REMOVE:
                self.removes.append(struct.unpack_from("<Q", data, body)[0])
            elif rtype == TRANSFORM:
                node_id = struct.unpack_from("<Q", data, body)[0]
                m = struct.unpack_from("<16d", data, body + 8)
                self.transforms[node_id] = [m[0:4], m[4:8], m[8:12], m[12:16]]
            off += size
        assert off == total, (off, total)

    @property
    def full_sync(self):
        return bool(self.flags & FULL_SYNC)

    def id_of(self, name):
        ids = [i for i, u in self.upserts.items() if u[2] == name]
        assert len(ids) == 1, (name, self.upserts)
        return ids[0]


def request():
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
        return Request(path)
    finally:
        os.remove(path)


class Tracker(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def cube(self, name="box"):
        transform = cmds.polyCube(name=name, constructionHistory=False)[0]
        shape = cmds.listRelatives(transform, shapes=True, fullPath=True)[0]
        return transform, shape

    def test_new_scene_full_sync(self):
        transform, shape = self.cube()
        r = request()
        self.assertTrue(r.full_sync)
        self.assertEqual(len(r.upserts), 2)
        t, m = r.id_of("box"), r.id_of("boxShape")
        self.assertEqual(r.upserts[t][:2], (0, KIND_TRANSFORM))
        self.assertEqual(r.upserts[m][:2], (t, KIND_MESH))
        self.assertEqual(r.upserts[m][3], cmds.ls(shape, uuid=True)[0])
        self.assertEqual(r.upserts[t][3], cmds.ls(transform, uuid=True)[0])
        self.assertEqual(list(r.transforms), [t])
        # Upserts come first, then the transforms, then the mesh's slot,
        # topology and frame (test_meshes.py).
        self.assertEqual(r.types, [NODE_UPSERT, NODE_UPSERT, TRANSFORM, 0x30, 0x20, 0x21])

        # Nothing changed: nothing but the header.
        quiet = request()
        self.assertFalse(quiet.full_sync)
        self.assertEqual(quiet.types, [])

    def test_move_sends_only_the_transform(self):
        transform, _ = self.cube()
        t = request().id_of("box")
        cmds.setAttr(transform + ".translate", 1.0, 2.0, 3.0)
        r = request()
        self.assertEqual(r.types, [TRANSFORM])
        self.assertEqual(list(r.transforms), [t])
        self.assertEqual(r.transforms[t][3][:3], (1.0, 2.0, 3.0))

    def test_parent_moves_children_too(self):
        transform, _ = self.cube()
        first = request()
        t, m = first.id_of("box"), first.id_of("boxShape")
        group = cmds.group(empty=True, name="grp")
        cmds.parent(transform, group)
        r = request()
        g = r.id_of("grp")
        self.assertEqual(r.upserts[g][:2], (0, KIND_TRANSFORM))
        self.assertEqual(r.upserts[t][0], g)  # same id, new parent
        self.assertNotIn(m, r.upserts)       # the shape's parent did not change

        cmds.setAttr(group + ".translateX", 5.0)
        moved = request()
        self.assertEqual(set(moved.transforms), {g, t})
        self.assertEqual(moved.transforms[t][3][0], 5.0)

    def test_delete_removes_both(self):
        transform, _ = self.cube()
        first = request()
        t, m = first.id_of("box"), first.id_of("boxShape")
        cmds.delete(transform)
        r = request()
        self.assertEqual(r.removes, [m, t])  # deepest first
        self.assertEqual(r.upserts, {})

    def test_hidden_shapes_leave_ue(self):
        for setup in ("hide", "mayaOnly", "intermediate"):
            with self.subTest(setup=setup):
                cmds.file(new=True, force=True)
                transform, shape = self.cube()
                first = request()
                t, m = first.id_of("box"), first.id_of("boxShape")
                if setup == "hide":
                    cmds.setAttr(shape + ".visibility", False)
                elif setup == "mayaOnly":
                    cmds.addAttr(shape, longName="luvMayaOnly", attributeType="bool")
                    cmds.setAttr(shape + ".luvMayaOnly", True)
                else:
                    cmds.setAttr(shape + ".intermediateObject", True)
                r = request()
                self.assertEqual(r.removes, [m, t])  # the transform has no other shape

    def test_unshaded_meshes_leave_ue_and_come_back(self):
        """Templated meshes and meshes whose drawing override turns shading
        off are not sent; undoing the setting sends them again at once."""
        def template_attr(transform, shape, on):
            cmds.setAttr(transform + ".template", on)

        def parent_template(transform, shape, on):
            group = cmds.listRelatives(transform, parent=True, fullPath=True)[0]
            cmds.setAttr(group + ".template", on)

        def override_template(transform, shape, on):
            cmds.setAttr(shape + ".overrideEnabled", True)
            cmds.setAttr(shape + ".overrideDisplayType", 1 if on else 0)

        def override_shading(transform, shape, on):
            cmds.setAttr(shape + ".overrideEnabled", True)
            cmds.setAttr(shape + ".overrideShading", not on)

        def parent_shading(transform, shape, on):
            group = cmds.listRelatives(transform, parent=True, fullPath=True)[0]
            cmds.setAttr(group + ".overrideEnabled", True)
            cmds.setAttr(group + ".overrideShading", not on)

        def layer_template(transform, shape, on):
            layer = cmds.ls("cageLayer") or [cmds.createDisplayLayer(transform, name="cageLayer", noRecurse=True)]
            cmds.setAttr(layer[0] + ".displayType", 1 if on else 0)

        def layer_shading(transform, shape, on):
            layer = cmds.ls("cageLayer") or [cmds.createDisplayLayer(transform, name="cageLayer", noRecurse=True)]
            cmds.setAttr(layer[0] + ".shading", not on)

        for change in (template_attr, parent_template, override_template, override_shading, parent_shading,
                       layer_template, layer_shading):
            with self.subTest(change=change.__name__):
                cmds.file(new=True, force=True)
                transform, shape = self.cube()
                transform = cmds.group(transform, name="grp")
                transform = cmds.ls(transform + "|box", long=True)[0]
                shape = cmds.listRelatives(transform, shapes=True, fullPath=True)[0]
                first = request()
                t, m = first.id_of("box"), first.id_of("boxShape")
                change(transform, shape, True)
                r = request()
                self.assertEqual(r.removes[:2], [m, t])  # the empty group goes too
                change(transform, shape, False)
                back = request()
                self.assertIn("boxShape", [u[2] for u in back.upserts.values()])

    def test_reference_display_type_is_still_sent(self):
        """Display type Reference draws shaded (only not selectable)."""
        transform, _ = self.cube()
        request()
        layer = cmds.createDisplayLayer(transform, name="geoLayer", noRecurse=True)
        cmds.setAttr(layer + ".displayType", 2)
        r = request()
        self.assertEqual(r.removes, [])

    def test_shown_again_comes_back(self):
        _, shape = self.cube()
        request()
        cmds.setAttr(shape + ".visibility", False)
        request()
        cmds.setAttr(shape + ".visibility", True)
        r = request()
        self.assertEqual(sorted(u[2] for u in r.upserts.values()), ["box", "boxShape"])

    def test_edits_while_a_send_is_skipped(self):
        transform, _ = self.cube()
        t = request().id_of("box")
        # Two edits with no request in between: both must arrive.
        cmds.setAttr(transform + ".translateY", 4.0)
        self.cube("other")
        r = request()
        self.assertIn(t, r.transforms)
        self.assertEqual(r.transforms[t][3][1], 4.0)
        self.assertEqual(sorted(u[2] for u in r.upserts.values()), ["other", "otherShape"])

    def test_instances_are_separate_nodes(self):
        transform, _ = self.cube()
        cmds.instance(transform, name="copy")
        r = request()
        meshes = [i for i, u in r.upserts.items() if u[1] == KIND_MESH]
        self.assertEqual(len(meshes), 2)
        parents = {r.upserts[i][0] for i in meshes}
        self.assertEqual(parents, {r.id_of("box"), r.id_of("copy")})

    def test_full_sync_command(self):
        self.cube()
        request()
        cmds.liveUnrealViewport(fullSync=True)
        r = request()
        self.assertTrue(r.full_sync)
        self.assertEqual(len(r.upserts), 2)


if __name__ == "__main__":
    unittest.main()

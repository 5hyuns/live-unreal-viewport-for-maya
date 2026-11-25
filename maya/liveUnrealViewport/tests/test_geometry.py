"""Geometry extraction tests, Maya standalone.

They read the file that `liveUnrealViewport -debugExtract <shape> -file <path>`
writes (layout in LuvCommand.cpp).
"""
import os
import struct
import tempfile
import unittest

import maya.cmds as cmds

PLUGIN = os.environ["LUV_PLUGIN_PATH"]


class Extracted:
    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        magic, self.vertex_count, self.index_count, section_count = struct.unpack_from("<4I", data, 0)
        assert magic == 0x4756554C, hex(magic)
        self.topology_hash, self.positions_hash, self.indices_hash = struct.unpack_from("<3Q", data, 16)
        off = 40
        self.sections = []
        for _ in range(section_count):
            self.sections.append(struct.unpack_from("<QII", data, off))
            off += 16
        v, n = self.vertex_count, self.index_count
        self.indices = struct.unpack_from("<%dI" % n, data, off)
        off += 4 * n
        self.uv = struct.unpack_from("<%df" % (2 * v), data, off)
        off += 8 * v
        flat = struct.unpack_from("<%df" % (3 * v), data, off)
        self.positions = [flat[i:i + 3] for i in range(0, len(flat), 3)]
        off += 12 * v
        flat = struct.unpack_from("<%df" % (3 * v), data, off)
        self.normals = [flat[i:i + 3] for i in range(0, len(flat), 3)]
        off += 12 * v
        assert off == len(data), (off, len(data))


def extract(shape):
    fd, path = tempfile.mkstemp(suffix=".luvg")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugExtract=shape, file=path)
        return Extracted(path)
    finally:
        os.remove(path)


class Geometry(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_cube_one_group(self):
        cube = cmds.polyCube(width=2, height=2, depth=2, constructionHistory=False)[0]
        g = extract(cube)
        self.assertEqual(g.vertex_count, 24)  # split at the hard edges
        self.assertEqual(g.index_count, 36)
        self.assertEqual(len(g.sections), 1)
        self.assertNotEqual(g.sections[0][0], 0)  # lambert1's group
        self.assertEqual(g.sections[0][1:], (0, 36))
        self.assertTrue(all(i < g.vertex_count for i in g.indices))
        for p in g.positions:
            for c in p:
                self.assertAlmostEqual(abs(c), 1.0, places=5)
        for nrm in g.normals:
            self.assertAlmostEqual(sum(c * c for c in nrm), 1.0, places=4)

    def test_plane_two_groups(self):
        plane = cmds.polyPlane(subdivisionsX=4, subdivisionsY=4, constructionHistory=False)[0]
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="redSG")
        mat = cmds.shadingNode("lambert", asShader=True)
        cmds.connectAttr(mat + ".outColor", sg + ".surfaceShader")
        cmds.sets(plane + ".f[0:5]", edit=True, forceElement=sg)
        g = extract(plane)
        self.assertEqual(len(g.sections), 2)
        self.assertEqual(sum(s[2] for s in g.sections), g.index_count)
        self.assertEqual(sorted(s[2] for s in g.sections), [6 * 6, 10 * 6])
        self.assertNotEqual(g.sections[0][0], g.sections[1][0])
        # Sections lie back to back.
        self.assertEqual(g.sections[0][1], 0)
        self.assertEqual(g.sections[1][1], g.sections[0][2])

    def test_hash_follows_topology_not_pose(self):
        plane = cmds.polyPlane(subdivisionsX=3, subdivisionsY=3, constructionHistory=False)[0]
        base = extract(plane)
        again = extract(plane)
        self.assertEqual((base.topology_hash, base.positions_hash, base.indices_hash),
                         (again.topology_hash, again.positions_hash, again.indices_hash))

        # A pose change keeps the vertex layout. The quads around the moved
        # vertex become non-planar, and their triangles may change.
        cmds.move(0, 1, 0, plane + ".vtx[5]", relative=True)
        moved = extract(plane)
        self.assertEqual(moved.topology_hash, base.topology_hash)
        self.assertEqual(moved.uv, base.uv)
        self.assertEqual(moved.index_count, base.index_count)
        self.assertNotEqual(moved.positions_hash, base.positions_hash)
        self.assertEqual(moved.indices_hash == base.indices_hash, moved.indices == base.indices)

        cmds.polyEditUV(plane + ".map[5]", uValue=0.05, vValue=0.0)
        uv_changed = extract(plane)
        self.assertNotEqual(uv_changed.topology_hash, moved.topology_hash)

        cmds.delete(plane + ".f[0]")
        deleted = extract(plane)
        self.assertNotEqual(deleted.topology_hash, uv_changed.topology_hash)
        self.assertEqual(deleted.index_count, 8 * 6)

    def test_layout_does_not_follow_flatness(self):
        # Vertices are split along hard edges whether or not the faces on
        # both sides happen to be coplanar.
        plane = cmds.polyPlane(subdivisionsX=3, subdivisionsY=3, constructionHistory=False)[0]
        cmds.polySoftEdge(plane, angle=0, constructionHistory=False)
        flat = extract(plane)
        self.assertEqual(flat.vertex_count, 36)
        cmds.move(0, 1, 0, plane + ".vtx[5]", relative=True)
        self.assertEqual(extract(plane).topology_hash, flat.topology_hash)

    def test_deformed_pose_is_read(self):
        cube = cmds.polyCube(width=2, height=2, depth=2)[0]
        cluster = cmds.cluster([cube + ".vtx[0:1]", cube + ".vtx[6:7]"])[1]  # the y = -1 corners
        cmds.move(0, -3, 0, cluster, relative=True)
        g = extract(cube)
        ys = sorted({round(p[1], 4) for p in g.positions})
        self.assertEqual(ys, [-4.0, 1.0])

    def test_bad_input(self):
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(debugExtract="noSuchNode", file=os.path.join(tempfile.gettempdir(), "x.luvg"))
        loc = cmds.spaceLocator()[0]
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(debugExtract=loc, file=os.path.join(tempfile.gettempdir(), "x.luvg"))


if __name__ == "__main__":
    unittest.main()

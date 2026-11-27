"""What a Maya shader without a UE material sends beyond its base color:
the file texture on its color, the mesh's displayed vertex colors and its
second UV set. Maya standalone; reads the request `-debugRequest` writes.
Layouts: shared/protocol/LuvProtocol.h.
"""
import os
import struct
import tempfile
import unittest
import zlib

import maya.cmds as cmds

from test_materials import SCALAR, TEXTURE, VECTOR, slots
from test_meshes import MESH_FRAME, MESH_TOPOLOGY, PLUGIN, make_cube, request

COLORS_OVERWRITE = 4


def write_png(path, w=2, h=2):
    """A small RGB image, so the file exists for Maya's path resolution."""
    raw = b"".join(b"\x00" + b"\xff\x00\x00" * w for _ in range(h))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def assign(shape, shader_type, color_attr="color"):
    shader = cmds.shadingNode(shader_type, asShader=True)
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True)
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets(shape, edit=True, forceElement=sg)
    return shader


def file_texture(path, target):
    file_node = cmds.shadingNode("file", asTexture=True, isColorManaged=True)
    place = cmds.shadingNode("place2dTexture", asUtility=True)
    for attr in ("repeatUV", "offset", "coverage", "translateFrame", "rotateFrame", "uvCoord"):
        cmds.connectAttr("%s.%s" % (place, attr if attr != "uvCoord" else "outUV"), "%s.%s" % (file_node, attr))
    cmds.setAttr(file_node + ".fileTextureName", path, type="string")
    cmds.connectAttr(file_node + ".outColor", target)
    return file_node, place


def only_slot(r):
    (slot,) = slots(r).values()
    return slot


def params_by_name(params):
    return {p[0]: p for p in params}


def enum_index(node, attr, field):
    names = cmds.attributeQuery(attr, node=node, listEnum=True)[0].split(":")
    return [n.lower() for n in names].index(field.lower())


class FileTexture(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        fd, self.png = tempfile.mkstemp(suffix=".png")
        os.close(fd)
        write_png(self.png)

    def tearDown(self):
        cmds.file(new=True, force=True)
        os.remove(self.png)

    def test_lambert_file_texture_parameters(self):
        _, shape = make_cube()
        shader = assign(shape, "lambert")
        file_node, place = file_texture(self.png, shader + ".color")
        cmds.setAttr(place + ".repeatUV", 2.0, 3.0, type="double2")
        cmds.setAttr(place + ".offset", 0.25, 0.5, type="double2")
        cmds.setAttr(file_node + ".colorGain", 0.5, 1.0, 1.0, type="double3")
        cmds.setAttr(file_node + ".colorSpace", "sRGB", type="string")
        path, params, color = only_slot(request())
        self.assertEqual(path, "")
        p = params_by_name(params)
        self.assertEqual(sorted(p), ["BaseColorTexture", "BaseColorTextureSrgb", "BaseColorUV"])
        self.assertEqual(p["BaseColorTexture"][1], TEXTURE)
        self.assertEqual(os.path.normcase(os.path.abspath(p["BaseColorTexture"][3])), os.path.normcase(self.png))
        self.assertEqual(p["BaseColorTextureSrgb"][1], SCALAR)
        self.assertEqual(p["BaseColorTextureSrgb"][2][0], 1.0)
        self.assertEqual(p["BaseColorUV"][1], VECTOR)
        for got, want in zip(p["BaseColorUV"][2], (2.0, 3.0, 0.25, 0.5)):
            self.assertAlmostEqual(got, want, places=5)
        for got, want in zip(color, (0.5, 1.0, 1.0, 1.0)):  # the gain tints the image
            self.assertAlmostEqual(got, want, places=5)

    def test_raw_color_space_is_not_srgb(self):
        _, shape = make_cube()
        shader = assign(shape, "lambert")
        file_node, _ = file_texture(self.png, shader + ".color")
        cmds.setAttr(file_node + ".colorSpace", "Raw", type="string")
        p = params_by_name(only_slot(request())[1])
        self.assertEqual(p["BaseColorTextureSrgb"][2][0], 0.0)

    def test_standard_surface_texture_times_base(self):
        _, shape = make_cube()
        shader = assign(shape, "standardSurface")
        cmds.setAttr(shader + ".base", 0.5)
        file_texture(self.png, shader + ".baseColor")
        _, params, color = only_slot(request())
        self.assertIn("BaseColorTexture", params_by_name(params))
        for got, want in zip(color, (0.5, 0.5, 0.5, 1.0)):
            self.assertAlmostEqual(got, want, places=5)

    def test_other_connections_stay_gray(self):
        _, shape = make_cube()
        shader = assign(shape, "lambert")
        ramp = cmds.shadingNode("ramp", asTexture=True)
        cmds.connectAttr(ramp + ".outColor", shader + ".color")
        _, params, color = only_slot(request())
        self.assertEqual(params, [])
        self.assertEqual(color, (0.5, 0.5, 0.5, 1.0))

    def test_ue_material_gets_no_texture_parameters(self):
        _, shape = make_cube()
        shader = assign(shape, "lambert")
        file_texture(self.png, shader + ".color")
        sg = cmds.listConnections(shader + ".outColor", type="shadingEngine")[0]
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_Test.M_Test", type="string")
        path, params, _ = only_slot(request())
        self.assertEqual(path, "/Game/M/M_Test.M_Test")
        self.assertEqual(params, [])

    def test_new_image_resends_the_slot(self):
        _, shape = make_cube()
        shader = assign(shape, "lambert")
        file_node, _ = file_texture(self.png, shader + ".color")
        request()
        other = self.png[:-4] + "_b.png"
        write_png(other)
        try:
            cmds.setAttr(file_node + ".fileTextureName", other, type="string")
            p = params_by_name(only_slot(request())[1])
            self.assertEqual(os.path.normcase(os.path.abspath(p["BaseColorTexture"][3])), os.path.normcase(other))
        finally:
            os.remove(other)


class VertexColorsAndUv1(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.box, self.shape = make_cube()
        cmds.polyColorPerVertex(self.box, rgb=(0.0, 1.0, 0.0), alpha=1.0)

    def topology(self, r):
        (t,) = [t for i, t in r.topologies.items()]
        return t

    def test_colors_only_while_displayed(self):
        cmds.setAttr(self.shape + ".displayColors", 0)
        r = request()
        self.assertEqual(self.topology(r)["colors"], ())

        cmds.setAttr(self.shape + ".displayColors", 1)
        r = request()
        self.assertIn(MESH_TOPOLOGY, r.types)
        t = self.topology(r)
        self.assertEqual(len(t["colors"]), t["vertices"] * 4)
        for v in range(t["vertices"]):
            self.assertEqual(t["colors"][v * 4:v * 4 + 4], (0.0, 1.0, 0.0, 1.0))

    def test_color_edit_sends_the_topology_again(self):
        cmds.setAttr(self.shape + ".displayColors", 1)
        first = self.topology(request())
        cmds.polyColorPerVertex(self.box + ".vtx[0]", rgb=(1.0, 0.0, 0.0))
        r = request()
        self.assertIn(MESH_TOPOLOGY, r.types)
        t = self.topology(r)
        self.assertNotEqual(t["hash"], first["hash"])
        self.assertIn((1.0, 0.0, 0.0, 1.0), [t["colors"][v * 4:v * 4 + 4] for v in range(t["vertices"])])

    def test_overwrite_flag_follows_material_blend(self):
        cmds.setAttr(self.shape + ".displayColors", 1)
        cmds.setAttr(self.shape + ".materialBlend", enum_index(self.shape, "materialBlend", "Overwrite"))
        r = request()
        (f,) = r.frames.values()
        self.assertTrue(f["flags"] & COLORS_OVERWRITE)

        cmds.setAttr(self.shape + ".materialBlend", enum_index(self.shape, "materialBlend", "Multiply"))
        cmds.move(0, 1, 0, self.box + ".vtx[0]", relative=True)  # a frame goes out
        r = request()
        self.assertIn(MESH_FRAME, r.types)
        (f,) = r.frames.values()
        self.assertFalse(f["flags"] & COLORS_OVERWRITE)

    def test_second_uv_set_is_uv1(self):
        r = request()
        self.assertEqual(self.topology(r)["uv1"], ())

        cmds.polyUVSet(self.box, create=True, uvSet="second")
        cmds.polyUVSet(self.box, copy=True, uvSet="map1", newUVSet="second")
        # polyEditUV edits the current UV set.
        cmds.polyUVSet(self.box, currentUVSet=True, uvSet="second")
        cmds.polyEditUV(self.box + ".map[*]", scaleU=0.5, scaleV=0.5, pivotU=0, pivotV=0)
        cmds.polyUVSet(self.box, currentUVSet=True, uvSet="map1")
        r = request()
        self.assertIn(MESH_TOPOLOGY, r.types)
        t = self.topology(r)
        self.assertEqual(len(t["uv1"]), t["vertices"] * 2)
        self.assertLessEqual(max(t["uv1"]), 0.5 + 1e-6)


if __name__ == "__main__":
    unittest.main()

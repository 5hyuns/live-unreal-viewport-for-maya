"""Light records, Maya standalone.

Reads the request that `liveUnrealViewport -debugRequest <path>` writes.
Layouts: shared/protocol/LuvProtocol.h.
"""
import math
import os
import struct
import tempfile
import unittest

import maya.cmds as cmds

PLUGIN = os.environ["LUV_PLUGIN_PATH"]

REQUEST_MAGIC = 0x5156554C  # 'LUVQ'
NODE_UPSERT, NODE_REMOVE, LIGHT = 0x10, 0x11, 0x40
KIND_LIGHT = 3
DIRECTIONAL, POINT, SPOT, AREA = 0, 1, 2, 3
# UE units per Maya intensity unit, per light type (see LuvLights.cpp).
FACTOR = {DIRECTIONAL: 4.33, POINT: 58.6, SPOT: 58.6, AREA: 29.7}
CAST_SHADOW = 1
PARAM_SCALAR, PARAM_VECTOR, PARAM_TEXTURE, PARAM_SWITCH = 0, 1, 2, 3


class Request:
    def __init__(self, data):
        magic, total, _seq, self.flags, count, first = struct.unpack_from("<IIQIII", data, 0)
        assert magic == REQUEST_MAGIC, hex(magic)
        self.data = data
        self.names = {}    # id -> node name
        self.kinds = {}    # id -> node kind
        self.removed = []
        self.lights = {}   # id -> dict
        off = first
        for _ in range(count):
            rtype, _flags, size = struct.unpack_from("<HHI", data, off)
            body = off + 8
            if rtype == NODE_UPSERT:
                node_id, _parent, kind, _pad, name_off, name_len = struct.unpack_from("<QQIIII", data, body)
                self.names[node_id] = data[name_off:name_off + name_len].decode("utf-8")
                self.kinds[node_id] = kind
            elif rtype == NODE_REMOVE:
                self.removed.append(struct.unpack_from("<Q", data, body)[0])
            elif rtype == LIGHT:
                assert size >= 64, size
                node_id, ltype, flags = struct.unpack_from("<QII", data, body)
                color = struct.unpack_from("<3f", data, body + 16)
                intensity, inner, outer = struct.unpack_from("<3f", data, body + 28)
                ext_off, ext_count = struct.unpack_from("<II", data, body + 40)
                area = struct.unpack_from("<2f", data, body + 48)
                ext = {}
                for i in range(ext_count):
                    p = ext_off + 40 * i
                    assert off < p and p + 40 <= off + size
                    n_off, n_len, kind, _pad = struct.unpack_from("<IIII", data, p)
                    value = struct.unpack_from("<4f", data, p + 16)
                    t_off, t_len = struct.unpack_from("<II", data, p + 32)
                    name = data[n_off:n_off + n_len].decode("utf-8")
                    ext[name] = (kind, value, data[t_off:t_off + t_len].decode("utf-8"))
                self.lights[node_id] = {
                    "type": ltype, "shadow": bool(flags & CAST_SHADOW), "color": color,
                    "intensity": intensity, "inner": inner, "outer": outer, "area": area, "ext": ext,
                }
            off += size
        assert off == total, (off, total)

    def id_of(self, name):
        ids = [i for i, n in self.names.items() if n == name]
        assert len(ids) == 1, (name, self.names)
        return ids[0]

    def light(self, name):
        return self.lights[self.id_of(name)]


def request():
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
        with open(path, "rb") as f:
            return Request(f.read())
    finally:
        os.remove(path)


def shape_of(transform):
    return cmds.listRelatives(transform, shapes=True, fullPath=True)[0]


class LightRecords(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.saved_scale = cmds.liveUnrealViewport(lightIntensityScale=1.0)

    def tearDown(self):
        cmds.liveUnrealViewport(lightIntensityScale=1.0)

    def make(self, kind, name):
        create = {"dir": cmds.directionalLight, "point": cmds.pointLight, "spot": cmds.spotLight,
                  "area": lambda **kw: cmds.shadingNode("areaLight", asLight=True, **kw)}[kind]
        node = create(name=name)
        # Some creators return the shape, others the transform.
        if cmds.nodeType(node) == "transform":
            return node, shape_of(node)
        return cmds.listRelatives(node, parent=True, fullPath=True)[0], cmds.ls(node, long=True)[0]

    def test_each_type_sends_its_values(self):
        _, d = self.make("dir", "sun")
        cmds.setAttr(d + ".intensity", 2.0)
        cmds.setAttr(d + ".color", 1.0, 0.5, 0.25, type="double3")
        cmds.setAttr(d + ".useDepthMapShadows", True)
        _, p = self.make("point", "bulb")
        cmds.setAttr(p + ".intensity", 3.0)
        cmds.setAttr(p + ".useRayTraceShadows", False)  # on by default
        _, s = self.make("spot", "spot")
        cmds.setAttr(s + ".coneAngle", 40.0)
        cmds.setAttr(s + ".penumbraAngle", 5.0)
        cmds.setAttr(s + ".useRayTraceShadows", True)
        a_xform, _ = self.make("area", "panel")
        cmds.setAttr(a_xform + ".scale", 50.0, 25.0, 1.0)

        r = request()
        self.assertEqual(r.kinds[r.id_of("sunShape")], KIND_LIGHT)
        sun = r.light("sunShape")
        self.assertEqual(sun["type"], DIRECTIONAL)
        self.assertAlmostEqual(sun["intensity"], 2.0 * FACTOR[DIRECTIONAL], places=3)
        for got, want in zip(sun["color"], (1.0, 0.5, 0.25)):
            self.assertAlmostEqual(got, want, places=5)
        self.assertTrue(sun["shadow"])

        bulb = r.light("bulbShape")
        self.assertEqual(bulb["type"], POINT)
        self.assertAlmostEqual(bulb["intensity"], 3.0 * FACTOR[POINT], places=3)
        self.assertFalse(bulb["shadow"])

        spot = r.light("spotShape")
        self.assertEqual(spot["type"], SPOT)
        self.assertAlmostEqual(spot["inner"], 20.0, places=3)  # half of the 40 degree cone
        self.assertAlmostEqual(spot["outer"], 25.0, places=3)  # plus the penumbra
        self.assertTrue(spot["shadow"])

        panel = r.light("panel")  # shadingNode names the shape
        self.assertEqual(panel["type"], AREA)
        self.assertAlmostEqual(panel["area"][0], 100.0, places=3)
        self.assertAlmostEqual(panel["area"][1], 50.0, places=3)
        self.assertEqual(spot["area"], (0.0, 0.0))

    def test_negative_penumbra_narrows_the_inner_cone(self):
        _, s = self.make("spot", "spot")
        cmds.setAttr(s + ".coneAngle", 60.0)
        cmds.setAttr(s + ".penumbraAngle", -10.0)
        spot = request().light("spotShape")
        self.assertAlmostEqual(spot["inner"], 20.0, places=3)
        self.assertAlmostEqual(spot["outer"], 30.0, places=3)

    def test_ambient_light_is_not_sent(self):
        cmds.ambientLight(name="amb")
        self.make("point", "bulb")
        r = request()
        self.assertEqual(len(r.lights), 1)
        self.assertNotIn("ambShape", r.names.values())

    def test_send_to_ue_off_removes_the_light(self):
        _, p = self.make("point", "bulb")
        first = request()
        light_id = first.id_of("bulbShape")
        cmds.addAttr(p, longName="luvSendToUe", attributeType="bool", defaultValue=True)
        self.assertEqual(request().lights, {})  # nothing changed
        cmds.setAttr(p + ".luvSendToUe", False)
        r = request()
        self.assertIn(light_id, r.removed)
        self.assertEqual(r.lights, {})
        cmds.setAttr(p + ".luvSendToUe", True)
        r = request()
        self.assertEqual(len(r.lights), 1)

    def test_hidden_light_is_removed(self):
        xform, _ = self.make("point", "bulb")
        light_id = request().id_of("bulbShape")
        cmds.setAttr(xform + ".visibility", False)
        self.assertIn(light_id, request().removed)

    def test_unchanged_light_is_not_resent_and_an_edit_is(self):
        _, p = self.make("point", "bulb")
        request()
        self.assertEqual(request().lights, {})
        cmds.setAttr(p + ".intensity", 5.0)
        r = request()
        self.assertEqual(len(r.lights), 1)
        self.assertAlmostEqual(list(r.lights.values())[0]["intensity"], 5.0 * FACTOR[POINT], places=3)

    def test_keyed_intensity_changes_per_frame(self):
        _, p = self.make("point", "bulb")
        cmds.setKeyframe(p, attribute="intensity", time=1, value=1.0)
        cmds.setKeyframe(p, attribute="intensity", time=11, value=11.0)
        cmds.keyTangent(p, attribute="intensity", inTangentType="linear", outTangentType="linear")
        cmds.currentTime(1)
        request()
        values = []
        for frame in (3, 6):
            cmds.currentTime(frame)
            r = request()
            self.assertEqual(len(r.lights), 1, frame)
            values.append(list(r.lights.values())[0]["intensity"])
        self.assertAlmostEqual(values[0], 3.0 * FACTOR[POINT], places=2)
        self.assertAlmostEqual(values[1], 6.0 * FACTOR[POINT], places=2)

    def test_intensity_scale_multiplies_and_resends(self):
        _, p = self.make("point", "bulb")
        cmds.setAttr(p + ".intensity", 2.0)
        request()
        self.assertAlmostEqual(cmds.liveUnrealViewport(lightIntensityScale=3.0), 3.0, places=5)
        lights = list(request().lights.values())
        self.assertEqual(len(lights), 1)
        self.assertAlmostEqual(lights[0]["intensity"], 6.0 * FACTOR[POINT], places=3)

    def test_extension_attributes_go_into_the_list(self):
        _, p = self.make("point", "bulb")
        cmds.addAttr(p, longName="luvUeAttenuationRadius", attributeType="double", defaultValue=1200.0)
        cmds.addAttr(p, longName="luvUeCastShadows", attributeType="bool", defaultValue=False)
        cmds.addAttr(p, longName="luvUeTint", attributeType="double3")
        for c in "XYZ":
            cmds.addAttr(p, longName="luvUeTint" + c, attributeType="double", parent="luvUeTint")
        cmds.setAttr(p + ".luvUeTint", 0.25, 0.5, 0.75, type="double3")
        ext = request().light("bulbShape")["ext"]
        self.assertEqual(sorted(ext), ["AttenuationRadius", "CastShadows", "Tint"])
        self.assertEqual(ext["AttenuationRadius"][0], PARAM_SCALAR)
        self.assertAlmostEqual(ext["AttenuationRadius"][1][0], 1200.0, places=3)
        self.assertEqual(ext["CastShadows"][0], PARAM_SWITCH)
        self.assertEqual(ext["CastShadows"][1][0], 0.0)
        self.assertEqual(ext["Tint"][0], PARAM_VECTOR)
        self.assertEqual(ext["Tint"][1], (0.25, 0.5, 0.75, 1.0))

    def test_deleting_a_light_removes_it(self):
        xform, _ = self.make("dir", "sun")
        light_id = request().id_of("sunShape")
        cmds.delete(xform)
        self.assertIn(light_id, request().removed)


if __name__ == "__main__":
    unittest.main()

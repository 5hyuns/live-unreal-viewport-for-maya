"""UE materials on shading groups, Maya standalone.

A shading group stands for a UE material through luvUeMaterial and
luvUeParams[] (added by `liveUnrealViewport -materialAttrs`). The tests read
the MaterialSlot records of the request `-debugRequest` writes, and use
fake-ue for the events (MaterialInfo, MaterialPicked, NodeError).
Layouts: shared/protocol/LuvProtocol.h.
"""
import os
import struct
import subprocess
import unittest

import maya.cmds as cmds
import maya.utils

import uuid

from test_meshes import FAKE_UE, MATERIAL_SLOT, PLUGIN, make_cube, request, through_file, wait_until

COMMAND = 0x60
OPEN_MATERIAL_PICKER = 3
SCALAR, VECTOR, TEXTURE, SWITCH = 0, 1, 2, 3


def records(r):
    """(type, offset) of every record in a parsed request."""
    _magic, _total, _seq, _flags, count, first = struct.unpack_from("<IIQIII", r.data, 0)
    out, off = [], first
    for _ in range(count):
        rtype, _f, size = struct.unpack_from("<HHI", r.data, off)
        out.append((rtype, off))
        off += size
    return out


def text(data, offset, length):
    return data[offset:offset + length].decode("utf-8") if length else ""


def slots(r):
    """slot id -> (path, [(name, kind, (v0..v3), text)], color)"""
    out = {}
    for rtype, off in records(r):
        if rtype != MATERIAL_SLOT:
            continue
        slot_id, p_off, p_len, a_off, a_count = struct.unpack_from("<QIIII", r.data, off + 8)
        color = struct.unpack_from("<4f", r.data, off + 32)
        params = []
        for i in range(a_count):
            n_off, n_len, kind, _pad = struct.unpack_from("<IIII", r.data, a_off + 40 * i)
            values = struct.unpack_from("<4f", r.data, a_off + 40 * i + 16)
            t_off, t_len = struct.unpack_from("<II", r.data, a_off + 40 * i + 32)
            params.append((text(r.data, n_off, n_len), kind, values, text(r.data, t_off, t_len)))
        out[slot_id] = (text(r.data, p_off, p_len), params, color)
    return out


def commands(r):
    return [struct.unpack_from("<IIQ", r.data, off + 8) for rtype, off in records(r) if rtype == COMMAND]


def red_group(shape, faces="f[0:1]"):
    shader = cmds.shadingNode("lambert", asShader=True, name="red")
    cmds.setAttr(shader + ".color", 0.8, 0.1, 0.05, type="double3")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="redSG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets("%s.%s" % (shape, faces), edit=True, forceElement=sg)
    return sg


def set_param(sg, index, name, kind, value):
    plug = "%s.luvUeParams[%d]" % (sg, index)
    cmds.setAttr(plug + ".luvName", name, type="string")
    cmds.setAttr(plug + ".luvKind", kind)
    if kind == SCALAR:
        cmds.setAttr(plug + ".luvScalar", value)
    elif kind == VECTOR:
        cmds.setAttr(plug + ".luvVector", *value, type="double4")
    elif kind == TEXTURE:
        cmds.setAttr(plug + ".luvTexture", value, type="string")
    else:
        cmds.setAttr(plug + ".luvSwitch", value)


def slot_of(r, path):
    ids = [i for i, s in slots(r).items() if s[0] == path]
    assert len(ids) == 1, (path, slots(r))
    return ids[0]


class MaterialAttrs(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_attributes_added_once(self):
        _, shape = make_cube()
        sg = red_group(shape)
        self.assertEqual(cmds.liveUnrealViewport(materialAttrs=sg), sg)
        cmds.liveUnrealViewport(materialAttrs=sg)
        names = cmds.listAttr(sg, userDefined=True) or []
        self.assertEqual(names.count("luvUeMaterial"), 1)
        self.assertEqual(names.count("luvUeParams"), 1)
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(materialAttrs="noSuchSG")

    def test_path_and_every_parameter_kind(self):
        _, shape = make_cube()
        sg = red_group(shape)
        request()
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_Test.M_Test", type="string")
        set_param(sg, 0, "Rough", SCALAR, 0.25)
        set_param(sg, 1, "Tint", VECTOR, (1.0, 0.5, 0.0, 1.0))
        set_param(sg, 2, "Albedo", TEXTURE, "/Game/T/T_Wood.T_Wood")
        set_param(sg, 5, "UseTint", SWITCH, True)  # sparse index
        r = request()
        self.assertEqual(r.types, [MATERIAL_SLOT])
        path, params, color = slots(r)[slot_of(r, "/Game/M/M_Test.M_Test")]
        self.assertEqual(path, "/Game/M/M_Test.M_Test")
        self.assertEqual([(p[0], p[1]) for p in params],
                         [("Rough", SCALAR), ("Tint", VECTOR), ("Albedo", TEXTURE), ("UseTint", SWITCH)])
        self.assertAlmostEqual(params[0][2][0], 0.25, places=6)
        self.assertEqual(params[1][2], (1.0, 0.5, 0.0, 1.0))
        self.assertEqual(params[2][3], "/Game/T/T_Wood.T_Wood")
        self.assertEqual(params[3][2][0], 1.0)
        self.assertAlmostEqual(color[0], 0.8, places=5)  # base color still goes along

    def test_texture_file_paths_are_sent_in_full(self):
        # An image file written relative to the project (as Maya writes
        # texture paths) reaches UE as the full path of the file; a UE
        # object path and a full path are sent as they are.
        import tempfile
        root = tempfile.mkdtemp(prefix="luvproject")
        os.makedirs(os.path.join(root, "sourceimages"))
        image = os.path.join(root, "sourceimages", "wood.png")
        open(image, "wb").close()
        cmds.workspace(root, openWorkspace=True)
        _, shape = make_cube()
        sg = red_group(shape)
        request()
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_Test.M_Test", type="string")
        set_param(sg, 0, "Albedo", TEXTURE, "sourceimages/wood.png")
        set_param(sg, 1, "Mask", TEXTURE, "/Game/T/T_Mask.T_Mask")
        set_param(sg, 2, "Detail", TEXTURE, image.replace("\\", "/"))
        r = request()
        _, params, _ = slots(r)[slot_of(r, "/Game/M/M_Test.M_Test")]
        sent = dict((p[0], p[3]) for p in params)
        self.assertEqual(os.path.normcase(os.path.normpath(sent["Albedo"])), os.path.normcase(os.path.normpath(image)))
        self.assertEqual(sent["Mask"], "/Game/T/T_Mask.T_Mask")
        self.assertEqual(os.path.normcase(os.path.normpath(sent["Detail"])), os.path.normcase(os.path.normpath(image)))

    def test_one_parameter_change_resends_only_that_slot(self):
        _, shape = make_cube()
        sg = red_group(shape)
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_A.M_A", type="string")
        set_param(sg, 0, "Rough", SCALAR, 0.25)
        first = request()
        self.assertEqual(len(slots(first)), 2)  # lambert1's and redSG's
        self.assertEqual(request().types, [])
        cmds.setAttr(sg + ".luvUeParams[0].luvScalar", 0.75)
        r = request()
        self.assertEqual(r.types, [MATERIAL_SLOT])
        _, params, _ = slots(r)[slot_of(r, "/Game/M/M_A.M_A")]
        self.assertAlmostEqual(params[0][2][0], 0.75, places=6)
        # An entry without a name is not sent.
        cmds.setAttr(sg + ".luvUeParams[3].luvScalar", 2.0)
        r = request()
        self.assertEqual(r.types, [])

    def test_keyed_parameter_follows_time(self):
        _, shape = make_cube()
        sg = red_group(shape)
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_A.M_A", type="string")
        set_param(sg, 0, "Rough", SCALAR, 0.0)
        cmds.setKeyframe(sg + ".luvUeParams[0].luvScalar", time=1, value=0.2)
        cmds.setKeyframe(sg + ".luvUeParams[0].luvScalar", time=10, value=0.8)
        cmds.currentTime(1)
        first = request()
        slot = slot_of(first, "/Game/M/M_A.M_A")
        self.assertAlmostEqual(slots(first)[slot][1][0][2][0], 0.2, places=5)
        cmds.currentTime(10)
        r = request()
        self.assertAlmostEqual(slots(r)[slot][1][0][2][0], 0.8, places=5)

    def test_removing_the_path_goes_back_to_the_base_color(self):
        _, shape = make_cube()
        sg = red_group(shape)
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_A.M_A", type="string")
        first = request()
        slot = slot_of(first, "/Game/M/M_A.M_A")
        cmds.deleteAttr(sg + ".luvUeMaterial")
        r = request()
        self.assertEqual(r.types, [MATERIAL_SLOT])
        path, params, color = slots(r)[slot]
        self.assertEqual((path, params), ("", []))
        self.assertAlmostEqual(color[0], 0.8, places=5)

    def test_pick_needs_a_connection(self):
        _, shape = make_cube()
        sg = red_group(shape)
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(pickMaterial=sg)

    def test_material_info_before_any_answer(self):
        _, shape = make_cube()
        sg = red_group(shape)
        self.assertEqual(cmds.liveUnrealViewport(materialInfo=sg), ["result=none path="])


class MaterialEvents(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue and self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def start(self, *extra):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"]] + list(extra),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def test_pick_info_and_error(self):
        _, shape = make_cube()
        sg = red_group(shape)
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_A.M_A", type="string")
        set_param(sg, 0, "Rough", SCALAR, 0.25)
        picked = "/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"
        self.start("--picked-path", picked)
        first = through_file(debugSend=True)
        slot = slot_of(first, "/Game/M/M_A.M_A")

        # fake-ue echoes the slot as MaterialInfo.
        def info():
            through_file(debugSend=True)
            return cmds.liveUnrealViewport(materialInfo=sg)
        self.assertTrue(wait_until(lambda: info()[0] == "result=ok path=/Game/M/M_A.M_A", 5.0), info())
        lines = info()
        self.assertEqual(len(lines), 2)
        name, kind, values, tex = lines[1].split("\t")
        self.assertEqual((name, kind, tex), ("Rough", "scalar", ""))
        self.assertAlmostEqual(float(values.split()[0]), 0.25, places=5)

        # Pick: the command goes out once, the answer lands in luvUeMaterial
        # and the slot goes out again with that path. (Without a GUI the
        # event is applied while a request is built, so that request already
        # carries the new path.)
        cmds.liveUnrealViewport(pickMaterial=sg)
        sent = [through_file(debugSend=True)]
        self.assertEqual(commands(sent[0]), [(OPEN_MATERIAL_PICKER, 0, slot)])

        def landed():
            sent.append(through_file(debugSend=True))
            maya.utils.processIdleEvents()
            return cmds.getAttr(sg + ".luvUeMaterial") == picked
        self.assertTrue(wait_until(landed, 5.0), cmds.getAttr(sg + ".luvUeMaterial"))
        sent.append(through_file(debugSend=True))
        self.assertEqual(sum(len(commands(r)) for r in sent), 1)
        self.assertEqual([slots(r)[slot][0] for r in sent if slot in slots(r)], [picked])

        # A missing material: NotFound, and UE's error shows once.
        cmds.setAttr(sg + ".luvUeMaterial", "/Missing/M_X.M_X", type="string")
        self.assertTrue(wait_until(lambda: info()[0] == "result=notFound path=/Missing/M_X.M_X", 5.0), info())
        self.assertEqual(len(info()), 1)  # no parameters for a failed load


if __name__ == "__main__":
    unittest.main()

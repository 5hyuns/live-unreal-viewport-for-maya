"""Material window model, Maya standalone, no widgets.

luv_materials.MaterialModel lists the shading groups streamed meshes use and
writes parameter values into luvUeParams; the window only shows it.
"""
import os
import sys
import unittest

import maya.cmds as cmds

from test_meshes import PLUGIN, make_cube

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
import luv_materials  # noqa: E402
from luv_materials import SCALAR, SWITCH, TEXTURE, VECTOR, MaterialModel, parse_info  # noqa: E402


def group(shape, faces, name, color):
    shader = cmds.shadingNode("lambert", asShader=True, name=name)
    cmds.setAttr(shader + ".color", *color, type="double3")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    cmds.sets("%s.%s" % (shape, faces), edit=True, forceElement=sg)
    return sg


class Model(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.model = MaterialModel()

    def test_groups_of_streamed_meshes(self):
        _, shape = make_cube()
        red = group(shape, "f[0:1]", "red", (1, 0, 0))
        green = group(shape, "f[2:3]", "green", (0, 1, 0))
        # A group only a Maya-only mesh uses is not listed.
        _, kept = make_cube("kept")
        cmds.addAttr(kept, longName="luvMayaOnly", attributeType="bool", defaultValue=True)
        group(kept, "f[0:5]", "mayaOnly", (0, 0, 1))
        # An unused group is not listed either.
        cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="unusedSG")
        cmds.liveUnrealViewport(materialAttrs=green)
        cmds.setAttr(green + ".luvUeMaterial", "/Game/M/M_Green.M_Green", type="string")
        self.assertEqual(self.model.groups(), [
            ("greenSG", "/Game/M/M_Green.M_Green", "none"),
            ("initialShadingGroup", "", "none"),
            ("redSG", "", "none"),
        ])
        self.assertEqual(red, "redSG")

    def test_parameter_edit_writes_one_entry(self):
        _, shape = make_cube()
        sg = group(shape, "f[0:5]", "red", (1, 0, 0))
        m = self.model
        self.assertEqual(m.set_parameter(sg, "Rough", SCALAR, 0.3, default=0.5), 0)
        self.assertEqual(m.set_parameter(sg, "Tint", VECTOR, (1.0, 1.0, 0.0), default=(1, 1, 1, 1)), 1)
        self.assertEqual(m.set_parameter(sg, "Rough", SCALAR, 0.4, default=0.5), 0)  # same entry
        m.set_parameter(sg, "Albedo", TEXTURE, "/Game/T/T_A.T_A")
        m.set_parameter(sg, "UseTint", SWITCH, True, default=False)
        self.assertEqual(cmds.getAttr(sg + ".luvUeParams", multiIndices=True), [0, 1, 2, 3])
        self.assertAlmostEqual(cmds.getAttr(sg + ".luvUeParams[0].luvScalar"), 0.4, places=6)
        self.assertEqual(cmds.getAttr(sg + ".luvUeParams[1].luvVector")[0], (1.0, 1.0, 0.0, 1.0))
        self.assertEqual(cmds.getAttr(sg + ".luvUeParams[2].luvTexture"), "/Game/T/T_A.T_A")
        self.assertTrue(cmds.getAttr(sg + ".luvUeParams[3].luvSwitch"))

        # Back to the default removes the entry; Reset does too.
        self.assertIsNone(m.set_parameter(sg, "Rough", SCALAR, 0.5, default=0.5))
        m.reset_parameter(sg, "UseTint")
        self.assertEqual(cmds.getAttr(sg + ".luvUeParams", multiIndices=True), [1, 2])
        values = dict((p.name, p.value) for p in m.parameters(sg))
        self.assertEqual(values, {"Tint": (1.0, 1.0, 0.0, 1.0), "Albedo": "/Game/T/T_A.T_A"})
        # A new entry goes after the highest index.
        self.assertEqual(m.set_parameter(sg, "Rough", SCALAR, 0.1, default=0.5), 3)

    def test_parameters_merge_ue_defaults(self):
        result, path, params = parse_info([
            "result=ok path=/Game/M/M_P.M_P",
            "Rough\tscalar\t0.5 0 0 0\t",
            "Tint\tvector\t1 1 1 1\t",
            "Albedo\ttexture\t0 0 0 0\t/Engine/T/T_Default.T_Default",
            "UseTint\tswitch\t0 0 0 0\t",
        ])
        self.assertEqual((result, path), ("ok", "/Game/M/M_P.M_P"))
        self.assertEqual([(p.name, p.kind, p.default) for p in params], [
            ("Rough", SCALAR, 0.5), ("Tint", VECTOR, (1.0, 1.0, 1.0, 1.0)),
            ("Albedo", TEXTURE, "/Engine/T/T_Default.T_Default"), ("UseTint", SWITCH, False),
        ])
        self.assertEqual(parse_info(["result=none path="]), ("none", "", []))

    def test_assign_to_selection_makes_one_group_per_call(self):
        box, shape = make_cube()
        cmds.select(shape + ".f[0:2]")
        sg = self.model.assign_to_selection("/Game/M/M_Wood.M_Wood")
        self.assertEqual(cmds.getAttr(sg + ".luvUeMaterial"), "/Game/M/M_Wood.M_Wood")
        self.assertEqual(sorted(cmds.sets(sg, query=True)), ["box.f[0:2]"])
        cmds.select(box)
        second = self.model.assign_to_selection("/Game/M/M_Wood.M_Wood")
        self.assertNotEqual(second, sg)
        self.assertEqual(len(cmds.ls(type="shadingEngine")), 4)  # 2 defaults + 2 new
        cmds.select(clear=True)
        with self.assertRaises(RuntimeError):
            self.model.assign_to_selection("/Game/M/M_Wood.M_Wood")

    def test_clear_goes_back_to_the_default_material(self):
        _, shape = make_cube()
        sg = group(shape, "f[0:5]", "red", (1, 0, 0))
        self.model.set_parameter(sg, "Rough", SCALAR, 0.3)
        cmds.setAttr(sg + ".luvUeMaterial", "/Game/M/M_A.M_A", type="string")
        self.model.clear(sg)
        self.assertEqual(self.model.material(sg), "")
        self.assertEqual(self.model.parameters(sg), [])

    def test_material_callback_flag(self):
        cmds.liveUnrealViewport(materialCallback="import luv_materials; luv_materials._on_material_event()")
        cmds.liveUnrealViewport(materialCallback="")
        luv_materials._on_material_event()  # no window: nothing happens


if __name__ == "__main__":
    unittest.main()

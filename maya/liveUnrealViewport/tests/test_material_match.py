"""Name matching of Maya shading groups to UE materials (luv_material_match).

Pure Python: runs under mayapy with the other tests, or with any Python 3:
  python -m unittest test_material_match   (from this folder)
"""
import os
import sys
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "python"))
import luv_material_match as mm  # noqa: E402

UE = [
    "/Game/Chars/Hero/M_Skin.M_Skin",
    "/Game/Chars/Hero/MI_Skin.MI_Skin",
    "/Game/Chars/Villain/MI_Skin.MI_Skin",
    "/Game/Props/M_Chair_Wood.M_Chair_Wood",
    "/Game/Props/MI_Metal_Inst.MI_Metal_Inst",
    "/Game/Env/M_Ground.M_Ground",
    "/Game/Env/Glass.Glass",
    "/Game/Env/M_glass.M_glass",
]


class KeyTest(unittest.TestCase):
    def test_maya_keys(self):
        for name, key in (("hero:skin_SG", "skin"), ("skinSG", "skin"), ("hero1:body:Chair_Wood_MAT", "chairwood"),
                          ("M_Ground_SG", "ground"), ("MI_metal_mtl", "metal"), ("glass_Shader", "glass"),
                          ("SG", "sg"), ("lambert2SG", "lambert2"), ("Car-Paint SG", "carpaint")):
            self.assertEqual(mm.maya_key(name), key, name)

    def test_ue_keys(self):
        for path, key in (("/Game/A/MI_Skin.MI_Skin", "skin"), ("/Game/A/M_Chair_Wood.M_Chair_Wood", "chairwood"),
                          ("/Game/A/MI_Metal_Inst.MI_Metal_Inst", "metal"), ("/Game/A/MIC_Car.MIC_Car", "car"),
                          ("/Game/A/Glass.Glass", "glass"), ("/Game/A/Rock_Mat.Rock_Mat", "rock")):
            self.assertEqual(mm.ue_key(path), key, path)

    def test_namespace(self):
        self.assertEqual(mm.namespace_of("a:b:skin_SG"), "a:b")
        self.assertEqual(mm.namespace_of("skin_SG"), "")


class MatchTest(unittest.TestCase):
    def setUp(self):
        self.index = mm.Index(UE)

    def test_single_candidate(self):
        self.assertEqual(self.index.match("prop:chair_wood_SG"),
                         (mm.AUTO, "/Game/Props/M_Chair_Wood.M_Chair_Wood", ["/Game/Props/M_Chair_Wood.M_Chair_Wood"]))
        self.assertEqual(self.index.match("Metal_SG")[:2], (mm.AUTO, "/Game/Props/MI_Metal_Inst.MI_Metal_Inst"))

    def test_none(self):
        self.assertEqual(self.index.match("lambert2SG", "lambert2"), (mm.NONE, "", []))

    def test_shader_name_when_group_name_is_generic(self):
        status, path, _ = self.index.match("blinn3SG", "ground")
        self.assertEqual((status, path), (mm.AUTO, "/Game/Env/M_Ground.M_Ground"))

    def test_instance_before_material_and_shorter_path(self):
        status, path, found = self.index.match("hero:skin_SG")
        self.assertEqual(status, mm.AMBIGUOUS)
        self.assertEqual(path, "/Game/Chars/Hero/MI_Skin.MI_Skin")
        self.assertEqual(found[-1], "/Game/Chars/Hero/M_Skin.M_Skin")

    def test_folder_hint_wins(self):
        path = self.index.match("villain:skin_SG", folder="/Game/Chars/Villain")[1]
        self.assertEqual(path, "/Game/Chars/Villain/MI_Skin.MI_Skin")

    def test_exact_name_wins_over_prefix(self):
        # "Glass" (exact, no prefix) before "M_glass"; case-exact name wins.
        self.assertEqual(self.index.match("set:Glass")[1], "/Game/Env/Glass.Glass")
        self.assertEqual(self.index.match("set:M_glass")[1], "/Game/Env/M_glass.M_glass")

    def test_namespaces_give_same_result(self):
        a = self.index.match("heroA:skin_SG")
        b = self.index.match("heroB:sub:skin_SG")
        self.assertEqual(a, b)

    def test_shader_name_before_group_name(self):
        status, path, found = self.index.match("ground_SG", "glass")
        self.assertEqual(path, "/Game/Env/Glass.Glass")
        self.assertEqual(found[-1], "/Game/Env/M_Ground.M_Ground")
        self.assertEqual(status, mm.AMBIGUOUS)

    def test_shader_name_before_instance(self):
        index = mm.Index(["/Game/A/MI_Skin.MI_Skin", "/Game/A/M_Cloth.M_Cloth"])
        self.assertEqual(index.match("skin_SG", "cloth")[1], "/Game/A/M_Cloth.M_Cloth")

    def test_prefixes_and_suffixes_in_any_case(self):
        index = mm.Index(["/Game/A/M_Skin.M_Skin"])
        for shader in ("skin", "SKIN", "M_skin", "m_Skin", "MI_Skin", "skin_MAT", "Skin_mat", "skin_Mtl",
                       "skin_SHD", "Skin_Shader", "hero:M_Skin_MAT"):
            self.assertEqual(index.match("x_SG", shader)[:2], (mm.AUTO, "/Game/A/M_Skin.M_Skin"), shader)
        for group in ("skin_SG", "skinSG", "SKIN_sg", "hero:skin_SG", "M_Skin_SG"):
            self.assertEqual(index.match(group)[:2], (mm.AUTO, "/Game/A/M_Skin.M_Skin"), group)

    def test_number_maya_appends(self):
        index = mm.Index(["/Game/A/M_Skin.M_Skin", "/Game/A/MI_Eye_2.MI_Eye_2"])
        for group, shader in (("skin_SG1", ""), ("skinSG2", ""), ("blinn2SG", "skin1"), ("x", "hero:skin12"),
                              ("x", "skin_3")):
            self.assertEqual(index.match(group, shader)[:2], (mm.AUTO, "/Game/A/M_Skin.M_Skin"), (group, shader))
        # A name whose number is part of a UE name keeps it.
        self.assertEqual(index.match("x", "eye_2")[1], "/Game/A/MI_Eye_2.MI_Eye_2")
        # The number is dropped only when the full name has no candidate.
        both = mm.Index(["/Game/A/M_Skin.M_Skin", "/Game/A/M_Skin1.M_Skin1"])
        self.assertEqual(both.match("x", "skin1")[:2], (mm.AUTO, "/Game/A/M_Skin1.M_Skin1"))
        self.assertEqual(mm.maya_key_without_number("skin_SG1"), "skin")
        self.assertEqual(mm.maya_key_without_number("123"), "123")

    def test_several_folders_without_hint_is_ambiguous(self):
        index = mm.Index(["/Game/Chars/Hero/M_Skin.M_Skin", "/Game/Chars/Villain/M_Skin.M_Skin"])
        status, path, found = index.match("hero:skin_SG", "skin")
        self.assertEqual(status, mm.AMBIGUOUS)
        self.assertEqual(len(found), 2)
        self.assertEqual(index.match("hero:skin_SG", "skin", "/Game/Chars/Villain")[1],
                         "/Game/Chars/Villain/M_Skin.M_Skin")

    def test_folder_hints(self):
        hints = mm.parse_folder_hints(["hero=/Game/Chars/Hero", " villain = /Game/Chars/Villain "])
        self.assertEqual(mm.folder_for("hero:skin_SG", hints), "/Game/Chars/Hero")
        self.assertEqual(mm.folder_for("villain:body:skin_SG", hints), "/Game/Chars/Villain")
        self.assertEqual(mm.folder_for("other:skin_SG", hints), "")


class SpeedTest(unittest.TestCase):
    def test_500_groups_against_2000_materials(self):
        paths = ["/Game/Lib/F%02d/MI_Mat%04d.MI_Mat%04d" % (i % 40, i, i) for i in range(2000)]
        start = time.time()
        index = mm.Index(paths)
        results = [index.match("ns%d:Mat%04d_SG" % (i % 7, i * 3), "shader%d" % i) for i in range(500)]
        seconds = time.time() - start
        self.assertEqual(sum(1 for r in results if r[0] == mm.AUTO), 500)
        self.assertLess(seconds, 0.5)


if __name__ == "__main__":
    unittest.main()

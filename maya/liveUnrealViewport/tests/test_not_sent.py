"""Items UE does not get, Maya standalone.

`liveUnrealViewport -notSent` lists the visible scene items that are not
polygon meshes or GPU caches (NURBS, USD stages, Bifrost shapes, instancers,
particles, hair) as category / DAG path pairs. Rig controls and UI are not
listed, hidden items are not listed, and an instanced node counts once.
While the tracker runs, the list follows scene changes and a Script Editor
warning names the items once per new category.
"""
import os
import sys
import tempfile
import time
import unittest

import maya.api.OpenMaya as om
import maya.cmds as cmds

from test_meshes import PLUGIN

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
from luv_panel import LiveModel  # noqa: E402


def not_sent():
    flat = cmds.liveUnrealViewport(notSent=True) or []
    return list(zip(flat[0::2], flat[1::2]))


def categories(items):
    out = {}
    for category, _ in items:
        out[category] = out.get(category, 0) + 1
    return out


def load_or_skip(test, plugin):
    try:
        cmds.loadPlugin(plugin, quiet=True)
    except RuntimeError:
        test.skipTest("Maya plug-in %s is not available" % plugin)


def track():
    """Runs the tracker over the scene once (as a draw does)."""
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugRequest=path)
    finally:
        os.remove(path)


class NotSent(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        cmds.liveUnrealViewport(debugTrack="")  # tracker off: the list is read from the scene

    def tearDown(self):
        cmds.liveUnrealViewport(debugTrack="")

    def test_rig_and_meshes_are_not_listed(self):
        cmds.polyCube(name="body")
        cmds.polySphere(name="head")
        cmds.circle(name="ctrl")
        cmds.select(clear=True)
        cmds.joint(name="root")
        cmds.spaceLocator(name="aim")
        cmds.camera(name="shotCam")
        cmds.directionalLight(name="sun")
        cmds.curve(name="path", point=[(0, 0, 0), (1, 0, 0), (2, 1, 0), (3, 1, 0)])
        self.assertEqual(not_sent(), [])

    def test_nurbs_surface(self):
        lid = cmds.sphere(name="lid", constructionHistory=False)[0]
        cmds.nurbsPlane(name="sheet", constructionHistory=False)
        items = not_sent()
        self.assertEqual(categories(items), {"NURBS": 2})
        self.assertTrue(any(path.startswith("|lid|") for _, path in items), items)
        self.assertEqual(LiveModel.not_sent_summary(items), "NURBS 2")
        cmds.setAttr(lid + ".visibility", 0)
        self.assertEqual(categories(not_sent()), {"NURBS": 1})

    def test_hidden_layer_and_lod_visibility(self):
        a = cmds.sphere(name="a", constructionHistory=False)[0]
        b = cmds.sphere(name="b", constructionHistory=False)[0]
        cmds.sphere(name="c", constructionHistory=False)
        layer = cmds.createDisplayLayer(a, name="hiddenLayer", noRecurse=True)
        cmds.setAttr(layer + ".visibility", 0)
        cmds.setAttr(b + ".lodVisibility", 0)
        self.assertEqual([p.split("|")[1] for _, p in not_sent()], ["c"])

    def test_template_and_wireframe_meshes(self):
        cage = cmds.polyCube(name="cage", constructionHistory=False)[0]
        proxy = cmds.polySphere(name="proxy", constructionHistory=False)[0]
        cmds.polyCube(name="body", constructionHistory=False)
        cmds.setAttr(cage + ".template", True)
        shape = cmds.listRelatives(proxy, shapes=True)[0]
        cmds.setAttr(shape + ".overrideEnabled", True)
        cmds.setAttr(shape + ".overrideShading", False)
        self.assertEqual(sorted((c, p.split("|")[1]) for c, p in not_sent()),
                         [("template", "cage"), ("wireframe", "proxy")])
        cmds.setAttr(cage + ".template", False)
        self.assertEqual(categories(not_sent()), {"wireframe": 1})

    def test_instance_counts_once(self):
        lid = cmds.sphere(name="lid", constructionHistory=False)[0]
        cmds.instance(lid, name="lid2")
        self.assertEqual(categories(not_sent()), {"NURBS": 1})
        cmds.setAttr(lid + ".visibility", 0)  # the other instance still shows it
        self.assertEqual(categories(not_sent()), {"NURBS": 1})

    def test_particles_instancer_and_hair(self):
        cmds.particle(position=[(0, 0, 0), (1, 0, 0)], name="dust")
        cmds.nParticle(position=[(0, 1, 0)], name="spray")
        box = cmds.polyCube(name="pebble")[0]
        cmds.particleInstancer("dustShape", object=box)
        cmds.createNode("hairSystem", name="hairShape")
        got = categories(not_sent())
        self.assertEqual(got.get("particles"), 2, got)
        self.assertEqual(got.get("instancer"), 1, got)
        self.assertEqual(got.get("hair"), 1, got)

    def test_gpu_cache_goes_to_unreal(self):
        load_or_skip(self, "gpuCache")
        cmds.createNode("gpuCache", name="setShape")
        self.assertEqual(not_sent(), [])

    def test_usd_stage(self):
        load_or_skip(self, "mayaUsdPlugin")
        cmds.createNode("mayaUsdProxyShape", name="stageShape")
        self.assertEqual(categories(not_sent()), {"USD": 1})

    def test_bifrost_graph(self):
        load_or_skip(self, "bifrostGraph")
        cmds.createNode("bifrostGraphShape", name="bfShape")
        self.assertEqual(categories(not_sent()), {"Bifrost": 1})

    def test_show_in_viewport_option(self):
        saved = cmds.optionVar(query="luvShowNotSent") if cmds.optionVar(exists="luvShowNotSent") else None
        try:
            cmds.optionVar(remove="luvShowNotSent")
            self.assertTrue(LiveModel.show_not_sent())  # on by default
            self.assertFalse(cmds.liveUnrealViewport(showNotSent=False))
            self.assertFalse(LiveModel.show_not_sent())
            self.assertTrue(LiveModel.set_show_not_sent(True))
            self.assertTrue(LiveModel.show_not_sent())
        finally:
            cmds.optionVar(remove="luvShowNotSent")
            if saved is not None:
                cmds.optionVar(intValue=("luvShowNotSent", saved))

    def test_select_selects_transforms(self):
        cmds.sphere(name="lid", constructionHistory=False)
        picked = LiveModel.select_not_sent([p for _, p in not_sent()])
        self.assertEqual(picked, ["|lid"])
        self.assertEqual(cmds.ls(selection=True, long=True), ["|lid"])

    def test_large_scene_listing_is_fast(self):
        group = cmds.createNode("transform", name="crowd")
        for i in range(2000):
            cmds.polyCube(name="c%d" % i, constructionHistory=False)
        cmds.sphere(name="lid", constructionHistory=False)
        start = time.perf_counter()
        for _ in range(10):
            items = not_sent()
        per_call_ms = (time.perf_counter() - start) * 100.0
        self.assertEqual(categories(items), {"NURBS": 1})
        print("not-sent scan of 2000 meshes: %.2f ms" % per_call_ms)
        self.assertLess(per_call_ms, 50.0)  # a full scan, done only when the DAG changes
        del group


class WhileTracking(unittest.TestCase):
    """With the tracker running the list is its cached copy."""

    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        cmds.liveUnrealViewport(debugTrack="")
        self.warnings = []

        def on_output(message, kind, *_):
            if kind == om.MCommandMessage.kWarning and "not sent to Unreal" in message:
                self.warnings.append(message)

        self.callback = om.MCommandMessage.addCommandOutputCallback(on_output)

    def tearDown(self):
        om.MMessage.removeCallback(self.callback)
        cmds.liveUnrealViewport(debugTrack="")

    def test_list_follows_changes(self):
        cmds.polyCube(name="body")
        track()
        self.assertEqual(not_sent(), [])
        lid = cmds.sphere(name="lid", constructionHistory=False)[0]
        track()
        self.assertEqual(categories(not_sent()), {"NURBS": 1})
        cmds.setAttr(lid + ".visibility", 0)
        track()
        self.assertEqual(not_sent(), [])
        cmds.setAttr(lid + ".visibility", 1)
        track()
        self.assertEqual(categories(not_sent()), {"NURBS": 1})
        cmds.delete(lid)
        track()
        self.assertEqual(not_sent(), [])

    def test_warning_once_per_new_category(self):
        for i in range(3):
            cmds.sphere(name="lid%d" % i, constructionHistory=False)
        track()
        if not self.warnings:
            self.skipTest("Maya standalone does not report warnings to command output callbacks here")
        self.assertEqual(len(self.warnings), 1)
        self.assertIn("NURBS 3", self.warnings[0])
        self.assertIn("lid0, lid1", self.warnings[0])
        self.assertNotIn("Shape", self.warnings[0])
        for _ in range(100):
            track()
        cmds.sphere(name="lid3", constructionHistory=False)  # same category: no new warning
        track()
        self.assertEqual(len(self.warnings), 1)
        cmds.particle(position=[(0, 0, 0)], name="dust")
        track()
        self.assertEqual(len(self.warnings), 2)
        self.assertIn("particles 1", self.warnings[1])

    def test_warning_names_five_and_counts_the_rest(self):
        for i in range(8):
            cmds.sphere(name="lid%d" % i, constructionHistory=False)
        track()
        if not self.warnings:
            self.skipTest("Maya standalone does not report warnings to command output callbacks here")
        self.assertIn("lid4", self.warnings[0])
        self.assertNotIn("lid5", self.warnings[0])
        self.assertIn("and 3 more", self.warnings[0])


if __name__ == "__main__":
    unittest.main()

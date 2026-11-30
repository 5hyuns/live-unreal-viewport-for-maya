"""Plugin tests that run in Maya's standalone Python (no GUI).

Environment (set by tools/run-maya-tests.ps1):
  LUV_PLUGIN_PATH   full path of liveUnrealViewport.mll
  LUV_FAKE_UE       full path of fake-ue.exe
"""
import os
import subprocess
import time
import unittest
import uuid

import maya.cmds as cmds

PLUGIN = os.environ["LUV_PLUGIN_PATH"]
FAKE_UE = os.environ["LUV_FAKE_UE"]


def wait_until(predicate, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.02)
    return predicate()


class PluginLoad(unittest.TestCase):
    def test_load_unload(self):
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.assertTrue(cmds.pluginInfo("liveUnrealViewport", query=True, loaded=True))
        self.assertEqual(cmds.liveUnrealViewport(status=True), "disconnected")
        cmds.unloadPlugin("liveUnrealViewport")
        self.assertFalse(cmds.pluginInfo("liveUnrealViewport", query=True, loaded=True))

    def test_unknown_flag_raises(self):
        cmds.loadPlugin(PLUGIN, quiet=True)
        with self.assertRaises(TypeError):
            cmds.liveUnrealViewport(noSuchFlag=True)

    def test_later_phase_flags_are_accepted(self):
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.assertEqual(cmds.liveUnrealViewport(fullSync=True), "disconnected")  # implemented: returns the status
        with self.assertRaises(RuntimeError):  # needs a connection (test_camera_pull.py)
            cmds.liveUnrealViewport(pullCamera="persp")


class Settings(unittest.TestCase):
    """-renderWarmup and -engineWarmup are kept in optionVars."""
    NAMES = ("luvRenderWarmup", "luvEngineWarmup")

    def setUp(self):
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.saved = {n: cmds.optionVar(query=n) for n in self.NAMES if cmds.optionVar(exists=n)}
        for n in self.NAMES:
            cmds.optionVar(remove=n)

    def tearDown(self):
        for n in self.NAMES:
            cmds.optionVar(remove=n)
        for n, value in self.saved.items():
            cmds.optionVar(intValue=(n, value))

    def test_defaults(self):
        reply = cmds.liveUnrealViewport(status=True, verbose=True)
        self.assertIn("renderWarmup=16 engineWarmup=0", reply)

    def test_round_trip(self):
        self.assertEqual(cmds.liveUnrealViewport(renderWarmup=12), "renderWarmup=12 engineWarmup=0")
        self.assertEqual(cmds.liveUnrealViewport(engineWarmup=3), "renderWarmup=12 engineWarmup=3")
        self.assertEqual(cmds.optionVar(query="luvRenderWarmup"), 12)
        self.assertEqual(cmds.optionVar(query="luvEngineWarmup"), 3)
        self.assertEqual(cmds.liveUnrealViewport(renderWarmup=0, engineWarmup=0), "renderWarmup=0 engineWarmup=0")
        cmds.optionVar(intValue=("luvRenderWarmup", 5))  # set from outside, e.g. a shelf script
        self.assertIn("renderWarmup=5 ", cmds.liveUnrealViewport(status=True, verbose=True))

    def test_negative_count_fails(self):
        with self.assertRaises(RuntimeError):
            cmds.liveUnrealViewport(renderWarmup=-1)
        self.assertFalse(cmds.optionVar(exists="luvRenderWarmup"))


class Connection(unittest.TestCase):
    def setUp(self):
        # A unique object-name suffix keeps the test away from a real session.
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue and self.ue.poll() is None:
            self.ue.kill()
            self.ue.wait()

    def start_fake_ue(self):
        self.ue = subprocess.Popen([FAKE_UE, "--quiet", "--suffix", os.environ["LUV_IPC_SUFFIX"]])

    def connect_with_retry(self):
        return wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0)

    def test_connect_without_server_warns(self):
        self.assertEqual(cmds.liveUnrealViewport(connect=True), "disconnected")
        # The reason says what to do (which one depends on the editors
        # running on this machine, none of which serves the test suffix).
        reason = cmds.liveUnrealViewport(lastError=True)
        self.assertTrue("Unreal Editor" in reason and "Start Live" in reason or "another version" in reason, reason)

    def test_last_error_clears_after_a_connect(self):
        cmds.liveUnrealViewport(connect=True)
        self.assertNotEqual(cmds.liveUnrealViewport(lastError=True), "")
        self.start_fake_ue()
        self.assertTrue(self.connect_with_retry())
        self.assertEqual(cmds.liveUnrealViewport(lastError=True), "")

    def test_connect_status_disconnect(self):
        self.start_fake_ue()
        self.assertTrue(self.connect_with_retry())
        self.assertEqual(cmds.liveUnrealViewport(status=True), "connected")
        self.assertEqual(cmds.liveUnrealViewport(disconnect=True), "disconnected")
        self.assertEqual(cmds.liveUnrealViewport(status=True), "disconnected")
        # The lock is released, so connecting again works.
        self.assertTrue(self.connect_with_retry())

    def test_editor_in_use_names_the_other_client(self):
        self.start_fake_ue()
        fake_maya = os.path.join(os.path.dirname(FAKE_UE), "fake-maya.exe")
        other = subprocess.Popen([fake_maya, "--suffix", os.environ["LUV_IPC_SUFFIX"], "--mode", "interactive",
                                  "--frames", "100000", "--client-name", "Blender", "--client-version", "5.3.0"],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            # The other client holds the editor once the editor list shows it in use.
            def in_use():
                rows = cmds.liveUnrealViewport(listEditors=True) or []
                return any(r.split("	")[3] != "0" for r in rows)
            self.assertTrue(wait_until(in_use, 10.0))
            self.assertEqual(cmds.liveUnrealViewport(connect=True), "disconnected")
            self.assertIn("Blender 5.3.0 is already connected to that Unreal Editor",
                          cmds.liveUnrealViewport(lastError=True))
        finally:
            other.kill()
            other.wait()

    def test_server_exit_is_noticed_within_one_second(self):
        self.start_fake_ue()
        self.assertTrue(self.connect_with_retry())
        self.ue.kill()
        start = time.time()
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(status=True) == "disconnected", 1.0))
        self.assertLess(time.time() - start, 1.0)

    def test_unload_while_connected(self):
        self.start_fake_ue()
        self.assertTrue(self.connect_with_retry())
        cmds.unloadPlugin("liveUnrealViewport")
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.assertEqual(cmds.liveUnrealViewport(status=True), "disconnected")

    def test_deformers_run_on_the_cpu_while_connected(self):
        if "deformer" not in (cmds.evaluator(query=True, name=True) or []):
            self.skipTest("deformer evaluator not registered")
        before = cmds.evaluator(name="deformer", query=True, enable=True)
        try:
            cmds.evaluator(name="deformer", enable=True)
            self.start_fake_ue()
            self.assertTrue(self.connect_with_retry())
            self.assertFalse(cmds.evaluator(name="deformer", query=True, enable=True))
            cmds.liveUnrealViewport(disconnect=True)
            self.assertTrue(cmds.evaluator(name="deformer", query=True, enable=True))
            # Turned on by the user while connected: it stays on.
            self.assertTrue(self.connect_with_retry())
            cmds.evaluator(name="deformer", enable=True)
            cmds.liveUnrealViewport(disconnect=True)
            self.assertTrue(cmds.evaluator(name="deformer", query=True, enable=True))
            # Off before connecting: it stays off.
            cmds.evaluator(name="deformer", enable=False)
            self.assertTrue(self.connect_with_retry())
            cmds.liveUnrealViewport(disconnect=True)
            self.assertFalse(cmds.evaluator(name="deformer", query=True, enable=True))
            # Unloading the plug-in while connected turns it back on too.
            cmds.evaluator(name="deformer", enable=True)
            self.assertTrue(self.connect_with_retry())
            cmds.unloadPlugin("liveUnrealViewport")
            cmds.loadPlugin(PLUGIN, quiet=True)
            self.assertTrue(cmds.evaluator(name="deformer", query=True, enable=True))
        finally:
            cmds.evaluator(name="deformer", enable=bool(before))

    def test_cache_fills_in_the_foreground_while_connected(self):
        before = cmds.cacheEvaluator(query=True, cacheFillMode=True)
        before_pref = cmds.optionVar(query="cachedPlaybackFillType")
        try:
            cmds.cacheEvaluator(cacheFillMode="syncAsync")
            self.start_fake_ue()
            self.assertTrue(self.connect_with_retry())
            self.assertEqual(cmds.cacheEvaluator(query=True, cacheFillMode=True), "syncOnly")
            cmds.optionVar(stringValue=("cachedPlaybackFillType", "syncOnly"))  # as Maya copies it on quit
            cmds.liveUnrealViewport(disconnect=True)
            self.assertEqual(cmds.cacheEvaluator(query=True, cacheFillMode=True), "syncAsync")
            self.assertEqual(cmds.optionVar(query="cachedPlaybackFillType"), "syncAsync")
            # A mode the user picks while connected stays.
            self.assertTrue(self.connect_with_retry())
            cmds.cacheEvaluator(cacheFillMode="asyncOnly")
            cmds.liveUnrealViewport(disconnect=True)
            self.assertEqual(cmds.cacheEvaluator(query=True, cacheFillMode=True), "asyncOnly")
            # Unloading the plug-in while connected puts the mode back too.
            cmds.cacheEvaluator(cacheFillMode="syncAsync")
            self.assertTrue(self.connect_with_retry())
            cmds.unloadPlugin("liveUnrealViewport")
            cmds.loadPlugin(PLUGIN, quiet=True)
            self.assertEqual(cmds.cacheEvaluator(query=True, cacheFillMode=True), "syncAsync")
        finally:
            cmds.cacheEvaluator(cacheFillMode=before)
            if before_pref:
                cmds.optionVar(stringValue=("cachedPlaybackFillType", before_pref))
            else:
                cmds.optionVar(remove="cachedPlaybackFillType")

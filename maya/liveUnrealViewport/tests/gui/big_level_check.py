"""Large level check: how a level with thousands of actors comes into Maya's
outliner and how Maya responds with them listed.

Started by tools/run-e2e-check.ps1 -Script big_level_check.py
-Level /Game/LuvTests/L_BigLevel1000 (or L_BigLevel5000, or a small level for
comparison) with LUV_BIG_COUNT set to the level's grid count (1000, 5000; 0
for a level without the grid). Scored by analyze_big_level.py.

Steps:
  list     from the connect until the |UE_Level group stops growing: time and
           node count; the grid's outliner folders (Grid/Rows_000 ...)
  orbit    120 camera steps around the grid, each step waits for Maya's
           event loop: time between steps (Maya's redraw with the list)
  click    a real mouse click on the grid cube in the middle selects its node
  box      a drag box over the middle of the grid selects the cubes in it
  pick     -pickUeActors at the centre, ten times (UE's pick alone)

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT, LUV_GUI_SCRIPT, LUV_EDITOR_PID,
LUV_BIG_COUNT.
"""
import json
import math
import os
import sys
import time
import traceback

import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
import level_click_check as L  # noqa: E402
from luv_time_scene import connect, make_panel  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
COUNT = int(os.environ.get("LUV_BIG_COUNT", "0"))
SPACING = 150.0


def grid_side():
    return int(math.ceil(math.sqrt(COUNT))) if COUNT else 0


def cube_point(row, column):
    """A grid cube's centre in Maya (Y up): UE (x, y, z) is Maya (x, z, y)."""
    half = (grid_side() - 1) * SPACING / 2.0
    return column * SPACING - half, 25.0, row * SPACING - half


def actor_count():
    return len(cmds.ls(type="luvLevelActor") or [])


def percentile(values, p):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(round(p * (len(ordered) - 1))))] if ordered else 0.0


def steps(result, camera, panel, window):
    start = time.time()
    result["connected"] = connect()
    # The list arrives in pieces; it is complete once the count holds for 3 s.
    last_count, last_change, first_seen = -1, time.time(), None
    while time.time() - start < 180.0:
        n = actor_count()
        if n and first_seen is None:
            first_seen = time.time() - start
        if n != last_count:
            last_count, last_change = n, time.time()
        elif n and time.time() - last_change > 3.0:
            break
        yield 0.05
    result["list"] = {"count": last_count, "first_seconds": first_seen,
                      "complete_seconds": last_change - start,
                      "folders": sorted(cmds.listRelatives("|UE_Level|Grid", children=True) or [])
                      if cmds.objExists("|UE_Level|Grid") else []}

    side = grid_side()
    middle = side // 2
    centre = cube_point(middle, middle) if side else (0.0, 0.0, 0.0)
    cmds.viewPlace(camera, eye=(centre[0], 900, centre[2] + 900), lookAt=centre)
    cmds.select(clear=True)
    cmds.setToolTo("selectSuperContext")
    L.front(window)
    yield 3.0
    screen = L.Screen(panel)

    # Orbit: each step is a camera move and one pass of Maya's event loop.
    gaps, previous = [], time.time()
    for i in range(120):
        angle = 2.0 * math.pi * i / 120.0
        cmds.viewPlace(camera, eye=(centre[0] + 1270 * math.sin(angle), 900, centre[2] + 1270 * math.cos(angle)),
                       lookAt=centre)
        yield 0.001
        now = time.time()
        gaps.append((now - previous) * 1000.0)
        previous = now
    result["orbit_ms"] = {"median": percentile(gaps, 0.5), "p95": percentile(gaps, 0.95), "max": max(gaps)}
    cmds.viewPlace(camera, eye=(centre[0], 900, centre[2] + 900), lookAt=centre)
    yield 3.0

    if side:
        label = "LuvGrid_%03d_%03d" % (middle, middle)
        node = L.node_of(label)
        ms, ok = yield from L.click_and_wait(screen.world(*centre), lambda: L.selection() == [node])
        result["click"] = {"ms": ms, "ok": ok, "node": node, "selection": L.selection()}
        cmds.select(clear=True)
        yield 0.5
        # A box over the 3 x 3 cubes around the middle.
        p = screen.world(*cube_point(middle - 1, middle - 1))
        q = screen.world(*cube_point(middle + 1, middle + 1))
        pad = 12
        a = (min(p[0], q[0]) - pad, min(p[1], q[1]) - pad)
        b = (max(p[0], q[0]) + pad, max(p[1], q[1]) + pad)
        ms, ok = yield from L.drag_and_wait(a, b, lambda: len(L.selection()) >= 9)
        names = [s.rsplit("|", 1)[-1] for s in L.selection()]
        result["box"] = {"ms": ms, "ok": ok, "count": len(names), "selection": names[:20]}
        cmds.select(clear=True)

    times = []
    for _ in range(10):
        reply = cmds.liveUnrealViewport(pickUeActors="0.499 0.499 0.501 0.501 1")
        times.append(float(reply[-1]))
        yield 0.1
    result["pick_ms"] = times
    result["ok"] = True


def run():
    result = {"ok": False, "grid": COUNT}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["plugin"] = cmds.pluginInfo("liveUnrealViewport", query=True, path=True)
        cmds.file(new=True, force=True)
        camera, _ = cmds.camera(name="luvBigCam", farClipPlane=100000)
        window, panel = make_panel(camera, "big level")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
    except Exception:
        result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)
        return

    def guarded():
        try:
            yield from steps(result, camera, panel, window)
        except Exception:
            result["error"] = traceback.format_exc()
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2, default=str)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)

    L.DRIVER = L.Driver(guarded())  # kept alive with its timer
    L.DRIVER.start()


if __name__ == "__main__":
    maya.utils.executeDeferred(run)

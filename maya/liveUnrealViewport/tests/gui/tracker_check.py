"""Check: does the tracker see every animated mesh change during playback?

Started by tools/run-maya-gui-check.ps1 -Script tracker_check.py. Runs inside
interactive Maya with the liveUnrealViewportOverride renderer on the panel
(no UE connection is needed: the tracker runs on every draw of the override).

Scene, built here:
  skinCyl    cylinder on three joints (skinCluster), joint rotation keyed
  blendSph   sphere with a blendShape target, weight keyed
  latCube    cube inside a lattice, lattice transform keyed (ffd)
  staticBox  never changes
  exprBox    cube moved by an expression (transform only)

Reference: DG mode, Cached Playback off, every frame set with currentTime
and drawn once. Then for each evaluation setup (EM mode DG / Serial /
Parallel x Cached Playback off / on) the range is played with "play every
frame" (twice when caching, so the second pass reads from the cache) and the
tracker records every draw. For each setup the result says:
  poseOk          every animated mesh matches the reference on every frame drawn
  missingFrames   frames of 1..48 that were never drawn
  dirtyMissed     frames where a mesh changed but no dirty callback fired
  timeSetMissed   frames where a mesh changed but the time-dependent set
                  did not cover it (mesh not in the set, or no time change)
  staticFlagged   draws where the static mesh was marked dirty
  mapOk           every animated mesh read through its point map (the mesh's
                  own points) gives the same positions as the extractor
Results: <LUV_GUI_OUT>/result.json plus the raw record files.
"""
import json
import os
import time
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils

FIRST, LAST = 1, 48
ANIMATED = ["skinCylShape", "blendSphShape", "latCubeShape", "exprBoxShape"]
STATIC = "staticBoxShape"


def build_scene():
    cmds.file(new=True, force=True)
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST)

    cyl = cmds.polyCylinder(name="skinCyl", radius=2, height=20, subdivisionsY=10)[0]
    cmds.xform(cyl, translation=(-15, 10, 0))
    cmds.select(clear=True)
    j1 = cmds.joint(position=(-15, 0, 0))
    j2 = cmds.joint(position=(-15, 10, 0))
    cmds.joint(position=(-15, 20, 0))
    cmds.skinCluster(j1, cyl, toSelectedBones=False, maximumInfluences=2)
    cmds.setKeyframe(j2, attribute="rotateZ", time=FIRST, value=0)
    cmds.setKeyframe(j2, attribute="rotateZ", time=LAST, value=70)

    sph = cmds.polySphere(name="blendSph", radius=4)[0]
    cmds.xform(sph, translation=(-3, 5, 0))
    target = cmds.duplicate(sph, name="blendSphTarget")[0]
    cmds.scale(1.0, 2.0, 1.0, target + ".vtx[*]", relative=True)
    bs = cmds.blendShape(target, sph)[0]
    cmds.delete(target)
    cmds.setKeyframe(bs, attribute="w[0]", time=FIRST, value=0)
    cmds.setKeyframe(bs, attribute="w[0]", time=LAST, value=1)

    cube = cmds.polyCube(name="latCube", width=6, height=6, depth=6, subdivisionsX=4, subdivisionsY=4,
                         subdivisionsZ=4)[0]
    cmds.xform(cube, translation=(10, 5, 0))
    _, lattice, _ = cmds.lattice(cube, divisions=(2, 3, 2), objectCentered=True)
    cmds.setKeyframe(lattice, attribute="translateY", time=FIRST, value=5)
    cmds.setKeyframe(lattice, attribute="translateY", time=LAST, value=9)

    box = cmds.polyCube(name="staticBox", width=3, height=3, depth=3)[0]
    cmds.xform(box, translation=(0, -8, 0))

    expr = cmds.polyCube(name="exprBox", width=3, height=3, depth=3)[0]
    cmds.expression(string="exprBox.translateX = 20 + 5 * sin(time * 3);")


def set_caching(enabled):
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    CachePreferences().cache_mgr.enabled = enabled


def caching_enabled():
    from maya.plugin.evaluator.cache_preferences import CachePreferences
    return bool(CachePreferences().cache_mgr.enabled)


def wait_for_cache():
    # Let the background fill finish; keep drawing so idle work runs.
    for flags in ({"waitForCache": 30},):
        try:
            cmds.cacheEvaluator(**flags)
            return "cacheEvaluator -waitForCache"
        except Exception:
            pass
    end = time.time() + 5
    while time.time() < end:
        cmds.refresh(currentView=True, force=True)
        time.sleep(0.05)
    return "slept 5 s"


def read_records(path):
    rows = []
    with open(path) as f:
        header = f.readline().split()[2:]
        for line in f:
            p = line.split()
            rows.append({
                "frame": round(float(p[0])),
                "mesh": p[1],
                "geoDirty": p[2] == "1",
                "xformDirty": p[3] == "1",
                "timeDep": p[4] == "1",
                "timeChanged": p[5] == "1",
                "hash": p[6],
                "sum": float(p[7]),
                "matrix": [float(v) for v in p[8:24]],
                "micros": int(p[24]),
                "mapHash": p[25] if len(p) > 25 else None,
            })
    return header, rows


def same_pose(a, b):
    if a["hash"] != b["hash"] and abs(a["sum"] - b["sum"]) > 1e-3 * max(1.0, abs(b["sum"])):
        return False
    return all(abs(x - y) < 1e-4 for x, y in zip(a["matrix"], b["matrix"]))


def map_mismatches(rows, meshes):
    """Draws of the given meshes where the positions read through the point
    map differ from the extracted ones (a map hash of 0: no map yet)."""
    return [(r["frame"], r["mesh"]) for r in rows
            if r["mesh"] in meshes and r["mapHash"] not in (None, "0" * 16) and r["mapHash"] != r["hash"]]


def map_compared(rows, meshes):
    return sum(1 for r in rows if r["mesh"] in meshes and r["mapHash"] not in (None, "0" * 16))


def record_reference(out, panel):
    cmds.evaluationManager(mode="off")
    set_caching(False)
    path = os.path.join(out, "reference.txt")
    cmds.currentTime(FIRST)
    cmds.liveUnrealViewport(debugTrack=path)
    for f in range(FIRST, LAST + 1):
        cmds.currentTime(f)
        cmds.refresh(currentView=True, force=True)
    cmds.liveUnrealViewport(debugTrack="")
    _, rows = read_records(path)
    ref = {}
    for r in rows:
        ref[(r["frame"], r["mesh"])] = r  # the last draw of a frame wins
    return ref


def play_once():
    cmds.currentTime(FIRST)
    cmds.refresh(currentView=True, force=True)
    cmds.play(forward=True, wait=True)


def run_setup(out, mode, cached, ref):
    cmds.evaluationManager(mode=mode)
    set_caching(cached)
    name = "%s-%s" % (mode, "cache" if cached else "nocache")
    info = {"emMode": cmds.evaluationManager(query=True, mode=True)[0], "cachingOn": caching_enabled()}
    passes = 2 if cached else 1
    rows = []
    for p in range(passes):
        if cached and p == 1:
            info["cacheWait"] = wait_for_cache()
        path = os.path.join(out, "%s-pass%d.txt" % (name, p + 1))
        cmds.currentTime(FIRST)
        header = cmds.liveUnrealViewport(debugTrack=path) or []
        play_once()
        cmds.liveUnrealViewport(debugTrack="")
        info["timeDependent"] = sorted(header)
        _, pass_rows = read_records(path)
        for r in pass_rows:
            r["pass"] = p + 1
        rows += pass_rows

    result = dict(info)
    result["draws"] = len(rows) // 5
    for p in range(1, passes + 1):
        prow = [r for r in rows if r["pass"] == p]
        drawn = {r["frame"] for r in prow}
        mismatches, dirty_missed, time_missed = [], [], []
        prev = {}
        for r in prow:
            key = (r["frame"], r["mesh"])
            if r["mesh"] in ANIMATED and key in ref and not same_pose(r, ref[key]):
                mismatches.append(key)
            last = prev.get(r["mesh"])
            if last is not None and not same_pose(r, last):
                if not (r["geoDirty"] or r["xformDirty"]):
                    dirty_missed.append(key)
                if not (r["timeDep"] and r["timeChanged"]):
                    time_missed.append(key)
            prev[r["mesh"]] = r
        map_bad = map_mismatches(prow, ANIMATED)
        result["pass%d" % p] = {
            "mapOk": not map_bad,
            "mapMismatchCount": len(map_bad),
            "mapCompared": map_compared(prow, ANIMATED),
            "mapMismatches": map_bad[:10],
            "poseOk": not mismatches,
            "mismatches": mismatches[:20],
            "mismatchCount": len(mismatches),
            "missingFrames": sorted(set(range(FIRST, LAST + 1)) - drawn),
            "dirtyMissed": len(dirty_missed),
            "dirtyMissedExamples": dirty_missed[:10],
            "timeSetMissed": len(time_missed),
            "timeSetMissedExamples": time_missed[:10],
            "staticFlagged": sum(1 for r in prow if r["mesh"] == STATIC and (r["geoDirty"] or r["xformDirty"])),
        }
    return name, result


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        build_scene()
        mel.eval('setNamedPanelLayout "Single Perspective View"')
        panel = "modelPanel4"
        cmds.modelEditor(panel, edit=True, grid=False, displayAppearance="smoothShaded",
                         rendererOverrideName="liveUnrealViewportOverride")
        cmds.setFocus(panel)
        cmds.viewFit("persp", all=True)
        cmds.playbackOptions(loop="once", playbackSpeed=0, maxPlaybackSpeed=0)

        ref = record_reference(out, panel)
        result["referenceFrames"] = len({k[0] for k in ref})
        setups = {}
        for mode in ("off", "serial", "parallel"):
            for cached in (False, True):
                name, r = run_setup(out, mode, cached, ref)
                setups[name] = r
        result["setups"] = setups
        result["device"] = os.environ.get("MAYA_VP2_DEVICE_OVERRIDE", "default")
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


if __name__ == "__main__":  # run by the GUI runner; gpu_override_check imports the helpers
    with open(os.path.join(os.environ["LUV_GUI_OUT"], "started.txt"), "w") as _marker:
        _marker.write("tracker_check started\n")
    maya.utils.executeDeferred(run)

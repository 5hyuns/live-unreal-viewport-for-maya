"""Check: extraction under GPU override (deformers evaluated on the GPU).

Started by tools/run-maya-gui-check.ps1 -Script gpu_override_check.py. Two meshes of
about 50k triangles each: a skinned cylinder (joint rotation keyed) and a
sphere with a keyed blendShape weight. Reference: DG mode, frame by frame.
Then in Parallel mode, with GPU override off and on, and Cached Playback
off and on, the range is played with "play every frame" and the tracker
records every draw, including the time spent extracting each mesh.

Result per setup: poseOk (every drawn frame matches the reference), the
mean and maximum extraction time per mesh (first draw excluded), and what
Maya reports about the deformer evaluator.
Results: <LUV_GUI_OUT>/result.json plus the raw record files.
"""
import json
import os
import sys
import traceback

import maya.cmds as cmds
import maya.mel as mel
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
import tracker_check  # noqa: E402  (helpers only; it runs nothing on import)

FIRST, LAST = tracker_check.FIRST, tracker_check.LAST
MESHES = ["skinCylShape", "blendSphShape"]


def build_scene():
    cmds.file(new=True, force=True)
    cmds.playbackOptions(minTime=FIRST, maxTime=LAST, animationStartTime=FIRST, animationEndTime=LAST)

    cyl = cmds.polyCylinder(name="skinCyl", radius=3, height=30, subdivisionsAxis=200, subdivisionsHeight=125)[0]
    cmds.xform(cyl, translation=(-10, 15, 0))
    cmds.select(clear=True)
    j1 = cmds.joint(position=(-10, 0, 0))
    j2 = cmds.joint(position=(-10, 15, 0))
    cmds.joint(position=(-10, 30, 0))
    cmds.skinCluster(j1, cyl, toSelectedBones=False, maximumInfluences=2)
    cmds.setKeyframe(j2, attribute="rotateZ", time=FIRST, value=0)
    cmds.setKeyframe(j2, attribute="rotateZ", time=LAST, value=70)

    sph = cmds.polySphere(name="blendSph", radius=6, subdivisionsX=200, subdivisionsY=125)[0]
    cmds.xform(sph, translation=(10, 8, 0))
    target = cmds.duplicate(sph, name="blendSphTarget")[0]
    cmds.scale(1.0, 2.0, 1.0, target + ".vtx[*]", relative=True)
    bs = cmds.blendShape(target, sph)[0]
    cmds.delete(target)
    cmds.setKeyframe(bs, attribute="w[0]", time=FIRST, value=0)
    cmds.setKeyframe(bs, attribute="w[0]", time=LAST, value=1)
    return {m: cmds.polyEvaluate(m.replace("Shape", ""), triangle=True) for m in MESHES}


def deformer_report():
    report = {}
    try:
        report["enabled"] = cmds.evaluator(name="deformer", query=True, enable=True)
    except Exception as e:
        report["enabled"] = "query failed: %s" % e
    # Nodes the deformer evaluator has taken over (evaluated on the GPU).
    # The graph is built on the first evaluation, so step one frame first.
    try:
        cmds.currentTime(FIRST + 1)
        cmds.currentTime(FIRST)
        clusters = cmds.evaluator(name="deformer", query=True, clusters=True) or []
        report["gpuNodes"] = sorted({n for n in clusters if not str(n).isdigit()})
    except Exception as e:
        report["gpuNodes"] = "query failed: %s" % e
    return report


def timing(rows, mesh):
    values = [r["micros"] for r in rows if r["mesh"] == mesh][1:]
    if not values:
        return None
    return {"meanMs": round(sum(values) / len(values) / 1000.0, 3), "maxMs": round(max(values) / 1000.0, 3)}


def run_setup(out, gpu, cached, ref):
    cmds.evaluationManager(mode="parallel")
    cmds.evaluator(name="deformer", enable=gpu)
    tracker_check.set_caching(cached)
    name = "parallel-%s-%s" % ("gpu" if gpu else "cpu", "cache" if cached else "nocache")
    result = {"cachingOn": tracker_check.caching_enabled(), "deformer": deformer_report()}
    passes = 2 if cached else 1
    for p in range(1, passes + 1):
        if cached and p == 2:
            result["cacheWait"] = tracker_check.wait_for_cache()
        path = os.path.join(out, "%s-pass%d.txt" % (name, p))
        cmds.currentTime(FIRST)
        cmds.liveUnrealViewport(debugTrack=path)
        tracker_check.play_once()
        cmds.liveUnrealViewport(debugTrack="")
        _, rows = tracker_check.read_records(path)
        mismatches = [(r["frame"], r["mesh"]) for r in rows
                      if (r["frame"], r["mesh"]) in ref and not tracker_check.same_pose(r, ref[(r["frame"], r["mesh"])])]
        drawn = {r["frame"] for r in rows}
        map_bad = tracker_check.map_mismatches(rows, MESHES)
        result["pass%d" % p] = {
            # With deformers on the GPU the CPU mesh is not updated, so the
            # map is expected to differ there; the tracker extracts instead.
            "mapOk": not map_bad,
            "mapMismatchCount": len(map_bad),
            "mapCompared": tracker_check.map_compared(rows, MESHES),
            "poseOk": not mismatches,
            "mismatchCount": len(mismatches),
            "mismatches": mismatches[:10],
            "missingFrames": sorted(set(range(FIRST, LAST + 1)) - drawn),
            "extract": {m: timing(rows, m) for m in MESHES},
        }
    return name, result


def run():
    out = os.environ["LUV_GUI_OUT"]
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        result["triangles"] = build_scene()
        mel.eval('setNamedPanelLayout "Single Perspective View"')
        panel = "modelPanel4"
        cmds.modelEditor(panel, edit=True, grid=False, displayAppearance="smoothShaded",
                         rendererOverrideName="liveUnrealViewportOverride")
        cmds.setFocus(panel)
        cmds.viewFit("persp", all=True)
        cmds.playbackOptions(loop="once", playbackSpeed=0, maxPlaybackSpeed=0)

        cmds.evaluator(name="deformer", enable=False)
        ref = tracker_check.record_reference(out, panel)
        result["referenceFrames"] = len({k[0] for k in ref})
        setups = {}
        for gpu in (False, True):
            for cached in (False, True):
                name, r = run_setup(out, gpu, cached, ref)
                setups[name] = r
        result["setups"] = setups
        result["device"] = os.environ.get("MAYA_VP2_DEVICE_OVERRIDE", "default")
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        try:
            cmds.evaluator(name="deformer", enable=False)
        except Exception:
            pass
        with open(os.path.join(out, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


if __name__ == "__main__":
    with open(os.path.join(os.environ["LUV_GUI_OUT"], "started.txt"), "w") as _marker:
        _marker.write("gpu_override_check started\n")
    maya.utils.executeDeferred(run)

"""Scores the results of rig_scene_check.py.

  python analyze_rig_scene.py <result folder>        (needs Pillow, numpy and scipy)

playback  per row: Maya fps, UE fps, lag, request and UE times. A row with
          the override passes when the UE image keeps up with Maya
          (ueFps >= 0.9 x drawFps) and, at real time, Maya reaches 23.5 fps
          when Maya alone does.
scrub     each jump's time from the time change to its UE frame on screen,
          and the part of it after Maya finished setting the time (Maya's
          own evaluation is not the viewport's); passes when that part is
          within 150 ms for every jump, and the last frame of the timeline
          drag shows within 150 ms of the drag's end.
match     the UE mask (finite depth of ue_<frame>.pfm) against Maya's own
          drawing (maya_<frame>.png, anything brighter than the black
          background): IoU >= 0.98 and outlines within 2 px.

Writes <folder>/rig_scores.json and match/diff_<frame>.png (white: both,
red: UE only, cyan: Maya only). Exit code 0 when all pass.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

from analyze_deform import outline_distance, read_pfm

MIN_IOU = 0.98
MAX_OUTLINE_PX = 2
MAX_AFTER_MAYA_MS = 150.0
REALTIME_FPS = 23.5


def match(folder, frame):
    depth = read_pfm(os.path.join(folder, "ue_%04d.pfm" % frame))
    rgb = np.asarray(Image.open(os.path.join(folder, "maya_%04d.png" % frame)).convert("RGB")).astype(np.int16)
    ue = np.isfinite(depth)
    maya = rgb.max(axis=2) > 12
    if ue.shape != maya.shape:
        return {"frame": frame, "error": "size differs", "pass": False}
    union = int((ue | maya).sum())
    iou = float((ue & maya).sum()) / union if union else 0.0
    d = max(outline_distance(ue, maya), outline_distance(maya, ue))
    diff = np.zeros(ue.shape + (3,), np.uint8)
    diff[ue & maya] = (255, 255, 255)
    diff[ue & ~maya] = (255, 0, 0)
    diff[maya & ~ue] = (0, 255, 255)
    Image.fromarray(diff).save(os.path.join(folder, "diff_%04d.png" % frame))
    return {"frame": frame, "iou": round(iou, 5), "outlinePx": d, "ueOnly": int((ue & ~maya).sum()),
            "mayaOnly": int((maya & ~ue).sum()), "pass": bool(union and iou >= MIN_IOU and d <= MAX_OUTLINE_PX)}


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        r = json.load(f)
    print("scene: %s" % json.dumps(r.get("scene", {})))
    if not r.get("ok"):
        print("rig_scene_check did not finish:\n" + r.get("error", "(no error text)"))
        return 1
    scores = {"playback": [], "pass": True}
    maya_only = {row["name"].split("_", 1)[1]: row["mayaFps"] for row in r["playback"] if row["name"].startswith("mayaOnly")}
    for row in r["playback"]:
        ok = True
        if "ueFps" in row:
            ok = row["ueFps"] >= 0.9 * row["drawFps"]
            if row["realtime"] and maya_only.get("realtime", 0) >= REALTIME_FPS:
                ok = ok and row["mayaFps"] >= REALTIME_FPS
        row["pass"] = ok
        scores["pass"] &= ok
        print("%-26s maya %6.1f fps  draw %6s  UE %6s fps  lag %5s  extract %6s  write %6s  UE apply %6s render %6s ms  %s" % (
            row["name"], row["mayaFps"], row.get("drawFps", "-"), row.get("ueFps", "-"), row.get("lagDraws", "-"),
            row.get("ms", {}).get("extract", "-"), row.get("ms", {}).get("write", "-"),
            row.get("ms", {}).get("ueApply", "-"), row.get("ms", {}).get("ueRender", "-"), "PASS" if ok else "FAIL"))
        scores["playback"].append(row)

    shown = [j["shownMs"] for j in r["scrub"]]
    after = [None if j["shownMs"] is None else round(j["shownMs"] - j["setTimeMs"], 2) for j in r["scrub"]]
    scrub_ok = all(a is not None and a <= MAX_AFTER_MAYA_MS for a in after)
    drag = r["drag"]
    drag_ok = drag["lastFrameShownMs"] is not None and drag["lastFrameShownMs"] <= MAX_AFTER_MAYA_MS
    print("scrub jumps: ms to UE frame %s, Maya setting the time %s, after Maya %s  %s" % (
        shown, [j["setTimeMs"] for j in r["scrub"]], after, "PASS" if scrub_ok else "FAIL"))
    print("drag 60 frames: UE frames during %d, draws %d, last frame shown %s ms  %s" % (
        drag["ueFramesDuring"], drag["draws"], drag["lastFrameShownMs"], "PASS" if drag_ok else "FAIL"))
    scores["scrub"] = {"shownMs": shown, "afterMayaMs": after, "pass": scrub_ok}
    scores["drag"] = dict(drag, **{"pass": drag_ok})
    scores["pass"] &= scrub_ok and drag_ok

    scores["match"] = []
    for shot in r["match"]:
        s = match(os.path.join(folder, "match"), shot["frame"])
        scores["match"].append(s)
        scores["pass"] &= s["pass"]
        print("match frame %3d  IoU %.4f  outline %s px  UE-only %6s  Maya-only %6s  %s" % (
            s["frame"], s.get("iou", 0), s.get("outlinePx"), s.get("ueOnly"), s.get("mayaOnly"),
            "PASS" if s["pass"] else "FAIL"))
    with open(os.path.join(folder, "rig_scores.json"), "w") as f:
        json.dump(scores, f, indent=2)
    print("rig scene " + ("PASS" if scores["pass"] else "FAIL"))
    return 0 if scores["pass"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

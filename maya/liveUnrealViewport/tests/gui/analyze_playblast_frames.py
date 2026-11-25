"""Scores the frames written by playblast_frames_check.py.

  python analyze_playblast_frames.py <result folder>        (needs Pillow, numpy and scipy)

For every frame 1-100:
  actor      the UE time test actor (green in ue/ue_<frame>.png) against its
             Maya twin (green in maya/frame.<frame>.png): their centroids lie
             within 1 px
  character  UE: pixels with finite depth (ue/ue_<frame>.pfm) apart from the
             actor; Maya: the red pixels of maya/frame.<frame>.png. Both
             within a box around the Maya character. Every outline pixel of
             either mask lies within 1 px of the other mask's outline (IoU is
             reported).
The check also needs every frame to have a saved UE frame of that Maya frame.
Writes <folder>/g4_scores.json. Exit code 0 when all frames pass.

The check is judged on a run with UE's anti-aliasing off
  tools/run-e2e-check.ps1 -Script playblast_frames_check.py -Level /Game/LuvTests/L_TimeTest
      -UeArgs '-ExecCmds="r.AntiAliasingMethod 0"' -Tag noaa
since temporal anti-aliasing moves the edges of a moving object by up to
about 1.5 px; a run with the default anti-aliasing is reported alongside.
A one-frame time error moves the actor 4-6 px in this scene.
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

from analyze_deform import outline_distance, read_pfm

MAX_CENTROID_PX = 1.0
MAX_OUTLINE_PX = 1


def rgb(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def green(img):
    r, g, b = img[..., 0], img[..., 1], img[..., 2]
    return (g > 100) & (g > 2 * r) & (g > 2 * b)


def red(img):
    r, g, b = img[..., 0], img[..., 1], img[..., 2]
    return (r > 100) & (r > 2 * g) & (r > 2 * b)


def centroid(mask):
    ys, xs = np.nonzero(mask)
    return (float(xs.mean()), float(ys.mean())) if len(xs) else None


def score(folder, frame):
    ue_png = os.path.join(folder, "ue", "ue_%04d.png" % frame)
    ue_pfm = os.path.join(folder, "ue", "ue_%04d.pfm" % frame)
    maya_png = os.path.join(folder, "maya", "frame.%04d.png" % frame)
    for p in (ue_png, ue_pfm, maya_png):
        if not os.path.exists(p):
            return {"frame": frame, "pass": False, "error": "missing " + os.path.relpath(p, folder)}
    ue_rgb, maya_rgb, depth = rgb(ue_png), rgb(maya_png), read_pfm(ue_pfm)
    if ue_rgb.shape != maya_rgb.shape or depth.shape != ue_rgb.shape[:2]:
        return {"frame": frame, "pass": False, "error": "sizes differ"}

    ue_actor, maya_actor = green(ue_rgb), green(maya_rgb)
    cu, cm = centroid(ue_actor), centroid(maya_actor)
    shift = float(np.hypot(cu[0] - cm[0], cu[1] - cm[1])) if cu and cm else float("inf")

    maya_char = red(maya_rgb)
    ys, xs = np.nonzero(maya_char)
    box = np.zeros_like(maya_char)
    if len(xs):
        box[max(0, ys.min() - 30):ys.max() + 31, max(0, xs.min() - 30):xs.max() + 31] = True
    actor_zone = ndimage.binary_dilation(ue_actor, iterations=3)
    ue_char = np.isfinite(depth) & ~actor_zone & box
    maya_char &= box
    union = int((ue_char | maya_char).sum())
    iou = float((ue_char & maya_char).sum()) / union if union else 0.0
    d = max(outline_distance(ue_char, maya_char), outline_distance(maya_char, ue_char))
    return {
        "frame": frame,
        "ueActor": [round(v, 2) for v in cu] if cu else None,
        "mayaActor": [round(v, 2) for v in cm] if cm else None,
        "actorShiftPx": round(shift, 3),
        "characterIoU": round(iou, 5),
        "characterOutlinePx": d,
        "pass": bool(shift <= MAX_CENTROID_PX and union > 0 and d <= MAX_OUTLINE_PX),
    }


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("playblast_frames_check did not finish:\n" + result.get("error", "(no error text)"))
        return 1
    saves = [s for s in result.get("ueSaves", []) if s != "none"]
    seqs = [int(float(s.split()[1])) for s in saves]
    saved_frames = sorted({int(round(float(s.split()[0]))) for s in saves})
    frames = list(range(result["first"], result["last"] + 1))
    rows = [score(folder, f) for f in frames]
    ok = all(r["pass"] for r in rows) and saved_frames == frames
    shifts = [r["actorShiftPx"] for r in rows if "actorShiftPx" in r]
    outlines = [r["characterOutlinePx"] for r in rows if "characterOutlinePx" in r]
    ious = [r["characterIoU"] for r in rows if "characterIoU" in r]
    for r in rows:
        if not r["pass"]:
            print("frame %3d FAIL %s" % (r["frame"], r.get("error") or r))
    print("settings %s; UE playblast %.1f s, Maya playblast %.1f s" % (
        result.get("settings"), result.get("ueSeconds", 0), result.get("mayaSeconds", 0)))
    print("saved UE frames: %d (Maya frames %s..%s, seqs %s..%s, consecutive: %s)" % (
        len(saves), saved_frames[0] if saved_frames else "-", saved_frames[-1] if saved_frames else "-",
        seqs[0] if seqs else "-", seqs[-1] if seqs else "-", seqs == list(range(seqs[0], seqs[0] + len(seqs))) if seqs else False))
    print("actor centroid shift: max %.3f px, mean %.3f px" % (max(shifts), sum(shifts) / len(shifts)))
    print("character outline: max %d px; IoU min %.4f" % (max(outlines), min(ious)))
    print("frames passing: %d of %d" % (sum(r["pass"] for r in rows), len(rows)))
    with open(os.path.join(folder, "g4_scores.json"), "w") as f:
        json.dump({"pass": ok, "frames": rows}, f, indent=2)
    print("playblast frames " + ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

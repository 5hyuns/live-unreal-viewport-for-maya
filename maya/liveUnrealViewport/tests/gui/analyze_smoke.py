"""Scores the output of smoke_check.py (tools/smoke-test.ps1).

  python analyze_smoke.py <result folder> <dist folder>   (needs Pillow, numpy and scipy)

Passes when:
  - the plug-in and luv_menu were loaded from the dist folder, the menu
    exists, Connect to UE connected and a UE frame was saved for the panel;
  - the playblast kept a UE frame of every Maya frame 1-10;
  - in every frame the character in UE (pixels with finite depth, on a
    level without geometry) and in Maya's own drawing (red) have outlines within 1 px of
    each other;
  - the character changes shape between the first and the last frame in UE.
Writes <folder>/smoke_scores.json. Exit code 0 on a pass.
UE runs with anti-aliasing off (tools/smoke-test.ps1), since temporal
anti-aliasing moves the edges of a moving object by up to about 1.5 px.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

from analyze_deform import outline_distance, read_pfm

MAX_OUTLINE_PX = 1
MAX_FIRST_LAST_IOU = 0.95


def red(path):
    img = np.asarray(Image.open(path).convert("RGB")).astype(np.int16)
    r, g, b = img[..., 0], img[..., 1], img[..., 2]
    return (r > 100) & (r > 2 * g) & (r > 2 * b)


def iou(a, b):
    union = int((a | b).sum())
    return float((a & b).sum()) / union if union else 0.0


def under(path, folder):
    try:
        return os.path.commonpath([os.path.abspath(path), os.path.abspath(folder)]) == os.path.abspath(folder)
    except ValueError:
        return False


def main(folder, dist):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    checks = {}
    checks["finished"] = bool(result.get("ok"))
    checks["plug-in from dist"] = under(result.get("pluginPath", ""), dist)
    checks["menu from dist"] = under(result.get("menuModule", ""), dist)
    checks["menu exists"] = bool(result.get("menu"))
    checks["connected"] = result.get("connect") == "connected"
    image = result.get("image", "none")
    checks["UE image in panel"] = image != "none" and bool(image)

    first, last = result.get("first", 1), result.get("last", 10)
    frames = list(range(first, last + 1))
    saves = [s for s in result.get("ueSaves", []) if s != "none"]
    saved = sorted({int(round(float(s.split()[0]))) for s in saves})
    checks["UE frame of every playblast frame"] = saved == frames

    rows, masks = [], {}
    for frame in frames:
        pfm = os.path.join(folder, "ue", "ue_%04d.pfm" % frame)
        png = os.path.join(folder, "maya", "frame.%04d.png" % frame)
        if not (os.path.exists(pfm) and os.path.exists(png)):
            rows.append({"frame": frame, "pass": False, "error": "missing image"})
            continue
        ue_mask, maya_mask = np.isfinite(read_pfm(pfm)), red(png)
        if ue_mask.shape != maya_mask.shape:
            rows.append({"frame": frame, "pass": False, "error": "sizes differ"})
            continue
        masks[frame] = ue_mask
        d = max(outline_distance(ue_mask, maya_mask), outline_distance(maya_mask, ue_mask))
        ok = bool(ue_mask.any() and maya_mask.any() and d <= MAX_OUTLINE_PX)
        rows.append({"frame": frame, "outlinePx": d, "iou": round(iou(ue_mask, maya_mask), 5), "pass": ok})
    checks["UE matches Maya in every frame"] = all(r["pass"] for r in rows)
    change = iou(masks[first], masks[last]) if first in masks and last in masks else 1.0
    checks["character deforms in UE"] = change < MAX_FIRST_LAST_IOU

    if result.get("error"):
        print(result["error"])
    for r in rows:
        print("frame %2d %s %s" % (r["frame"], "ok  " if r["pass"] else "FAIL", r.get("error") or
                                   "outline %d px, IoU %.4f" % (r["outlinePx"], r["iou"])))
    print("UE first/last frame IoU %.3f; UE playblast %.1f s" % (change, result.get("ueSeconds", 0)))
    for name, ok in checks.items():
        print("%s %s" % ("ok  " if ok else "FAIL", name))
    passed = all(checks.values())
    with open(os.path.join(folder, "smoke_scores.json"), "w") as f:
        json.dump({"pass": passed, "checks": checks, "frames": rows, "firstLastIoU": change}, f, indent=2)
    print("SMOKE " + ("PASS" if passed else "FAIL"))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))

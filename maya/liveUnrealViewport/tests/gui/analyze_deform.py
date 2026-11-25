"""Scores the images written by deform_check.py.

  python analyze_deform.py <result folder>        (needs Pillow, numpy and scipy)

For every setup and frame:
  UE mask    pixels with finite UE depth (ue_<frame>.pfm); the test level has
             nothing else that writes depth, so this is the streamed character
  Maya mask  bright pixels of maya_<frame>.png (the character in flat white
             on black, drawn by Maya itself)
Pass: IoU >= 0.99, and every outline pixel of either mask lies within 1 pixel
(8-neighbourhood) of the other mask's outline.

Writes <folder>/g1_scores.json and, per frame, <setup>/diff_<frame>.png
(white: both, red: UE only, cyan: Maya only). Exit code 0 when all pass.
"""
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

MIN_IOU = 0.99
MAX_OUTLINE_PX = 1


def read_pfm(path):
    with open(path, "rb") as f:
        if f.readline().strip() != b"Pf":
            raise ValueError("not a single-channel PFM: " + path)
        w, h = map(int, f.readline().split())
        scale = float(f.readline())
        data = np.frombuffer(f.read(w * h * 4), dtype="<f4" if scale < 0 else ">f4").reshape(h, w)
    return np.flipud(data)  # PFM rows run bottom to top


def outline(mask):
    return mask & ~ndimage.binary_erosion(mask, structure=np.ones((3, 3), bool), border_value=0)


def outline_distance(a, b):
    """Largest chessboard distance from an outline pixel of a to b's outline."""
    oa, ob = outline(a), outline(b)
    if not oa.any() or not ob.any():
        return float("inf")
    dist = ndimage.distance_transform_cdt(~ob, metric="chessboard")
    return int(dist[oa].max())


def score(ue_pfm, maya_png, diff_png):
    depth = read_pfm(ue_pfm)
    rgb = np.asarray(Image.open(maya_png).convert("RGB")).astype(np.int16)
    ue = np.isfinite(depth)
    maya = rgb.mean(axis=2) > 128
    if ue.shape != maya.shape:
        return {"error": "size differs: UE %s, Maya %s" % (ue.shape[::-1], maya.shape[::-1]), "pass": False}
    union = int((ue | maya).sum())
    iou = float((ue & maya).sum()) / union if union else 0.0
    d = max(outline_distance(ue, maya), outline_distance(maya, ue))
    diff = np.zeros(ue.shape + (3,), np.uint8)
    diff[ue & maya] = (255, 255, 255)
    diff[ue & ~maya] = (255, 0, 0)
    diff[maya & ~ue] = (0, 255, 255)
    Image.fromarray(diff).save(diff_png)
    return {
        "iou": round(iou, 5),
        "outlinePx": d,
        "uePixels": int(ue.sum()),
        "mayaPixels": int(maya.sum()),
        "ueOnly": int((ue & ~maya).sum()),
        "mayaOnly": int((maya & ~ue).sum()),
        "pass": bool(union > 0 and iou >= MIN_IOU and d <= MAX_OUTLINE_PX),
    }


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("deform_check did not finish:\n" + result.get("error", "(no error text)"))
        return 1
    scores = {"setups": [], "pass": True}
    for setup in result["setups"]:
        rows = []
        for shot in setup["shots"]:
            sub = os.path.join(folder, setup["name"])
            frame = shot["frame"]
            s = score(os.path.join(sub, "ue_%04d.pfm" % frame), os.path.join(sub, "maya_%04d.png" % frame),
                      os.path.join(sub, "diff_%04d.png" % frame))
            s["frame"] = frame
            rows.append(s)
            scores["pass"] &= s["pass"]
            print("%-16s frame %2d  IoU %.4f  outline %s px  UE-only %5s  Maya-only %5s  %s" % (
                setup["name"], frame, s.get("iou", 0), s.get("outlinePx", "-"), s.get("ueOnly", "-"),
                s.get("mayaOnly", "-"), "PASS" if s["pass"] else "FAIL " + s.get("error", "")))
        scores["setups"].append({"name": setup["name"], "emMode": setup["emMode"], "cachingOn": setup["cachingOn"],
                                 "frames": rows})
    with open(os.path.join(folder, "g1_scores.json"), "w") as f:
        json.dump(scores, f, indent=2)
    print("deform " + ("PASS" if scores["pass"] else "FAIL"))
    return 0 if scores["pass"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

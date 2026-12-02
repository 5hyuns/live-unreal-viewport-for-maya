"""Scores deform_lighting_check.py: is the deforming character's lighting in
the playblast as settled as in the same frame rendered alone?

Usage: python analyze_deform_lighting.py build/e2e-check/deform_lighting_check-<device>[-tag]

The character's pixels are the grey ones (low saturation, not dark) of the
settled frame (still/<f>/ue_<f>.png), shrunk by 3 px so edges do not count.
For each frame of STILL_FRAMES:
  noise   mean absolute difference between the image and its 5 x 5 box
          blur inside the mask (crawling light raises it), for the playblast
          frame and the settled one
  diff    mean absolute difference between the two, inside the mask
The playblast's noise must stay within NOISE_RATIO of the settled one's and
its diff under MAX_DIFF (8-bit levels).
Needs numpy and PIL.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

NOISE_RATIO = 1.5
MAX_DIFF = 6.0


def load(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def box(image, r):
    pad = np.pad(image, r, mode="edge")
    out = np.zeros_like(image)
    for dy in range(2 * r + 1):
        for dx in range(2 * r + 1):
            out += pad[dy:dy + image.shape[0], dx:dx + image.shape[1]]
    return out / (2 * r + 1) ** 2


def mask_of(rgb):
    hi, lo = rgb.max(axis=2), rgb.min(axis=2)
    grey = (hi > 40) & ((hi - lo) < 0.25 * hi)
    return box(grey.astype(np.float32), 3) > 0.999


def noise(gray, mask):
    return float(np.abs(gray - box(gray, 2))[mask].mean())


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    rows, ok = [], bool(result.get("ok"))
    for frame in result["still"]:
        still_path = os.path.join(folder, "still", str(frame), "ue_%04d.png" % frame)
        blast_path = os.path.join(folder, "blast", "ue_%04d.png" % frame)
        if not (os.path.exists(still_path) and os.path.exists(blast_path)):
            rows.append({"frame": frame, "missing": True})
            ok = False
            continue
        still, blast = load(still_path), load(blast_path)
        mask = mask_of(still)
        gs, gb = still.mean(axis=2), blast.mean(axis=2)
        row = {"frame": frame, "pixels": int(mask.sum()), "noiseStill": round(noise(gs, mask), 3),
               "noiseBlast": round(noise(gb, mask), 3), "diff": round(float(np.abs(gb - gs)[mask].mean()), 3)}
        row["pass"] = row["pixels"] > 2000 and row["noiseBlast"] <= NOISE_RATIO * row["noiseStill"] and row["diff"] <= MAX_DIFF
        ok = ok and row["pass"]
        rows.append(row)
    for row in rows:
        print(row)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

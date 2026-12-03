"""Scores a viewport saved by composite_check.py (viewport.png) or
live_panel_check.py (live.png) against fake-ue.

  python analyze_composite.py <result folder> [image name, default viewport.png]   (needs Pillow and numpy)

fake-ue's checkerboard is gray 200 / gray 64; its depth rises from 100 cm
(left) to 1000 cm (right), with the top 10 % of rows at +inf, and the Maya
plane is 500 cm away. Passes when:
  - left of the plane's edge (44.4 % of the width), below the top band, the
    viewport shows the checkerboard with UE's own colors (each channel within
    COLOR_TOLERANCE of 200 or 64, so Maya's view transform did not change
    them), both colors present;
  - right of the edge and in the top band, Maya's plane covers the checkerboard.
Writes <folder>/composite_scores.json. Exit code 0 on a pass.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

COLOR_TOLERANCE = 6
EDGE = 4.0 / 9.0  # where the plane's 500 cm meets UE depth 100..1000 cm
MIN_CHECKER = 0.97  # share of checker-colored pixels where UE is in front
MAX_CHECKER = 0.05  # where the plane is in front


def checker_mask(rgb):
    near = lambda v: np.all(np.abs(rgb - v) <= COLOR_TOLERANCE, axis=-1)  # noqa: E731
    return near(200.0), near(64.0)


def main(folder, name="viewport.png"):
    rgb = np.asarray(Image.open(os.path.join(folder, name)).convert("RGB"), dtype=np.float32)
    h, w, _ = rgb.shape
    light, dark = checker_mask(rgb)
    checker = light | dark
    body = slice(int(h * 0.15), int(h * 0.95))
    ue_front = (body, slice(int(w * 0.03), int(w * (EDGE - 0.04))))
    plane_front = (body, slice(int(w * (EDGE + 0.04)), int(w * 0.97)))
    top = (slice(int(h * 0.01), int(h * 0.08)), slice(int(w * 0.03), int(w * 0.97)))

    scores = {
        "image": name,
        "size": [w, h],
        "checkerWhereUeInFront": float(checker[ue_front].mean()),
        "lightShare": float(light[ue_front].mean()),
        "darkShare": float(dark[ue_front].mean()),
        "checkerWherePlaneInFront": float(checker[plane_front].mean()),
        "checkerInTopBand": float(checker[top].mean()),
        "meanColorWhereUeInFront": [float(c) for c in rgb[ue_front].reshape(-1, 3).mean(axis=0)],
    }
    checks = {
        "UE colors unchanged where UE is in front": scores["checkerWhereUeInFront"] >= MIN_CHECKER,
        "both checker colors": scores["lightShare"] > 0.3 and scores["darkShare"] > 0.3,
        "Maya plane in front on the right": scores["checkerWherePlaneInFront"] <= MAX_CHECKER,
        "Maya plane in front in the top band": scores["checkerInTopBand"] <= MAX_CHECKER,
    }
    scores["checks"] = checks
    scores["pass"] = all(checks.values())
    with open(os.path.join(folder, "composite_scores.json"), "w") as f:
        json.dump(scores, f, indent=2)
    for k, v in checks.items():
        print("%-5s %s" % ("PASS" if v else "FAIL", k))
    print(json.dumps({k: v for k, v in scores.items() if k != "checks"}))
    return 0 if scores["pass"] else 1


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:3]))

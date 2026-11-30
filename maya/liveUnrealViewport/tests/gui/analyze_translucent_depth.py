"""Scores a translucent_depth_check.py run (see that file for the scene).

    python analyze_translucent_depth.py <output folder>

Counts magenta pixels (red and blue >= 200, green <= 80: the Maya-only
cubes) in the left and right half of each shot.
Pass when:
  open    both halves show a cube (at least 2000 px each)
  left    the "glass" shot keeps at most 2 % of the left cube's open count:
          the plane with "Output Depth and Velocity" on hides it
  right   the "glass" shot keeps at least 90 % of the right cube's open
          count: the plane with the option off leaves it visible
  infos   both MaterialInfo answers are ok
"""
import json
import os
import sys

import numpy as np
from PIL import Image


def magenta_counts(path):
    rgb = np.asarray(Image.open(path).convert("RGB")).astype(int)
    mask = (rgb[..., 0] >= 200) & (rgb[..., 2] >= 200) & (rgb[..., 1] <= 80)
    half = mask.shape[1] // 2
    return int(mask[:, :half].sum()), int(mask[:, half:].sum())


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "the check did not finish"))
        return 1
    open_left, open_right = magenta_counts(result["shots"]["open"])
    glass_left, glass_right = magenta_counts(result["shots"]["glass"])
    checks = {
        "open": open_left >= 2000 and open_right >= 2000,
        "left": glass_left <= 0.02 * open_left,
        "right": glass_right >= 0.90 * open_right,
        "infos": all(lines and lines[0].startswith("result=ok") for lines in result["materials"].values()),
    }
    print("connected: %s" % result.get("connected"))
    print("%-8s %10s %10s" % ("shot", "left px", "right px"))
    print("%-8s %10d %10d" % ("open", open_left, open_right))
    print("%-8s %10d %10d" % ("glass", glass_left, glass_right))
    for label, lines in result["materials"].items():
        print("%s: %s" % (label, lines[0] if lines else "(no MaterialInfo)"))
    for name, ok in checks.items():
        print("%-6s %s" % (name, "ok" if ok else "FAIL"))
    passed = all(checks.values())
    print("PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

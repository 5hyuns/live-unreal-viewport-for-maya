"""Scores a one_live_view_check.py run: python analyze_one_live_view.py <run folder>.

Each grab is classified by its centre colour (red: camera A's object, blue:
camera B's) and by who drew it: UE (the level's sky, bluish, behind the
object) or Maya (its gray background). Expected:
  a_alone, both_*_A, still_*_A : red, UE
  both_*_B, still_*_B          : blue, Maya (never red, never UE)
  blast/frame.*                : blue, UE (a playblast takes the live panel)
  b_after                      : blue, UE
Needs PIL and numpy (system python).
"""
import glob
import os
import sys

import numpy as np
from PIL import Image


def classify(path):
    a = np.asarray(Image.open(path).convert("RGB")).astype(float)
    h, w, _ = a.shape
    c = a[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].reshape(-1, 3).mean(0)
    color = "red" if c[0] > c[2] + 30 else "blue" if c[2] > c[0] + 30 else "other"
    corner = a[int(h * 0.15):int(h * 0.25), int(w * 0.03):int(w * 0.12)].reshape(-1, 3).mean(0)
    drawer = "ue" if corner[2] > corner[0] + 12 else "maya"
    return color, drawer


def main(folder):
    expected = []
    for p in glob.glob(os.path.join(folder, "*.png")):
        n = os.path.basename(p)
        if n == "a_alone.png" or n.endswith("_A.png"):
            expected.append((p, ("red", "ue")))
        elif n.endswith("_B.png"):
            expected.append((p, ("blue", "maya")))
        elif n == "b_after.png":
            expected.append((p, ("blue", "ue")))
    for p in glob.glob(os.path.join(folder, "blast", "frame.*.png")):
        expected.append((p, ("blue", "ue")))
    bad = 0
    for p, want in sorted(expected):
        got = classify(p)
        if got != want:
            bad += 1
            print("FAIL %-22s got %s, expected %s" % (os.path.relpath(p, folder), got, want))
    print("%d grabs, %d wrong" % (len(expected), bad))
    ok = bad == 0 and len(expected) >= 70
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

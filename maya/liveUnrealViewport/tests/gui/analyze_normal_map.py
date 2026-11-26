"""Scores a normal_map_check.py run: python analyze_normal_map.py <run folder>.

The four UE static planes (turned 0/90/180/270 degrees) give four different
brightnesses, as their normal maps lean four ways. The four Maya planes (UVs
turned the same steps) must give the same four brightnesses, in some order:
each Maya plane within TOLERANCE of a different UE plane. Planes whose
tangents ignore the UVs all look alike, which fails. Needs PIL and numpy.
"""
import glob
import itertools
import json
import os
import sys

import numpy as np
from PIL import Image

TOLERANCE = 6.0   # levels of 255
SPREAD = 20.0     # the four reference planes must differ by at least this much


def brightness(image, point):
    x, y = int(round(point[0])), int(round(point[1]))
    return float(image[y - 8:y + 8, x - 8:x + 8].mean())


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    png = sorted(glob.glob(os.path.join(folder, "ue", "*.png")))[-1]
    image = np.asarray(Image.open(png).convert("L")).astype(float)
    ue = [brightness(image, p) for p in result["ue"]]
    maya = [brightness(image, p) for p in result["maya"]]
    print("UE static planes (0/90/180/270): " + "  ".join("%6.1f" % v for v in ue))
    print("Maya planes (uv 0/90/180/270):   " + "  ".join("%6.1f" % v for v in maya))
    spread_ue, spread_maya = max(ue) - min(ue), max(maya) - min(maya)
    best = min(itertools.permutations(range(4)),
               key=lambda p: max(abs(maya[i] - ue[p[i]]) for i in range(4)))
    worst = max(abs(maya[i] - ue[best[i]]) for i in range(4))
    print("spread UE %.1f, Maya %.1f; best pairing %s, largest difference %.1f" % (spread_ue, spread_maya, best, worst))
    ok = spread_ue >= SPREAD and spread_maya >= SPREAD and worst <= TOLERANCE
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

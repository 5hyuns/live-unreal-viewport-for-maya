"""Scores a depth_scale_check.py run: python analyze_depth_scale.py <run folder>.

The yellow Maya curve passes behind (and through) the UE sphere at the panel's
centre. In each screen_sp<N>.png the curve must be visible left and right of
the sphere and hidden over its middle. Needs PIL and numpy (system python).
"""
import os
import sys

import numpy as np
from PIL import Image


def yellow(im):
    a = np.asarray(im.convert("RGB")).astype(int)
    return (a[..., 0] > 180) & (a[..., 1] > 180) & (a[..., 2] < 90)


def score(path):
    mask = yellow(Image.open(path))
    h, w = mask.shape
    cx = w // 2
    middle = int(mask[:, cx - 30:cx + 30].sum())
    sides = int(mask[:, :w // 6].sum() + mask[:, -w // 6:].sum())
    return middle, sides


def main(folder):
    ok = True
    for pct in (100, 50, 25):
        path = os.path.join(folder, "screen_sp%d.png" % pct)
        middle, sides = score(path)
        good = middle == 0 and sides > 100
        ok &= good
        print("sp%-3d curve pixels over the sphere %5d, beside it %5d  %s" % (pct, middle, sides, "ok" if good else "FAIL"))
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

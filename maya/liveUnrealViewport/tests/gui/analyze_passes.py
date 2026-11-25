"""Scores the images of passes_check.py.

usage: python analyze_passes.py <folder>   (build/gui-check/passes_check-<device>)

Pass when:
  - connected, nothing selected: no red pixels (the streamed cube is left to
    UE), the green cube in front of the fake depth shows, the one behind it
    does not
  - selecting the streamed cube changes pixels inside its outline (its
    wireframe) and almost nothing elsewhere; deselecting removes them again
  - disconnected: the red cube and both green cubes show (Maya's own drawing)
"""
import os
import sys

import numpy as np
from PIL import Image


def load(folder, name):
    img = np.asarray(Image.open(os.path.join(folder, name + ".png")).convert("RGB")).astype(np.int16)
    img = img.copy()
    img[-100:, :100] = 0  # the view axis indicator (red X, green Y) sits in this corner
    img[:30, :] = 0  # the HUD status line, whose timings change from draw to draw
    return img


def mask(img, channel):
    others = [c for c in range(3) if c != channel]
    return (img[..., channel] > 150) & (img[..., others[0]] < 80) & (img[..., others[1]] < 80)


def bbox(m, grow):
    ys, xs = np.nonzero(m)
    out = np.zeros_like(m)
    out[max(ys.min() - grow, 0):ys.max() + grow + 1, max(xs.min() - grow, 0):xs.max() + grow + 1] = True
    return out


def main(folder):
    none, sel, desel, disc = (load(folder, n) for n in
                              ("connected_none", "connected_selected", "connected_deselected", "disconnected"))
    width = none.shape[1]
    checks = []

    red_disc = mask(disc, 0)
    green_disc = mask(disc, 1)
    left = np.zeros_like(red_disc)
    left[:, :width // 2] = True
    checks.append(("disconnected: red cube drawn", int(red_disc.sum()), red_disc.sum() > 200))
    checks.append(("disconnected: green cube left drawn", int((green_disc & left).sum()), (green_disc & left).sum() > 200))
    checks.append(("disconnected: green cube right drawn", int((green_disc & ~left).sum()),
                   (green_disc & ~left).sum() > 200))

    red_none = int(mask(none, 0).sum())
    green_none = mask(none, 1)
    front = int((green_none & ~left).sum())
    behind = int((green_none & left).sum())
    checks.append(("connected: red pixels", red_none, red_none < 10))
    checks.append(("connected: green in front", front, front > 0.8 * (green_disc & ~left).sum()))
    checks.append(("connected: green behind", behind, behind < 10))

    outline = bbox(red_disc, 4)
    changed = np.abs(sel - none).max(axis=2) > 40
    inside, outside = int((changed & outline).sum()), int((changed & ~outline).sum())
    checks.append(("selected: changed px inside the cube", inside, inside > 50))
    checks.append(("selected: changed px elsewhere", outside, outside < 50))
    back = int((np.abs(desel - none).max(axis=2) > 40).sum())
    checks.append(("deselected: changed px", back, back < 20))

    ok = True
    for name, value, passed in checks:
        print("%-40s %8d  %s" % (name, value, "ok" if passed else "FAIL"))
        ok &= bool(passed)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

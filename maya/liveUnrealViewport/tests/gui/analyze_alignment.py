"""Scores the images written by alignment_check.py.

  python analyze_alignment.py <result folder>        (needs Pillow and numpy)

Alignment: the cube is the largest magenta region of a "big" image. In
the matching "small" image the cube is 1 % smaller and should be hidden by
UE's cube; any magenta left inside the cube region is misalignment. The 1 %
margin is 0.5 cm, under one pixel at the test distance, so a clean cube means
the two worlds agree within a pixel. The spheres (5 % margin, since UE's
sphere mesh is faceted) confirm the axis signs: a sphere on the wrong axis
stays fully visible.

Manipulator depth: in manipulator.png the move manipulator of a
locator behind the UE cube must not show inside the cube's outline, and must
show outside it.

Exit code 0 when every check passes.
"""
import json
import os
import sys
from collections import deque

import numpy as np
from PIL import Image


def load(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def magenta(img):
    r, g, b = img[..., 0], img[..., 1], img[..., 2]
    return (r > 150) & (b > 150) & (g < 100)


def manipulator(img):
    r, g, b = img[..., 0], img[..., 1], img[..., 2]
    hi, lo = 170, 90
    red = (r > hi) & (g < lo) & (b < lo)
    green = (g > hi) & (r < lo) & (b < lo)
    blue = (b > hi) & (r < lo) & (g < lo)
    yellow = (r > hi) & (g > hi) & (b < lo)
    return red | green | blue | yellow


def components(mask):
    """Connected regions (4-neighbour) as lists of (y, x), largest first."""
    seen = np.zeros_like(mask, dtype=bool)
    h, w = mask.shape
    out = []
    for y0, x0 in zip(*np.nonzero(mask)):
        if seen[y0, x0]:
            continue
        seen[y0, x0] = True
        queue, pixels = deque([(y0, x0)]), []
        while queue:
            y, x = queue.popleft()
            pixels.append((y, x))
            for ny, nx in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
                if 0 <= ny < h and 0 <= nx < w and mask[ny, nx] and not seen[ny, nx]:
                    seen[ny, nx] = True
                    queue.append((ny, nx))
        if len(pixels) >= 30:
            out.append(pixels)
    out.sort(key=len, reverse=True)
    return out


def region_mask(shape, pixels):
    m = np.zeros(shape, dtype=bool)
    ys, xs = zip(*pixels)
    m[list(ys), list(xs)] = True
    return m


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if not result.get("ok"):
        print("e2e run failed:\n" + result.get("error", ""))
        return 1
    shots = {}
    for s in result["shots"]:
        shots[(os.path.basename(s["image"]).rsplit("_", 1)[0], s["mode"])] = s["image"]

    failures = 0
    cube_masks = {}
    print("%-26s %9s %9s %8s  %s" % ("view", "cube px", "leak px", "leak %", "sphere leak % (count)"))
    for key in sorted({k for k, _ in shots}):
        big, small = load(shots[(key, "big")]), load(shots[(key, "small")])
        regions = components(magenta(big))
        if not regions:
            print("%-26s no magenta in the big image" % key)
            failures += 1
            continue
        small_mag = magenta(small)
        cube = region_mask(small_mag.shape, regions[0])
        cube_masks[key] = cube
        leak = int((small_mag & cube).sum())
        pct = 100.0 * leak / len(regions[0])
        spheres = []
        for pixels in regions[1:4]:
            m = region_mask(small_mag.shape, pixels)
            spheres.append(100.0 * (small_mag & m).sum() / len(pixels))
        ok = pct <= 0.5 and all(p < 10.0 for p in spheres)
        failures += 0 if ok else 1
        print("%-26s %9d %9d %7.2f%%  %s (%d)  %s" % (key, len(regions[0]), leak, pct,
              " ".join("%.0f" % p for p in spheres), len(spheres), "ok" if ok else "FAIL"))

    manip = result.get("manipulator")
    if manip:
        img = load(manip["image"])
        h, w = img.shape[:2]
        # The manipulator shot uses the first camera in the last window size.
        key = next((k for k in cube_masks if k.startswith("luvPersp") and cube_masks[k].shape == (h, w)), None)
        if key is None:
            print("manipulator: no cube outline of size %dx%d" % (w, h))
            failures += 1
        else:
            manip = manipulator(img)
            inside = int((manip & cube_masks[key]).sum())
            outside = int((manip & ~cube_masks[key]).sum())
            ok = inside <= 20 and outside >= 200
            failures += 0 if ok else 1
            print("manipulator (outline from %s): %d px inside the cube, %d px outside  %s"
                  % (key, inside, outside, "ok" if ok else "FAIL"))
    print("PASS" if failures == 0 else "%d check(s) failed" % failures)
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

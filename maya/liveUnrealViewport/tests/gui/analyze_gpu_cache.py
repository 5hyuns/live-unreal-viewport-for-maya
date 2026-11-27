"""Scores a gpu_cache_check.py run: python analyze_gpu_cache.py <output folder>.

In UE's linear depth of frames 1, 5 and 10, the near pixels (closer than
1000 cm: the two boxes, about 600 cm away) of the left half are the Maya
cube and of the right half the GPU cache. Pass when the cache shows in
every frame, its rows match the cube's within 2 px (same height, same
size), and both rise from frame 1 to frame 10.
"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_deform import read_pfm  # noqa: E402

NEAR_CM = 1000.0
TOLERANCE_PX = 2


def extent(mask):
    """(top row, bottom row, pixel count) of a mask, or None when empty."""
    rows = np.where(mask.any(axis=1))[0]
    if rows.size == 0:
        return None
    return int(rows[0]), int(rows[-1]), int(mask.sum())


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "run failed"))
        return 1
    failures = []
    tops = {}
    for frame in ("1", "5", "10"):
        path = os.path.join(folder, "ue", "ue_%04d.pfm" % int(frame))
        if not os.path.exists(path):
            print("frame %s: no UE frame saved (%s)" % (frame, result["frames"].get(frame)))
            failures.append(frame)
            continue
        depth = read_pfm(path)
        near = np.isfinite(depth) & (depth > 0) & (depth < NEAR_CM)
        half = depth.shape[1] // 2
        maya, cache = extent(near[:, :half]), extent(near[:, half:])
        ok = maya is not None and cache is not None and \
            abs(maya[0] - cache[0]) <= TOLERANCE_PX and abs(maya[1] - cache[1]) <= TOLERANCE_PX
        print("frame %-2s  Maya cube rows %s  GPU cache rows %s  %s" % (frame, maya, cache, "ok" if ok else "FAIL"))
        if not ok:
            failures.append(frame)
        if maya and cache:
            tops[frame] = (maya[0], cache[0])
    if "1" in tops and "10" in tops:
        rose = tops["10"][0] < tops["1"][0] - 20 and tops["10"][1] < tops["1"][1] - 20
        print("both rise from frame 1 to 10: %s" % ("ok" if rose else "FAIL"))
        if not rose:
            failures.append("rise")
    print("PASS" if not failures else "FAIL")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

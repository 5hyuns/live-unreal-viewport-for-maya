"""Scores motion_blur_check.py: how wide the moving cards' side edges smear in
the UE frames of the playblast.

Usage: python analyze_motion_blur.py build/e2e-check/motion_blur_check-<device>[-tag]

For each card (luminance), its middle 20 rows are averaged into one
profile across it. Around the card, the background is a straight line
between the pixels just outside the window, and each pixel gets a coverage:
its difference from that background over the card centre's. The smear is the number of pixels with a
coverage between 0.1 and 0.9 (both side edges together).
Moving frames (MOVING) must show a smear for the rigid cube, and the deformed
cube's smear must be at least RATIO of it; still frames after the motion
(STILL) must be sharp for both.
Needs numpy and PIL.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

MOVING = range(8, 23)
STILL = range(34, 41)
RATIO = 0.6
MIN_MOVING_SMEAR = 8
MAX_STILL_SMEAR = 8
# Card centre rows (fraction of the height): the rigid card above the
# deformed one.
WINDOW = 120  # pixels beside the card searched for its smeared edges
BANDS = {"rigid": (0.15, 0.34), "deformed": (0.35, 0.49)}  # above the horizon (0.5)


def smear(image, band):
    h, w = image.shape
    top, bottom = int(band[0] * h), int(band[1] * h)
    block = image[top:bottom]
    ends = (block[:, :40].mean(axis=1) + block[:, -40:].mean(axis=1)) / 2.0
    diff = np.abs(block - ends[:, None]).max(axis=1)
    rows = np.nonzero(diff > 0.5 * diff.max())[0]
    if diff.max() < 0.02 or rows.size == 0:
        return None, None
    # The card's middle rows, averaged: one profile across the card.
    mid = (rows[0] + rows[-1]) // 2
    profile = block[max(mid - 10, 0):mid + 10].mean(axis=0)
    y = int(top + mid)
    ends_mid = (profile[:40].mean() + profile[-40:].mean()) / 2.0
    core = np.nonzero(np.abs(profile - ends_mid) > 0.5 * np.abs(profile - ends_mid).max())[0]
    # Background across a window around the card: a straight line between
    # the pixels just outside it.
    left, right = max(core[0] - WINDOW, 8), min(core[-1] + WINDOW, w - 9)
    bg = np.linspace(profile[left - 8:left].mean(), profile[right + 1:right + 9].mean(), right - left + 1)
    centre = profile[core[len(core) // 2]]
    full = centre - bg[len(bg) // 2]
    if abs(full) < 0.02:
        return None, y
    coverage = (profile[left:right + 1] - bg) / full
    return int(np.count_nonzero((coverage > 0.1) & (coverage < 0.9))), y


def main(folder):
    ue = os.path.join(folder, "ue")
    rows = []
    for frame in list(MOVING) + list(STILL):
        path = os.path.join(ue, "ue_%04d.png" % frame)
        if not os.path.exists(path):
            continue
        image = np.asarray(Image.open(path).convert("L"), dtype=np.float32) / 255.0
        entry = {"frame": frame, "moving": frame in MOVING}
        for name, band in BANDS.items():
            entry[name], entry[name + "Row"] = smear(image, band)
        rows.append(entry)

    moving = [r for r in rows if r["moving"] and r["rigid"] is not None and r["deformed"] is not None]
    still = [r for r in rows if not r["moving"] and r["rigid"] is not None and r["deformed"] is not None]
    rigid_moving = float(np.median([r["rigid"] for r in moving])) if moving else 0.0
    deformed_moving = float(np.median([r["deformed"] for r in moving])) if moving else 0.0
    still_max = max([max(r["rigid"], r["deformed"]) for r in still], default=999)
    ok = (len(moving) >= len(MOVING) - 2 and len(still) >= 3 and rigid_moving >= MIN_MOVING_SMEAR
          and deformed_moving >= RATIO * rigid_moving and still_max <= MAX_STILL_SMEAR)
    for r in rows:
        print("frame %3d %-6s rigid %4s px  deformed %4s px" % (r["frame"], "moving" if r["moving"] else "still",
                                                              r["rigid"], r["deformed"]))
    print("moving median: rigid %.1f px, deformed %.1f px (ratio %.2f, needs %.2f); still max %s px"
          % (rigid_moving, deformed_moving, deformed_moving / rigid_moving if rigid_moving else 0.0, RATIO, still_max))
    summary = {"rigidMoving": rigid_moving, "deformedMoving": deformed_moving, "stillMax": still_max, "pass": ok,
               "frames": rows}
    with open(os.path.join(folder, "analysis.json"), "w") as f:
        json.dump(summary, f, indent=2)
    print("motion blur", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

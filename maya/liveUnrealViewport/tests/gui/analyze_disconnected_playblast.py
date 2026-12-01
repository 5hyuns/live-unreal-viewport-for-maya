"""Scores disconnected_playblast_check.py: python analyze_disconnected_playblast.py <output folder>

Every Live panel playblast frame without UE must match the Viewport 2.0 frame
of the same background, alpha included. The top 40 rows are left out: the
Live panel writes its status line there. Passes when at most 0.1 % of the
pixels of each frame differ by more than 8 levels in any channel, and the top
and bottom rows of a Viewport 2.0 gradient frame differ (so the gradient really
was on).
"""
import json
import os
import sys

from PIL import Image, ImageChops

FRAMES = range(1, 5)
PAIRS = [
    ("vp2_color", "live_color"),
    ("vp2_gradient", "live_gradient"),
    ("vp2_gradient", "live_after_disconnect_gradient"),
]


def load(folder, name, frame):
    return Image.open(os.path.join(folder, "%s.%04d.png" % (name, frame))).convert("RGBA")


def main(folder):
    checks = {}
    ok = True
    for ref, live in PAIRS:
        for frame in FRAMES:
            a, b = load(folder, ref, frame), load(folder, live, frame)
            a, b = a.crop((0, 40, a.size[0], a.size[1])), b.crop((0, 40, b.size[0], b.size[1]))
            diff = ImageChops.difference(a, b)
            worst = [max(p) for p in diff.getdata()]
            share = sum(1 for v in worst if v > 8) / len(worst)
            passed = share <= 0.001
            checks["%s.%04d" % (live, frame)] = {"differingShare": round(share, 6), "pass": passed}
            ok = ok and passed
    gradient = load(folder, "vp2_gradient", 1)
    w, h = gradient.size
    top, bottom = gradient.getpixel((w // 2, 4)), gradient.getpixel((w // 2, h - 5))
    gradient_on = sum(abs(t - u) for t, u in zip(top[:3], bottom[:3])) > 60
    checks["gradientShown"] = {"top": top, "bottom": bottom, "pass": gradient_on}
    ok = ok and gradient_on
    print(json.dumps({"ok": ok, "checks": checks}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

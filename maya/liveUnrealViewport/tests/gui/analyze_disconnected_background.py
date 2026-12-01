"""Scores disconnected_background_check.py: python analyze_disconnected_background.py <output folder>

Each Live panel image without UE must match the Viewport 2.0 image of the same
background. The viewport's corners hold UI drawn in different places by the
two renderers (status line, view cube, axes, camera name), so pixels are
compared on a centre band that leaves out the top and bottom 80 rows and the
left and right 120 columns. Passes when at most 0.1 % of those pixels differ
by more than 8 levels, and the top and bottom of the band differ in a gradient
image (so the gradient really was on).
"""
import json
import os
import sys

from PIL import Image, ImageChops

PAIRS = [
    ("vp2_color", "live_new_color"),
    ("vp2_gradient", "live_new_gradient"),
    ("vp2_gradient", "live_reopened_gradient"),
    ("vp2_gradient", "live_after_disconnect_gradient"),
]


def band(path):
    image = Image.open(path).convert("RGB")
    w, h = image.size
    return image.crop((120, 80, w - 120, h - 80))


def main(folder):
    checks = {}
    ok = True
    for ref, live in PAIRS:
        a, b = band(os.path.join(folder, ref + ".png")), band(os.path.join(folder, live + ".png"))
        diff = ImageChops.difference(a, b).convert("L")
        bad = sum(1 for v in diff.getdata() if v > 8)
        share = bad / (a.size[0] * a.size[1])
        passed = share <= 0.001
        checks[live] = {"differingShare": round(share, 6), "pass": passed}
        ok = ok and passed
    gradient = band(os.path.join(folder, "vp2_gradient.png"))
    w, h = gradient.size
    top, bottom = gradient.getpixel((4, 4)), gradient.getpixel((4, h - 5))
    gradient_on = sum(abs(t - u) for t, u in zip(top, bottom)) > 60
    checks["gradientShown"] = {"top": top, "bottom": bottom, "pass": gradient_on}
    ok = ok and gradient_on
    print(json.dumps({"ok": ok, "checks": checks}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

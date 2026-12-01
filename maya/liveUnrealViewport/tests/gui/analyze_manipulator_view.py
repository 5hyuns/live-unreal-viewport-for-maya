"""Scores manipulator_view_check.py: python analyze_manipulator_view.py <output folder>

Each Live panel image without UE must match the Viewport 2.0 image of the same
tool and camera. The viewport's corners hold UI drawn in different places by
the two renderers (status line, view cube, axes, camera name), so pixels are
compared on a centre band that leaves out the top and bottom 80 rows and the
left and right 150 columns, where the cube and its manipulator are. Passes
when at most 0.05 % of those pixels differ by more than 24 levels.
"""
import glob
import json
import os
import sys

from PIL import Image, ImageChops


def band(path):
    image = Image.open(path).convert("RGB")
    w, h = image.size
    return image.crop((150, 80, w - 150, h - 80))


def main(folder):
    checks = {}
    ok = True
    refs = sorted(glob.glob(os.path.join(folder, "vp2_*.png")))
    for ref in refs:
        name = os.path.basename(ref)[len("vp2_"):-len(".png")]
        a, b = band(ref), band(os.path.join(folder, "live_" + name + ".png"))
        diff = ImageChops.difference(a, b).convert("L")
        bad = sum(1 for v in diff.getdata() if v > 24)
        share = bad / (a.size[0] * a.size[1])
        passed = share <= 0.0005
        checks[name] = {"differingPixels": bad, "differingShare": round(share, 6), "pass": passed}
        ok = ok and passed
    ok = ok and len(refs) == 12
    print(json.dumps({"ok": ok, "images": len(refs), "checks": checks}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

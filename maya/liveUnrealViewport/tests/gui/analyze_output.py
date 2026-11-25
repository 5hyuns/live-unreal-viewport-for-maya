"""Scores a output_check.py run: python analyze_output.py <run folder>.

unlit: no shadows, so the floor under the cube is about as bright as the
open floor (the lit image has a dark shadow there); normal: colored (world
normals); depth: gray (R = G = B); lit25: rendered at a quarter of the
resolution and scaled up, so it has at most half the lit image's sharp edge
pixels. The lit25 check needs UE's temporal anti-aliasing off (run with
-UeArgs '-ExecCmds="r.AntiAliasingMethod 0"' -Tag noaa): temporal upsampling
brings a still image back to full detail. Needs PIL (system python, not mayapy).
"""
import glob
import json
import os
import sys

from PIL import Image, ImageFilter, ImageStat


def image(folder, name):
    return Image.open(sorted(glob.glob(os.path.join(folder, name, "*.png")))[-1]).convert("RGB")


def mean(im, box):
    return ImageStat.Stat(im.crop(box).convert("L")).mean[0]


def sharp_edges(im):
    """Pixels where the brightness steps by 40 or more within one pixel."""
    return sum(im.convert("L").filter(ImageFilter.FIND_EDGES).histogram()[40:])


def main(folder):
    lit, unlit = image(folder, "lit"), image(folder, "unlit")
    w, h = lit.size
    # The cube's shadow falls right of the cube, on the floor (L_AxisTest
    # seen from (0, 150, 700)); the open floor is left of the cube.
    shadow = (int(w * 0.60), int(h * 0.85), int(w * 0.66), int(h * 0.90))
    floor = (int(w * 0.15), int(h * 0.85), int(w * 0.25), int(h * 0.90))
    lit_ratio = mean(lit, shadow) / max(mean(lit, floor), 1e-3)
    unlit_ratio = mean(unlit, shadow) / max(mean(unlit, floor), 1e-3)
    ok_unlit = unlit_ratio > 0.9 and lit_ratio < 0.8
    print("unlit: shadow/floor lit %.2f, unlit %.2f -> %s" % (lit_ratio, unlit_ratio, "PASS" if ok_unlit else "FAIL"))

    r, g, b = ImageStat.Stat(image(folder, "normal")).mean
    ok_normal = max(r, g, b) - min(r, g, b) > 20
    print("normal: mean RGB %.0f %.0f %.0f -> %s" % (r, g, b, "PASS" if ok_normal else "FAIL"))

    depth = image(folder, "depth")
    r, g, b = ImageStat.Stat(depth).mean
    ok_depth = max(r, g, b) - min(r, g, b) < 3 and ImageStat.Stat(depth.convert("L")).stddev[0] > 5
    print("depth: mean RGB %.0f %.0f %.0f -> %s" % (r, g, b, "PASS" if ok_depth else "FAIL"))

    e100, e25 = sharp_edges(lit), sharp_edges(image(folder, "lit25"))
    ok_sp = e25 <= 0.5 * e100
    print("screen percentage: sharp edge pixels 100 %% %d, 25 %% %d -> %s" % (e100, e25, "PASS" if ok_sp else "FAIL"))
    result = json.load(open(os.path.join(folder, "result.json")))
    print("(UE GPU ms per frame 100 %% %.1f, 25 %% %.1f; not judged: a light scene sits near a fixed GPU cost)"
          % (result["litGpuMs"], result["lit25GpuMs"]))
    ok = ok_unlit and ok_normal and ok_depth and ok_sp
    print("RESULT", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

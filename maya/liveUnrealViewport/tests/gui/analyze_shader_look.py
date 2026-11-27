"""Scores a shader_look_check.py run: python analyze_shader_look.py <run folder>.

Each sample patch is named by its bright channels (red, green, blue, yellow,
magenta, cyan, white, gray, dark), since lighting and UE's tone curve change
the levels. Expected in UE's image; Maya's own image of the same panel is
printed too and scored for the two vertex-color planes (Maya's blend is what
UE has to match; its lighting of the texture plane differs):
  texture    each point, and the points 15 px around it, the quadrant colour
             Maya's UVs put there
  overwrite  green (the vertex colors in place of the red shader)
  multiply   red (yellow shader times magenta vertex colors)
  uv1        red at every point (UE only: Maya does not draw UE materials)
Needs PIL and numpy.
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image


def name_of(rgb):
    # Bright channels are those well above the darkest one: sunlight and
    # UE's tone curve lift every channel of a saturated colour.
    top, low = max(rgb), min(rgb)
    if top < 25:
        return "dark"
    if top - low < 0.2 * top:
        return "white" if low >= 150 else "gray"
    bright = tuple(c >= low + 0.5 * (top - low) for c in rgb)
    names = {(1, 0, 0): "red", (0, 1, 0): "green", (0, 0, 1): "blue", (1, 1, 0): "yellow",
             (1, 0, 1): "magenta", (0, 1, 1): "cyan"}
    return names[tuple(int(b) for b in bright)]


def patch(image, point):
    x, y = int(round(point[0])), int(round(point[1]))
    return tuple(float(c) for c in image[y - 6:y + 6, x - 6:x + 6].reshape(-1, 3).mean(axis=0))


def spread(point, step=15):
    # Points around a sample point, still inside its quadrant: a quadrant has
    # one colour, not a blend of its neighbours.
    x, y = point
    return [(x, y), (x - step, y), (x + step, y), (x, y - step), (x, y + step)]


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if not result.get("ok"):
        print(result.get("error"))
        print("FAIL")
        return 1
    ue = np.asarray(Image.open(sorted(glob.glob(os.path.join(folder, "ue", "*.png")))[-1]).convert("RGB")).astype(float)
    maya_png = os.path.join(folder, "maya.png")
    maya = np.asarray(Image.open(maya_png).convert("RGB")).astype(float) if os.path.exists(maya_png) else None
    expected = {
        "texture": result["texture_expected"],
        "overwrite": ["green"] * 4,
        "multiply": ["red"] * 4,
        "uv1": ["red"] * 4,
    }
    ok = True
    for name, points in result["points"].items():
        got_ue = [name_of(patch(ue, p)) for p in points]
        line = "%-9s want %-28s UE %-28s" % (name, " ".join(expected[name]), " ".join(got_ue))
        ok &= got_ue == expected[name]
        if name == "texture":
            for point, want in zip(points, expected[name]):
                around = [name_of(patch(ue, q)) for q in spread(point)]
                if any(n != want for n in around):
                    print("          UE quadrant around (%d %d) is not one colour: %s" % (point[0], point[1], " ".join(around)))
                    ok = False
        if maya is not None and name != "uv1":
            got_maya = [name_of(patch(maya, p)) for p in points]
            line += " Maya %s" % " ".join(got_maya)
            if name in ("overwrite", "multiply"):  # how Maya blends vertex colors: UE must match
                ok &= got_maya == expected[name]
        print(line)
        print("          UE levels " + "  ".join("(%3.0f %3.0f %3.0f)" % patch(ue, p) for p in points))
        if maya is not None and name != "uv1":
            print("        Maya levels " + "  ".join("(%3.0f %3.0f %3.0f)" % patch(maya, p) for p in points))
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

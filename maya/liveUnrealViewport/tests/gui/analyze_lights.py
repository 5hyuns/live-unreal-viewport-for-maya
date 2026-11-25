"""Scores a lights_check.py run (system python with Pillow).

  python analyze_lights.py <output folder>

Brightness of the lit side: the mean Rec. 709 luma (display values, 0-1) of
the brightest quarter of the pixels inside the sphere's disc. For each light
type it prints Maya's value, UE's value at lightIntensityScale 1 and the
scale at which UE matches Maya (log-interpolated in the sweep): multiplying
that type's factor in LuvLights.cpp by this scale makes them match.

PASS when UE at scale 1 is within 10 % of Maya for every type.

Maya's viewport does not light the sphere with an area light, so UE's rect
light is compared with Maya's point light reference (same place, same
intensity): an area light then looks like a point light of the same
intensity, as close as the viewport offers.

The sphere's disc is scaled to each image's size (UE frames can be a few
pixels smaller than the playblast when the panel is).
"""
import json
import math
import os
import sys

from PIL import Image

TOLERANCE = 0.10


REFERENCE = {"area": "point"}


def lit_side(path, radius, size):
    img = Image.open(path).convert("RGB")
    px = img.load()
    k = img.size[0] / float(size[0])
    cx, cy = img.size[0] / 2.0, img.size[1] / 2.0
    r = radius * k * 0.95
    values = []
    for y in range(int(cy - r), int(cy + r) + 1):
        for x in range(int(cx - r), int(cx + r) + 1):
            if (x - cx) ** 2 + (y - cy) ** 2 > r * r:
                continue
            red, green, blue = px[x, y]
            values.append((0.2126 * red + 0.7152 * green + 0.0722 * blue) / 255.0)
    values.sort(reverse=True)
    top = values[:max(1, len(values) // 4)]
    return sum(top) / len(top)


def matching_scale(curve, target):
    """curve: [(scale, value)] in rising scale order."""
    for (s0, v0), (s1, v1) in zip(curve, curve[1:]):
        if (v0 - target) * (v1 - target) <= 0 and v0 != v1:
            t = (target - v0) / (v1 - v0)
            return 2.0 ** (math.log2(s0) + t * (math.log2(s1) - math.log2(s0)))
    return None


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("run failed:", result.get("error"))
        return 1
    radius, size = result["sphereRadius"], result["size"]
    all_ok = True
    print("%-12s %8s %8s %8s %10s  %s" % ("type", "maya", "ue@1", "diff", "scale", "verdict"))
    maya_of = {kind: lit_side(entry["maya"], radius, size) for kind, entry in result["types"].items()}
    for kind, entry in result["types"].items():
        maya = maya_of[REFERENCE.get(kind, kind)]
        curve = [(u["scale"], lit_side(u["image"], radius, size)) for u in entry["ue"] if u["image"]]
        at_one = next((v for s, v in curve if abs(s - 1.0) < 1e-9), None)
        scale = matching_scale(curve, maya)
        diff = (at_one - maya) / maya if at_one is not None and maya > 0 else float("nan")
        ok = at_one is not None and abs(diff) <= TOLERANCE
        all_ok &= ok
        print("%-12s %8.4f %8.4f %+7.1f%% %10s  %s" % (kind, maya, at_one if at_one is not None else float("nan"),
                                                     100 * diff, "%.4g" % scale if scale else "none",
                                                     "PASS" if ok else "FAIL"))
        print("    curve: " + "  ".join("%g:%.3f" % (s, v) for s, v in curve))
    print("PASS" if all_ok else "FAIL")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

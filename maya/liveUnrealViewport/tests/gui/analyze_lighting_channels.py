"""Scores a lighting_channels_check.py run (system python with Pillow).

  python analyze_lighting_channels.py <output folder>

For each sphere: the mean color (display values, 0-1) of the brightest
quarter of the pixels inside its disc, and its green / red ratio (1 = lit
white, 0 = lit red only).

PASS when
  channels  the left sphere is lit (red > 0.05) and white (green / red > 0.8),
            the right sphere is lit and red only (green / red < 0.4: UE's tone
            mapping turns saturated red a little orange)
  default   both spheres are lit by both lights alike (their green / red
            within 0.15 of each other, between the two above)
"""
import json
import os
import sys

from PIL import Image


def sphere_color(path, center, radius, size):
    img = Image.open(path).convert("RGB")
    px = img.load()
    k = img.size[0] / float(size[0])
    cx, cy, r = center[0] * k, center[1] * k, radius * k * 0.9
    values = []
    for y in range(int(cy - r), int(cy + r) + 1):
        for x in range(int(cx - r), int(cx + r) + 1):
            if (x - cx) ** 2 + (y - cy) ** 2 <= r * r and 0 <= x < img.size[0] and 0 <= y < img.size[1]:
                values.append(px[x, y])
    values.sort(key=lambda c: sum(c), reverse=True)
    top = values[:max(1, len(values) // 4)]
    return [sum(c[i] for c in top) / (255.0 * len(top)) for i in range(3)]


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "the check did not finish"))
        return 1
    ratios, ok = {}, True
    for phase, image in result["phases"].items():
        for name, center in result["centers"].items():
            rgb = sphere_color(image, center, result["radius"], result["size"])
            ratio = rgb[1] / rgb[0] if rgb[0] > 0 else 0.0
            ratios[(phase, name)] = (rgb, ratio)
            print("%-9s %-6s rgb %.3f %.3f %.3f  green/red %.2f" % (phase, name, rgb[0], rgb[1], rgb[2], ratio))
    left, right = ratios[("channels", "left")], ratios[("channels", "right")]
    if not (left[0][0] > 0.05 and left[1] > 0.8):
        print("FAIL: in channel 0 the left sphere should be lit white only")
        ok = False
    if not (right[0][0] > 0.05 and right[1] < 0.4):
        print("FAIL: in channel 1 the right sphere should be lit red only")
        ok = False
    dl, dr = ratios[("default", "left")][1], ratios[("default", "right")][1]
    if not (abs(dl - dr) < 0.15 and right[1] < dl < left[1]):
        print("FAIL: without channels both spheres should be lit by both lights")
        ok = False
    print("lighting channels " + ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

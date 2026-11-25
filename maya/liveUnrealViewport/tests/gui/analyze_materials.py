"""Scores a materials_check.py run (see that file for the steps).

    python analyze_materials.py <output folder>

Each region's color is the mean of a 41 x 41 px patch around its center in
the saved UE frame, named by which channels are bright:
  red / green / blue  that channel >= 150, the other two <= 100
  yellow              red and green >= 150, blue <= 100
  gray                the channels within 40 of each other (UE's default
                      material, lit)
The unlit materials go through UE's tone curve, so the image values are not
the material's linear values; the check names colors instead of comparing
exact levels.
Pass when:
  colors     left red, middle green, right blue, every MaterialInfo ok
  change     the first UE frame answering a request sent after the change
             shows the middle region yellow, the others unchanged
  playblast  frames 1-4 middle green, 5-10 yellow, left red and right blue
             throughout
  missing    left gray, the UE depth there at the plane (600 cm, so the
             region was drawn, not left empty), MaterialInfo notFound,
             exactly one warning
"""
import json
import os
import struct
import sys

from PIL import Image

HALF = 20


def mean_color(path, center):
    img = Image.open(path).convert("RGB")
    x, y = center
    box = img.crop((x - HALF, y - HALF, x + HALF + 1, y + HALF + 1))
    pixels = list(box.getdata())
    return tuple(round(sum(p[i] for p in pixels) / len(pixels)) for i in range(3))


def depth_at(pfm, center):
    """Linear depth in cm from a saved .pfm (rows stored bottom to top)."""
    with open(pfm, "rb") as f:
        data = f.read()
    _kind, size, _scale, pixels = data.split(b"\n", 3)
    width, height = (int(v) for v in size.split())
    x, y = center
    return struct.unpack_from("<f", pixels, 4 * ((height - 1 - y) * width + x))[0]


def name_of(rgb):
    r, g, b = rgb
    hi, lo = 150, 100
    if r >= hi and g <= lo and b <= lo:
        return "red"
    if g >= hi and r <= lo and b <= lo:
        return "green"
    if b >= hi and r <= lo and g <= lo:
        return "blue"
    if r >= hi and g >= hi and b <= lo:
        return "yellow"
    if max(rgb) - min(rgb) <= 40:
        return "gray"
    return "other"


def regions_of(path, regions):
    return {label: mean_color(path, center) for label, center in regions.items()}


def check(label, got, want, failures):
    names = {k: name_of(v) for k, v in got.items()}
    ok = all(names[k] == w for k, w in want.items())
    print("%-22s %s  %s" % (label, "  ".join("%s %-6s %-13s" % (k[0], names[k], v) for k, v in got.items()),
                            "ok" if ok else "FAIL (want %s)" % want))
    if not ok:
        failures.append(label)


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "the check did not finish"))
        return 1
    regions = {k: tuple(v) for k, v in result["regions"].items()}
    failures = []

    c = result["colors"]
    check("colors", regions_of(c["image"], regions), {"Left": "red", "Middle": "green", "Right": "blue"}, failures)
    for label, lines in c["info"].items():
        if not lines or not lines[0].startswith("result=ok"):
            print("  MaterialInfo %s: %s  FAIL" % (label, lines[:1]))
            failures.append("info " + label)

    ch = result["change"]
    print("change: requests up to seq %d before it, first request with it seq %d" % (ch["seqBefore"], ch["changeSeq"]))
    for i, frame in enumerate(ch["frames"]):
        if not frame["image"]:
            continue
        after = frame["seq"] >= ch["changeSeq"]
        want = {"Left": "red", "Middle": "yellow" if after else "green", "Right": "blue"}
        label = "change %02d seq %d%s" % (i, frame["seq"], " first" if i == ch["firstAfter"] else "")
        check(label, regions_of(frame["image"], regions), want, failures if after else [])
    if ch["firstAfter"] is None:
        print("change: no UE frame answered the change  FAIL")
        failures.append("change")

    blast = os.path.join(folder, "playblast")
    for frame in range(1, 11):
        path = os.path.join(blast, "ue_%04d.png" % frame)
        if not os.path.exists(path):
            print("playblast %2d: no UE frame saved  FAIL" % frame)
            failures.append("playblast %d" % frame)
            continue
        want = {"Left": "red", "Middle": "green" if frame <= 4 else "yellow", "Right": "blue"}
        check("playblast %2d" % frame, regions_of(path, regions), want, failures)

    m = result["missing"]
    check("missing", regions_of(m["image"], regions), {"Left": "gray"}, failures)
    depth = depth_at(os.path.splitext(m["image"])[0] + ".pfm", regions["Left"])
    print("missing: UE depth at the left region %.1f cm" % depth)
    if not 590.0 <= depth <= 610.0:
        failures.append("missing depth")
    info = m["info"][0] if m["info"] else ""
    warnings = m["warnings"]
    print("missing: %s; %d warning(s)%s" % (info, len(warnings), (": " + warnings[0]) if warnings else ""))
    if not info.startswith("result=notFound"):
        failures.append("missing info")
    if len(warnings) != 1:
        failures.append("missing warnings")

    print("PASS" if not failures else "FAIL: " + ", ".join(failures))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

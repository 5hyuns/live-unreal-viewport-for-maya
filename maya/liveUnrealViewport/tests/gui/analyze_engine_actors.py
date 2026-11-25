"""Scores a engine_actors_check.py run: python analyze_engine_actors.py <output folder>

Per actor, the share of pixels inside a box around its image position whose
color changed between the "empty" and "shown" UE frames. Then:
  moved    the static mesh box changes and a box 120 cm higher changes
  swapped  the static mesh box differs from "shown" (cube -> cone)
PASS when the static and skeletal mesh actors show up and both checks of
the static mesh actor hold. The Niagara system is a one-shot burst, so it
is reported but not required (it may be over by the time of the frame).
"""
import json
import os
import sys

from PIL import Image, ImageChops

PIXEL_STEP = 3   # a pixel counts as changed when a channel moved by more than this (0-255)
THRESHOLD = 2.0  # percent of the box's pixels that must change
BOX_CM = 40.0    # half size of the box, in cm at the actors' depth


def box_change(a, b, center, half):
    x, y = center
    box = (int(x - half), int(y - half), int(x + half), int(y + half))
    diff = ImageChops.difference(a.crop(box), b.crop(box))
    pixels = list(diff.getdata())
    changed = sum(1 for p in pixels if max(p) > PIXEL_STEP)
    return 100.0 * changed / max(1, len(pixels))


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("run failed:", result.get("error"))
        return 1
    frames = {k: Image.open(v).convert("RGB") for k, v in result["frames"].items() if v}
    if len(frames) != 4:
        print("missing frames:", sorted(set(result["frames"]) - set(frames)))
        return 1
    ok = True
    for name, actor in result["actors"].items():
        half = BOX_CM * actor["pixelsPerCm"]
        change = box_change(frames["empty"], frames["shown"], actor["center"], half)
        required = name != "luvNiagara"
        seen = change > THRESHOLD
        ok &= seen or not required
        print("%-12s shown vs empty %6.2f %%  %s%s" % (name, change, "seen" if seen else "NOT seen",
                                                   "" if required else " (not required)"))
    static = result["actors"]["luvStatic"]
    half = BOX_CM * static["pixelsPerCm"]
    left = box_change(frames["shown"], frames["moved"], static["center"], half)
    arrived = box_change(frames["shown"], frames["moved"], result["movedCenter"], half)
    swapped = box_change(frames["shown"], frames["swapped"], static["center"], half)
    for label, value in (("moved: old place", left), ("moved: new place", arrived), ("swapped", swapped)):
        passed = value > THRESHOLD
        ok &= passed
        print("%-18s %6.2f %%  %s" % (label, value, "ok" if passed else "FAIL"))
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

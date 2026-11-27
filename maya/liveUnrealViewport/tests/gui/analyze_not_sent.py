"""Scores not_sent_check.py: counts the orange text pixels of the "Not in
Unreal" line in the top-left strip of each grab.

  python maya/liveUnrealViewport/tests/gui/analyze_not_sent.py <output folder>

PASS when the line shows in on.png and after_blast.png, not in none.png,
off.png or the playblast frames, -notSent named the sphere and the
particles, and one Script Editor warning named them.
"""
import glob
import json
import os
import sys

from PIL import Image

MIN_ON = 40   # orange pixels of a shown line
MAX_OFF = 5   # stray pixels allowed where it must not show


def orange_pixels(path):
    """Pixels whose hue is the line's orange (1.0, 0.55, 0.1), anti-aliased
    edges included: red strong, green about half of red, little blue. The
    status line above it is yellow (green near red) and does not count."""
    image = Image.open(path).convert("RGB")
    w, h = image.size
    strip = image.crop((0, 0, w * 2 // 3, min(h, 110)))
    count = 0
    for r, g, b in strip.getdata():
        if r >= 120 and 0.38 * r <= g <= 0.72 * r and b <= 0.35 * r:
            count += 1
    return count


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    counts = {}
    for name in ("none", "on", "off", "after_blast"):
        path = os.path.join(folder, name + ".png")
        counts[name] = orange_pixels(path) if os.path.exists(path) else None
    frames = sorted(glob.glob(os.path.join(folder, "blast", "*.png")))
    counts["blast"] = [orange_pixels(p) for p in frames]

    listed = result.get("not_sent", [])
    kinds = sorted(set(listed[0::2]))
    checks = {
        "run ok": result.get("ok") is True,
        "no line without such items": counts["none"] is not None and counts["none"] <= MAX_OFF,
        "line shows": (counts["on"] or 0) >= MIN_ON,
        "showNotSent off hides it": counts["off"] is not None and counts["off"] <= MAX_OFF,
        "not in playblast frames": bool(frames) and all(c <= MAX_OFF for c in counts["blast"]),
        "back after the playblast": (counts["after_blast"] or 0) >= MIN_ON,
        "-notSent lists NURBS and particles": kinds == ["NURBS", "particles"],
        "one warning for %d draws" % result.get("draws", 0): len(result.get("warnings", [])) == 1,
    }
    for name, ok in checks.items():
        print("%-4s %s" % ("ok" if ok else "FAIL", name))
    print("orange pixels:", counts)
    print("warnings:", result.get("warnings"))
    passed = all(checks.values())
    print("PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

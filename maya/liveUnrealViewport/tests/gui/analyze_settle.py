"""Reads a run of tests/gui/settle_check.py: one line per sample with the
time since the camera stopped, Maya's draw/request counters, UE frames and
the image's sharpness relative to the reference (the same view rendered with
a camera cut and full warm-up: no blur from the move). Sharpness is the mean
horizontal gradient over the mean gray level, so the reference's other
exposure (a camera cut resets auto exposure) does not count; motion blur and
temporal smear along the turn lower it.

PASS when, within 1 s of the stop, the sharpness stays at LIMIT of the
reference or above, and Maya sends no request over the last 2 s (an idle
view does not keep UE rendering).

    python analyze_settle.py <run folder>   (the folder holding result.json)
"""
import json
import os
import sys

from PIL import Image, ImageChops, ImageStat

LIMIT = 0.95  # of the reference's sharpness


def sharpness(path):
    gray = Image.open(path).convert("L")
    gradient = ImageStat.Stat(ImageChops.difference(gray, ImageChops.offset(gray, 1, 0))).mean[0]
    return gradient / max(ImageStat.Stat(gray).mean[0], 1e-6)


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if not result.get("ok"):
        print("run failed:", result.get("error"))
        return 1
    reference = os.path.join(folder, "settle", "reference.png")
    if not os.path.exists(reference):
        print("no reference image")
        return 1
    print("renderWarmup:", result.get("renderWarmup"), " stop counters:", result["atStop"])
    print("     t   draws  requests  ueFrames  sharpness/reference")
    ref = sharpness(reference)
    settled_at = None
    for s in result["samples"]:
        diff = sharpness(s["image"]) / ref if s.get("image") else None
        if diff is not None and diff >= LIMIT:
            settled_at = s["t"] if settled_at is None else settled_at
        else:
            settled_at = None
        print("%6.2f %7d %9d %9d  %s" % (s["t"], s["draws"], s["requests"], s["ueFrames"],
                                         "%.3f" % diff if diff is not None else "-"))
    samples = result["samples"]
    idle = samples[-1]["requests"] - samples[-8]["requests"]
    print("at %.2f of the reference or sharper from %s s on; requests in the last 2 s: %d" % (LIMIT, settled_at, idle))
    ok = settled_at is not None and settled_at <= 1.0 and idle == 0
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

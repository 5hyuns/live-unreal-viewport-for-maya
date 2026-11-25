"""Scores a run of tests/gui/view_options_check.py.

  exposure  mean gray at fixed EV100 3 is under 0.6 of that at EV100 0
            (three stops apart), and auto exposure back on gives the first
            auto image's level again (within 15 %)
  blur      the image saved while turning is sharper with motion blur off
            than with it on: the floor's (lower half) gradient energy, mean
            of the squared horizontal and vertical differences, at least
            doubles

    python analyze_view_options.py <run folder>   (the folder holding result.json)
"""
import json
import os
import sys

import numpy as np
from PIL import Image, ImageStat


def gray(path):
    return ImageStat.Stat(Image.open(path).convert("L")).mean[0]


def edge_energy(path):
    g = np.asarray(Image.open(path).convert("L"), dtype=np.float64)
    g = g[g.shape[0] // 2:]
    return float((np.diff(g, axis=1) ** 2).mean() + (np.diff(g, axis=0) ** 2).mean())


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if result.get("error"):
        print("run failed:", result["error"])
        return 1
    ok = True
    for c in result["checks"]:
        print("%-28s %s" % (c["name"], "ok" if c["ok"] else "FAIL"))
        ok = ok and c["ok"]
    img = result["images"]
    g = {k: gray(img[k]) for k in ("auto", "ev0", "ev3", "auto_again")}
    print("mean gray: " + "  ".join("%s %.1f" % kv for kv in g.items()))
    darker = g["ev3"] < 0.6 * g["ev0"]
    back = abs(g["auto_again"] - g["auto"]) <= 0.15 * max(g["auto"], 1.0)
    print("EV100 3 darker than 0: %s   auto exposure restored: %s" % (darker, back))
    on, off = edge_energy(img["blur_on"]), edge_energy(img["blur_off"])
    sharper = off >= 2.0 * on
    print("floor edge energy while turning: blur on %.2f  off %.2f  (%.2fx)  %s" % (on, off, off / on, sharper))
    ok = ok and darker and back and sharper
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

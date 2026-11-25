"""Scores the draw logs and images written by playblast_override_check.py.

  python analyze_playblast_override.py <result folder>        (needs Pillow and numpy)

Pass per playblast case: the override drew exactly once per frame, frames
1-24 in order, at the playblast's output size, with the "playblasting"
condition true on every draw. For interactive playback the condition must
be false on every draw.

Also reported, not judged (playblast_wait_check.py covers waiting for UE): how many
images of each playblast to images carry the UE image, recognised as
fake-ue's two-level checkerboard covering the frame.
Exit code 0 when every case passes.
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image

FRAMES = [float(f) for f in range(1, 25)]


def has_ue_image(path):
    gray = np.asarray(Image.open(path).convert("L")).astype(int)
    values, counts = np.unique(gray, return_counts=True)
    top = counts[np.argsort(-counts)[:2]].sum() / gray.size
    levels = set(values[np.argsort(-counts)[:2]].tolist())
    return top > 0.95 and levels == {200, 64}


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("playblast_override_check did not finish:\n" + result.get("error", ""))
        return 1
    panel = tuple(result["panelSize"])
    expected = {"panel": None, "size": (1280, 720), "offscreen": (1280, 720), "movie": None}
    ok = True
    for name, case in result["cases"].items():
        draws = case["draws"]
        sizes = sorted({(d["width"], d["height"]) for d in draws})
        if name == "play":
            good = bool(draws) and not any(d["playblasting"] for d in draws)
            print("%-10s %2d draws, playblasting never set: %s" % (name, len(draws), "PASS" if good else "FAIL"))
        else:
            times = [d["time"] for d in draws]
            size_ok = len(sizes) == 1 and (expected[name] is None or sizes[0] == expected[name])
            good = times == FRAMES and size_ok and all(d["playblasting"] for d in draws) and "error" not in case
            line = "%-10s %2d draws, times 1-24 in order: %s, size %s, playblasting on all: %s  %s" % (
                name, len(draws), times == FRAMES, sizes, all(d["playblasting"] for d in draws),
                "PASS" if good else "FAIL")
            images = sorted(glob.glob(os.path.join(folder, name, "*.png")))
            if images:
                missing = [i + 1 for i, p in enumerate(images) if not has_ue_image(p)]
                line += "\n           UE image in %d of %d images%s" % (
                    len(images) - len(missing), len(images), ", missing in frames %s" % missing if missing else "")
            print(line)
        ok &= good
    print("panel size %s; playblast override %s" % (panel, "PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

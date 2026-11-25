"""Scores the frames written by repeat_playblast_check.py.

  python analyze_repeat_playblast.py <result folder>        (needs Pillow and numpy)

Pass: per frame 1-100, run b and run c (after reconnecting) against run a: at
least 99.9 % of pixels within 2 levels of 255 on every channel.

Warm-up default: frames 1-48 with render warm-up 0, 2, 4, 8 and 16 against
warm-up 32. The default is the smallest count whose frames all have at least
99.9 % of pixels within 2 levels of the reference. The time per playblast
frame of each count is listed (Maya and UE together).

Writes <folder>/repeat_scores.json. Exit code 0 when the frames match and a warm-up
default was found.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

MIN_SHARE = 0.999
MAX_LEVELS = 2
REFERENCE = "32"


def load(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def share_within(a, b):
    """Share of pixels whose every channel differs by at most MAX_LEVELS, and
    the largest difference."""
    diff = np.abs(a - b).max(axis=2)
    return float((diff <= MAX_LEVELS).mean()), int(diff.max())


def compare_runs(folder, ref, other, frames):
    rows = []
    for f in frames:
        pa = os.path.join(folder, ref, "ue_%04d.png" % f)
        pb = os.path.join(folder, other, "ue_%04d.png" % f)
        if not (os.path.exists(pa) and os.path.exists(pb)):
            rows.append({"frame": f, "pass": False, "error": "missing"})
            continue
        share, worst = share_within(load(pa), load(pb))
        rows.append({"frame": f, "share": round(share, 6), "maxDiff": worst, "pass": share >= MIN_SHARE})
    return rows


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("repeat_playblast_check did not finish:\n" + result.get("error", "(no error text)"))
        return 1
    frames = list(range(result["first"], result["last"] + 1))
    scores = {"runs": {}, "warmups": {}}
    same = True
    for name, run in result["runs"].items():
        print("run %s: %.1f s, %d frames saved" % (name, run["seconds"], sum(s != "none" for s in run["saves"])))
    for other in ("b", "c"):
        rows = compare_runs(folder, "a", other, frames)
        scores["runs"][other] = rows
        bad = [r for r in rows if not r["pass"]]
        shares = [r["share"] for r in rows if "share" in r]
        print("a vs %s: %d of %d frames pass; lowest share %.5f; largest difference %s levels%s" % (
            other, len(rows) - len(bad), len(rows), min(shares) if shares else 0,
            max((r.get("maxDiff", 0) for r in rows), default=0),
            "; failing frames %s" % [r["frame"] for r in bad][:20] if bad else ""))
        same &= not bad

    wf = result["warmupFrames"]
    default = None
    for n in sorted(int(k) for k in result["warmups"] if k != REFERENCE):
        rows = compare_runs(folder, "warmup_" + REFERENCE, "warmup_%d" % n, wf)
        seconds = result["warmups"][str(n)]["seconds"]
        ok = all(r["pass"] for r in rows)
        scores["warmups"][str(n)] = {"frames": rows, "secondsPerFrame": seconds / len(wf), "pass": ok}
        shares = [r.get("share", 0) for r in rows]
        worst = min(rows, key=lambda r: r.get("share", 0))
        print("warm-up %2d: lowest share %.4f (frame %d), frame 1 %.4f, frames from 2 on %.4f-%.4f, "
              "largest difference %s; %.0f ms per frame  %s" % (
                  n, worst.get("share", 0), worst["frame"], shares[0], min(shares[1:]), max(shares[1:]),
                  max(r.get("maxDiff", 0) for r in rows), 1000 * seconds / len(wf), "within" if ok else "-"))
        if ok and default is None:
            default = n
    ref_seconds = result["warmups"][REFERENCE]["seconds"]
    print("warm-up %s (reference): %.0f ms per frame" % (REFERENCE, 1000 * ref_seconds / len(wf)))
    scores["warmupDefault"] = default
    scores["same"] = same
    print("smallest warm-up within the reference: %s" % default)
    with open(os.path.join(folder, "repeat_scores.json"), "w") as f:
        json.dump(scores, f, indent=2)
    print("repeat playblast " + ("PASS" if same else "FAIL"))
    return 0 if same and default is not None else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

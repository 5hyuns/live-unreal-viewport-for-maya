"""Scores the frames written by sequence_playblast_check.py.

  python analyze_sequence_playblast.py <result folder>        (needs Pillow and numpy)

Every frame FIRST-LAST of the sequence playblast:
  once     exactly one saved UE frame of that Maya frame, request numbers
           one apart (no frame dropped, none shown twice)
  camera   the panel looked through the shot's camera (read when the time
           moves on to the next frame)
Every reference frame (see sequence_playblast_check.py): the sequence's
playblast image against the separate playblast of that frame, which starts
without history. Mean absolute difference (0-255) and the share of pixels off
by more than 32 must stay under MAX_MEAN / MAX_SHARE: a frame from the wrong
time, or history from the frame or the shot before (a ghost), shows up there.
Writes <folder>/sequence_scores.json. Exit code 0 when all pass.
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image

MAX_MEAN = 2.0
MAX_SHARE = 0.005
OFF = 32


def rgb(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def compare(a, b):
    d = np.abs(rgb(a) - rgb(b)).max(axis=2)
    return float(d.mean()), float((d > OFF).mean())


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("sequence_playblast_check did not finish:\n" + result.get("error", "(no error text)"))
        return 1
    first, last = result["first"], result["last"]
    shots = result["shots"]

    def shot_of(frame):
        return next(s for s in shots if s[1] <= frame <= s[2])

    saves = [s for s in result["saves"] if s["save"] != "none"]
    by_frame = {}
    for s in saves:
        by_frame.setdefault(int(round(float(s["save"].split()[0]))), []).append(s)
    seqs = [int(float(s["save"].split()[1])) for s in saves]
    problems = []
    for f in range(first, last + 1):
        got = by_frame.get(f, [])
        if len(got) != 1:
            problems.append("frame %d: %d saved UE frames" % (f, len(got)))
            continue
        # The camera is read when the time moves on, so it is the next frame's.
        if f < last:
            cam = got[0]["camera"].split("|")[-1]
            if not cam.startswith(shot_of(f + 1)[3]):
                problems.append("frame %d: panel camera %s, shot camera %s" % (f + 1, cam, shot_of(f + 1)[3]))
    if seqs != list(range(seqs[0], seqs[0] + len(seqs))):
        problems.append("request numbers not consecutive")

    rows = []
    for f in result["referenceFrames"]:
        seq_png = os.path.join(folder, "seq", "blast", "frame.%04d.png" % f)
        refs = sorted(glob.glob(os.path.join(folder, "ref", str(f), "frame.*.png")))
        if not os.path.exists(seq_png) or not refs:
            rows.append({"frame": f, "pass": False, "error": "missing image"})
            continue
        mean, share = compare(seq_png, refs[-1])
        start = shot_of(f)[1]
        rows.append({"frame": f, "shotFrame": f - start, "mean": round(mean, 3), "share": round(share, 5),
                     "pass": mean <= MAX_MEAN and share <= MAX_SHARE})
    for r in rows:
        mark = "ok  " if r["pass"] else "FAIL"
        print("%s frame %3d (shot frame %s) mean %s share %s" % (mark, r["frame"], r.get("shotFrame"),
                                                                 r.get("mean"), r.get("share", r.get("error"))))
    for p in problems:
        print("FAIL " + p)
    ok = not problems and all(r["pass"] for r in rows)
    print("sequence %.1f s, references %.1f s; saved UE frames %d for %d frames" % (
        result.get("sequenceSeconds", 0), result.get("referenceSeconds", 0), len(saves), last - first + 1))
    print("reference frames passing: %d of %d" % (sum(r["pass"] for r in rows), len(rows)))
    with open(os.path.join(folder, "sequence_scores.json"), "w") as f:
        json.dump({"pass": ok, "problems": problems, "frames": rows}, f, indent=2)
    print("sequence playblast " + ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

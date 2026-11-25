"""Reads a run of tests/gui/move_stop_check.py: per cycle, the sharpness
of the image while moving and at each sample after the stop, relative to the
reference (the same view with a camera cut and full warm-up), plus the
UE frame rate and per-frame UE GPU time of the whole run. Sharpness is the
mean horizontal gradient over the mean gray level (analyze_settle.sharpness).

PASS when, in every cycle, the samples from 0.5 s after the stop on stay at
LIMIT of the reference or above, Maya sends no request in the last two
samples of a hold (a still view does not keep UE rendering), and UE's mean
GPU time per frame stays under GPU_LIMIT_MS (no warm-up passes while moving).

    python analyze_move_stop.py <run folder>   (the folder holding result.json)
"""
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_settle import sharpness  # noqa: E402

LIMIT = 0.95
GPU_LIMIT_MS = 5.0


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if not result.get("ok"):
        print("run failed:", result.get("error"))
        return 1
    ok = True
    for c in result["cycles"]:
        ref = sharpness(c["reference"])
        values = [sharpness(s["image"]) / ref for s in c["samples"]]
        settled = all(v >= LIMIT for s, v in zip(c["samples"], values) if s["t"] >= 0.5)
        idle = c["samples"][-1]["requests"] - c["samples"][-2]["requests"]
        print("cycle %d  moving %.2f  after stop %s  requests in last samples %d  %s" % (
            c["index"], sharpness(c["moving"]) / ref,
            " ".join("%.2fs:%.2f" % (s["t"], v) for s, v in zip(c["samples"], values)), idle,
            "ok" if settled and idle == 0 else "FAIL"))
        ok = ok and settled and idle == 0
    stats = dict(re.findall(r"(\w+)=([\d.]+)", result["status"]))
    frames = float(stats["ueFrames"])
    gpu = float(stats["ueGpuMsTotal"]) / frames if frames else 0.0
    print("draws %s requests %s UE frames shown %d  UE GPU per frame %.2f ms" % (
        stats["draws"], stats["requests"], frames, gpu))
    ok = ok and gpu < GPU_LIMIT_MS
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

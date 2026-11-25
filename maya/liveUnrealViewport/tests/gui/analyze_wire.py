"""Scores the shots of wire_check.py.

usage: python analyze_wire.py <folder>   (build/e2e-check/wire_check-<device>[-tag])

Wire pixels of a shot: pixels that differ from the median of the
nothing-selected shots by more than THRESHOLD (sum over RGB). Reported:
  noise     pixels that differ between nothing-selected shots (UE's own
            frame-to-frame change), as a share of the wire pixels
  wire      wire pixels per selected shot
  flicker   per pair of consecutive selected shots, the wire pixels in one
            but not the other, as a share of the wire pixels in either
Pass when flicker stays under MAX_FLICKER.
"""
import os
import sys

import numpy as np
from PIL import Image

THRESHOLD = 90
MAX_FLICKER = 0.03


def load(folder, name):
    return np.asarray(Image.open(os.path.join(folder, name + ".png")).convert("RGB")).astype(np.int16)


def main(folder):
    n = sum(1 for f in os.listdir(folder) if f.startswith("selected_") and f.endswith(".png"))
    none = [load(folder, "none_%d" % k) for k in range(n)]
    sel = [load(folder, "selected_%d" % k) for k in range(n)]
    base = np.median(np.stack(none), axis=0)
    wire = [np.abs(s - base).sum(axis=2) > THRESHOLD for s in sel]
    noise = [np.abs(s - base).sum(axis=2) > THRESHOLD for s in none]
    mean_wire = float(np.mean([w.sum() for w in wire]))
    flicker = [float((a ^ b).sum()) / max(float((a | b).sum()), 1.0) for a, b in zip(wire, wire[1:])]
    print("wire pixels per shot: %s" % " ".join(str(int(w.sum())) for w in wire))
    print("noise (unselected) share of wire: %.4f" % (np.mean([m.sum() for m in noise]) / max(mean_wire, 1.0)))
    print("flicker per pair: %s" % " ".join("%.4f" % f for f in flicker))
    worst = max(flicker) if flicker else 1.0
    ok = mean_wire > 500 and worst < MAX_FLICKER
    print("flicker mean %.4f max %.4f" % (float(np.mean(flicker)), worst))
    print("wire " + ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

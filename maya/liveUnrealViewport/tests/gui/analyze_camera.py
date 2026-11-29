"""Scores a camera_check.py run: python analyze_camera.py <run folder>.

Pulled camera: position within 0.1 cm and horizontal FOV within 0.01 degrees
of what UE logged. Depth of field: turning it on in Maya's camera leaves the
UE image as sharp as before (strongest edges within 10 %), since UE takes
depth of field from its level.
Needs PIL (system python, not mayapy).
"""
import glob
import json
import os
import re
import sys

from PIL import Image, ImageFilter


def sharpness(path):
    """99.5th percentile of the absolute Laplacian: the strength of the
    strongest edges (flat, slightly noisy areas do not count)."""
    gray = Image.open(path).convert("L")
    edges = gray.filter(ImageFilter.Kernel((3, 3), [0, 1, 0, 1, -4, 1, 0, 1, 0], scale=1, offset=128))
    counts = [0] * 129
    for v, n in enumerate(edges.histogram()):
        counts[min(abs(v - 128), 128)] += n
    target = 0.995 * gray.width * gray.height
    seen = 0
    for level, n in enumerate(counts):
        seen += n
        if seen >= target:
            return float(level)
    return 128.0


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if not result.get("ok"):
        print("FAIL: run did not finish:", result.get("error"))
        return 1
    lines = [l for l in open(os.path.join(folder, "ue.log"), errors="replace") if "viewport camera sent" in l]
    if not lines:
        print("FAIL: UE did not log a viewport camera")
        return 1
    m = re.search(r"position (\S+) (\S+) (\S+), horizontal FOV (\S+)", lines[-1])
    ue_pos = [float(m.group(i)) for i in (1, 2, 3)]
    ue_fov = float(m.group(4))
    maya_pos = result["pulledMatrix"][12:15]
    dpos = max(abs(a - b) for a, b in zip(ue_pos, maya_pos))
    dfov = abs(ue_fov - result["pulledFov"])
    ok_pull = dpos <= 0.1 and dfov <= 0.01
    print("pull: UE %s fov %.4f | Maya %s fov %.4f | d %.5f cm, %.5f deg -> %s" %
          (ue_pos, ue_fov, [round(v, 4) for v in maya_pos], result["pulledFov"], dpos, dfov,
           "PASS" if ok_pull else "FAIL"))

    sharp = sorted(glob.glob(os.path.join(folder, "sharp", "*.png")))
    dof = sorted(glob.glob(os.path.join(folder, "dof", "*.png")))
    if not sharp or not dof:
        print("FAIL: missing frames")
        return 1
    s0, s1 = sharpness(sharp[-1]), sharpness(dof[-1])
    ok_dof = abs(s1 - s0) <= 0.1 * s0
    print("Maya depth of field ignored: sharpness off %.3f, on %.3f (ratio %.2f) -> %s" % (s0, s1, s1 / s0, "PASS" if ok_dof else "FAIL"))
    print("RESULT", "PASS" if ok_pull and ok_dof else "FAIL")
    return 0 if ok_pull and ok_dof else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

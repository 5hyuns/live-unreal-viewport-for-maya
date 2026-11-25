"""Scores the playblast images written by playblast_wait_check.py.

  python analyze_playblast_wait.py <result folder> delay|busy|stall    (needs Pillow and numpy)

fake-ue ran with --time-color, so a UE image's color tells the Maya frame it
answers: R = (f % 16) * 16 + 8, G = (f / 16 % 16) * 16 + 8, B = 200. Each
image is decoded from a patch away from the cube and the HUD.

  delay  (fake-ue --time-color --delay-ms 30): every image carries its own
         frame, and the playblast took at least 30 ms per frame.
  busy   (--time-color --busy 3 --busy-after 10): every image carries its own
         frame, and the playblast took at least 3 s (it waited through the
         busy time instead of giving up).
  stall  (--time-color --stall-after 10): frames 1-10 carry their own frame,
         later frames UE's last image (frame 10); one warning names frame 11;
         the playblast finished within 10 s (Maya did not hang); the red HUD
         line shows in frames 11-48 and not before.
Exit code 0 on PASS.
"""
import json
import os
import sys

import numpy as np
from PIL import Image


def decode(path):
    """The Maya frame whose time color fills the image's test patch, or None."""
    rgb = np.asarray(Image.open(path).convert("RGB")).astype(int)
    h, w, _ = rgb.shape
    patch = rgb[h * 2 // 5:h * 2 // 5 + 40, 60:120].reshape(-1, 3)
    r, g, b = np.median(patch, axis=0)
    if abs(b - 200) > 3 or abs((r - 8) / 16 - round((r - 8) / 16)) * 16 > 3 or \
            abs((g - 8) / 16 - round((g - 8) / 16)) * 16 > 3:
        return None
    return int(round((g - 8) / 16)) * 16 + int(round((r - 8) / 16))


def red_hud_pixels(path):
    """Pixels of the red warning color in the HUD's corner (upper left)."""
    rgb = np.asarray(Image.open(path).convert("RGB")).astype(int)
    corner = rgb[0:60, 0:700]
    red = (corner[..., 0] > 180) & (corner[..., 1] < 130) & (corner[..., 2] < 130)
    return int(red.sum())


def main(folder, mode):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print("playblast_wait_check did not finish:\n" + result.get("error", ""))
        return 1
    first, last = result["first"], result["last"]
    frames = list(range(first, last + 1))
    files = result["files"]
    print("settings: %s; connected: %s" % (result.get("settings"), result.get("connected")))
    print("playblast: %d images in %.2f s (%.0f ms per frame)%s" % (
        len(files), result["seconds"], 1000 * result["seconds"] / max(1, len(frames)),
        "; ERROR " + result["playblastError"] if "playblastError" in result else ""))
    print("warnings: %s" % (result["warnings"] or "none"))
    if len(files) != len(frames):
        print("playblast wait %s FAIL: expected %d images" % (mode, len(frames)))
        return 1
    decoded = [decode(os.path.join(folder, "frames", name)) for name in files]
    expected = list(frames)
    if mode == "stall":
        expected = [f if f <= 10 else 10 for f in frames]
    wrong = [(f, d) for f, d, e in zip(frames, decoded, expected) if d != e]
    print("images with the expected frame color: %d of %d%s" % (
        len(frames) - len(wrong), len(frames), "; wrong (frame, decoded): %s" % wrong if wrong else ""))

    ok = not wrong and "playblastError" not in result
    if mode == "delay":
        ok &= result["seconds"] >= 0.030 * len(frames)
    elif mode == "busy":
        ok &= result["seconds"] >= 3.0 and not result["warnings"]
    elif mode == "stall":
        ok &= result["seconds"] < 10.0
        ok &= len(result["warnings"]) == 1 and "frame 11" in result["warnings"][0]
        red = [red_hud_pixels(os.path.join(folder, "frames", name)) for name in files]
        late = sum(1 for f, n in zip(frames, red) if f > 10 and n > 20)
        early = sum(1 for f, n in zip(frames, red) if f <= 10 and n > 20)
        print("red HUD line: in %d of %d frames after 10, in %d of 10 before" % (late, len(frames) - 10, early))
        ok &= late == len(frames) - 10 and early == 0
    else:
        print("unknown mode %s" % mode)
        return 2
    print("after the playblast: %s" % result.get("afterStatus", "")[:40])
    print("playblast wait %s %s" % (mode, "PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))

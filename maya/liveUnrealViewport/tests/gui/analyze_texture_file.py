"""Scores a texture_file_check.py run:
python analyze_texture_file.py <output folder>.

For each phase, the colour UE drew on the plane's left and right halves,
named by the channel that leads the other two by 30 or more (the material
is lit, so pure colours come out darker): red, green, blue, or "even" when
no channel leads (the white texture under light).
Pass when: asset = even / even, file = red / blue, edited = green / red.
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_materials import mean_color  # noqa: E402

WANT = {"asset": ("even", "even"), "file": ("red", "blue"), "edited": ("green", "red")}


def lead(rgb):
    names = ("red", "green", "blue")
    top = max(range(3), key=lambda i: rgb[i])
    others = [rgb[i] for i in range(3) if i != top]
    return names[top] if rgb[top] - max(others) >= 30 else "even"


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "run failed"))
        return 1
    failures = []
    for phase, want in WANT.items():
        entry = result["phases"].get(phase, {})
        if "frame" not in entry:
            failures.append(phase)
            print("%-7s no frame" % phase)
            continue
        colours = [mean_color(entry["frame"], p) for p in result["pixels"]]
        got = tuple(lead(c) for c in colours)
        ok = got == want
        if not ok:
            failures.append(phase)
        print("%-7s left %-5s %-15s right %-5s %-15s %s" % (phase, got[0], colours[0], got[1], colours[1],
                                                            "ok" if ok else "want %s / %s" % want))
    print("PASS" if not failures else "FAIL")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

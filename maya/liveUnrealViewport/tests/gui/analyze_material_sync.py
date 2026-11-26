"""Scores a material_sync_check.py run: python analyze_material_sync.py <output folder>.

Colors are named as in analyze_materials.py (mean of a 41 x 41 px patch).
Pass when, with the automatic match on, the three groups name the matching
test materials and the saved UE frame shows left red, middle green, right
blue. A run with LUV_MATERIAL_SYNC=off is reported (no test colors
expected) and never passes.
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_materials import mean_color, name_of  # noqa: E402

WANT = {"Left": ("red", "/Game/LuvTests/Materials/M_LuvTestRed.M_LuvTestRed"),
        "Middle": ("green", "/Game/LuvTests/Materials/M_LuvTestGreen.M_LuvTestGreen"),
        "Right": ("blue", "/Game/LuvTests/Materials/M_LuvTestBlue.M_LuvTestBlue")}


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "run failed"))
        return 1
    print("automatic match %s, UE list %d materials, matched after %.1f s" %
          ("on" if result["sync"] else "off", result["ue_list_size"], result["matched_after_s"]))
    failures = []
    for label, (color, path) in WANT.items():
        rgb = mean_color(result["frame"], result["regions"][label])
        got = name_of(rgb)
        material = result["materials"][label]
        ok = got == color and material == path
        print("%-6s %-6s %-15s %s  %s" % (label, got, rgb, material or "(no UE material)", "ok" if ok else "FAIL"))
        if not ok:
            failures.append(label)
    passed = result["sync"] and not failures
    print("PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

"""Scores a character_materials_check.py run:
python analyze_character_materials.py <output folder>.

For every phase, row (reference) and face: the UE material the group holds
and the colour UE drew there (named as in analyze_materials.py). Pass when,
with the automatic match on, every group holds what is expected and every
face shows its material's colour (red / green / blue; the face without a UE
material shows the default: a dim gray the sky light tints, no channel above 150). A run with LUV_MATERIAL_SYNC=off is
printed as the "before" image and never passes. In the UE edit phases
M_LuvTestRed shows the colour UE gave it (yellow).
"""
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_materials import mean_color, name_of  # noqa: E402

COLOR = {"M_LuvTestRed": "red", "M_LuvTestGreen": "green", "M_LuvTestBlue": "blue", "": "gray"}


def colour_for(path, recolour=None):
    name = path.rsplit("/", 1)[-1].split(".")[0]
    return (recolour or {}).get(name) or COLOR.get(name, "other")


def main(folder):
    with open(os.path.join(folder, "result.json")) as f:
        result = json.load(f)
    if not result.get("ok"):
        print(result.get("error", "run failed"))
        return 1
    print("automatic match %s" % ("on" if result["sync"] else "off"))
    failures = []
    for phase, entry in result["phases"].items():
        print("%s: groups ready after %.1f s, UE list %d" % (phase, entry["ready_after_s"], entry["ue_list_size"]))
        for ns, faces in entry["rows"].items():
            cells = []
            for face in faces:
                got = name_of(mean_color(entry["frame"], face["pixel"])) if "frame" in entry else "no-frame"
                if got in ("gray", "other") and max(mean_color(entry["frame"], face["pixel"])) < 150:
                    got = "gray"  # the default material (gray, tinted by the sky light)
                want = colour_for(face["expected"], entry.get("recolour"))
                ok = face["material"] == face["expected"] and got == want
                cells.append("%-5s%s" % (got, "" if ok else "(!%s)" % want))
                if not ok:
                    failures.append((phase, face["group"], face["material"], got))
            print("  %-6s %s" % (ns, "  ".join(cells)))
    for f in failures:
        print("FAIL %s %s material=%r colour=%s" % f)
    passed = result["sync"] and not failures
    print("PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

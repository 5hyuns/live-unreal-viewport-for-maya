"""Scores an asset_picker_check.py run: python analyze_asset_picker.py <run folder>.

For each of Maya's four entries (level, texture, engineActor, material) UE's picker
window has to open with the title of that kind, close after the pick, and
the picked asset has to land in Maya (opened level, texture parameter,
Engine Actor asset path, a new shading group on the faces selected).
"""
import json
import os
import sys

TITLES = {"level": "level", "texture": "texture", "engineActor": "Engine Actor", "material": "material"}


def main(folder):
    result = json.load(open(os.path.join(folder, "result.json")))
    if result.get("error"):
        print(result["error"])
    ok = bool(result.get("ok")) and result.get("connected") == "connected"
    for kind, word in TITLES.items():
        rec = result.get(kind) or {}
        checks = {
            "window opened": bool(rec.get("title")) and word.lower() in rec["title"].lower(),
            "window closed": bool(rec.get("closed")),
            "pick landed in Maya": bool(rec.get("landed")),
        }
        for name, passed in checks.items():
            print("%-5s %-12s %-20s %s" % ("PASS" if passed else "FAIL", kind, name,
                                         rec.get("title", "") if name == "window opened" else
                                         rec.get("value", "") if name == "pick landed in Maya" else rec.get("how", "")))
            ok &= passed
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

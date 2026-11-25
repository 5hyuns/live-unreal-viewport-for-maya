"""Prints a menu_check.py run: python analyze_menu.py <run folder>.

Also deletes the asset the bake action saved in the host project
(Content/LiveUnrealViewport/Baked/luvMenuCubeShape*.uasset).
"""
import glob
import json
import os
import sys


BAKED = os.path.join(os.path.dirname(__file__), "..", "..", "..", "..", "ue", "LiveUnrealViewportHost", "Content",
                     "LiveUnrealViewport", "Baked", "luvMenuCubeShape*.uasset")


def main(folder):
    for path in glob.glob(BAKED):
        os.remove(path)
        print("deleted", os.path.basename(path))
    result = json.load(open(os.path.join(folder, "result.json")))
    if result.get("error"):
        print(result["error"])
    for name, value in result.get("checks", {}).items():
        print("%-24s %s" % (name, "PASS" if value else "FAIL"))
    ok = result.get("ok") and result.get("checks") and all(result["checks"].values())
    print("RESULT", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))

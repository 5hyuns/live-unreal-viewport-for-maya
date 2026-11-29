"""Checks that docs/user-guide.md names every user-facing control.

Collected from the sources: the liveUnrealViewport command's flags (long
form, without the debug and test flags), the luv.* UE console variables
(without luv.Debug.*), the luvSettings and luvEngineActor attributes, the
dynamic attributes users set by hand, and the Live Unreal menu labels.
Prints what is missing; exit code 1 when anything is.

Usage: python tools/check-guide.py [guide.md]
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MAYA_SRC = ROOT / "maya/liveUnrealViewport/src"
UE_SRC = ROOT / "ue/LiveUnrealViewportHost/Plugins/LiveUnrealViewport/Source"
GUIDE = ROOT / "docs/user-guide.md"

# Flags for tests and diagnosis, not for users.
HIDDEN_FLAGS = {"-file"}
# Attributes users set by hand on Maya nodes (created by the plug-in or
# the menu on demand, so not found as node attributes).
DYNAMIC_ATTRS = ["luvMayaOnly", "luvCollision", "luvUeMaterial", "luvUeParams", "luvSendToUe", "luvUe"]


def read(path):
    return path.read_text(encoding="utf-8")


def command_flags():
    text = read(MAYA_SRC / "LuvCommand.cpp")
    flags = re.findall(r'const char\* k\w+\[\] = \{"-\w+", "(-\w+)"\};', text)
    return [f for f in flags if not f.startswith("-debug") and f not in HIDDEN_FLAGS]


def console_variables():
    names = set()
    for path in UE_SRC.rglob("*.cpp"):
        names.update(re.findall(r'TAutoConsoleVariable<\w+>\s+\w+\(TEXT\("(luv\.[\w.]+)"\)', read(path)))
    return sorted(n for n in names if not n.startswith("luv.Debug."))


def node_attributes(file_name):
    text = read(MAYA_SRC / file_name)
    # A hidden attribute (create line followed by n.setHidden(true)) is not a user control.
    pattern = r'(?:\.create|createParamsAttribute)\("(\w+)", "\w+"[^\n]*\n(\s*n\.setHidden\(true\);)?'
    return [name for name, hidden in re.findall(pattern, text) if not hidden]


def menu_labels():
    text = read(ROOT / "maya/liveUnrealViewport/python/luv_menu.py")
    block = text[text.index("ITEMS = ["):]
    block = block[:block.index("\n]")]
    return re.findall(r'^\s+\("([^"]+)",', block, re.M)


def main():
    guide = read(pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else GUIDE)
    groups = {
        "command flags": command_flags(),
        "UE console variables": console_variables(),
        "luvSettings attributes": node_attributes("LuvSettingsNode.cpp"),
        "luvEngineActor attributes": node_attributes("LuvEngineActorNode.cpp"),
        "dynamic attributes": DYNAMIC_ATTRS,
        "menu labels": menu_labels(),
    }
    missing = 0
    for group, names in groups.items():
        if not names:
            print(f"FAIL {group}: none found in the sources (pattern out of date?)")
            missing += 1
            continue
        absent = [n for n in names if n not in guide]
        print(f"{'ok  ' if not absent else 'FAIL'} {group}: {len(names) - len(absent)}/{len(names)}")
        for n in absent:
            print(f"     missing: {n}")
        missing += len(absent)
    print("PASS" if missing == 0 else f"{missing} missing")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())

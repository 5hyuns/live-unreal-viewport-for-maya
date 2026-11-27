"""Checks dist/ (made by tools/package.ps1) before it is handed out.

Every required file must be there, and nothing that must not ship: tests,
debug symbols (unless --with-pdb), build intermediates, Python caches,
test levels and assets, or hidden files and folders.
Prints the problems; exit code 1 when there are any.

Usage: python tools/check-dist.py [--with-pdb] [dist folder]
"""
import pathlib
import re
import sys

REQUIRED = [
    "user-guide.md",
    "THIRD_PARTY_NOTICES.txt",
    "maya/LiveUnrealViewport.mod",
    "maya/LiveUnrealViewport/user-guide.md",
    "maya/LiveUnrealViewport/plug-ins/liveUnrealViewport.mll",
    "maya/LiveUnrealViewport/plug-ins/shaders/luvComposite.fx",
    "maya/LiveUnrealViewport/plug-ins/shaders/luvComposite.ogsfx",
    "maya/LiveUnrealViewport/plug-ins/shaders/luvManipComposite.fx",
    "maya/LiveUnrealViewport/plug-ins/shaders/luvManipComposite.ogsfx",
    "maya/LiveUnrealViewport/scripts/luv_materials.py",
    "maya/LiveUnrealViewport/scripts/luv_material_match.py",
    "maya/LiveUnrealViewport/scripts/luv_material_sync.py",
    "maya/LiveUnrealViewport/scripts/luv_menu.py",
    "maya/LiveUnrealViewport/scripts/luv_panel.py",
    "ue/LiveUnrealViewport/LiveUnrealViewport.uplugin",
    "ue/LiveUnrealViewport/Binaries/Win64/UnrealEditor.modules",
    "ue/LiveUnrealViewport/Binaries/Win64/UnrealEditor-LiveUnrealViewportEditor.dll",
    "ue/LiveUnrealViewport/Binaries/Win64/UnrealEditor-LiveUnrealViewportRuntime.dll",
    "ue/LiveUnrealViewport/Content/M_LuvDefault.uasset",
    "ue/LiveUnrealViewport/Shaders",
    "ue/LiveUnrealViewport/Source/ThirdParty/LuvShared",
]

# (pattern on the path relative to dist, with forward slashes; reason).
FORBIDDEN = [
    (r"(?i)(^|/)tests?(/|$)", "tests"),
    (r"(?i)test", "test file"),
    (r"(^|/)Intermediate(/|$)", "build intermediates"),
    (r"(^|/)(Saved|DerivedDataCache|HostProject)(/|$)", "UE working folders"),
    (r"(^|/)__pycache__(/|$)|\.pyc$", "Python cache"),
    (r"(^|/)\.[^/]+(/|$)", "hidden file or folder"),
    (r"(?i)\.(obj|lib|exp|ilk|log|rsp)$", "build output"),
]


def main(argv):
    with_pdb = "--with-pdb" in argv
    rest = [a for a in argv if a != "--with-pdb"]
    dist = pathlib.Path(rest[0]) if rest else pathlib.Path(__file__).resolve().parent.parent / "dist"
    if not dist.is_dir():
        print(f"FAIL no folder {dist}")
        return 1

    problems = []
    for rel in REQUIRED:
        if not (dist / rel).exists():
            problems.append(f"missing: {rel}")

    rules = FORBIDDEN + ([] if with_pdb else [(r"(?i)\.pdb$", "debug symbols")])
    files = sorted(p.relative_to(dist).as_posix() for p in dist.rglob("*") if p.is_file())
    for rel in files:
        for pattern, reason in rules:
            if re.search(pattern, rel):
                problems.append(f"must not ship ({reason}): {rel}")
                break

    for p in problems:
        print(p)
    size = sum((dist / f).stat().st_size for f in files)
    print(f"{len(files)} files, {size / 1e6:.1f} MB; " + ("PASS" if not problems else f"{len(problems)} problems"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

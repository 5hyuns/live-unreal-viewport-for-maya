"""Checks dist/ (made by tools/package.ps1) before it is handed out.

Every required file must be there, and nothing that must not ship: tests,
debug symbols (unless --with-pdb), build intermediates, Python caches,
test levels and assets, or hidden files and folders.
The Maya module file names the Maya versions in the package (one section
each, with its plug-ins folder); every one of them needs its plug-in and
shaders, and every plug-in folder in the module needs its section.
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

# Each Maya version's folder in maya/LiveUnrealViewport/plug-ins/<version>/.
PER_MAYA_VERSION = [
    "liveUnrealViewport.mll",
    "shaders/luvComposite.fx",
    "shaders/luvComposite.ogsfx",
    "shaders/luvManipComposite.fx",
    "shaders/luvManipComposite.ogsfx",
]


def mod_sections(text):
    """(Maya version, plug-ins folder) of each section of a module file."""
    sections = []
    for line in text.splitlines():
        m = re.match(r"\+ MAYAVERSION:(\d{4}) ", line)
        if m:
            sections.append([m.group(1), None])
        m = re.match(r"plug-ins:\s*plug-ins/(\S+)\s*$", line)
        if m and sections:
            sections[-1][1] = m.group(1)
    return sections


def maya_problems(dist):
    """Problems with the Maya versions of the module: its sections and plug-in folders."""
    mod = dist / "maya/LiveUnrealViewport.mod"
    if not mod.is_file():
        return []  # reported as missing
    problems = []
    sections = mod_sections(mod.read_text(encoding="utf-8"))
    if not sections:
        problems.append("module file: no MAYAVERSION section")
    versions = []
    for version, folder in sections:
        if version != folder:
            problems.append(f"module file: the Maya {version} section needs plug-ins: plug-ins/{version}")
        versions.append(version)
        for rel in PER_MAYA_VERSION:
            if not (dist / "maya/LiveUnrealViewport/plug-ins" / version / rel).exists():
                problems.append(f"missing: maya/LiveUnrealViewport/plug-ins/{version}/{rel}")
    plugins = dist / "maya/LiveUnrealViewport/plug-ins"
    for folder in sorted(p.name for p in plugins.iterdir()) if plugins.is_dir() else []:
        if folder not in versions:
            problems.append(f"plug-ins/{folder} has no section in the module file")
    print("Maya versions: " + (", ".join(versions) or "none"))
    return problems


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
    problems += maya_problems(dist)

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

"""Matching Maya shading groups to UE materials by name.

Pure Python (no Maya), so the rules can be tested on their own. A Maya group
is described by its name and its surface shader's name; UE materials by their
object paths (/Game/Chars/MI_Skin.MI_Skin). Names are compared as keys:

  Maya:  drop the namespace (hero:skin_SG -> skin_SG), one trailing SG, _SG,
         _MAT, _MTL, _Shader or _SHD, one leading M_, MI_, MAT_ or MTL_
  UE:    the asset name without a leading M_, MI_, MIC_ or MAT_ and a trailing
         _Mat or _Inst
  both:  lower case, without '_', '-', '.' and spaces

A UE material is a candidate when its key equals the key of the shader's
(Maya material's) name or of its group's name. Only when neither name has a
candidate are the names tried again without the number Maya appends to keep
names unique (skin1, skin_SG1, hero:skin2 -> skin). Candidates are ranked
(first wins):
  1. under the folder hint given for the group's namespace
  2. its asset name equals the shader's or group's name without namespace
     (case and all)
  3. matched through the shader's name before the group's name
  4. a material instance (MI_/MIC_) before a material
  5. the shorter path, then alphabetical
"""
import re

MAYA_SUFFIXES = ("_sg", "sg", "_mat", "_mtl", "_shader", "_shd")
MAYA_PREFIXES = ("mi_", "m_", "mat_", "mtl_")
UE_PREFIXES = ("mic_", "mi_", "m_", "mat_")
UE_SUFFIXES = ("_mat", "_inst")
_SEPARATORS = re.compile(r"[_\-.\s]+")
_TRAILING_DIGITS = re.compile(r"[_\-.\s]*\d+$")

AUTO, AMBIGUOUS, NONE, MANUAL = "auto", "auto-ambiguous", "none", "manual"


def strip_namespace(name):
    return name.rsplit("|", 1)[-1].rsplit(":", 1)[-1]


def _drop_prefix(lower, prefixes):
    for p in prefixes:
        if lower.startswith(p) and len(lower) > len(p):
            return lower[len(p):]
    return lower


def _drop_suffix(lower, suffixes):
    for s in suffixes:
        if lower.endswith(s) and len(lower) > len(s):
            return lower[:-len(s)]
    return lower


def _squash(text):
    return _SEPARATORS.sub("", text)


def maya_key(name):
    lower = strip_namespace(name).lower()
    lower = _drop_suffix(lower, MAYA_SUFFIXES)
    lower = _drop_prefix(lower, MAYA_PREFIXES)
    return _squash(lower)


def _drop_number(lower):
    short = _TRAILING_DIGITS.sub("", lower)
    return short if short else lower


def maya_key_without_number(name):
    """The key with the number Maya appends removed, before and after the
    group suffix: skin1, skin_SG1, skin2SG -> skin."""
    lower = _drop_number(strip_namespace(name).lower())
    lower = _drop_number(_drop_suffix(lower, MAYA_SUFFIXES))
    lower = _drop_prefix(lower, MAYA_PREFIXES)
    return _squash(lower)


def asset_name(path):
    """/Game/A/MI_Skin.MI_Skin -> MI_Skin"""
    tail = path.rsplit("/", 1)[-1]
    return tail.split(".", 1)[0]


def ue_key(path):
    lower = asset_name(path).lower()
    lower = _drop_prefix(lower, UE_PREFIXES)
    lower = _drop_suffix(lower, UE_SUFFIXES)
    return _squash(lower)


def is_instance(path):
    return asset_name(path).lower().startswith(("mi_", "mic_"))


def namespace_of(name):
    """hero:body:skin_SG -> hero:body (empty without a namespace)."""
    short = name.rsplit("|", 1)[-1]
    return short.rsplit(":", 1)[0] if ":" in short else ""


class Index(object):
    """UE materials grouped by key, built once per material list."""

    def __init__(self, paths):
        self.paths = list(paths)
        self.by_key = {}
        for p in self.paths:
            self.by_key.setdefault(ue_key(p), []).append(p)

    def candidates(self, group, shader="", folder=""):
        """Ranked candidate paths for a group (best first)."""
        seen = {}
        for key_of in (maya_key, maya_key_without_number):
            for via, name in ((0, shader), (1, group)):
                if not name:
                    continue
                for p in self.by_key.get(key_of(name), ()):
                    if p not in seen or via < seen[p][0]:
                        seen[p] = (via, strip_namespace(name))
            if seen:
                break
        if not seen:
            return []
        folder = folder.rstrip("/") + "/" if folder else ""

        def rank(path):
            via, plain = seen[path]
            return (
                0 if folder and path.startswith(folder) else 1,
                0 if asset_name(path) == plain else 1,
                via,
                0 if is_instance(path) else 1,
                len(path),
                path,
            )

        return sorted(seen, key=rank)

    def match(self, group, shader="", folder=""):
        """(status, path or '', candidates)."""
        found = self.candidates(group, shader, folder)
        if not found:
            return NONE, "", []
        return (AUTO if len(found) == 1 else AMBIGUOUS), found[0], found


def parse_folder_hints(entries):
    """['hero=/Game/Chars/Hero', ...] -> {'hero': '/Game/Chars/Hero'}"""
    hints = {}
    for e in entries or ():
        if "=" in e:
            ns, folder = e.split("=", 1)
            hints[ns.strip()] = folder.strip()
    return hints


def folder_for(group, hints):
    """The hint of the group's namespace, or of the nearest enclosing one."""
    ns = namespace_of(group)
    while ns:
        if ns in hints:
            return hints[ns]
        ns = ns.rsplit(":", 1)[0] if ":" in ns else ""
    return hints.get("", "")

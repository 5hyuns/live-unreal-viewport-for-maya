"""Automatic UE materials for Maya shading groups, by name (see
luv_material_match for the rules).

State on each shading group:
  luvUeMaterial      the UE material path in use (empty: the default material)
  luvUeMaterialAuto  the path the automatic match last wrote, or "<none>" when
                     the user cleared the group on purpose

so a group is
  manual  when luvUeMaterial is set and differs from luvUeMaterialAuto (picked
          in UE, typed, assigned from the window: never changed here)
  auto    when luvUeMaterial equals luvUeMaterialAuto
  none    when luvUeMaterial is empty
Groups inside references keep this state as reference edits of the scene.
Per-namespace UE folders that win among several candidates live in
luvSettings.luvMaterialFolders ("namespace=/Game/Folder" entries).
"""
import maya.cmds as cmds

import luv_material_match as match

AUTO_ATTR = "luvUeMaterialAuto"
CLEARED = "<none>"
FOLDERS_ATTR = "luvMaterialFolders"
SKIP = ("initialParticleSE",)


def _material(sg):
    if not cmds.attributeQuery("luvUeMaterial", node=sg, exists=True):
        return ""
    return cmds.getAttr(sg + ".luvUeMaterial") or ""


def _auto(sg):
    if not cmds.attributeQuery(AUTO_ATTR, node=sg, exists=True):
        return ""
    return cmds.getAttr(sg + "." + AUTO_ATTR) or ""


def _ensure_attrs(sg):
    if not cmds.attributeQuery("luvUeMaterial", node=sg, exists=True):
        cmds.liveUnrealViewport(materialAttrs=sg)
    if not cmds.attributeQuery(AUTO_ATTR, node=sg, exists=True):
        cmds.addAttr(sg, longName=AUTO_ATTR, dataType="string")


def state(sg):
    path, auto = _material(sg), _auto(sg)
    if auto == CLEARED and not path:
        return match.MANUAL
    if not path:
        return match.NONE
    return match.AUTO if path == auto else match.MANUAL


def shader_of(sg):
    shaders = cmds.listConnections(sg + ".surfaceShader", source=True, destination=False) or []
    return shaders[0] if shaders else ""


def groups():
    """Shading groups with members, except Maya's particle group."""
    return [sg for sg in sorted(cmds.ls(type="shadingEngine") or [])
            if sg not in SKIP and cmds.sets(sg, query=True)]


def folder_hints():
    nodes = cmds.ls(type="luvSettings") or []
    if not nodes or not cmds.attributeQuery(FOLDERS_ATTR, node=nodes[0], exists=True):
        return {}
    return match.parse_folder_hints(cmds.getAttr(nodes[0] + "." + FOLDERS_ATTR) or [])


def set_folder_hint(namespace, folder):
    node = cmds.liveUnrealViewport(settingsNode=True)
    if not cmds.attributeQuery(FOLDERS_ATTR, node=node, exists=True):
        cmds.addAttr(node, longName=FOLDERS_ATTR, dataType="stringArray")
    hints = folder_hints()
    if folder:
        hints[namespace] = folder
    else:
        hints.pop(namespace, None)
    entries = ["%s=%s" % kv for kv in sorted(hints.items())]
    cmds.setAttr(node + "." + FOLDERS_ATTR, len(entries), *entries, type="stringArray")


def rows(paths=None, only=None):
    """[{group, namespace, shader, material, state, candidates}] for the table.
    paths: UE's material list (default: the last one UE sent)."""
    index = match.Index(cmds.liveUnrealViewport(ueMaterials=True) or [] if paths is None else paths)
    hints = folder_hints()
    out = []
    for sg in (only or groups()):
        shader = shader_of(sg)
        found = index.candidates(sg, shader, match.folder_for(sg, hints))
        current = state(sg)
        if current == match.AUTO and len(found) > 1:
            current = match.AMBIGUOUS
        out.append({"group": sg, "namespace": match.namespace_of(sg), "shader": shader,
                    "material": _material(sg), "state": current, "candidates": found})
    return out


def auto_match(paths=None, only=None):
    """Gives every group that is not manual its best UE candidate (or none).
    Returns the number of groups whose material changed."""
    changed = 0
    for row in rows(paths, only):
        sg = row["group"]
        if row["state"] == match.MANUAL:
            continue
        best = row["candidates"][0] if row["candidates"] else ""
        if best == row["material"] and (not best or _auto(sg) == best):
            continue
        if not best and not row["material"]:
            continue
        _ensure_attrs(sg)
        cmds.setAttr(sg + ".luvUeMaterial", best, type="string")
        cmds.setAttr(sg + "." + AUTO_ATTR, best, type="string")
        changed += 1
    return changed


def set_manual(sg, path):
    """The user's choice: kept until the user changes it (an empty path keeps
    the group on the default material)."""
    _ensure_attrs(sg)
    cmds.setAttr(sg + ".luvUeMaterial", path, type="string")
    cmds.setAttr(sg + "." + AUTO_ATTR, "" if path else CLEARED, type="string")


def release(sg):
    """Hands a group back to the automatic match."""
    _ensure_attrs(sg)
    cmds.setAttr(sg + ".luvUeMaterial", "", type="string")
    cmds.setAttr(sg + "." + AUTO_ATTR, "", type="string")


UNMATCHED = (match.NONE, match.AMBIGUOUS)


def filter_rows(table, text="", unmatched_only=False):
    """The rows of rows() whose reference, group, shader or UE material holds
    text (case ignored); with unmatched_only, only groups without a match or
    with several candidates."""
    text = text.strip().lower()
    out = []
    for row in table:
        if unmatched_only and row["state"] not in UNMATCHED:
            continue
        if text and not any(text in (row[k] or "").lower() for k in ("namespace", "group", "shader", "material")):
            continue
        out.append(row)
    return out


def filter_paths(paths, text=""):
    """UE material paths holding text (case ignored)."""
    text = text.strip().lower()
    return [p for p in paths if text in p.lower()]


# ---------------------------------------------------------------------------
# When it runs: UE's list arrives (after connect or Refresh), a reference is
# loaded or reloaded, a scene is opened.
# ---------------------------------------------------------------------------

_callbacks = []
_list_seen = [None]
CALLBACK = "import luv_material_sync; luv_material_sync.on_material_event()"
OPTION = "luvAutoMaterials"  # optionVar; 0 turns the automatic match off


def enabled():
    return not cmds.optionVar(exists=OPTION) or bool(cmds.optionVar(query=OPTION))


def request_list(folder=""):
    cmds.liveUnrealViewport(listUeMaterials=folder)


def on_material_event():
    """Run by the plug-in's material callback when UE sent its list: matches
    again when the list changed. An empty list is a real answer (UE has no
    materials there any more), so automatic groups go back to the default."""
    paths = cmds.liveUnrealViewport(ueMaterials=True) or []
    key = tuple(paths)
    if key != _list_seen[0]:
        _list_seen[0] = key
        if enabled():
            auto_match(paths)
    import sys
    window = sys.modules.get("luv_materials")
    if window is not None:
        window._on_material_event()


def _after_scene_change(*_):
    if enabled() and cmds.liveUnrealViewport(ueMaterials=True):
        if cmds.about(batch=True):
            auto_match()  # no idle queue in batch/standalone Maya
        else:
            cmds.evalDeferred(lambda: auto_match(), lowestPriority=True)


def install():
    """The plug-in's material callback and scene callbacks (idempotent)."""
    cmds.liveUnrealViewport(materialCallback=CALLBACK)
    if _callbacks:
        return
    import maya.api.OpenMaya as om
    for message in (om.MSceneMessage.kAfterLoadReference, om.MSceneMessage.kAfterCreateReference,
                    om.MSceneMessage.kAfterOpen, om.MSceneMessage.kAfterImport):
        _callbacks.append(om.MSceneMessage.addCallback(message, _after_scene_change))


def uninstall():
    import maya.api.OpenMaya as om
    for cb in _callbacks:
        om.MMessage.removeCallback(cb)
    del _callbacks[:]

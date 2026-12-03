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


# What a group shows in Unreal, first that applies: a UE material chosen by
# hand, a UE material matched by name, the Maya shader's file texture on UE's
# default material, the Maya shader's colour on UE's default material (gray
# when the colour comes from anything but a plain value or a file texture).
SHOWS_CHOSEN, SHOWS_BY_NAME, SHOWS_TEXTURE, SHOWS_COLOR = (
    "UE material (chosen)", "UE material (by name)", "Maya texture", "Maya color")


def _texture_file(shader):
    """The image of a file node connected straight to the shader's base
    colour (the plug-in sends that one to UE's default material), or ""."""
    if not shader:
        return ""
    for attr in ("baseColor", "color"):
        if cmds.attributeQuery(attr, node=shader, exists=True):
            source = cmds.connectionInfo("%s.%s" % (shader, attr), sourceFromDestination=True)
            node = source.split(".")[0] if source else ""
            if node and cmds.nodeType(node) == "file":
                return cmds.getAttr(node + ".fileTextureName") or ""
            return ""
    return ""


def _vertex_colors(sg):
    """How the group's meshes show their vertex colours ("overwrite",
    "multiply"), "" when none of them shows any."""
    for member in cmds.sets(sg, query=True) or []:
        node = member.split(".")[0]
        shapes = ([node] if cmds.nodeType(node) == "mesh" else
                  cmds.listRelatives(node, shapes=True, fullPath=True, noIntermediate=True, type="mesh") or [])
        for shape in shapes:
            if not cmds.getAttr(shape + ".displayColors") or not cmds.polyColorSet(shape, query=True,
                                                                                    allColorSets=True):
                continue
            blend = cmds.getAttr(shape + ".materialBlend", asString=True) or ""
            return "overwrite" if blend.lower() == "overwrite" else "multiply"
    return ""


def shows(sg, current=None):
    """What the group shows in Unreal (one of SHOWS_*), with ", vertex
    colours (<blend>)" when it is on UE's default material and its meshes
    show vertex colours."""
    current = current or state(sg)
    if _material(sg):
        return SHOWS_CHOSEN if current == match.MANUAL else SHOWS_BY_NAME
    out = SHOWS_TEXTURE if _texture_file(shader_of(sg)) else SHOWS_COLOR
    colors = _vertex_colors(sg)
    return out + (", vertex colors (%s)" % colors if colors else "")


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
    """[{group, namespace, shader, material, state, shows, candidates}] for the table.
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
                    "material": _material(sg), "state": current, "shows": shows(sg, current),
                    "candidates": found})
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


def normalize_path(text):
    """A UE material's object path from what UE gives when copying or
    dragging an asset: "/Script/Engine.Material'/Game/M/M_Wood.M_Wood'",
    "Material'/Game/M/M_Wood.M_Wood'", a quoted path or a package path
    (/Game/M/M_Wood) all become /Game/M/M_Wood.M_Wood. Of several lines the
    first that holds a path is used; "" stays ""."""
    for line in (text or "").splitlines():
        line = line.strip().strip('"').strip()
        if not line:
            continue
        if line.endswith("'") and "'" in line[:-1]:
            line = line[line.index("'") + 1:-1]
        if not line.startswith("/"):
            continue
        if "." not in line.rsplit("/", 1)[-1]:
            line = "%s.%s" % (line, line.rsplit("/", 1)[-1])
        return line
    return ""


def set_manual(sg, path):
    """The user's choice: kept until the user changes it (an empty path keeps
    the group on the default material)."""
    path = normalize_path(path)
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
# When it runs: UE's list arrives (after connect, Refresh, or when materials
# change in UE), a scene is opened, made new or imported, a reference is
# loaded, and a shading group or its shader is made, renamed or given other
# members (those groups only).
# ---------------------------------------------------------------------------

_callbacks = []
_list_seen = [0]
_pending = set()
_flush_queued = [False]
CALLBACK = "import luv_material_sync; luv_material_sync.on_material_event()"
OPTION = "luvAutoMaterials"  # optionVar; 0 turns the automatic match off


def enabled():
    return not cmds.optionVar(exists=OPTION) or bool(cmds.optionVar(query=OPTION))


def request_list(folder=""):
    cmds.liveUnrealViewport(listUeMaterials=folder)


def _list_serial():
    try:
        return cmds.liveUnrealViewport(ueMaterialsSerial=True) or 0
    except (RuntimeError, TypeError):
        return 0


def _quiet(fn, *args, **kwargs):
    """Runs an automatic change without an undo step of its own, so Undo
    takes back what the user did (the match follows it again)."""
    state = cmds.undoInfo(query=True, stateWithoutFlush=True)
    cmds.undoInfo(stateWithoutFlush=False)
    try:
        return fn(*args, **kwargs)
    finally:
        cmds.undoInfo(stateWithoutFlush=state)


def on_material_event():
    """Run by the plug-in's material callback (UE sent its list, a material
    loaded or was picked): matches every group again for each list UE sends,
    also an unchanged one, since groups may have changed while it was away.
    An empty list is a real answer (UE has no materials there any more), so
    automatic groups go back to the default."""
    serial = _list_serial()
    if serial and serial != _list_seen[0]:
        _list_seen[0] = serial
        if enabled():
            _quiet(auto_match, cmds.liveUnrealViewport(ueMaterials=True) or [])
    import sys
    window = sys.modules.get("luv_materials")
    if window is not None:
        window._on_material_event()


def _after_scene_change(*_):
    _pending.clear()
    _pending.add(None)  # every group
    _queue_flush()


def _queue_flush():
    if cmds.about(batch=True):
        flush()  # no idle queue in batch/standalone Maya
    elif not _flush_queued[0]:
        _flush_queued[0] = True
        cmds.evalDeferred(flush, lowestPriority=True)


def flush():
    """Matches the groups changed since the last call, once UE's list of
    this connection is known."""
    _flush_queued[0] = False
    changed = set(_pending)
    _pending.clear()
    if not changed or not enabled() or not _list_serial():
        return 0
    if None in changed:
        return _quiet(auto_match)
    live = set(groups())
    only = sorted(sg for sg in changed if sg in live)
    return _quiet(auto_match, only=only) if only else 0


def _groups_of_shader(node):
    return [sg for sg in cmds.listConnections(node, source=False, destination=True, type="shadingEngine") or []]


def _touch(node_name):
    """Queues the groups a node change concerns: the node itself when it is
    a group, else the groups using it as their surface shader."""
    if not node_name or not cmds.objExists(node_name):
        return
    sgs = [node_name] if cmds.nodeType(node_name) == "shadingEngine" else _groups_of_shader(node_name)
    sgs = [sg for sg in sgs if sg not in SKIP]
    if sgs:
        _pending.update(sgs)
        _queue_flush()


def _reading_file():
    import maya.OpenMaya as om1  # MFileIO is not in API 2.0
    return om1.MFileIO.isReadingFile()  # the scene callback matches all after it


def _on_name_changed(node, _previous, *_):
    import maya.api.OpenMaya as om
    if _reading_file() or node.hasFn(om.MFn.kDagNode):
        return
    _touch(om.MFnDependencyNode(node).name())


def _on_connection(src, dst, made, *_):
    """Members join or leave a group (dagSetMembers), or a group gets
    another surface shader."""
    import maya.api.OpenMaya as om
    if _reading_file():
        return
    attr = dst.partialName(useLongNames=True)
    if not (attr.startswith("dagSetMembers") or attr == "surfaceShader"):
        return
    node = dst.node()
    if node.hasFn(om.MFn.kShadingEngine):
        _touch(om.MFnDependencyNode(node).name())


def install():
    """The plug-in's material callback and scene callbacks (idempotent)."""
    cmds.liveUnrealViewport(materialCallback=CALLBACK)
    if _callbacks:
        return
    import maya.api.OpenMaya as om
    for message in (om.MSceneMessage.kAfterLoadReference, om.MSceneMessage.kAfterCreateReference,
                    om.MSceneMessage.kAfterOpen, om.MSceneMessage.kAfterImport, om.MSceneMessage.kAfterNew):
        _callbacks.append(om.MSceneMessage.addCallback(message, _after_scene_change))
    _callbacks.append(om.MNodeMessage.addNameChangedCallback(om.MObject(), _on_name_changed))
    _callbacks.append(om.MDGMessage.addConnectionCallback(_on_connection))


def uninstall():
    import maya.api.OpenMaya as om
    for cb in _callbacks:
        om.MMessage.removeCallback(cb)
    del _callbacks[:]
    _pending.clear()

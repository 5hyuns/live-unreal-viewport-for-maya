"""The "Live Unreal" menu in Maya's main window.

The plug-in calls install() when it loads in interactive Maya and remove()
when it unloads. Every item runs an existing liveUnrealViewport command or
sets an attribute the plug-in reads; the functions are usable without the
menu (and are what the menu check calls).
"""
import maya.cmds as cmds
import maya.mel as mel

MENU = "luvMainMenu"
RENDERER = "liveUnrealViewportOverride"


def editors():
    """The UE editors serving Maya: dicts with pid, project, projectFile, mayaPid (0 = free)."""
    result = []
    for entry in cmds.liveUnrealViewport(listEditors=True) or []:
        pid, project, project_file, maya_pid = entry.split("\t")
        result.append({"pid": int(pid), "project": project, "projectFile": project_file,
                       "mayaPid": int(maya_pid)})
    return result


def _editor_label(editor):
    label = "%s (pid %d)" % (editor["project"] or "?", editor["pid"])
    return label + " - in use" if editor["mayaPid"] else label


def choose_editor(found=None):
    """Asks which of several free editors to use; returns its pid, or None."""
    free = [e for e in (found if found is not None else editors()) if not e["mayaPid"]]
    if not free:
        return None
    buttons = [_editor_label(e) for e in free] + ["Cancel"]
    answer = cmds.confirmDialog(title="Connect to UE", message="Several Unreal Editors are running.\nConnect to:",
                                button=buttons, defaultButton=buttons[0], cancelButton="Cancel",
                                dismissString="Cancel")
    for editor, label in zip(free, buttons):
        if answer == label:
            return editor["pid"]
    return None


def connect(editor=None):
    """Connects to UE. editor: a process id or project name; without it the
    only free editor is used, or, when several are free, the user picks one."""
    if editor is None:
        free = [e for e in editors() if not e["mayaPid"]]
        if len(free) > 1:
            if cmds.about(batch=True):
                return cmds.liveUnrealViewport(connect=True)  # warns with the list
            editor = choose_editor(free)
            if editor is None:
                return cmds.liveUnrealViewport(status=True)
    if editor is None:
        return cmds.liveUnrealViewport(connect=True)
    return cmds.liveUnrealViewport(connect=True, editor=str(editor))


def disconnect():
    return cmds.liveUnrealViewport(disconnect=True)


def status():
    text = cmds.liveUnrealViewport(status=True, verbose=True)
    print(text)
    return text


def use_in_panel(panel=None, on=True):
    """Sets the given (or focused) model panel's renderer to UE, or back to Viewport 2.0."""
    panel = panel or cmds.getPanel(withFocus=True)
    if not panel or cmds.getPanel(typeOf=panel) != "modelPanel":
        visible = cmds.getPanel(visiblePanels=True) or []
        panel = next((p for p in visible if cmds.getPanel(typeOf=p) == "modelPanel"), None)
    if not panel:
        cmds.warning("Live Unreal Viewport: no model panel to use")
        return None
    cmds.modelEditor(panel, edit=True, rendererOverrideName=RENDERER if on else "")
    return panel


def settings_node():
    node = cmds.liveUnrealViewport(settingsNode=True)
    cmds.select(node)
    return node


def _selected_mesh_shapes():
    shapes = cmds.ls(selection=True, dagObjects=True, type="mesh", noIntermediate=True) or []
    if not shapes:
        cmds.warning("Live Unreal Viewport: select one or more polygon meshes")
    return shapes


def set_mesh_flag(attr, value, shapes=None):
    """Adds the bool attribute (luvCollision or luvMayaOnly) when missing and sets it."""
    shapes = shapes if shapes is not None else _selected_mesh_shapes()
    for shape in shapes:
        if not cmds.attributeQuery(attr, node=shape, exists=True):
            cmds.addAttr(shape, longName=attr, attributeType="bool")
        cmds.setAttr(shape + "." + attr, bool(value))
    return shapes


LIGHTING_CHANNELS_ATTR = "luvLightingChannels"


def _channel_shapes():
    """The selected meshes, GPU caches and lights."""
    types = ["mesh", "light"]
    if "gpuCache" in (cmds.allNodeTypes() or []):  # its plug-in may not be loaded
        types.append("gpuCache")
    return cmds.ls(selection=True, dagObjects=True, noIntermediate=True, type=types) or []


def set_lighting_channels(channels, shapes=None):
    """Puts meshes, GPU caches and lights (the selected ones by default) in
    these UE lighting channels (e.g. (0, 1)); None goes back to UE's default
    (channel 0 only). Returns the shapes changed."""
    if shapes is None:
        shapes = _channel_shapes()
        if not shapes:
            cmds.warning("Live Unreal Viewport: select meshes, GPU caches or lights")
    for shape in shapes:
        exists = cmds.attributeQuery(LIGHTING_CHANNELS_ATTR, node=shape, exists=True)
        if channels is None:
            if exists:
                cmds.deleteAttr(shape, attribute=LIGHTING_CHANNELS_ATTR)
            continue
        if not exists:
            cmds.addAttr(shape, longName=LIGHTING_CHANNELS_ATTR, attributeType="long", minValue=0, maxValue=7)
        cmds.setAttr(shape + "." + LIGHTING_CHANNELS_ATTR, sum(1 << c for c in set(channels) if 0 <= c <= 2))
    return shapes


def lighting_channels_dialog():
    """Asks which UE lighting channels the selection is in."""
    shapes = _channel_shapes()
    if not shapes:
        cmds.warning("Live Unreal Viewport: select meshes, GPU caches or lights")
        return None
    first = shapes[0]
    mask = cmds.getAttr(first + "." + LIGHTING_CHANNELS_ATTR) \
        if cmds.attributeQuery(LIGHTING_CHANNELS_ATTR, node=first, exists=True) else 1
    boxes = []

    def build():
        form = cmds.setParent(query=True)
        cmds.formLayout(form, edit=True, width=260)
        col = cmds.columnLayout(adjustableColumn=True, rowSpacing=6)
        cmds.text(label="UE lighting channels of %d selected item(s):" % len(shapes), align="left")
        for c in range(3):
            boxes.append(cmds.checkBox(label="Channel %d" % c, value=bool(mask & (1 << c))))
        row = cmds.rowLayout(numberOfColumns=3)
        cmds.button(label="Apply", command=lambda *_: cmds.layoutDialog(dismiss="apply " + " ".join(
            str(c) for c, b in enumerate(boxes) if cmds.checkBox(b, query=True, value=True))))
        cmds.button(label="UE Default", command=lambda *_: cmds.layoutDialog(dismiss="default"))
        cmds.button(label="Cancel", command=lambda *_: cmds.layoutDialog(dismiss="cancel"))
        cmds.setParent(col)
        cmds.formLayout(form, edit=True, attachForm=[(col, s, 8) for s in ("top", "left", "right", "bottom")])
        return row

    answer = cmds.layoutDialog(title="Lighting Channels", uiScript=build) or ""
    if answer.startswith("apply"):
        return set_lighting_channels([int(c) for c in answer.split()[1:]], shapes)
    if answer == "default":
        return set_lighting_channels(None, shapes)
    return None


def create_engine_actor():
    node = cmds.createNode("luvEngineActor")
    cmds.select(node)
    return node


def import_ue_actors():
    """Brings the actors selected in UE's editor into Maya as luvLevelActor
    nodes; moving a node moves its actor in UE's level. Returns the import id,
    or None when not connected."""
    try:
        return cmds.liveUnrealViewport(importUeActors=True)
    except RuntimeError:
        cmds.warning("Live Unreal Viewport: connect to UE first")
        return None


# Engine Actors the next pick from UE's asset picker goes to.
_engine_actor_targets = []


def pick_engine_actor_asset(nodes=None):
    """Opens UE's asset picker (static and skeletal meshes, Niagara systems, Blueprints);
    the chosen asset becomes the assetPath of the Engine Actors (the selected
    ones by default). Returns the pick id, or None without Engine Actors."""
    if nodes is None:
        nodes = cmds.ls(selection=True, dag=True, type="luvEngineActor") or []
    if not nodes:
        cmds.warning("Live Unreal Viewport: select one or more Engine Actors first")
        return None
    _engine_actor_targets[:] = nodes
    try:
        return cmds.liveUnrealViewport(pickAsset="engineActor",
                                       pickCallback="import luv_menu; luv_menu._on_engine_actor_picked")
    except RuntimeError:
        return None  # the command has said why


def _on_engine_actor_picked(path):
    for node in _engine_actor_targets:
        if cmds.objExists(node):
            cmds.setAttr(node + ".assetPath", path, type="string")
    del _engine_actor_targets[:]


def bake_selection():
    ids = []
    for shape in _selected_mesh_shapes():
        ids.append(cmds.liveUnrealViewport(bake=shape))
    return ids


def _panel_camera():
    panel = cmds.getPanel(withFocus=True)
    if panel and cmds.getPanel(typeOf=panel) == "modelPanel":
        return cmds.modelEditor(panel, query=True, camera=True)
    return None


def pull_camera(camera=None):
    camera = camera or _panel_camera()
    if not camera:
        cmds.warning("Live Unreal Viewport: no camera to pull to")
        return None
    try:
        return cmds.liveUnrealViewport(pullCamera=camera)
    except RuntimeError:
        return None  # the command has said why


def focus_on_selection(camera=None, targets=None):
    """Sets the camera's Focus Distance (the panel's camera by default) to
    the depth of the targets' bounding box center (the selection by
    default), measured along the camera's view axis, so UE's depth of field
    keeps them sharp. Returns the distance, or None."""
    camera = camera or _panel_camera()
    if not camera:
        cmds.warning("Live Unreal Viewport: no camera to focus")
        return None
    if cmds.nodeType(camera) != "camera":
        shapes = cmds.listRelatives(camera, shapes=True, type="camera", fullPath=True) or []
        if not shapes:
            cmds.warning("Live Unreal Viewport: %s is not a camera" % camera)
            return None
        camera = shapes[0]
    targets = targets if targets is not None else cmds.ls(selection=True)
    if not targets:
        cmds.warning("Live Unreal Viewport: select what the camera should keep sharp")
        return None
    box = cmds.exactWorldBoundingBox(targets)
    center = [(box[i] + box[i + 3]) * 0.5 for i in range(3)]
    m = cmds.xform(cmds.listRelatives(camera, parent=True, fullPath=True)[0], query=True, worldSpace=True,
                   matrix=True)
    axis = [-m[8], -m[9], -m[10]]  # a camera looks down its local -Z
    length = sum(a * a for a in axis) ** 0.5 or 1.0
    depth = sum((center[i] - m[12 + i]) * axis[i] for i in range(3)) / length
    if depth <= 0.0:
        cmds.warning("Live Unreal Viewport: the selection is behind the camera")
        return None
    cmds.setAttr(camera + ".focusDistance", depth)
    if not cmds.getAttr(camera + ".depthOfField"):
        print("Live Unreal Viewport: focus distance set; turn on the camera's Depth of Field to see it in UE")
    return depth


def live_panel():
    import luv_panel
    return luv_panel.show()


def material_window():
    import luv_materials
    return luv_materials.show()


def guide_path():
    """The user guide: in the installed module (next to scripts/), or in the
    source tree when the scripts run from it. None when neither exists."""
    import os
    here = os.path.dirname(os.path.abspath(__file__))
    for path in (os.path.join(here, "..", "user-guide.md"),
                 os.path.join(here, "..", "..", "..", "docs", "user-guide.md")):
        if os.path.isfile(path):
            return os.path.normpath(path)
    return None


_guide_window = []


def show_help():
    """Shows the user guide in a Maya window; returns its path."""
    path = guide_path()
    if not path:
        cmds.warning("Live Unreal Viewport: the user guide was not found next to the plug-in")
        return None
    from PySide6 import QtCore, QtWidgets
    import maya.OpenMayaUI as omui
    from shiboken6 import wrapInstance
    if not _guide_window:
        parent = wrapInstance(int(omui.MQtUtil.mainWindow()), QtWidgets.QWidget)
        browser = QtWidgets.QTextBrowser(parent)
        browser.setWindowFlags(QtCore.Qt.Window)
        browser.setWindowTitle("Live Unreal Viewport - User Guide")
        browser.setOpenExternalLinks(True)
        browser.resize(760, 820)
        _guide_window.append(browser)
    browser = _guide_window[0]
    with open(path, encoding="utf-8") as f:
        browser.setMarkdown(f.read())
    browser.show()
    browser.raise_()
    return path


# The menu holds the Live Panel and the tools the panel does not cover.
# Connecting, choosing the viewport and the scene options live in the panel;
# the functions above stay for scripts.
ITEMS = [
    ("Live Panel...", live_panel),
    None,
    ("Material Window", material_window),
    ("Create Engine Actor", create_engine_actor),
    ("Pick Engine Actor Asset in UE...", pick_engine_actor_asset),
    ("Import Selected UE Actors", import_ue_actors),
    ("Pull UE Camera to This Panel's Camera", pull_camera),
    ("Focus Camera on Selection", focus_on_selection),
    ("Bake Selection to Static Mesh", bake_selection),
    None,
    ("Collision On for Selection", lambda: set_mesh_flag("luvCollision", True)),
    ("Collision Off for Selection", lambda: set_mesh_flag("luvCollision", False)),
    ("Maya Only On for Selection", lambda: set_mesh_flag("luvMayaOnly", True)),
    ("Maya Only Off for Selection", lambda: set_mesh_flag("luvMayaOnly", False)),
    ("Lighting Channels for Selection...", lighting_channels_dialog),
    None,
    ("Help", show_help),
]

# One line in Maya's help line for each item.
ANNOTATIONS = {
    "Live Panel...": "Connect to an Unreal Editor and show UE's image in a Maya viewport",
    "Material Window": "Choose which UE material each shading group uses",
    "Create Engine Actor": "Add a node that places a UE asset (mesh, Niagara system or Blueprint) in UE from Maya",
    "Pick Engine Actor Asset in UE...": "Choose the UE asset of the selected Engine Actors in UE's asset picker",
    "Import Selected UE Actors": "Bring the actors selected in UE's level into Maya, to move them from Maya",
    "Pull UE Camera to This Panel's Camera": "Copy the view of UE's level viewport onto the camera of the focused Maya panel",
    "Focus Camera on Selection": "Set the focus distance of the focused panel's camera to the selection",
    "Bake Selection to Static Mesh": "Save the selected meshes' current shape as static mesh assets in UE",
    "Collision On for Selection": "UE builds collision for the selected meshes (traces hit them in the editor)",
    "Collision Off for Selection": "UE builds no collision for the selected meshes",
    "Maya Only On for Selection": "Maya draws the selected meshes and UE does not get them",
    "Maya Only Off for Selection": "Send the selected meshes to UE again",
    "Lighting Channels for Selection...": "Choose the UE lighting channels of the selected meshes, GPU caches or lights",
    "Help": "Open the Live Unreal Viewport user guide",
}


def install():
    remove()
    parent = mel.eval("$luvTmp = $gMainWindow")
    cmds.menu(MENU, parent=parent, label="Live Unreal", tearOff=True)
    for item in ITEMS:
        if item is None:
            cmds.menuItem(divider=True, parent=MENU)
        else:
            label, fn = item
            cmds.menuItem(label=label, parent=MENU, annotation=ANNOTATIONS.get(label, ""),
                          command=lambda *_, f=fn: f())
    import luv_material_sync
    luv_material_sync.install()
    return MENU


def remove():
    if cmds.menu(MENU, exists=True):
        cmds.deleteUI(MENU, menu=True)
    import sys
    if "luv_material_sync" in sys.modules:
        sys.modules["luv_material_sync"].uninstall()

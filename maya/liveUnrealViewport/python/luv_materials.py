"""Live Unreal Viewport material window.

Lists the shading groups that streamed meshes use, with the UE material each
one stands for, and edits that material's parameter values. The values live
on the shading group (luvUeMaterial, luvUeParams[]); the plugin sends them to
UE and reports back what UE loaded (`liveUnrealViewport -materialInfo`).

    import luv_materials
    luv_materials.show()

The Mapping tab lists every shading group with the UE material it is matched
to by name or was given by hand (luv_material_sync), filters them, and takes
UE materials dragged from UE's list onto a group.

MaterialModel holds the logic and needs no Qt; MaterialWindow is the PySide6
view on top of it.
"""
import os

import maya.cmds as cmds

import luv_material_sync

KINDS = ("scalar", "vector", "texture", "switch")
# Image files UE can load for a texture parameter.
TEXTURE_FILE_FILTER = "Images (*.png *.jpg *.jpeg *.exr *.tga *.tif *.tiff *.bmp *.hdr);;All files (*.*)"
SCALAR, VECTOR, TEXTURE, SWITCH = range(4)
PLUGIN = "liveUnrealViewport"


class Param(object):
    """One material parameter: UE's default and the group's value (None = default)."""

    def __init__(self, name, kind, default=None, value=None, index=None):
        self.name = name
        self.kind = kind
        self.default = default
        self.value = value
        self.index = index  # luvUeParams index holding the value

    @property
    def current(self):
        return self.default if self.value is None else self.value

    def __repr__(self):
        return "Param(%r, %s, default=%r, value=%r)" % (self.name, KINDS[self.kind], self.default, self.value)


def parse_info(lines):
    """-materialInfo text -> (result, path, [Param with defaults])."""
    result, path, params = "none", "", []
    if not lines:
        return result, path, params
    head = lines[0]
    if head.startswith("result="):
        result, _, rest = head[len("result="):].partition(" ")
        path = rest[len("path="):] if rest.startswith("path=") else ""
    for line in lines[1:]:
        fields = line.split("\t")
        if len(fields) != 4 or fields[1] not in KINDS:
            continue
        name, kind_word, values, text = fields
        kind = KINDS.index(kind_word)
        v = [float(x) for x in values.split()]
        params.append(Param(name, kind, default=_value_of(kind, v, text)))
    return result, path, params


def _value_of(kind, v, text):
    if kind == SCALAR:
        return v[0]
    if kind == VECTOR:
        return tuple(v[:4])
    if kind == TEXTURE:
        return text
    return v[0] != 0.0


def _same(kind, a, b):
    if a is None or b is None:
        return False
    if kind == SCALAR:
        return abs(a - b) < 1e-6
    if kind == VECTOR:
        return all(abs(x - y) < 1e-6 for x, y in zip(a, b))
    return a == b


class MaterialModel(object):
    """Shading groups and their UE materials, read from and written to the scene."""

    # -- groups ------------------------------------------------------------
    def groups(self):
        """[(group, luvUeMaterial, load result)] for the groups streamed meshes use."""
        out = []
        for sg in sorted(cmds.ls(type="shadingEngine") or []):
            if not self._streamed_members(sg):
                continue
            result, _, _ = parse_info(self.info(sg))
            out.append((sg, self.material(sg), result))
        return out

    @staticmethod
    def _streamed_members(sg):
        members = cmds.sets(sg, query=True) or []
        for m in members:
            shape = m.split(".")[0]
            if cmds.nodeType(shape) == "transform":
                shapes = cmds.listRelatives(shape, shapes=True, fullPath=True, noIntermediate=True) or []
            else:
                shapes = [shape]
            for s in shapes:
                if cmds.nodeType(s) != "mesh":
                    continue
                if cmds.attributeQuery("luvMayaOnly", node=s, exists=True) and cmds.getAttr(s + ".luvMayaOnly"):
                    continue
                return True
        return False

    @staticmethod
    def material(sg):
        if not cmds.attributeQuery("luvUeMaterial", node=sg, exists=True):
            return ""
        return cmds.getAttr(sg + ".luvUeMaterial") or ""

    @staticmethod
    def info(sg):
        try:
            return cmds.liveUnrealViewport(materialInfo=sg) or []
        except RuntimeError:
            return []

    # -- parameters ----------------------------------------------------------
    def parameters(self, sg):
        """UE's parameters of the group's material with the group's values,
        then values the group sets for names UE did not list."""
        _, _, params = parse_info(self.info(sg))
        by_name = dict((p.name, p) for p in params)
        for index, name, kind, value in self._entries(sg):
            p = by_name.get(name)
            if p is None:
                p = Param(name, kind)
                params.append(p)
                by_name[name] = p
            p.value, p.index = value, index
        return params

    @staticmethod
    def _entries(sg):
        if not cmds.attributeQuery("luvUeParams", node=sg, exists=True):
            return []
        out = []
        for index in cmds.getAttr(sg + ".luvUeParams", multiIndices=True) or []:
            plug = "%s.luvUeParams[%d]" % (sg, index)
            name = cmds.getAttr(plug + ".luvName") or ""
            if not name:
                continue
            kind = cmds.getAttr(plug + ".luvKind")
            if kind == SCALAR:
                value = cmds.getAttr(plug + ".luvScalar")
            elif kind == VECTOR:
                value = tuple(cmds.getAttr(plug + ".luvVector")[0])
            elif kind == TEXTURE:
                value = cmds.getAttr(plug + ".luvTexture") or ""
            else:
                value = bool(cmds.getAttr(plug + ".luvSwitch"))
            out.append((index, name, kind, value))
        return out

    def set_parameter(self, sg, name, kind, value, default=None):
        """Writes the value. A value equal to UE's default removes the entry."""
        cmds.liveUnrealViewport(materialAttrs=sg)
        entries = self._entries(sg)
        index = next((i for i, n, _, _ in entries if n == name), None)
        if _same(kind, value, default):
            if index is not None:
                self.reset_parameter(sg, name)
            return None
        if index is None:
            used = cmds.getAttr(sg + ".luvUeParams", multiIndices=True) or []
            index = max(used) + 1 if used else 0
        plug = "%s.luvUeParams[%d]" % (sg, index)
        cmds.setAttr(plug + ".luvName", name, type="string")
        cmds.setAttr(plug + ".luvKind", kind)
        if kind == SCALAR:
            cmds.setAttr(plug + ".luvScalar", float(value))
        elif kind == VECTOR:
            v = tuple(value) + (1.0,) * (4 - len(value))
            cmds.setAttr(plug + ".luvVector", *v[:4], type="double4")
        elif kind == TEXTURE:
            cmds.setAttr(plug + ".luvTexture", value, type="string")
        else:
            cmds.setAttr(plug + ".luvSwitch", bool(value))
        return index

    def reset_parameter(self, sg, name):
        for index, n, _, _ in self._entries(sg):
            if n == name:
                cmds.removeMultiInstance("%s.luvUeParams[%d]" % (sg, index), b=True)

    # -- buttons -------------------------------------------------------------
    @staticmethod
    def pick(sg):
        """Opens UE's material picker for the group; the pick lands in luvUeMaterial."""
        return cmds.liveUnrealViewport(pickMaterial=sg)

    @staticmethod
    def pick_texture(sg, name, default=None):
        """Opens UE's asset picker for textures; the pick becomes the value
        of the group's texture parameter `name`."""
        _texture_target[:] = [(sg, name, default)]
        return cmds.liveUnrealViewport(pickAsset="texture",
                                       pickCallback="import luv_materials; luv_materials._on_texture_picked")

    def assign_to_selection(self, path="", selection=None):
        """New lambert + shading group standing for the UE material at path
        (as UE copies or drags it, see luv_material_sync.normalize_path),
        assigned to the selected objects or faces. The choice is kept: the
        automatic match leaves the group alone. Returns the group."""
        selection = cmds.ls(selection=True) if selection is None else selection
        if not selection:
            raise RuntimeError("Select objects or faces to assign a UE material to.")
        path = luv_material_sync.normalize_path(path)
        base = path.rsplit("/", 1)[-1].split(".")[0] if path else "luvUeMaterial"
        shader = cmds.shadingNode("lambert", asShader=True, name=base)
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=shader + "SG")
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", path, type="string")
        cmds.sets(selection, edit=True, forceElement=sg)
        return sg

    @staticmethod
    def pick_for_selection(selection=None):
        """Opens UE's material picker; the material picked there is assigned
        to the objects or faces selected now (assign_to_selection)."""
        selection = cmds.ls(selection=True) if selection is None else list(selection)
        if not selection:
            raise RuntimeError("Select objects or faces to assign a UE material to.")
        _selection_target[:] = [selection]
        return cmds.liveUnrealViewport(pickAsset="material",
                                       pickCallback="import luv_materials; luv_materials._on_material_picked")

    def clear(self, sg):
        """Back to UE's default material with the shader's base color (kept
        so: the automatic match leaves the group alone)."""
        luv_material_sync.set_manual(sg, "")
        for index, _, _, _ in self._entries(sg):
            cmds.removeMultiInstance("%s.luvUeParams[%d]" % (sg, index), b=True)


# ---------------------------------------------------------------------------
# Window
# ---------------------------------------------------------------------------

_window = None
# (shading group, parameter name, UE default) the next texture pick goes to.
_texture_target = []
# [objects or faces] the next material pick is assigned to.
_selection_target = []


def close():
    """Closes the window (its timer and Maya jobs stop) and forgets it: the
    plug-in calls this when it unloads."""
    global _window
    if _window is not None:
        try:
            _window.close()
            _window.deleteLater()
        except RuntimeError:  # the Qt object is already gone
            pass
    _window = None


def _on_texture_picked(path):
    """Called with the texture chosen in UE's asset picker."""
    if not _texture_target:
        return
    sg, name, default = _texture_target.pop()
    if cmds.objExists(sg):
        MaterialModel().set_parameter(sg, name, TEXTURE, path, default)
    if _window is not None and _window.isVisible():
        _window.refresh()


def _on_material_picked(path):
    """Called with the material chosen in UE's picker for the selection."""
    if not _selection_target:
        return
    selection = [s for s in _selection_target.pop() if cmds.objExists(s)]
    if not selection:
        cmds.warning("Live Unreal Viewport: the objects to assign %s to are gone" % path)
        return
    sg = MaterialModel().assign_to_selection(path, selection)
    print("Live Unreal Viewport: %s assigned to %d item(s) (%s)" % (path, len(selection), sg))
    if _window is not None and _window.isVisible():
        _window.refresh()


def assign_from_ue():
    """The menu's Assign UE Material to Selection: pick in UE, assign in Maya."""
    try:
        MaterialModel.pick_for_selection()
    except RuntimeError as e:
        cmds.warning("Live Unreal Viewport: %s" % str(e).strip())


def show():
    """Opens (or raises) the material window."""
    global _window
    if _window is None:
        _window = MaterialWindow()
    _window.show()
    _window.raise_()
    _window.refresh()
    return _window


def _on_material_event():
    """Called by the plugin after MaterialInfo or MaterialPicked."""
    if _window is not None and _window.isVisible():
        _window.refresh()


def MaterialWindow(*args, **kwargs):  # noqa: N802 - built on first use, Qt is not needed by the model
    return _window_class()(*args, **kwargs)


def _window_class():
    try:
        from PySide6 import QtCore, QtGui, QtWidgets
        from shiboken6 import wrapInstance
    except ImportError:  # Maya 2024 and older: Qt 5
        from PySide2 import QtCore, QtGui, QtWidgets
        from shiboken2 import wrapInstance
    from maya import OpenMayaUI

    def drop_point(event):  # Qt 6: position(); Qt 5: pos()
        return event.position().toPoint() if hasattr(event, "position") else event.pos()

    ROLE = QtCore.Qt.UserRole          # a row's shading group (column 0), its namespace (column 1)
    NS_ROLE = QtCore.Qt.UserRole + 1   # a reference row's namespace

    def maya_main_window():
        ptr = OpenMayaUI.MQtUtil.mainWindow()
        return wrapInstance(int(ptr), QtWidgets.QWidget) if ptr else None

    class _MaterialWindow(QtWidgets.QWidget):
        def __init__(self, parent=None):
            super(_MaterialWindow, self).__init__(parent or maya_main_window(), QtCore.Qt.Window)
            self.setObjectName("luvMaterialWindow")
            self.setWindowTitle("Live Unreal Viewport - Materials")
            self.resize(640, 480)
            self.model = MaterialModel()
            self._job = None
            self._loading = False

            self.groups = QtWidgets.QTreeWidget()
            self.groups.setHeaderLabels(["Shading group", "UE material", "UE load"])
            self.groups.setRootIsDecorated(False)
            self.groups.itemSelectionChanged.connect(self._show_params)

            self.params = QtWidgets.QTableWidget(0, 4)
            self.params.setHorizontalHeaderLabels(["Parameter", "Kind", "Value", ""])
            self.params.horizontalHeader().setSectionResizeMode(2, QtWidgets.QHeaderView.Stretch)
            self.params.verticalHeader().setVisible(False)

            pick = QtWidgets.QPushButton("Pick in UE")
            pick.clicked.connect(self._pick)
            pick.setToolTip("Choose the UE material of the selected shading group in UE's asset picker")
            assign = QtWidgets.QPushButton("Assign to selection")
            assign.clicked.connect(self._assign)
            assign.setToolTip("Pick a material in UE's picker; the selected objects or faces get a new\n"
                              "shading group that stands for it")
            clear = QtWidgets.QPushButton("Clear")
            clear.clicked.connect(self._clear)
            clear.setToolTip("The selected shading group goes back to the default material")
            self.status = QtWidgets.QLabel()

            buttons = QtWidgets.QHBoxLayout()
            for b in (pick, assign, clear):
                buttons.addWidget(b)
            buttons.addStretch(1)
            split = QtWidgets.QSplitter(QtCore.Qt.Vertical)
            split.addWidget(self.groups)
            split.addWidget(self.params)
            parameters = QtWidgets.QWidget()
            page = QtWidgets.QVBoxLayout(parameters)
            page.addLayout(buttons)
            page.addWidget(split)

            self.tabs = QtWidgets.QTabWidget()
            self.tabs.addTab(parameters, "Parameters")
            self.tabs.addTab(self._mapping_page(), "Mapping")
            self.tabs.currentChanged.connect(lambda _=0: self.refresh())
            layout = QtWidgets.QVBoxLayout(self)
            layout.addWidget(self.tabs)
            layout.addWidget(self.status)

        # -- Mapping tab: which UE material each shading group stands for,
        #    matched by name (luv_material_sync) or chosen by hand.
        def _mapping_page(self):
            window = self

            class GroupTree(QtWidgets.QTreeWidget):
                """Takes UE material paths dropped from the UE list onto a group row."""

                def dragEnterEvent(self, event):
                    if event.mimeData().hasText():
                        event.acceptProposedAction()

                def dragMoveEvent(self, event):
                    item = self.itemAt(drop_point(event))
                    if event.mimeData().hasText() and item is not None and item.data(0, ROLE):
                        event.acceptProposedAction()
                    else:
                        event.ignore()

                def dropEvent(self, event):
                    item = self.itemAt(drop_point(event))
                    sg = item.data(0, ROLE) if item is not None else None
                    if sg and event.mimeData().hasText():
                        window._set_manual([sg], event.mimeData().text().strip())
                        event.acceptProposedAction()

            page = QtWidgets.QWidget()
            self.map_search = QtWidgets.QLineEdit()
            self.map_search.setPlaceholderText("Search groups, shaders, UE materials")
            self.map_search.textChanged.connect(lambda _="": self._refresh_mapping())
            self.map_unmatched = QtWidgets.QCheckBox("Unmatched only")
            self.map_unmatched.toggled.connect(lambda _=False: self._refresh_mapping())

            self.map_tree = GroupTree()
            self.map_tree.setHeaderLabels(["Shading group", "Shader", "UE material", "State", "In Unreal"])
            self.map_tree.headerItem().setToolTip(
                4, "What UE shows, first that applies: a UE material chosen by hand, a UE material\n"
                   "matched by name, the Maya file texture, the Maya color (gray if it cannot be read)")
            self.map_tree.setSelectionMode(QtWidgets.QAbstractItemView.ExtendedSelection)
            self.map_tree.setAcceptDrops(True)
            self.map_tree.setDragDropMode(QtWidgets.QAbstractItemView.DropOnly)
            self.map_tree.itemDoubleClicked.connect(self._candidates_menu)

            self.ue_search = QtWidgets.QLineEdit()
            self.ue_search.setPlaceholderText("Search UE materials")
            self.ue_search.textChanged.connect(lambda _="": self._refresh_ue_list())
            self.ue_list = QtWidgets.QListWidget()
            self.ue_list.setDragEnabled(True)
            self.ue_list.setDragDropMode(QtWidgets.QAbstractItemView.DragOnly)
            self.ue_list.itemDoubleClicked.connect(
                lambda item: self._set_manual(self._selected_mapping_groups(), item.text()))

            actions = QtWidgets.QHBoxLayout()
            for label, slot, tip in (
                    ("Auto-match all", self._auto_match_all,
                     "Match every group that has no material chosen by hand"),
                    ("Refresh UE list", self._refresh_ue_request, "Ask UE again for its materials under /Game"),
                    ("Use selected UE material", self._use_ue_selection,
                     "Give the selected groups the material selected in the UE list"),
                    ("Assign to selected objects", self._assign_ue_selection,
                     "Give the objects or faces selected in Maya a new shading group that stands for\n"
                     "the material selected in the UE list"),
                    ("Clear selected", self._clear_mapping, "The selected groups show the default material and are not matched by name again"),
                    ("Back to automatic", self._release_mapping, "Selected groups: matched by name again"),
                    ("Folder hint...", self._folder_hint,
                     "UE folder whose materials win for the selected group's reference")):
                b = QtWidgets.QPushButton(label)
                b.setToolTip(tip)
                b.clicked.connect(slot)
                actions.addWidget(b)
            actions.addStretch(1)

            top = QtWidgets.QHBoxLayout()
            top.addWidget(self.map_search, 1)
            top.addWidget(self.map_unmatched)
            right = QtWidgets.QWidget()
            right_layout = QtWidgets.QVBoxLayout(right)
            right_layout.setContentsMargins(0, 0, 0, 0)
            right_layout.addWidget(self.ue_search)
            right_layout.addWidget(self.ue_list)
            split = QtWidgets.QSplitter(QtCore.Qt.Horizontal)
            split.addWidget(self.map_tree)
            split.addWidget(right)
            split.setStretchFactor(0, 3)
            split.setStretchFactor(1, 2)
            layout = QtWidgets.QVBoxLayout(page)
            layout.addLayout(top)
            layout.addLayout(actions)
            layout.addWidget(split)
            return page

        def _selected_mapping_groups(self):
            return [item.data(0, ROLE) for item in self.map_tree.selectedItems() if item.data(0, ROLE)]

        def _selected_namespace(self):
            for item in self.map_tree.selectedItems():
                return item.data(1, ROLE) if item.data(0, ROLE) else item.data(0, NS_ROLE)
            return None

        def _refresh_mapping(self):
            keep = set(self._selected_mapping_groups())
            table = luv_material_sync.filter_rows(luv_material_sync.rows(), self.map_search.text(),
                                                 self.map_unmatched.isChecked())
            self.map_tree.clear()
            parents = {}
            for row in table:
                ns = row["namespace"]
                parent = parents.get(ns)
                if parent is None:
                    parent = QtWidgets.QTreeWidgetItem([ns or "(scene)"])
                    parent.setData(0, NS_ROLE, ns)
                    parent.setFirstColumnSpanned(True)
                    self.map_tree.addTopLevelItem(parent)
                    parent.setExpanded(True)
                    parents[ns] = parent
                state = row["state"]
                if state == "auto-ambiguous":
                    state += " (%d)" % len(row["candidates"])
                short = row["group"][len(ns) + 1:] if ns else row["group"]
                item = QtWidgets.QTreeWidgetItem([short, row["shader"], row["material"] or "(default material)", state,
                                                  row["shows"]])
                item.setData(0, ROLE, row["group"])
                item.setData(1, ROLE, ns)
                item.setToolTip(2, "\n".join(row["candidates"]) or "no UE material with a matching name")
                if row["state"] in luv_material_sync.UNMATCHED:
                    item.setForeground(3, QtGui.QBrush(QtGui.QColor(230, 160, 60)))
                parent.addChild(item)
                if row["group"] in keep:
                    item.setSelected(True)
            for c in range(5):
                self.map_tree.resizeColumnToContents(c)
            self._refresh_ue_list()

        def _refresh_ue_list(self):
            paths = cmds.liveUnrealViewport(ueMaterials=True) or []
            self.ue_list.clear()
            self.ue_list.addItems(luv_material_sync.filter_paths(paths, self.ue_search.text()))
            if not paths:
                self.status.setText("No UE material list yet: connect, or use Refresh UE list.")

        def _set_manual(self, groups, path):
            if not groups:
                self.status.setText("Select shading groups first.")
                return
            for sg in groups:
                luv_material_sync.set_manual(sg, path)
            self.status.setText(("1 shading group now uses %s" if len(groups) == 1 else "%d shading groups now use %s")
                                % ((path or "the default material",) if len(groups) == 1 else (len(groups), path or "the default material")))
            self.refresh()

        def _candidates_menu(self, item, _column=0):
            sg = item.data(0, ROLE)
            if not sg:
                return
            rows = luv_material_sync.rows(only=[sg])
            menu = QtWidgets.QMenu(self)
            for path in (rows[0]["candidates"] if rows else []):
                menu.addAction(path, lambda p=path: self._set_manual([sg], p))
            if menu.isEmpty():
                menu.addAction("No UE material with a matching name").setEnabled(False)
            (getattr(menu, "exec", None) or menu.exec_)(QtGui.QCursor.pos())

        def _auto_match_all(self):
            changed = luv_material_sync.auto_match()
            self.status.setText("Auto-match: %d group(s) changed." % changed)
            self.refresh()

        def _refresh_ue_request(self):
            try:
                luv_material_sync.request_list()
                self.status.setText("Asked UE for its materials; the list updates when UE answers.")
            except RuntimeError as e:
                self.status.setText(str(e).strip())

        def _use_ue_selection(self):
            items = self.ue_list.selectedItems()
            if not items:
                self.status.setText("Select a UE material in the list on the right.")
                return
            self._set_manual(self._selected_mapping_groups(), items[0].text())

        def _clear_mapping(self):
            self._set_manual(self._selected_mapping_groups(), "")

        def _release_mapping(self):
            groups = self._selected_mapping_groups()
            for sg in groups:
                luv_material_sync.release(sg)
            if groups:
                luv_material_sync.auto_match(only=groups)
            self.refresh()

        def _folder_hint(self):
            ns = self._selected_namespace()
            if not ns:
                self.status.setText("Select a group of a reference (a namespace) first.")
                return
            current = luv_material_sync.folder_hints().get(ns, "")
            folder, ok = QtWidgets.QInputDialog.getText(
                self, "Folder hint", "UE folder whose materials win for %s (empty: none):" % ns, text=current)
            if ok:
                luv_material_sync.set_folder_hint(ns, folder.strip())
                luv_material_sync.auto_match()
                self.refresh()

        # Refresh on Maya's selection change and on the plugin's events.
        def showEvent(self, event):
            if self._job is None:
                self._job = cmds.scriptJob(event=["SelectionChanged", self.refresh], protected=True)
            try:
                cmds.liveUnrealViewport(materialCallback=luv_material_sync.CALLBACK)
            except RuntimeError:
                pass
            super(_MaterialWindow, self).showEvent(event)

        def closeEvent(self, event):
            if self._job is not None and cmds.scriptJob(exists=self._job):
                cmds.scriptJob(kill=self._job, force=True)
            self._job = None
            super(_MaterialWindow, self).closeEvent(event)

        def selected_group(self):
            items = self.groups.selectedItems()
            return items[0].text(0) if items else None

        def refresh(self):
            if self.tabs.currentIndex() == 1:
                self._refresh_mapping()
                return
            keep = self.selected_group()
            self._loading = True
            self.groups.clear()
            for sg, path, result in self.model.groups():
                item = QtWidgets.QTreeWidgetItem([sg, path or "(default material)", result])
                if result in ("notFound", "notAMaterial"):
                    item.setForeground(2, QtGui.QBrush(QtGui.QColor(230, 90, 80)))
                self.groups.addTopLevelItem(item)
                if sg == keep:
                    item.setSelected(True)
            for c in range(3):
                self.groups.resizeColumnToContents(c)
            self._loading = False
            self._show_params()

        def _show_params(self):
            sg = self.selected_group()
            self.params.setRowCount(0)
            if not sg:
                return
            for row, p in enumerate(self.model.parameters(sg)):
                self.params.insertRow(row)
                self.params.setItem(row, 0, QtWidgets.QTableWidgetItem(p.name))
                self.params.setItem(row, 1, QtWidgets.QTableWidgetItem(KINDS[p.kind]))
                self.params.setCellWidget(row, 2, self._editor(sg, p))
                reset = QtWidgets.QPushButton("Reset")
                reset.setEnabled(p.value is not None)
                reset.setToolTip("Use the material's own value again")
                reset.clicked.connect(lambda _=False, n=p.name: self._reset(sg, n))
                self.params.setCellWidget(row, 3, reset)

        def _editor(self, sg, p):
            def write(value):
                self.model.set_parameter(sg, p.name, p.kind, value, p.default)
            if p.kind == SCALAR:
                w = QtWidgets.QDoubleSpinBox()
                w.setRange(-1e6, 1e6)
                w.setDecimals(4)
                w.setSingleStep(0.05)
                w.setValue(float(p.current or 0.0))
                w.editingFinished.connect(lambda: write(w.value()))
                return w
            if p.kind == VECTOR:
                w = QtWidgets.QPushButton()
                color = p.current or (0.0, 0.0, 0.0, 1.0)

                def paint(c):
                    w.setText("%.3f %.3f %.3f %.3f" % tuple(c))

                def choose():
                    q = QtGui.QColor.fromRgbF(*[min(max(x, 0.0), 1.0) for x in color])
                    picked = QtWidgets.QColorDialog.getColor(q, self, p.name,
                                                             QtWidgets.QColorDialog.ShowAlphaChannel)
                    if picked.isValid():
                        write((picked.redF(), picked.greenF(), picked.blueF(), picked.alphaF()))
                        self._show_params()
                paint(color)
                w.clicked.connect(choose)
                return w
            if p.kind == TEXTURE:
                # A UE texture asset or an image file on disk.
                line = QtWidgets.QLineEdit(p.current or "")
                line.setPlaceholderText("/Game/Textures/T_Name.T_Name or an image file")
                line.setToolTip("A UE texture asset path, or an image file (png, jpg, exr, tga, tif...) "
                                "that UE loads without importing it")
                line.editingFinished.connect(lambda: write(line.text().strip()))

                def browse():
                    start = os.path.dirname(line.text()) if os.path.isabs(line.text()) else \
                        cmds.workspace(query=True, rootDirectory=True)
                    files = cmds.fileDialog2(caption="Texture file for " + p.name, fileMode=1, startingDirectory=start,
                                             fileFilter=TEXTURE_FILE_FILTER) or []
                    if files:
                        line.setText(files[0])
                        write(files[0])

                pick = QtWidgets.QPushButton("File...")
                pick.setToolTip("Choose an image file")
                pick.clicked.connect(browse)

                def pick_in_ue():
                    try:
                        self.model.pick_texture(sg, p.name, p.default)
                        self.status.setText("Pick a texture in UE's window.")
                    except RuntimeError as e:
                        self.status.setText(str(e).strip())

                ue = QtWidgets.QPushButton("UE...")
                ue.setToolTip("Choose a texture asset in UE's asset picker")
                ue.clicked.connect(pick_in_ue)
                w = QtWidgets.QWidget()
                row = QtWidgets.QHBoxLayout(w)
                row.setContentsMargins(0, 0, 0, 0)
                row.addWidget(line, 1)
                row.addWidget(ue)
                row.addWidget(pick)
                return w
            w = QtWidgets.QCheckBox()
            w.setChecked(bool(p.current))
            w.toggled.connect(write)
            return w

        def _reset(self, sg, name):
            self.model.reset_parameter(sg, name)
            self._show_params()

        def _pick(self):
            sg = self.selected_group()
            if not sg:
                self.status.setText("Select a shading group first.")
                return
            try:
                self.model.pick(sg)
                self.status.setText("Pick a material in UE's window.")
            except RuntimeError as e:
                self.status.setText(str(e).strip())

        def _assign(self):
            try:
                self.model.pick_for_selection()
            except RuntimeError as e:
                self.status.setText(str(e).strip())
                return
            self.status.setText("Pick a material in UE's window; it goes to the objects selected now.")

        def _assign_ue_selection(self):
            items = self.ue_list.selectedItems()
            if not items:
                self.status.setText("Select a material in the UE list first.")
                return
            try:
                sg = self.model.assign_to_selection(items[0].text())
            except RuntimeError as e:
                self.status.setText(str(e).strip())
                return
            self.refresh()
            self.status.setText("%s assigned (%s)." % (items[0].text(), sg))

        def _clear(self):
            sg = self.selected_group()
            if sg:
                self.model.clear(sg)
                self.refresh()

    return _MaterialWindow

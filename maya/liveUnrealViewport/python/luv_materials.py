"""Live Unreal Viewport material window.

Lists the shading groups that streamed meshes use, with the UE material each
one stands for, and edits that material's parameter values. The values live
on the shading group (luvUeMaterial, luvUeParams[]); the plugin sends them to
UE and reports back what UE loaded (`liveUnrealViewport -materialInfo`).

    import luv_materials
    luv_materials.show()

MaterialModel holds the logic and needs no Qt; MaterialWindow is the PySide6
view on top of it.
"""
import maya.cmds as cmds

KINDS = ("scalar", "vector", "texture", "switch")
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

    def assign_to_selection(self, path="", selection=None):
        """New lambert + shading group standing for the UE material at path,
        assigned to the selected objects or faces. Returns the group."""
        selection = cmds.ls(selection=True) if selection is None else selection
        if not selection:
            raise RuntimeError("Select objects or faces to assign a UE material to.")
        base = path.rsplit("/", 1)[-1].split(".")[0] if path else "luvUeMaterial"
        shader = cmds.shadingNode("lambert", asShader=True, name=base)
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=shader + "SG")
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", path, type="string")
        cmds.sets(selection, edit=True, forceElement=sg)
        return sg

    def clear(self, sg):
        """Back to UE's default material with the shader's base color."""
        if cmds.attributeQuery("luvUeMaterial", node=sg, exists=True):
            cmds.setAttr(sg + ".luvUeMaterial", "", type="string")
        for index, _, _, _ in self._entries(sg):
            cmds.removeMultiInstance("%s.luvUeParams[%d]" % (sg, index), b=True)


# ---------------------------------------------------------------------------
# Window
# ---------------------------------------------------------------------------

_window = None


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
    from PySide6 import QtCore, QtGui, QtWidgets
    from maya import OpenMayaUI
    from shiboken6 import wrapInstance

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
            assign = QtWidgets.QPushButton("Assign to selection")
            assign.clicked.connect(self._assign)
            clear = QtWidgets.QPushButton("Clear")
            clear.clicked.connect(self._clear)
            self.status = QtWidgets.QLabel()

            buttons = QtWidgets.QHBoxLayout()
            for b in (pick, assign, clear):
                buttons.addWidget(b)
            buttons.addStretch(1)
            split = QtWidgets.QSplitter(QtCore.Qt.Vertical)
            split.addWidget(self.groups)
            split.addWidget(self.params)
            layout = QtWidgets.QVBoxLayout(self)
            layout.addLayout(buttons)
            layout.addWidget(split)
            layout.addWidget(self.status)

        # Refresh on Maya's selection change and on the plugin's events.
        def showEvent(self, event):
            if self._job is None:
                self._job = cmds.scriptJob(event=["SelectionChanged", self.refresh], protected=True)
            try:
                cmds.liveUnrealViewport(materialCallback="import luv_materials; luv_materials._on_material_event()")
            except RuntimeError:
                pass
            super(_MaterialWindow, self).showEvent(event)

        def closeEvent(self, event):
            if self._job is not None and cmds.scriptJob(exists=self._job):
                cmds.scriptJob(kill=self._job, force=True)
            self._job = None
            try:
                cmds.liveUnrealViewport(materialCallback="")
            except RuntimeError:
                pass
            super(_MaterialWindow, self).closeEvent(event)

        def selected_group(self):
            items = self.groups.selectedItems()
            return items[0].text(0) if items else None

        def refresh(self):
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
                w = QtWidgets.QLineEdit(p.current or "")
                w.setPlaceholderText("/Game/Textures/T_Name.T_Name")
                w.editingFinished.connect(lambda: write(w.text()))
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
                sg = self.model.assign_to_selection()
            except RuntimeError as e:
                self.status.setText(str(e).strip())
                return
            self.refresh()
            for i in range(self.groups.topLevelItemCount()):
                item = self.groups.topLevelItem(i)
                item.setSelected(item.text(0) == sg)
            self.status.setText("Created %s; use Pick in UE to choose its material." % sg)

        def _clear(self):
            sg = self.selected_group()
            if sg:
                self.model.clear(sg)
                self.refresh()

    return _MaterialWindow

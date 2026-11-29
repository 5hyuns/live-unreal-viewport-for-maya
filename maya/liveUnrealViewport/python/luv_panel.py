"""Live Unreal Viewport panel: one place to pick a running Unreal Editor and a
Maya viewport, turn the live UE view on and off with one button, and change
the scene's render options.

    import luv_panel
    luv_panel.show()

LiveModel holds the logic and needs no Qt (Maya standalone tests use it);
the window is the PySide6 view on top of it.
"""
import maya.cmds as cmds

import luv_menu

RENDERER = luv_menu.RENDERER
SETTINGS_TYPE = "luvSettings"
OUTPUT_MODES = ("Lit", "Unlit", "Normal", "Depth")

# name, kind, default, optionVar. Values live on the scene's luvSettings
# node; the three with an optionVar fall back to it while the scene has no
# node (as the plug-in reads them), so the panel shows what the plug-in uses.
SETTINGS = (
    ("screenPercentage", float, 100.0, None),
    ("outputMode", int, 0, None),
    ("sendLights", bool, True, None),
    ("lightIntensityScale", float, 1.0, "luvLightIntensityScale"),
    ("renderWarmup", int, 16, "luvRenderWarmup"),
    ("engineWarmup", int, 0, "luvEngineWarmup"),
    # How UE renders the view (on: as the level's own settings).
    ("motionBlur", bool, True, None),
    ("autoExposure", bool, True, None),
    ("exposureCompensation", float, 0.0, None),
    ("fixedEv100", float, 1.0, None),
    ("bloom", bool, True, None),
    ("lensFlares", bool, True, None),
    ("vignette", bool, True, None),
    ("fog", bool, True, None),
    ("ambientOcclusion", bool, True, None),
    ("filmGrain", bool, True, None),
    # Off: the level's motion blur amount; on: the camera's shutter angle.
    ("shutterFromCamera", bool, False, None),
)

# The effect switches of the Unreal View section: attribute, label.
EFFECTS = (
    ("motionBlur", "Motion blur"),
    ("bloom", "Bloom"),
    ("lensFlares", "Lens flares"),
    ("vignette", "Vignette"),
    ("fog", "Fog"),
    ("ambientOcclusion", "Ambient occlusion"),
    ("filmGrain", "Film grain"),
)
VIEW_SETTINGS = [n for n, _ in EFFECTS] + ["autoExposure", "exposureCompensation", "fixedEv100",
                                           "shutterFromCamera"]


def _settings_node():
    nodes = cmds.ls(type=SETTINGS_TYPE) or []
    return nodes[0] if nodes else None


class LiveModel(object):
    """What the panel shows and does, in Maya commands only."""

    # --- Unreal Editors and viewports -------------------------------------
    def editors(self):
        """The UE editors serving Maya (dicts: pid, project, projectFile, mayaPid)."""
        try:
            return luv_menu.editors()
        except RuntimeError:
            return []

    @staticmethod
    def editor_label(editor):
        return luv_menu._editor_label(editor)

    def viewports(self):
        """Visible model panels as (panel, camera), the focused one first."""
        visible = [p for p in (cmds.getPanel(visiblePanels=True) or []) if cmds.getPanel(typeOf=p) == "modelPanel"]
        focus = cmds.getPanel(withFocus=True)
        if focus in visible:
            visible.remove(focus)
            visible.insert(0, focus)
        result = []
        for panel in visible:
            camera = cmds.modelEditor(panel, query=True, camera=True) or ""
            result.append((panel, camera.split("|")[-1]))
        return result

    # --- Live on / off -----------------------------------------------------
    def connected(self):
        return cmds.liveUnrealViewport(status=True) == "connected"

    def live_panels(self):
        """Model panels that show UE now."""
        return [p for p in (cmds.getPanel(type="modelPanel") or [])
                if cmds.modelEditor(p, query=True, rendererOverrideName=True) == RENDERER]

    def is_live(self):
        return self.connected() and bool(self.live_panels())

    def connected_editor(self):
        """The pid of the editor this Maya is connected to, or None."""
        if not self.connected():
            return None
        pid = self._status_fields().get("editor", "")
        return int(pid) if pid.isdigit() else None

    def _status_fields(self):
        text = cmds.liveUnrealViewport(status=True, verbose=True) or ""
        return dict(f.split("=", 1) for f in text.split() if "=" in f)

    def start(self, editor_pid, panel):
        """Connects to the given editor (None: the only one running) and shows
        UE in the panel. Raises RuntimeError with the reason when it cannot."""
        if not panel or not cmds.modelPanel(panel, exists=True):
            raise RuntimeError("Choose a Maya viewport first.")
        if self.connected() and editor_pid is not None and self.connected_editor() not in (None, editor_pid):
            luv_menu.disconnect()
        if not self.connected():
            if editor_pid is None:
                found = self.editors()
                if not found:
                    cmds.liveUnrealViewport(connect=True)  # finds none, and says why
                    raise RuntimeError(self.last_error() or "No Unreal Editor serves Maya.")
                free = [e for e in found if not e["mayaPid"]]
                if len(free) != 1:
                    raise RuntimeError("Choose the Unreal Editor to connect to.")
                editor_pid = free[0]["pid"]
            result = cmds.liveUnrealViewport(connect=True, editor=str(editor_pid))
            if result != "connected":
                raise RuntimeError(self.last_error() or str(result))
        luv_menu.use_in_panel(panel, on=True)
        return panel

    @staticmethod
    def last_error():
        """Why the last connect failed, with what to do ("" when it worked)."""
        return cmds.liveUnrealViewport(lastError=True) or ""

    def stop(self):
        """Puts every panel showing UE back to Viewport 2.0 and disconnects."""
        panels = self.live_panels()
        for panel in panels:
            luv_menu.use_in_panel(panel, on=False)
        if self.connected():
            luv_menu.disconnect()
        return panels

    def status_text(self):
        if not self.connected():
            return "Not connected"
        fields = self._status_fields()
        line ="Connected to %s (pid %s)" % (fields.get("project", "?"), fields.get("editor", "?"))
        if float(fields.get("ueFps") or 0) >= 0.5:  # a still view asks UE for nothing
            line += "   UE %s fps" % fields["ueFps"]
        if not self.live_panels():
            line += "   (no viewport shows UE)"
        return line

    # --- Options -----------------------------------------------------------
    def setting(self, name):
        kind, default, option = next((k, d, o) for n, k, d, o in SETTINGS if n == name)
        node = _settings_node()
        if node:
            return kind(cmds.getAttr(node + "." + name))
        if option and cmds.optionVar(exists=option):
            return kind(cmds.optionVar(query=option))
        return default

    def set_setting(self, name, value):
        """Writes the value on the scene's luvSettings node, made when missing
        (seeded with the values the plug-in used until then)."""
        kind = next(k for n, k, d, o in SETTINGS if n == name)
        node = _settings_node()
        if not node:
            before = dict((n, self.setting(n)) for n, _, _, _ in SETTINGS)
            node = cmds.liveUnrealViewport(settingsNode=True)
            for n, v in before.items():
                cmds.setAttr(node + "." + n, v)
            cmds.select(clear=True)
        cmds.setAttr(node + "." + name, kind(value))
        return node

    def reset_view(self):
        """Puts the Unreal View options back to the level's own look."""
        for name, kind, default, _ in SETTINGS:
            if name in VIEW_SETTINGS and self.setting(name) != default:
                self.set_setting(name, default)

    def level(self):
        node = _settings_node()
        return (cmds.getAttr(node + ".levelPath") or "") if node else ""

    def load_level(self, path):
        cmds.liveUnrealViewport(loadLevel=path)

    def pick_level(self):
        """Opens UE's asset picker for levels; the chosen level is opened."""
        return cmds.liveUnrealViewport(pickAsset="level", pickCallback="import luv_panel; luv_panel._on_level_picked")

    # --- Not in Unreal -------------------------------------------------------
    def not_sent(self):
        """Visible items UE does not get, as (category, DAG path) pairs."""
        flat = cmds.liveUnrealViewport(notSent=True) or []
        return list(zip(flat[0::2], flat[1::2]))

    @staticmethod
    def not_sent_summary(items):
        """'gpuCache 3, NURBS 2' (categories in the order they appear)."""
        counts = []
        for category, _ in items:
            for entry in counts:
                if entry[0] == category:
                    entry[1] += 1
                    break
            else:
                counts.append([category, 1])
        return ", ".join("%s %d" % (c, n) for c, n in counts)

    @staticmethod
    def show_not_sent():
        """Whether the viewport shows the 'Not in Unreal' line."""
        return not cmds.optionVar(exists="luvShowNotSent") or bool(cmds.optionVar(query="luvShowNotSent"))

    @staticmethod
    def set_show_not_sent(on):
        return cmds.liveUnrealViewport(showNotSent=bool(on))

    @staticmethod
    def save_level_with_scene():
        """Whether saving the Maya scene also saves the level actors moved from Maya in UE."""
        return not cmds.optionVar(exists="luvSaveLevelWithScene") or bool(cmds.optionVar(query="luvSaveLevelWithScene"))

    @staticmethod
    def set_save_level_with_scene(on):
        return cmds.liveUnrealViewport(saveLevelWithScene=bool(on))

    @staticmethod
    def select_not_sent(paths):
        """Selects the given items in Maya (their transforms)."""
        targets = []
        for path in paths:
            parent = (cmds.listRelatives(path, parent=True, fullPath=True) or [path])[0]
            if parent not in targets:
                targets.append(parent)
        if targets:
            cmds.select(targets, replace=True)
        return targets


_window = None


def show():
    """Opens (or raises) the panel."""
    global _window
    if _window is None:
        _window = LiveWindow()
    _window.refresh()
    _window.show()
    _window.raise_()
    _window.activateWindow()
    return _window


def _on_level_picked(path):
    """Called with the level chosen in UE's asset picker: opens it."""
    cmds.liveUnrealViewport(loadLevel=path)
    if _window is not None and _window.isVisible():
        _window.refresh()


def LiveWindow(*args, **kwargs):  # noqa: N802 - built on first use, Qt is not needed by the model
    return _window_class()(*args, **kwargs)


# On Maya's dark theme: cards a step lighter than the window, one accent for
# "go" and one for "stop".
STYLE = """
QWidget#luvLiveWindow { background: #262626; }
QLabel { color: #c8c8c8; }
QLabel#luvTitle { color: #f0f0f0; font-size: 15px; font-weight: 600; }
QLabel#luvSubtle, QLabel#luvStatus { color: #8c8c8c; }
QLabel#luvPill { border-radius: 9px; padding: 2px 10px; font-weight: 600; }
QFrame#luvCard { background: #303030; border: 1px solid #3c3c3c; border-radius: 6px; }
QToolButton#luvSection { color: #e0e0e0; font-weight: 600; border: none; padding: 2px 0; }
QToolButton#luvSection:hover { color: #ffffff; }
QPushButton#luvLiveButton { border: none; border-radius: 6px; color: white; font-size: 14px; font-weight: 600;
    min-height: 40px; }
QPushButton#luvLiveButton[live="false"] { background: #2f7de1; }
QPushButton#luvLiveButton[live="false"]:hover { background: #4690ee; }
QPushButton#luvLiveButton[live="true"] { background: #c0473a; }
QPushButton#luvLiveButton[live="true"]:hover { background: #d25a4d; }
QPushButton#luvFlat { background: #3a3a3a; border: 1px solid #474747; border-radius: 4px; padding: 3px 10px;
    color: #d0d0d0; }
QPushButton#luvFlat:hover { background: #444444; }
QComboBox, QSpinBox, QDoubleSpinBox, QLineEdit { background: #232323; border: 1px solid #454545;
    border-radius: 4px; padding: 3px 6px; color: #e0e0e0; min-height: 20px; }
QComboBox:disabled { color: #7a7a7a; }
QCheckBox { color: #d0d0d0; spacing: 7px; }
QSlider::groove:horizontal { height: 4px; background: #454545; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #2f7de1; border-radius: 2px; }
QSlider::handle:horizontal { background: #e0e0e0; width: 12px; margin: -5px 0; border-radius: 6px; }
"""

# The state shown at the top right: text and colors.
PILL = {
    "live": ("LIVE", "background: #1f5a2e; color: #7fe39a;"),
    "connected": ("CONNECTED", "background: #213f63; color: #8cc0ff;"),
    "offline": ("OFFLINE", "background: #3a3a3a; color: #9a9a9a;"),
}


def _window_class():
    from PySide6 import QtCore, QtWidgets
    from maya import OpenMayaUI
    from shiboken6 import wrapInstance

    def maya_main_window():
        ptr = OpenMayaUI.MQtUtil.mainWindow()
        return wrapInstance(int(ptr), QtWidgets.QWidget) if ptr else None

    class Section(QtWidgets.QFrame):
        """A card whose title folds its content away."""

        def __init__(self, title, expanded=True, parent=None):
            super(Section, self).__init__(parent)
            self.setObjectName("luvCard")
            self.toggle = QtWidgets.QToolButton()
            self.toggle.setObjectName("luvSection")
            self.toggle.setText(title)
            self.toggle.setCheckable(True)
            self.toggle.setChecked(expanded)
            self.toggle.setToolButtonStyle(QtCore.Qt.ToolButtonTextBesideIcon)
            self.toggle.setSizePolicy(QtWidgets.QSizePolicy.Expanding, QtWidgets.QSizePolicy.Fixed)
            self.body = QtWidgets.QWidget()
            self.form = QtWidgets.QFormLayout(self.body)
            self.form.setContentsMargins(4, 6, 4, 2)
            self.form.setHorizontalSpacing(12)
            self.form.setVerticalSpacing(8)
            self.form.setLabelAlignment(QtCore.Qt.AlignRight | QtCore.Qt.AlignVCenter)
            layout = QtWidgets.QVBoxLayout(self)
            layout.setContentsMargins(12, 8, 12, 10)
            layout.setSpacing(2)
            layout.addWidget(self.toggle)
            layout.addWidget(self.body)
            self.toggle.toggled.connect(self._fold)
            self._fold(expanded)

        def _fold(self, expanded):
            self.toggle.setArrowType(QtCore.Qt.DownArrow if expanded else QtCore.Qt.RightArrow)
            self.body.setVisible(expanded)

    class _LiveWindow(QtWidgets.QWidget):
        def __init__(self, parent=None):
            super(_LiveWindow, self).__init__(parent or maya_main_window(), QtCore.Qt.Window)
            self.setObjectName("luvLiveWindow")
            self.setWindowTitle("Live Unreal Viewport")
            self.setStyleSheet(STYLE)
            self.model = LiveModel()
            self._loading = False
            self._jobs = []
            self._error = ""  # why Start Live failed, shown until it works

            # --- header: title and state ---
            title = QtWidgets.QLabel("Live Unreal Viewport")
            title.setObjectName("luvTitle")
            self.pill = QtWidgets.QLabel()
            self.pill.setObjectName("luvPill")
            header = QtWidgets.QHBoxLayout()
            header.addWidget(title)
            header.addStretch(1)
            header.addWidget(self.pill)

            # --- connection ---
            self.editor = QtWidgets.QComboBox()
            self.editor.setToolTip("The Unreal Editor that renders for this Maya (project name and process id)")
            rescan = QtWidgets.QPushButton("Refresh")
            rescan.setObjectName("luvFlat")
            rescan.setToolTip("List the Unreal Editors and Maya viewports again")
            rescan.clicked.connect(self.refresh)
            editor_row = QtWidgets.QHBoxLayout()
            editor_row.addWidget(self.editor, 1)
            editor_row.addWidget(rescan)
            self.viewport = QtWidgets.QComboBox()
            self.viewport.setToolTip("The Maya viewport that shows UE's image")
            for combo in (self.editor, self.viewport):
                combo.setSizeAdjustPolicy(QtWidgets.QComboBox.AdjustToMinimumContentsLengthWithIcon)
                combo.setMinimumContentsLength(12)
                combo.setSizePolicy(QtWidgets.QSizePolicy.Expanding, QtWidgets.QSizePolicy.Fixed)
            self.live = QtWidgets.QPushButton()
            self.live.setObjectName("luvLiveButton")
            self.live.setToolTip("Connect to the chosen editor and show UE in the chosen viewport, or disconnect")
            self.live.setCursor(QtCore.Qt.PointingHandCursor)
            self.live.clicked.connect(self.toggle)
            self.status = QtWidgets.QLabel()
            self.status.setObjectName("luvStatus")
            self.status.setWordWrap(True)

            connection = Section("Connection")
            connection.form.addRow("Unreal Editor", editor_row)
            connection.form.addRow("Maya viewport", self.viewport)
            connection.form.addRow(self.live)
            connection.form.addRow(self.status)

            # --- Unreal view: effects and exposure ---
            view = Section("Unreal View")
            self.effects = {}
            grid = QtWidgets.QGridLayout()
            grid.setHorizontalSpacing(18)
            grid.setVerticalSpacing(6)
            for i, (name, label) in enumerate(EFFECTS):
                box = QtWidgets.QCheckBox(label)
                box.toggled.connect(lambda on, n=name: self._set(n, on))
                self.effects[name] = box
                grid.addWidget(box, i // 2, i % 2)
            view.form.addRow(grid)
            shutter = QtWidgets.QCheckBox("Shutter from camera")
            shutter.setToolTip("Motion blur amount from the Maya camera's Shutter Angle "
                               "(180 degrees = UE's 0.5) instead of the level's")
            shutter.toggled.connect(lambda on: self._set("shutterFromCamera", on))
            self.effects["shutterFromCamera"] = shutter
            view.form.addRow(shutter)

            self.auto_exposure = QtWidgets.QCheckBox("Auto exposure")
            self.auto_exposure.setToolTip("On: follow the level's exposure, with Compensation on top. Off: use Fixed EV100")
            self.auto_exposure.toggled.connect(self._auto_exposure)
            view.form.addRow(self.auto_exposure)
            self.compensation = QtWidgets.QDoubleSpinBox()
            self.compensation.setToolTip("Exposure on top of the level's auto exposure, in EV")
            self.compensation.setRange(-10.0, 10.0)
            self.compensation.setSingleStep(0.5)
            self.compensation.setSuffix(" EV")
            self.compensation_slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
            self.compensation_slider.setRange(-10, 10)  # half stops: -5 .. +5 EV
            self.ev100 = QtWidgets.QDoubleSpinBox()
            self.ev100.setToolTip("Fixed exposure while Auto exposure is off; a higher value is darker")
            self.ev100.setRange(-10.0, 20.0)
            self.ev100.setSingleStep(0.5)
            self.ev100_slider = QtWidgets.QSlider(QtCore.Qt.Horizontal)
            self.ev100_slider.setRange(-8, 32)  # half stops: -4 .. 16
            self.compensation_row = self._slider_row(self.compensation, self.compensation_slider,
                                                     "exposureCompensation")
            self.ev100_row = self._slider_row(self.ev100, self.ev100_slider, "fixedEv100")
            view.form.addRow("Compensation", self.compensation_row)
            view.form.addRow("Fixed EV100", self.ev100_row)
            self.compensation_label = view.form.labelForField(self.compensation_row)
            self.ev100_label = view.form.labelForField(self.ev100_row)
            reset = QtWidgets.QPushButton("As the level")
            reset.setObjectName("luvFlat")
            reset.setToolTip("Turn every effect back on and use the level's auto exposure and motion blur amount")
            reset.clicked.connect(self._reset_view)
            reset_row = QtWidgets.QHBoxLayout()
            reset_row.addStretch(1)
            reset_row.addWidget(reset)
            view.form.addRow(reset_row)

            # --- render ---
            self.output = QtWidgets.QComboBox()
            self.output.setToolTip("What UE shows: the lit image, base color without lighting, normals or depth")
            self.output.addItems(OUTPUT_MODES)
            self.screen = QtWidgets.QSpinBox()
            self.screen.setToolTip("UE's render resolution in percent of the viewport size")
            self.screen.setRange(10, 200)
            self.screen.setSuffix(" %")
            self.warmup = QtWidgets.QSpinBox()
            self.warmup.setRange(0, 256)
            self.warmup.setToolTip("Extra UE passes for a still view and for each playblast frame")
            self.engine = QtWidgets.QSpinBox()
            self.engine.setRange(0, 1000)
            self.engine.setToolTip("World ticks before the first playblast frame (particles, physics)")
            render = Section("Render", expanded=False)
            render.form.addRow("Output", self.output)
            render.form.addRow("Screen percentage", self.screen)
            render.form.addRow("Warm-up passes", self.warmup)
            render.form.addRow("Playblast start ticks", self.engine)

            # --- scene ---
            self.lights = QtWidgets.QCheckBox("Send Maya lights to UE")
            self.lights.setToolTip("Maya's lights become UE lights; off: only the level's lights")
            self.scale = QtWidgets.QDoubleSpinBox()
            self.scale.setToolTip("Multiplies the intensity of every Maya light sent to UE")
            self.scale.setRange(0.0, 1000.0)
            self.scale.setDecimals(3)
            self.scale.setSingleStep(0.1)
            self.level = QtWidgets.QLineEdit()
            self.level.setPlaceholderText("/Game/Maps/MyLevel")
            self.level.setToolTip("Empty: the level open in UE")
            open_level = QtWidgets.QPushButton("Open")
            open_level.setToolTip("Open this level in UE")
            open_level.setObjectName("luvFlat")
            open_level.clicked.connect(self._open_level)
            level_row = QtWidgets.QHBoxLayout()
            level_row.addWidget(self.level, 1)
            level_row.addWidget(open_level)
            pick_level = QtWidgets.QPushButton("Pick in UE")
            pick_level.setObjectName("luvFlat")
            pick_level.setToolTip("Choose a level in UE's asset picker; it opens right away")
            pick_level.clicked.connect(self._pick_level)
            level_row.addWidget(pick_level)
            scene = Section("Scene", expanded=False)
            scene.form.addRow(self.lights)
            scene.form.addRow("Light intensity", self.scale)
            scene.form.addRow("UE level", level_row)
            self.save_level = QtWidgets.QCheckBox("Save UE level with Maya scene")
            self.save_level.setToolTip("Saving the Maya scene also saves, in UE, the level actors moved from Maya")
            self.save_level.toggled.connect(self._save_level_with_scene)
            scene.form.addRow(self.save_level)

            self.output.currentIndexChanged.connect(lambda i: self._set("outputMode", i))
            self.screen.editingFinished.connect(lambda: self._set("screenPercentage", self.screen.value()))
            self.warmup.editingFinished.connect(lambda: self._set("renderWarmup", self.warmup.value()))
            self.engine.editingFinished.connect(lambda: self._set("engineWarmup", self.engine.value()))
            self.lights.toggled.connect(lambda on: self._set("sendLights", on))
            self.scale.editingFinished.connect(lambda: self._set("lightIntensityScale", self.scale.value()))

            # --- what UE does not get ---
            self.not_sent_text = QtWidgets.QLabel()
            self.not_sent_text.setWordWrap(True)
            self.not_sent_list = QtWidgets.QListWidget()
            self.not_sent_list.setSelectionMode(QtWidgets.QAbstractItemView.ExtendedSelection)
            self.not_sent_list.setMaximumHeight(120)
            self.not_sent_list.itemDoubleClicked.connect(lambda *_: self._select_not_sent())
            select = QtWidgets.QPushButton("Select")
            select.setObjectName("luvFlat")
            select.setToolTip("Select the chosen items in Maya (all when none is chosen)")
            select.clicked.connect(self._select_not_sent)
            self.not_sent_show = QtWidgets.QCheckBox("Show in the viewport")
            self.not_sent_show.setToolTip("A line in the live viewport names what Maya draws without UE")
            self.not_sent_show.toggled.connect(self._show_not_sent)
            not_sent_row = QtWidgets.QHBoxLayout()
            not_sent_row.addWidget(self.not_sent_show)
            not_sent_row.addStretch(1)
            not_sent_row.addWidget(select)
            self.not_sent_card = Section("Not in Unreal", expanded=False)
            self.not_sent_card.form.addRow(self.not_sent_text)
            self.not_sent_card.form.addRow(self.not_sent_list)
            self.not_sent_card.form.addRow(not_sent_row)
            self._not_sent = None

            note = QtWidgets.QLabel("Scene options are saved with the Maya scene.")
            note.setObjectName("luvSubtle")

            content = QtWidgets.QWidget()
            column = QtWidgets.QVBoxLayout(content)
            column.setContentsMargins(0, 0, 0, 0)
            column.setSpacing(10)
            for card in (connection, view, render, scene, self.not_sent_card):
                column.addWidget(card)
            column.addWidget(note)
            column.addStretch(1)
            scroll = QtWidgets.QScrollArea()
            scroll.setWidgetResizable(True)
            scroll.setFrameShape(QtWidgets.QFrame.NoFrame)
            scroll.setHorizontalScrollBarPolicy(QtCore.Qt.ScrollBarAlwaysOff)
            scroll.setWidget(content)
            scroll.viewport().setAutoFillBackground(False)
            content.setAutoFillBackground(False)

            layout = QtWidgets.QVBoxLayout(self)
            layout.setContentsMargins(14, 12, 14, 12)
            layout.setSpacing(12)
            layout.addLayout(header)
            layout.addWidget(scroll, 1)
            self.resize(420, 680)

            # The state follows the connection (UE may close or another Maya
            # may take the editor) while the panel is open.
            self.timer = QtCore.QTimer(self)
            self.timer.setInterval(1000)
            self.timer.timeout.connect(self.update_state)

        def _slider_row(self, spin, slider, name):
            """A slider (half stops) and a spin box kept in step; both write `name`."""
            def from_slider(v):
                spin.blockSignals(True)
                spin.setValue(v / 2.0)
                spin.blockSignals(False)
                self._set(name, v / 2.0)

            def from_spin():
                slider.blockSignals(True)
                slider.setValue(int(round(spin.value() * 2.0)))
                slider.blockSignals(False)
                self._set(name, spin.value())

            slider.valueChanged.connect(from_slider)
            spin.editingFinished.connect(from_spin)
            spin.setFixedWidth(84)
            row = QtWidgets.QWidget()
            box = QtWidgets.QHBoxLayout(row)
            box.setContentsMargins(0, 0, 0, 0)
            box.addWidget(slider, 1)
            box.addWidget(spin)
            return row

        def showEvent(self, event):
            if not self._jobs:
                for e in ("SceneOpened", "NewSceneOpened"):
                    self._jobs.append(cmds.scriptJob(event=[e, self.refresh], protected=True))
            self.timer.start()
            super(_LiveWindow, self).showEvent(event)

        def closeEvent(self, event):
            self.timer.stop()
            for job in self._jobs:
                if cmds.scriptJob(exists=job):
                    cmds.scriptJob(kill=job, force=True)
            self._jobs = []
            super(_LiveWindow, self).closeEvent(event)

        # --- lists and values ---
        def refresh(self, *_):
            self._loading = True
            keep_editor = self.editor.currentData()
            current = self.model.connected_editor()
            self.editor.clear()
            for e in self.model.editors():
                self.editor.addItem(self.model.editor_label(e), e["pid"])
            want = current if current is not None else keep_editor
            index = self.editor.findData(want)
            if index >= 0:
                self.editor.setCurrentIndex(index)
            if self.editor.count() == 0:
                self.editor.addItem("No Unreal Editor with the plug-in", None)

            keep_panel = self.viewport.currentData()
            live = self.model.live_panels()
            self.viewport.clear()
            for panel, camera in self.model.viewports():
                self.viewport.addItem("%s  —  %s" % (camera or panel, panel), panel)
            want = live[0] if live else keep_panel
            index = self.viewport.findData(want)
            if index >= 0:
                self.viewport.setCurrentIndex(index)

            m = self.model
            for name, box in self.effects.items():
                box.setChecked(m.setting(name))
            self.auto_exposure.setChecked(m.setting("autoExposure"))
            for spin, slider, name in ((self.compensation, self.compensation_slider, "exposureCompensation"),
                                       (self.ev100, self.ev100_slider, "fixedEv100")):
                value = m.setting(name)
                spin.setValue(value)
                slider.setValue(int(round(value * 2.0)))
            self._show_exposure(m.setting("autoExposure"))
            self.screen.setValue(int(round(m.setting("screenPercentage"))))
            self.output.setCurrentIndex(max(0, min(len(OUTPUT_MODES) - 1, m.setting("outputMode"))))
            self.lights.setChecked(m.setting("sendLights"))
            self.scale.setValue(m.setting("lightIntensityScale"))
            self.warmup.setValue(m.setting("renderWarmup"))
            self.engine.setValue(m.setting("engineWarmup"))
            self.level.setText(m.level())
            self.not_sent_show.setChecked(m.show_not_sent())
            self.save_level.setChecked(m.save_level_with_scene())
            self._not_sent = None
            self._loading = False
            self.update_state()

        def update_state(self):
            # Editors started or closed while the panel is open appear
            # without pressing Refresh.
            if not self.model.is_live():
                listed = [self.editor.itemData(i) for i in range(self.editor.count())]
                running = [e["pid"] for e in self.model.editors()] or [None]
                if listed != running:
                    self.refresh()
                    return
            live = self.model.is_live()
            connected = live or self.model.connected()
            self.live.setText("Stop Live" if live else "Start Live")
            self.live.setProperty("live", "true" if live else "false")
            self.live.style().unpolish(self.live)
            self.live.style().polish(self.live)
            text, color = PILL["live" if live else "connected" if connected else "offline"]
            self.pill.setText(text)
            self.pill.setStyleSheet(color)
            self.editor.setEnabled(not live)
            self.viewport.setEnabled(not live)
            if connected:
                self._error = ""
            self.status.setText(self._error or self.model.status_text())
            self._update_not_sent()

        def _update_not_sent(self):
            items = self.model.not_sent()
            if items == self._not_sent:
                return
            self._not_sent = items
            summary = self.model.not_sent_summary(items)
            self.not_sent_card.toggle.setText("Not in Unreal (%s)" % summary if items else "Not in Unreal")
            self.not_sent_text.setText(
                "Maya draws these over the UE image, without UE lighting or shadows." if items
                else "Every visible item goes to Unreal.")
            self.not_sent_list.clear()
            for category, path in items:
                item = QtWidgets.QListWidgetItem("%s   %s" % (category, path.split("|")[-1]))
                item.setData(QtCore.Qt.UserRole, path)
                item.setToolTip(path)
                self.not_sent_list.addItem(item)
            self.not_sent_list.setVisible(bool(items))

        def _show_exposure(self, auto):
            for widget in (self.compensation_row, self.compensation_label):
                widget.setVisible(auto)
            for widget in (self.ev100_row, self.ev100_label):
                widget.setVisible(not auto)

        # --- actions ---
        def toggle(self):
            try:
                if self.model.is_live():
                    self.model.stop()
                else:
                    self.model.start(self.editor.currentData(), self.viewport.currentData())
            except RuntimeError as e:
                self._error = str(e).strip()
                self.update_state()
                return
            self.refresh()

        def _set(self, name, value):
            if self._loading:
                return
            self.model.set_setting(name, value)
            cmds.refresh(force=True)

        def _auto_exposure(self, on):
            self._show_exposure(on)
            self._set("autoExposure", on)

        def _reset_view(self):
            self.model.reset_view()
            cmds.refresh(force=True)
            self.refresh()

        def _select_not_sent(self):
            chosen = self.not_sent_list.selectedItems() or [
                self.not_sent_list.item(i) for i in range(self.not_sent_list.count())]
            self.model.select_not_sent([i.data(QtCore.Qt.UserRole) for i in chosen])

        def _show_not_sent(self, on):
            if not self._loading:
                self.model.set_show_not_sent(on)

        def _save_level_with_scene(self, on):
            if not self._loading:
                self.model.set_save_level_with_scene(on)

        def _open_level(self):
            self.model.load_level(self.level.text().strip())

        def _pick_level(self):
            try:
                self.model.pick_level()
            except RuntimeError as e:
                self._error = str(e).strip()
                self.status.setText(self._error)

    return _LiveWindow

"""Lets the GUI checks import PySide6 and shiboken6 in every supported Maya.

Maya 2025 and later ship Qt 6 (PySide6); Maya 2024 and older ship Qt 5
(PySide2). In a Maya without PySide6 the names PySide6 and shiboken6 stand for
PySide2 and shiboken2, and QtGui.QAction (in QtWidgets in Qt 5) is added, so
the checks run unchanged. run_gui_script.mel runs this before the check.
"""
import sys

try:
    import PySide6  # noqa: F401
except ImportError:
    import PySide2
    import shiboken2
    from PySide2 import QtCore, QtGui, QtWidgets

    if not hasattr(QtGui, "QAction"):
        QtGui.QAction = QtWidgets.QAction
    sys.modules["PySide6"] = PySide2
    sys.modules["PySide6.QtCore"] = QtCore
    sys.modules["PySide6.QtGui"] = QtGui
    sys.modules["PySide6.QtWidgets"] = QtWidgets
    sys.modules["shiboken6"] = shiboken2

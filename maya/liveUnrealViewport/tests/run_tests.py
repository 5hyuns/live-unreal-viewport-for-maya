"""Starts Maya standalone, runs every test_*.py in this folder, exits with 0 on success."""
import os
import sys
import unittest

import maya.standalone

maya.standalone.initialize(name="python")
try:
    here = os.path.dirname(os.path.abspath(__file__))
    suite = unittest.defaultTestLoader.discover(here, pattern="test_*.py")
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    code = 0 if result.wasSuccessful() else 1
finally:
    maya.standalone.uninitialize()
# os._exit skips Python's clean-up, so the report is flushed first (stderr is
# block-buffered into a file before Python 3.9, as in Maya 2022's mayapy).
sys.stdout.flush()
sys.stderr.flush()
os._exit(code)

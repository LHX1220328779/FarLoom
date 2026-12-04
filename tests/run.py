#!/usr/bin/python3 -I
import sys
import os
import unittest
from pathlib import Path

root = Path(__file__).resolve().parents[1]
# Unit/UI tests must never discover a system-installed host runtime.
os.environ["FARLOOM_RUNTIME"] = str(root / "build/nonexistent-test-runtime")
sys.path.insert(0, str(root))
suite = unittest.TestLoader().discover(str(root / "tests"), pattern=sys.argv[1] if len(sys.argv) == 2 else "test_*.py")
raise SystemExit(not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful())

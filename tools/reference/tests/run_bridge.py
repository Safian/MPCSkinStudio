# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run one Studio bridge suite in isolation, rejecting empty or fully skipped suites."""
from pathlib import Path
import sys
import unittest


def main():
    directory = Path(__file__).resolve().parent
    if len(sys.argv) != 2:
        raise SystemExit("Expected the path to one Studio bridge test file")
    path = Path(sys.argv[1]).resolve()
    if path.parent != directory or not path.match("test_skin_studio*.py") or not path.is_file():
        raise SystemExit(f"Unknown Studio bridge suite: {path}")
    sys.path.insert(0, str(directory.parents[2]))
    suite = unittest.defaultTestLoader.discover(str(directory), pattern=path.name)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if not result.wasSuccessful() or not result.testsRun:
        return 1
    if len(result.skipped) == result.testsRun:
        print(f"No tests executed in {path.name}", file=sys.stderr)
        return 77
    return 0


if __name__ == "__main__":
    sys.exit(main())

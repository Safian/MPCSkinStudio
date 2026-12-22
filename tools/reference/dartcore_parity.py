#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: dartcore_parity.py WORK_DIR [--only roundtrip|new|insert|catalogue]

Compares the pure-Dart core (app, command `dart run tool/kit.dart ...`) with the Python
implementation, byte for byte: JSON round trip of every skin/*.json, a new empty skin, its revision hash, the
insertion of every base element of sdk_widgets.json one after another, and the element catalogue.
Prints the first difference and exits 1, or one summary line and exits 0. WORK_DIR must be new or empty."""
import argparse
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CORE = HERE.parents[1] / "app"
WIDGETS = HERE.parents[1] / "app" / "assets" / "sdk_widgets.json"
sys.path.insert(0, str(HERE))

import skin_document as document  # noqa: E402
import skin_json  # noqa: E402
import skin_kit  # noqa: E402


def dart(*args):
    result = subprocess.run(["dart", "run", "tool/kit.dart", *map(str, args)], cwd=CORE, capture_output=True)
    if result.returncode != 0:
        fail(f"dart run tool/kit.dart {' '.join(map(str, args))} exited {result.returncode}:\n{result.stderr.decode(errors='replace')[-1500:]}")
    return result.stdout


def fail(message):
    print(f"FAIL: {message}")
    sys.exit(1)


def first_difference(label, expected, actual):
    if expected == actual:
        return
    limit = min(len(expected), len(actual))
    at = next((i for i in range(limit) if expected[i] != actual[i]), limit)
    line = expected[:at].count(b"\n") + 1
    fail(f"{label}: differs at byte {at} (line {line}); python has {expected[max(0, at - 60):at + 60]!r}, dart has {actual[max(0, at - 60):at + 60]!r}")


def compare_folders(label, expected, actual):
    names = sorted(p.name for p in expected.iterdir())
    got = sorted(p.name for p in actual.iterdir()) if actual.is_dir() else None
    if names != got:
        fail(f"{label}: python wrote files {names}, dart wrote {got}")
    for name in names:
        first_difference(f"{label} {name}", (expected / name).read_bytes(), (actual / name).read_bytes())


def check_roundtrip():
    files = sorted((ROOT / "skin").glob("*.json"))
    for path in files:
        text = path.read_text(encoding="utf-8")
        expected = skin_json.dumps(skin_json.formatter.loads(text, preserve_numbers=True)).encode("utf-8")
        first_difference(f"roundtrip {path.name}", expected, dart("roundtrip", path))
    return f"{len(files)} files round-tripped"


def check_new(work):
    skin_kit.new_skin(work / "py-new")
    dart("new", work / "dart-new")
    compare_folders("new skin", work / "py-new", work / "dart-new")
    expected = document.revision(work / "py-new")
    actual = dart("revision", work / "dart-new").decode().strip()
    if expected != actual:
        fail(f"revision: python {expected}, dart {actual}")
    return "new skin and revision equal"


def check_insert(work):
    document.plain_parameters(True)
    if not (work / "py-new").is_dir():
        skin_kit.new_skin(work / "py-new")
    py_source = dart_source = work / "py-new"
    items = skin_kit.widgets()
    for number, item in enumerate(items):
        w, h = item["size"]
        rect = [40 + number, 40, w, h]
        py_out, dart_out = work / f"py-{number}", work / f"dart-{number}"
        document.apply_edits(py_source, py_out, document.revision(py_source), 0, 0,
                             [{"op": "insertInstance", "template": {"sdk": item["id"]}, "rect": rect}])
        dart("insert", WIDGETS, dart_source, dart_out, item["id"], *rect)
        compare_folders(f"insert #{number} {item['id']}", py_out, dart_out)
        py_source, dart_source = py_out, dart_out
    return f"{len(items)} inserts equal"


def check_catalogue():
    expected = skin_kit.catalogue()
    try:
        actual = json.loads(dart("catalogue", WIDGETS))
    except ValueError as exc:
        fail(f"catalogue: dart output is not JSON: {exc}")
    if expected != actual:
        for ge, ga in zip(expected["groups"], actual.get("groups", [])):
            if ge != ga:
                for ie, ia in zip(ge["items"], ga.get("items", [])):
                    if ie != ia:
                        fail(f"catalogue: item differs; python {json.dumps(ie)[:700]} dart {json.dumps(ia)[:700]}")
                fail(f"catalogue: group {ge['title']!r} differs in title or item count")
        fail("catalogue: group count differs")
    return "catalogue equal"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("work")
    parser.add_argument("--only", choices=["roundtrip", "new", "insert", "catalogue"])
    args = parser.parse_args()
    work = Path(args.work).resolve()  # the Dart tool runs in another folder: a relative path would point elsewhere there
    work.mkdir(parents=True, exist_ok=True)
    if any(work.iterdir()):
        fail("WORK_DIR is not empty")
    steps = {"roundtrip": check_roundtrip, "new": lambda: check_new(work), "insert": lambda: check_insert(work), "catalogue": check_catalogue}
    done = [steps[name]() for name in steps if args.only in (None, name)]
    print("OK: " + "; ".join(done))


if __name__ == "__main__":
    main()

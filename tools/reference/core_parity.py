#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: core_parity.py SKIN_OUT_DIR [--flutter-dart PATH]

Checks that the standalone Dart core and the Python tools write the same skin files. A new skin gets all base
elements, then one edit of every kind the app uses (bounds, binding, text, name, duplicate, remove, background,
Q-Link, ...) and three page edits, once through skin_document.apply_edits (Python) and once through
DartToolBridge (`dart run tool/core_check.dart`). After every step the revision hash and the bytes of TUI.json and
Q-Links.json are compared; at the end also the base-element catalogue, the component factory, the layout review,
the definition catalogue and the projection of screen 0. SKIN_OUT_DIR must not exist or be empty (it keeps both
snapshot trees). Prints the first difference and exits 1, or one summary line and exits 0."""
import argparse
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import skin_audit  # noqa: E402
import skin_document as document  # noqa: E402
import skin_kit  # noqa: E402
import skin_screens  # noqa: E402


def entry_names(folder):
    tui = json.loads((Path(folder) / "TUI.json").read_text(encoding="utf-8"))
    tab = next(t for t in tui["pageData"]["tabs"] if t["fnKeyIndex"] == 0 and t["fnKeySubIndex"] == 0)
    return [e["componentData"]["name"] for e in tab["componentDefinition"]["componentsData"]]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("--dart", default="dart", help="the dart executable (default: dart)")
    args = parser.parse_args()
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    if any(out.iterdir()):
        sys.exit("SKIN_OUT_DIR is not empty")
    document.plain_parameters(True)
    steps, revisions, folders = [], [], []

    def run(kind, tab, screen, payload):
        source = folders[-1]
        output = out / "py" / f"step-{len(folders):02d}"
        if kind == "edits":
            result = document.apply_edits(source, output, document.revision(source), tab, screen, payload)
        else:
            result = skin_screens.restructure(source, output, document.revision(source), payload, generic=False)
        steps.append({"kind": kind, "tab": tab, "screen": screen, "payload": payload})
        revisions.append(result["revision"])
        folders.append(output)

    first = out / "py" / "step-00"
    skin_kit.new_skin(first)
    folders.append(first)
    revisions.append(document.revision(first))
    steps.append({"kind": "blank", "tab": 0, "screen": 0, "payload": None})
    for item in skin_kit.widgets():
        w, h = item["size"]
        run("edits", 0, 0, [{"op": "insertInstance", "template": {"sdk": item["id"]}, "rect": [40, 40, w, h]}])
    base = len(skin_kit.widgets())

    def at(name):
        return entry_names(folders[-1]).index(name)

    run("edits", 0, 0, [{"op": "setBounds", "index": at("Knob"), "rect": [100, 120, 150, 160]}])
    run("edits", 0, 0, [{"op": "setBinding", "index": at("Knob"), "alias": "Data", "parameter": 300}])
    run("edits", 0, 0, [{"op": "setLabelText", "index": at("Text"), "text": 'Caf\u00e9 "one" \\ end'}])
    run("edits", 0, 0, [{"op": "setLabelColourValue", "index": at("Text"), "colour": "FF00AA55"}])
    run("edits", 0, 0, [{"op": "setLabelFont", "index": at("Text"), "name": "Roboto", "style": "Bold", "height": 31}])
    run("edits", 0, 0, [{"op": "renameInstance", "index": at("Parameter name"), "name": "Renamed label"}])
    run("edits", 0, 0, [{"op": "setElementColour", "index": at("Rectangle  picture"), "colour": "80ABCDEF"}])
    run("edits", 0, 0, [{"op": "setGates", "index": at("Knob"), "gates": ["IndexedEnabling/1/3/Local/3/mode"]}])
    run("edits", 0, 0, [{"op": "duplicateInstance", "index": at("Slider"), "rect": [300, 40, 278, 107]}])
    run("edits", 0, 0, [{"op": "reorderInstance", "index": at("Knob"), "target": 2}])
    run("edits", 0, 0, [{"op": "removeInstance", "index": at("Lamp")}])
    run("edits", 0, 0, [{"op": "setBackgroundColour", "colour": "FF112233"}])
    run("edits", 0, 0, [{"op": "setQLink", "slot": 3, "parameter": 300}])
    run("edits", 0, 0, [{"op": "setQLinkDirection", "direction": "Column"}])
    run("restructure", 0, 0, {"op": "renameScreen", "tab": 0, "screen": 0, "name": "Main"})
    run("restructure", 0, 0, {"op": "moveScreen", "tab": 1, "screen": 1, "targetTab": 0, "targetScreen": 0})
    run("restructure", 0, 0, {"op": "removeScreen", "tab": 1, "screen": 0})

    last = folders[-1]
    expected = {
        "kit": skin_kit.catalogue(),
        "factory": document.instance_factory(last),
        "audit": skin_audit.audit(last, document.revision(last), 0, 0),
        "definitions": document.definition_catalogue(last),
        "projection": strip(document.project(last, 0, 0)),
        "parameters": document.resolve_parameters({"indices": [0, 300, 4095]}),
    }
    plan_file = out / "plan.json"
    plan_file.write_text(json.dumps({"steps": steps, "revisions": revisions, "dir": str(out / "dart"), "last": str(last),
                                     "final": str(out / "dart" / f"step-{len(folders) - 1:02d}")}), encoding="utf-8")
    app = HERE.parents[1] / "app"
    done = subprocess.run([args.dart, "run", "tool/core_check.dart", str(plan_file), str(out / "dart")], cwd=app,
                          capture_output=True, text=True)
    if done.returncode:
        sys.exit("core_check.dart failed:\n" + (done.stdout + done.stderr)[-4000:])
    got = json.loads((out / "dart" / "results.json").read_text(encoding="utf-8"))
    for number, (revision, folder) in enumerate(zip(revisions, folders)):
        other = out / "dart" / f"step-{number:02d}"
        label = f"step {number} ({steps[number]['kind']} {json.dumps(steps[number]['payload'])[:90]})"
        if got["revisions"][number] != revision:
            sys.exit(f"{label}: revision differs: python {revision}, dart {got['revisions'][number]}")
        if document.revision(other) != revision:
            sys.exit(f"{label}: the Dart files hash to {document.revision(other)} under the Python revision scheme, expected {revision}")
        for name in ("TUI.json", "Q-Links.json"):
            a, b = (folder / name).read_bytes(), (other / name).read_bytes()
            if a != b:
                at_byte = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
                sys.exit(f"{label}: {name} differs at byte {at_byte}: python ...{a[max(0, at_byte - 60):at_byte + 60]!r} dart ...{b[max(0, at_byte - 60):at_byte + 60]!r}")
    for key, value in expected.items():
        other = got[key]
        if key == "projection":
            other = strip(other)
        if key in ("factory", "audit", "definitions"):
            value, other = {**value}, {**other}
        if json.loads(json.dumps(value)) != other:
            sys.exit(f"{key} differs:\n python {json.dumps(value, sort_keys=True)[:1500]}\n dart   {json.dumps(other, sort_keys=True)[:1500]}")
    print(f"core parity: {len(folders)} steps, {base} base elements: revisions and TUI.json/Q-Links.json bytes identical; catalogue, factory, audit, definitions, projection, parameters equal")


def strip(projection):
    """The parts of a projection that depend on where the files are or on a plugin's palette."""
    result = {k: v for k, v in projection.items() if k not in ("assetRoot", "palette", "fixtureRegions")}
    return json.loads(json.dumps(result))


if __name__ == "__main__":
    main()

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Document palette input; does not rewrite generated native artwork."""
import copy
import json
from pathlib import Path
import re
from collections import defaultdict

from components import style

PACKAGE_ORIGIN = "studio-package.json"


def path_for(root):
    root = Path(root)
    return (root / "resources" if (root / "layout.json").is_file() else root) / "colors.json"


def reference():
    # The canonical loader resolves opacity, role names and theme metadata.
    return copy.deepcopy(style.color_document())


def presets():
    data = json.loads((style.DIRECTORY / "colors.json").read_text(encoding="utf-8"))
    return ["reference", *data.get("variants", {})]


def preset(name):
    if name not in presets():
        raise ValueError("Unknown palette preset")
    previous = style.color_variant()
    try:
        style.set_color_variant(None if name == "reference" else name)
        return reference()
    finally:
        style.set_color_variant(previous)


def validate(document):
    if not isinstance(document, dict) or type(document.get("version")) is not int or document["version"] != 1:
        raise ValueError("Expected a version 1 colour document")
    colors = document.get("colors")
    if not isinstance(colors, dict) or not reference()["colors"].keys() <= colors.keys():
        raise ValueError("Palette omits canonical colour roles")
    if any(not isinstance(v, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", v) for v in colors.values()):
        raise ValueError("Palette roles require #RRGGBB")
    # Theme metadata and opacity are read-only in the editor. Preserve imported
    # extensions; do not treat unvalidated extra metadata as install approval.
    return document


def load(root):
    path = path_for(root)
    if path.is_symlink():
        raise ValueError("Unsafe palette path")
    if path.is_file():
        return validate(json.loads(path.read_text(encoding="utf-8")))
    return reference()


def info(root):
    current = load(root)
    base = preset("reference")["colors"]
    baseline = base
    origin = path_for(root).with_name(PACKAGE_ORIGIN)
    if origin.is_file() and not origin.is_symlink():
        candidate = json.loads(origin.read_text(encoding="utf-8")).get("baselineColors")
        if isinstance(candidate, dict) and all(isinstance(v, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", v) for v in candidate.values()):
            baseline = candidate
    groups = defaultdict(set)
    for role, original in baseline.items():
        if role in current["colors"]:
            groups[original.lower()[1:]].add(current["colors"][role].lower()[1:])
    mapping = {old: next(iter(values)) for old, values in groups.items()
               if len(values) == 1 and next(iter(values)) != old}
    ambiguous = [old for old, values in groups.items() if len(values) > 1]
    return {"roles": current["colors"], "reference": base, "presets": presets(),
            "mapping": mapping, "ambiguous": sorted(ambiguous),
            "authored": path_for(root).is_file(), "fidelity": "draft-colours-only"}


def apply(root, edits):
    """Apply palette operations once per snapshot, preserving non-color metadata."""
    document = load(root)
    previous = copy.deepcopy(document)
    for edit in edits:
        op = edit["op"]
        if op == "setPaletteRole":
            role, value = edit["role"], edit["value"]
            if role not in document["colors"] or not isinstance(value, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
                raise ValueError("Unknown role or invalid #RRGGBB")
            document["colors"][role] = value.lower()
        elif op == "setPalettePreset":
            # Explicit preset replaces known roles, preserving imported extensions.
            document["colors"].update(preset(edit["preset"])["colors"])
        elif op == "importPalette":
            incoming = validate(json.loads(Path(edit["path"]).read_text(encoding="utf-8")))
            # Import only role values; the document keeps canonical metadata and
            # existing extensions rather than trusting unrelated theme metadata.
            document["colors"].update(incoming["colors"])
        else:
            raise ValueError("Unsupported palette operation")
    validate(document)
    if document != previous:
        path_for(root).write_text(json.dumps(document, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def export(root, output):
    document = load(root)
    with Path(output).open("x", encoding="utf-8") as file:
        json.dump(document, file, ensure_ascii=False, indent=2)
        file.write("\n")

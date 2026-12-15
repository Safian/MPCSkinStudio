# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Adapter over the existing MPC lossless formatter; objects remain ordered pairs."""
import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("skin_format", ROOT / "scripts/skin-format.py")
formatter = importlib.util.module_from_spec(spec)
spec.loader.exec_module(formatter)
Obj = formatter.Obj


def get(obj, key):
    if not isinstance(obj, Obj):
        raise ValueError(f"Expected object for {key}")
    for k, value in obj:
        if k == key:
            return value
    raise ValueError(f"Missing key {key}")


def pop(obj, key):
    value = get(obj, key)
    obj[:] = [(k, v) for k, v in obj if k != key]
    return value


def has(obj, key):
    return isinstance(obj, Obj) and any(k == key for k, _ in obj)


def put(obj, key, value, *, before=None):
    if has(obj, key):
        raise ValueError(f"Duplicate key {key}")
    index = next((i for i, (k, _) in enumerate(obj) if k == before), len(obj))
    obj.insert(index, (key, value))


def from_plain(value):
    if isinstance(value, Obj):
        return value
    if isinstance(value, dict):
        return Obj((k, from_plain(v)) for k, v in value.items())
    if isinstance(value, list):
        return [from_plain(v) for v in value]
    return value


def loads(text):
    value = formatter.loads(text, preserve_numbers=True)
    # Reuse the validator's single policy for allowed duplicate members.
    if str(ROOT / "scripts") not in sys.path:
        sys.path.insert(0, str(ROOT / "scripts"))
    import validate_synthyboy_skin as validator

    def pairs(node):
        if isinstance(node, Obj):
            return validator._Pairs((k, pairs(v)) for k, v in node)
        if isinstance(node, list):
            return [pairs(v) for v in node]
        return node

    findings = validator.Findings()
    validator.dedupe(pairs(value), [], findings)
    if findings.errors:
        raise ValueError(str(findings.errors[0]))
    return value


def dumps(value):
    out = []
    formatter.dump(from_plain(value), 0, out)
    return "".join(out) + "\n"


def read(path):
    path = Path(path)
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Missing or unsafe file: {path}")
    return loads(path.read_text(encoding="utf-8"))


def write(path, value):
    Path(path).write_text(dumps(value), encoding="utf-8")

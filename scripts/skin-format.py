#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rewrite every skin/*.json (TUI.json, the skin/defs_<family>.json definition files, Q-Links.json) with one JSON element per line (lossless: only whitespace changes, duplicate keys and key order are kept).

Why: with one element per line git merges edits of different screens (tabs) without conflicts. Run it after every hand edit of the skin:
    python3 scripts/skin-format.py [path ...]        # default: every skin/*.json
"""
import json
import json.decoder
import json.scanner
import sys
from pathlib import Path


class Obj(list):
    """A JSON object as a list of (key, value) pairs: keeps duplicate keys and order."""


class RawInt(int):
    def __new__(cls, token):
        value = super().__new__(cls, token)
        value.raw = token
        return value


class RawFloat(float):
    def __new__(cls, token):
        value = super().__new__(cls, token)
        value.raw = token
        return value


class Raw(str):
    """A JSON string that remembers its source token (quotes and escapes as read: `\\u2713`, `\\/`, a raw UTF-8 character), so a rewrite writes it back verbatim."""
    raw = ""


_SCANSTRING = json.decoder.scanstring


def _parse_string(text, end, strict=True):
    value, new_end = _SCANSTRING(text, end, strict)
    result = Raw(value)
    result.raw = '"' + text[end:new_end]
    return result, new_end


def loads(text, *, preserve_numbers=False):
    """json.loads into Obj / list / Raw strings / numbers (objects as ordered pair lists, strings keeping their token)."""
    def invalid_constant(token):
        raise ValueError(f"Invalid JSON constant: {token}")

    decoder = json.JSONDecoder(
        object_pairs_hook=lambda pairs: Obj(tuple(pair) for pair in pairs),
        parse_int=RawInt if preserve_numbers else int,
        parse_float=RawFloat if preserve_numbers else float,
        parse_constant=invalid_constant,
    )
    decoder.parse_string = _parse_string
    decoder.scan_once = json.scanner.py_make_scanner(decoder)
    # object keys are read by json.decoder.scanstring itself, not by decoder.parse_string: swap it for the duration of the parse
    saved, json.decoder.scanstring = json.decoder.scanstring, lambda text, end, strict=True: _parse_string(text, end, strict)
    try:
        return decoder.decode(text)
    finally:
        json.decoder.scanstring = saved


def _string(value):
    return value.raw if isinstance(value, (Raw, RawInt, RawFloat)) else json.dumps(value, ensure_ascii=False, allow_nan=False)


def dump(o, ind, out):
    pad = ' ' * ind
    if isinstance(o, Obj):
        if not o:
            out.append('{}')
            return
        out.append('{\n')
        for i, (k, v) in enumerate(o):
            out.append(pad + ' ' + _string(k) + ': ')
            dump(v, ind + 1, out)
            out.append(',\n' if i < len(o) - 1 else '\n')
        out.append(pad + '}')
    elif isinstance(o, list):
        if not o:
            out.append('[]')
            return
        out.append('[\n')
        for i, v in enumerate(o):
            out.append(pad + ' ')
            dump(v, ind + 1, out)
            out.append(',\n' if i < len(o) - 1 else '\n')
        out.append(pad + ']')
    else:
        out.append(_string(o))


def strip(text):
    res, in_string, escaped = [], False, False
    for ch in text:
        if in_string:
            res.append(ch)
            if escaped:
                escaped = False
            elif ch == '\\':
                escaped = True
            elif ch == '"':
                in_string = False
        elif ch == '"':
            in_string = True
            res.append(ch)
        elif ch not in ' \n\t\r':
            res.append(ch)
    return ''.join(res)


def format_file(path):
    raw = path.read_text(encoding='utf-8')
    data = loads(raw, preserve_numbers=True)
    out = []
    dump(data, 0, out)
    text = ''.join(out) + '\n'
    if strip(raw) != strip(text):
        raise SystemExit(f'skin-format: {path}: not lossless, nothing written')
    if text != raw:
        path.write_text(text, encoding='utf-8')
        print('skin-format: rewritten', path)


def main():
    if any(a in ('-h', '--help') for a in sys.argv[1:]):
        print(__doc__)
        return
    paths = [Path(a) for a in sys.argv[1:]] or sorted((Path(__file__).resolve().parent.parent / 'skin').glob('*.json'))
    for path in paths:
        format_file(path)


if __name__ == '__main__':
    main()

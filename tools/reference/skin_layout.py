#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Lossless native MPC layout split/compile, independent of GPU and skin installer."""
import argparse
import re
import shutil
import tempfile
from pathlib import Path
from skin_json import Obj, get, pop, has, put, read, write

TAB = re.compile(r"tab[^/]*")
SCREEN = re.compile(r"screen[^/]*\.json")
NATIVE = ("TUI.json", "Q-Links.json")
COMMON = ("tui-common.json", "qlinks-common.json")

def copy_resources(src, dst, excluded=()):
    for p in sorted(src.rglob("*")):
        if p.is_symlink(): raise ValueError(f"symlink not supported: {p}")
        rel=p.relative_to(src)
        if rel.parts[0] in excluded: continue
        if p.is_dir(): (dst/rel).mkdir(parents=True,exist_ok=True)
        elif p.is_file():
            if p.suffix.lower() not in (".json",".png",".jpg",".jpeg",".bmp",".gif",".ttf",".otf",".svg",".webp"):
                raise ValueError(f"unexpected skin resource: {p}")
            target=dst/rel;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,target)
        else: raise ValueError(f"unsupported resource: {p}")

def publish(output, fn, source):
    output=Path(output).absolute()
    if Path(source).resolve() in (output.resolve(), *output.resolve().parents): raise ValueError("output must be outside source")
    if output.exists() or output.is_symlink(): raise ValueError("output already exists; use a new directory")
    output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".skin-layout-",dir=output.parent) as d:
        stage=Path(d)/"result";stage.mkdir()
        fn(stage)
        stage.rename(output)

def check_complete(tui, qlinks):
    page = get(tui, "pageData")
    if get(get(page, "info"), "type") != "CompleteDescription" or get(get(qlinks, "info"), "type") != "CompleteDescription":
        raise ValueError("Modular conversion requires CompleteDescription")
    return page, get(qlinks, "Screen Mode Q-Links")


def split(source, output):
    source = Path(source)
    if source.is_symlink():
        raise ValueError("Symlink source")
    tui, q = read(source / NATIVE[0]), read(source / NATIVE[1])
    page, qmap = check_complete(tui, q)
    tabs, maps = pop(page, "tabs"), pop(qmap, "map")
    mapping = {}
    for row in maps:
        key = (get(row, "Tab") - 1, get(row, "SubTab") - 1)
        if key in mapping:
            raise ValueError(f"Duplicate Q-Link mapping: {key}")
        mapping[key] = row
    seen = set()

    def generate(stage):
        write(stage / "layout.json", {"formatVersion": 1, "format": "modular"})
        write(stage / COMMON[0], tui)
        write(stage / COMMON[1], q)
        resources = stage / "resources"
        resources.mkdir()
        copy_resources(source, resources, NATIVE)
        for screen in tabs:
            ti, si = pop(screen, "fnKeyIndex"), pop(screen, "fnKeySubIndex")
            key = (ti, si)
            if not all(isinstance(i, int) and not isinstance(i, bool) for i in key) or min(key) < 0 or max(key) > 98 or key in seen:
                raise ValueError(f"Invalid/duplicate native position: {key}")
            seen.add(key)
            if key not in mapping:
                raise ValueError(f"Missing Q-Link row: {key}")
            row = mapping[key]
            pop(row, "Tab")
            pop(row, "SubTab")
            folder = stage / f"tab{ti+1:02d}"
            folder.mkdir(exist_ok=True)
            write(folder / f"screen{si+1:02d}.json", {"tui": screen, "qlinks": row})
        if set(mapping) != seen or not seen:
            raise ValueError("Unmatched Q-Link rows or empty layout")
    publish(output, generate, source)


def screen_paths(source):
    """Canonical lexical screen enumeration for compile and inspect."""
    ti = 0
    for folder in sorted(Path(source).iterdir()):
        if not TAB.fullmatch(folder.name):
            continue
        if folder.is_symlink():
            raise ValueError("Symlink tab")
        if not folder.is_dir():
            continue
        files = sorted(p for p in folder.iterdir() if SCREEN.fullmatch(p.name))
        if not files:
            continue
        for si, path in enumerate(files):
            yield ti, si, path
        ti += 1


def compile_layout(source, output, mode="auto"):
    source = Path(source)
    if source.is_symlink():
        raise ValueError("Symlink source")
    native = all((source / n).is_file() for n in NATIVE)
    modular = (source / "layout.json").is_file()
    if mode == "auto":
        if native == modular:
            raise ValueError("Ambiguous or absent layout; specify format")
        mode = "native" if native else "modular"
    if mode == "native":
        if not native:
            raise ValueError("Missing native TUI/Q-Links")
        excluded = (*COMMON, "layout.json", "resources", *(p.name for p in source.iterdir() if p.is_dir() and TAB.fullmatch(p.name))) if modular else ()
        publish(output, lambda stage: copy_resources(source, stage, excluded), source)
        return
    if mode != "modular" or not modular or dict(read(source / "layout.json")) != {"formatVersion": 1, "format": "modular"}:
        raise ValueError("Unsupported layout format")
    tui, q = read(source / COMMON[0]), read(source / COMMON[1])
    page, qmap = check_complete(tui, q)
    if has(page, "tabs") or has(qmap, "map"):
        raise ValueError("Common files must not duplicate screen definitions")
    tabs, maps = [], []
    for ti, si, p in screen_paths(source):
        item = read(p)
        if not isinstance(item, Obj) or {k for k, _ in item} != {"tui", "qlinks"}:
            raise ValueError(f"Invalid screen keys: {p}")
        t, row = get(item, "tui"), get(item, "qlinks")
        if any(has(t, k) for k in ("fnKeyIndex", "fnKeySubIndex")) or any(has(row, k) for k in ("Tab", "SubTab")):
            raise ValueError(f"Screen position is derived from filename: {p}")
        if not isinstance(get(t, "tabName"), str) or not get(t, "tabName"):
            raise ValueError(f"Missing screen name: {p}")
        put(t, "fnKeyIndex", ti, before="componentDefinition")
        put(t, "fnKeySubIndex", si, before="componentDefinition")
        put(row, "Tab", ti + 1, before=row[0][0] if row else None)
        put(row, "SubTab", si + 1, before=row[1][0] if len(row) > 1 else None)
        tabs.append(t)
        maps.append(row)
    if not tabs:
        raise ValueError("No screens")
    put(page, "tabs", tabs)
    put(qmap, "map", maps)

    def generate(stage):
        resources = source / "resources"
        if resources.is_symlink() or not resources.is_dir():
            raise ValueError("Missing resources")
        copy_resources(resources, stage, NATIVE)
        write(stage / NATIVE[0], tui)
        write(stage / NATIVE[1], q)
    publish(output, generate, source)


def main():
    p=argparse.ArgumentParser(description=__doc__);s=p.add_subparsers(dest="command",required=True)
    for name in ("split","compile"):
        a=s.add_parser(name);a.add_argument("source");a.add_argument("output")
        if name=="compile":a.add_argument("--format",choices=("auto","native","modular"),default="auto")
    a=p.parse_args()
    if a.command=="split":split(a.source,a.output)
    else:compile_layout(a.source,a.output,a.format)
if __name__=="__main__":main()

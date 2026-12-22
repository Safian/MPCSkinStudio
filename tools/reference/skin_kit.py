# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The MPC kit: the MPC's own widgets (SDK docs/ui-reference.md section 6, data in sdk_widgets.json) and a new skin
written from scratch. Nothing here reads a plugin's skin: no shared definitions, no pictures, no palette."""
import copy
import json
import re
from pathlib import Path

from skin_json import from_plain, write
from skin_layout import NATIVE

_FILE = Path(__file__).resolve().parents[2] / "app" / "assets" / "sdk_widgets.json"


def widgets():
    """The SDK widget list with the shared text style filled in."""
    doc = json.loads(_FILE.read_text(encoding="utf-8"))
    style = doc["textStyle"]
    result = []
    for item in doc["widgets"]:
        item = copy.deepcopy(item)
        item["data"] = {k: copy.deepcopy(style) if v == "$textStyle" else v for k, v in item["data"].items()}
        result.append(item)
    return result


def _aliases(item):
    """Local handle names of a widget that the entry's remapping binds to a host parameter."""
    if item.get("unbound"):
        return []
    keys = item.get("handles") or ["handleName"]
    seen = []
    for key in keys:
        alias = item["data"].get(key)
        if isinstance(alias, str) and alias != "Invalid" and alias not in seen:
            seen.append(alias)
    return seen


def sdk_entries(widget_id, rect, used, name=None):
    """New page entries for an SDK widget at `rect` (x, y, w, h). A radio group yields one button per choice, side by side."""
    item = next((w for w in widgets() if w["id"] == widget_id), None)
    if item is None:
        raise ValueError("Unknown base element")
    if not isinstance(rect, list) or len(rect) != 4 or any(type(v) is not int for v in rect) or min(rect[2:]) <= 0:
        raise ValueError("Expected integer x/y/width/height with positive size")
    base = name if isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9 ]{1,32}", name) else re.sub(r"[^A-Za-z0-9 ]", "", item["title"])
    used = set(used)
    count = item.get("radio", 1)
    entries = []
    for step in range(count):
        candidate, number = base, 1
        while candidate in used:
            number += 1
            candidate = f"{base} {number}"
        used.add(candidate)
        data = copy.deepcopy(item["data"])
        if count > 1:
            data["buttonId"] = step
        x = rect[0] + step * (rect[2] + 8)
        entries.append(from_plain({
            "version": 2,
            "componentData": {"version": 1, "name": candidate, "type": item["type"], "data": data},
            "handle remapping": {"version": 1, "map": [{"key": alias, "value": "Parameter 0"} for alias in _aliases(item)]},
            "bounds": {"version": 2, "additionalInvalidatingHandles": [], "acceptsHWFocus": item.get("focus", "No"), "showWhenDataModelInvalid": "Show",
                       "whenVisible": item.get("whenVisible", "Always"), "boundsType": "Absolute",
                       "bounds": f"{x} {rect[1]} {rect[2]} {rect[3]}"},
        }))
    return entries


def catalogue():
    """What the UI tab offers: the MPC's own widgets by group. Each item carries `template` for insertInstance and the node its thumbnail is drawn from."""
    groups = {}
    for item in widgets():
        w, h = item["size"]
        groups.setdefault(item["group"], []).append({
            "id": f"sdk:{item['id']}", "title": item["title"], "note": item["note"], "status": item["status"], "section": item["section"],
            "type": item["type"], "size": [w, h], "radio": item.get("radio", 1), "template": {"sdk": item["id"]},
            "nodes": [{"type": item["type"], "rect": [0, 0, w, h], "data": item["data"], "preview": "native-primitive", "handle": None}]})
    return {"groups": [{"title": title, "items": items} for title, items in groups.items()]}


def new_skin(output, layout=(1, 2)):
    """Write an empty skin: `layout[i]` screens on tab i, named Screen 1..n. Two files (SDK ui-reference 3 and 8.1), no shared
    definitions, no imports, no replacement strings, no pictures, every Q-Link unassigned (-1)."""
    root = Path(output)
    if root.exists():
        raise ValueError("output already exists; use a new directory")
    background = {"version": 1, "colour": "00000000", "image": ""}
    qlinks = {f"Q-Link {n}": -1 for n in range(1, 17)}
    tabs, rows, number = [], [], 0
    for tab, count in enumerate(layout):
        for sub in range(count):
            number += 1
            tabs.append({"version": 1, "tabName": f"Screen {number}", "fnKeyIndex": tab, "fnKeySubIndex": sub,
                         "componentDefinition": {"version": 2, "actions": [],
                                                 "backgroundData": {"version": 1, "focussed": dict(background), "unfocussed": dict(background)},
                                                 "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": []},
                         "qlinkBoundsData": []})
            rows.append({"Tab": tab + 1, "SubTab": sub + 1, "Bank Direction": "Row", "Q-Links": dict(qlinks)})
    info = {"version": 1, "type": "CompleteDescription"}
    root.mkdir(parents=True)
    write(root / NATIVE[0], from_plain({"pageData": {
        "version": 1,
        "componentDefinitions": {"version": 2, "importFiles": [], "localComponentDefinitions": []},
        "replacementStrings": [], "info": info, "tabs": tabs}}))
    write(root / NATIVE[1], from_plain({"version": 4, "info": info, "Screen Mode Q-Links": {"version": 4, "map": rows},
                                        "Program Mode Q-Links": dict(qlinks)}))
    return {"output": str(root), "screens": number}

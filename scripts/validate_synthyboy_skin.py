#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the native skin that the MPC looks up for the SynthyBoy instrument."""
import argparse
import json
import math
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

from PIL import Image

try:
    from jsonschema import Draft7Validator
except ImportError:  # a missing validator must fail the install, never skip the check
    sys.exit("jsonschema is required (pip install jsonschema); the skin schema check cannot be skipped")

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))   # components/native/host_params (the header probe) when the validator runs as a script
TUI_SCHEMA = ROOT / "schemas/skin-tui.schema.json"
QLINKS_SCHEMA = ROOT / "schemas/skin-qlinks.schema.json"
SDK_MAX_TABS = 32  # SDK docs/ui-reference.md 3.5 "Limits: at most 32 tabs in total and at most 8 sub-tabs per function key"; the proven skin (git 1fd0d592) runs 37 tabs on both devices
PROVEN_MAX_TABS = 37  # the 37 tabs of skin/TUI.json run on the Key 61 and the XL (docs/MPC.md "Package layout", docs/dsp-knowledge/skin-host-behaviour.md); more is a warning until proven
# Largest values the proven skin uses; the SDK gives no upper limit, so anything above is a warning.
PROVEN_BUTTON_MAX = {"buttonId": 98, "numButtonsInGroup": 99}
IMAGE_KEYS = {"image", "onImage", "offImage", "filmStrip", "foregroundImage", "backgroundImage", "thumbImage", "revealedImage", "inactiveImage", "peakImage", "rmsImage"}
# One identifying control per physical tab. The shared OSC surface serves five tabs.
SKIN_PARAM_MAX = 4096  # docs/dsp-knowledge/skin-host-behaviour.md: host skin binds only Parameter N < 4096
# Picture size limits found by the Open MPC community (no SDK statement; docs/dsp-knowledge/skin-host-behaviour.md "Picture and filmstrip size"):
# no picture taller or wider than 16384 px (Open MPC docs/PORTING.md section 3, NOTES.md "Knob filmstrips over 16384 px drift as they turn"); a knob strip of 16128 px works, one of 21760 px drifts;
# a slider or meter strip over 12288 px is drawn wrongly (NOTES.md "reported by other forks", open-mpc-org plugin-manager DESIGN.md "Safety").
LABEL_KEY_ORDER = ("version", "textStyle", "type", "handleName", "text")   # SDK ui-reference 6.3 "Key order"
PICTURE_MAX_PX = 16384
KNOB_STRIP_PROVEN_PX = 16128
OTHER_STRIP_MAX_PX = 12288
SURFACES = {
    "Play": "playOscHeaderSelectorRoutedW288", "Macros": "macroCard", "Osc A": "oscNativeSurface",
    "Osc B": "oscNativeSurface", "Osc C": "oscNativeSurface", "Osc D": "oscNativeSurface",
    "Noise": "oscNoiseSurface", **dict.fromkeys(("Env 1", "Env 2", "Env 3", "Env 4", "Env 5", "Env 6"), "envNativeFullFields"), **{f"LFO {i}": "lfoNativeFullEditor" for i in range(1, 11)},
    **{f"RND {i}": "rndNativeControls" for i in range(1, 5)},
    "FX": "fxNativeEditorSurface", "Mix": "mixerStripSourceFrame", "Filter 1": "filterNativeEditorSurface", "Filter 2": "filterNativeEditorSurface", "Note": "filterNativeCurveSurface", "Velo": "filterNativeCurveSurface",
    "Mod": "modNativeRowNormal", "Master": "masterNativeOutputMeters", "Tuning": "masterNativeBlock_scale", "Voice": "voiceNativeStepLevel",
}
_TYPES = json.loads(TUI_SCHEMA.read_text(encoding="utf-8"))
BUILTINS = set(_TYPES["x-proven-component-types"]) | set(_TYPES["x-unproven-component-types"])   # every component type of the SDK (the one list is the schema)
SDK_TEMPLATES = {"knobUni", "knobBi", "knob overlay", "menu overlay", "toggle", "faderUni", "faderBi",
                 "radio3", "radio4", "sliderWithFocus", "sliderWithFocusMenu"}


# Repeating screens: the items shared by every tab of a family live in '<family>Screen' definitions (skin/defs_<family>.json), one per run of shared
# items between the per-tab items (<family>Screen, <family>ScreenTop, ...). Every tab of the family holds those instances, in that order (z-order).
SCREEN_FAMILIES = {
    ("oscScreen", "oscScreenTop"): ["Osc A", "Osc B", "Osc C", "Osc D"],
    ("oscNoiseScreen",): ["Noise"],
    ("envScreen", "envScreenTop"): [f"Env {i}" for i in range(1, 7)],
    ("lfoScreen", "lfoScreenTop", "lfoScreenTop2", "lfoScreenTop3"): [f"LFO {i}" for i in range(1, 11)],
    ("lfoScreen", "rndNativeControls", "rndScreenTop3"): [f"RND {i}" for i in range(1, 5)],
    ("filterScreen", "filterScreenTop"): ["Filter 1", "Filter 2"],
}
# Headers use the stricter rule even for one focusable child.
HEADER_FORMS = (
    "oscHeaderAbc", "oscHeaderNoise", "oscHeaderNoiseSample",
    "envHeader", "lfoHeader", "rndHeader", "curveHeader", "modHeader",
    "tuningHeader", "voiceHeader", "masterHeader", "macroHeader",
    "fxHeader", "filterHeader",
)
# Established composite touch surfaces. See docs/dsp-knowledge/skin-host-behaviour.md.
COMPOSITE_TOUCH_SURFACES = {
    "voiceStepButtons", "voiceStepValueButtons", "native keyboard overlay",
    "compactNativeSmoothWithIndicator56", "compactNativeSmoothReadout56", "macroCard",
    "oscPanelUnison", "oscPhasePair_286", "oscPanelPair_286", "oscPanelPair_324", "oscNoisePair_324",
    "oscPanelTriple_302", "oscPanelWarp_302", "oscPanelWarp_302_one", "oscWarpDials_two",
    "oscWaveViewButtons", "oscWaveViewHit",
}


def walk(value):
    yield value
    if isinstance(value, dict):
        for child in value.values():
            yield from walk(child)
    elif isinstance(value, list):
        for child in value:
            yield from walk(child)


def read_imports(tui_path, loader=lambda text: json.loads(text), fail=None, sources=None, *, require_listed_definitions=True):
    """TUI.json with its importFiles merged in: the host's own importFiles split (docs/MPC.md, skin section). Returns the document whose
    componentDefinitions.localComponentDefinitions is the union (TUI.json's own definitions first, then every import file in the listed
    order) and whose importFiles is empty, so every other check sees one merged view. `fail(path, message)` reports a problem; default raises."""
    tui_path = Path(tui_path)

    def raise_error(path, message):
        raise ValueError(f"{path}: {message}")

    fail = fail or raise_error
    doc = loader(tui_path.read_text(encoding="utf-8"))
    try:
        definitions = doc["pageData"]["componentDefinitions"]
        names = definitions["importFiles"]
        merged = list(definitions["localComponentDefinitions"])
    except (KeyError, TypeError):  # a shape error: the schema check reports it
        return doc
    if sources is not None:
        for item in merged:
            if isinstance(item, dict) and isinstance(item.get("key"), str):
                sources[item["key"]] = tui_path.name
    if not isinstance(names, list) or not all(isinstance(n, str) for n in names):
        return doc
    for name in names:
        path = tui_path.parent / name
        if not name or any(separator in name for separator in ("/", "\\", ":")) or name in (".", "..", tui_path.name, "Q-Links.json"):
            fail("$.pageData.componentDefinitions.importFiles", f"import file '{name}' must be a flat file name at the skin root")
            continue
        if path.is_symlink():
            fail("$.pageData.componentDefinitions.importFiles", f"import file '{name}' must be a regular file, not a symbolic link")
            continue
        if not path.is_file():
            fail("$.pageData.componentDefinitions.importFiles", f"import file '{name}' is missing (the host would silently drop its definitions)")
            continue
        imported = loader(path.read_text(encoding="utf-8"))
        try:
            wrapped = imported["componentDefinitions"]
            ok = (list(imported) == ["componentDefinitions"] and wrapped["version"] == 2 and wrapped["importFiles"] == []
                  and isinstance(wrapped["localComponentDefinitions"], list))
        except (KeyError, TypeError):
            ok = False
        if not ok:
            fail(name, 'import file must have the wrapped shape {"componentDefinitions": {"version": 2, "importFiles": [], "localComponentDefinitions": [...]}}')
            continue
        if sources is not None:
            for item in wrapped["localComponentDefinitions"]:
                if isinstance(item, dict) and isinstance(item.get("key"), str):
                    sources[item["key"]] = name
        merged += wrapped["localComponentDefinitions"]
    if require_listed_definitions:
        for stray in sorted(tui_path.parent.glob("defs_*.json")):
            if stray.name not in names:
                fail(stray.name, "skin definitions file is not listed in TUI.json importFiles (the host would ignore it)")
    definitions["localComponentDefinitions"] = merged
    definitions["importFiles"] = []
    return doc


def check_handle_list_shape(page):
    """additionalInvalidatingHandles must be a flat list of strings and requires version == 2: a nested list or version != 2 made the host drop the whole TUI (blank page, Key 61)."""
    for node in walk(page):
        if isinstance(node, dict) and "additionalInvalidatingHandles" in node:
            handles = node["additionalInvalidatingHandles"]
            if not isinstance(handles, list) or not all(isinstance(h, str) for h in handles):
                raise ValueError("additionalInvalidatingHandles must be a flat list of strings: %r" % (handles,))
            if node.get("version") != 2:
                raise ValueError("additionalInvalidatingHandles requires version == 2 (got %r)" % (node.get("version"),))


def plugin_param_count():
    """The number of parameters on the host list (`hostmap::hostParamCount()`: the lines of shell-mpc/host_list.inc), through the header probe of components/native/host_params."""
    from components.native.host_params import host_params
    return host_params._values(("hostmap::hostParamCount ()",))["hostmap::hostParamCount ()"]


def check_parameter_handles(page):
    count = plugin_param_count()
    used = {int(m[1]) for value in walk(page) if isinstance(value, str) for m in re.finditer(r"\bParameter (\d+)\b", value)}
    bad_skin = sorted(n for n in used if n >= SKIN_PARAM_MAX)
    if bad_skin:
        raise ValueError(f"'Parameter N' handles at or above the host skin limit {SKIN_PARAM_MAX}: {bad_skin[:20]}")
    bad = sorted(n for n in used if n >= count)
    if bad:
        raise ValueError(f"'Parameter N' handles at or above the plugin parameter count {count}: {bad[:20]}")


def check_qlink_handles(qlinks):
    """Every Q-Link of skin/Q-Links.json binds a host index that is on the host list (below the plugin parameter count)."""
    count = plugin_param_count()
    groups = [row["Q-Links"] for row in qlinks["Screen Mode Q-Links"]["map"]] + [qlinks["Program Mode Q-Links"]]
    for group in groups:
        for index in group.values():
            if not isinstance(index, int) or not 0 <= index < count:
                raise ValueError(f"Q-Link binds host index {index}, which is not on the host list (0 .. {count - 1})")


class _Pairs(list):
    """A JSON object as an ordered (key, value) list, so duplicate keys survive parsing."""


class Findings:
    """Errors and (aggregated) warnings, each with a JSON path."""

    def __init__(self):
        self.errors = []
        self.warnings = {}
        self.warning_contexts = {}

    def error(self, path, message):
        self.errors.append((path, message))

    def warn(self, path, message, *, context=None):
        entry = self.warnings.setdefault(message, [0, path])
        self.warning_contexts.setdefault(message, context)
        entry[0] += 1

    def report(self, label, limit=60):
        for path, message in self.errors[:limit]:
            print(f"ERROR   {label} {path}: {message}", file=sys.stderr)
        if len(self.errors) > limit:
            print(f"ERROR   {label} ... and {len(self.errors) - limit} more errors", file=sys.stderr)
        for message, (count, first) in self.warnings.items():
            context = self.warning_contexts.get(message)
            where = f"{first} (first of {count})" if count > 1 else first
            detail = f"{context}: " if context else ""
            print(f"WARNING {label} {where}: {detail}{message}", file=sys.stderr)


def json_path(parts):
    out = "$"
    for part in parts:
        out += f"[{part}]" if isinstance(part, int) else (f".{part}" if re.fullmatch(r"\w+", part) else f'["{part}"]')
    return out


def dedupe(node, path, findings):
    """Plain dicts and lists from _Pairs. Only the proven duplicate 'version' key of an overlay widget's data is tolerated (first wins)."""
    if isinstance(node, _Pairs):
        out = {}
        for key, value in node:
            child = json_path([*path, key])
            converted = dedupe(value, [*path, key], findings)
            if key in out:
                if not (key == "version" and path[-2:] == ["componentData", "data"]):
                    findings.error(child, f"duplicate key '{key}' (only the 'version' key of a component's data is a proven duplicate)")
                continue
            out[key] = converted
        return out
    if isinstance(node, list):
        return [dedupe(item, [*path, i], findings) for i, item in enumerate(node)]
    return node


def load_skin_json(path, findings):
    return dedupe(json.loads(Path(path).read_text(encoding="utf-8"), object_pairs_hook=_Pairs), [], findings)


def load_skin_tui(path, findings, sources=None, *, require_listed_definitions=True):
    """Merge declared imports. Only SynthyBoy requires every defs_*.json file to be declared."""
    return read_imports(path, loader=lambda text: dedupe(json.loads(text, object_pairs_hook=_Pairs), [], findings),
                        fail=findings.error, sources=sources, require_listed_definitions=require_listed_definitions)


def schema_errors(schema_path, document, findings):
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    for err in sorted(Draft7Validator(schema).iter_errors(document), key=lambda e: [str(p) for p in e.absolute_path]):
        text = " ".join(err.message.split())
        findings.error(json_path(err.absolute_path), (text[:260] + "...") if len(text) > 260 else text)
    return schema


COVER_OVERLAP_PX = 4.0
# Confirmed false-positive passive covers (and deferred REAL covers needing bounds/Button->actions changes):
# (cover_source, cover_name) -> reason.
COVER_ALLOWLIST = {
}


def _parse_rect(text):
    return tuple(float(part) for part in text.split())


def _resolve_rect(parent_rect, bounds):
    px, py, pw, ph = parent_rect
    bx, by, bw, bh = _parse_rect(bounds["bounds"])
    if bounds.get("boundsType") == "Proportional":
        return (px + bx * pw, py + by * ph, bw * pw, bh * ph)
    return (px + bx, py + by, bw, bh)


def _fmt_rect(rect):
    return " ".join(str(int(round(v))) if abs(v - round(v)) < 1e-6 else f"{v:.2f}" for v in rect)


def _apply_increment(text, index):
    def replace(match):
        attrs = dict(part.split("=", 1) for part in match.group(1).split(","))
        base = int(attrs["Base"])
        step = int(attrs.get("Step", 1))
        offset = int(attrs.get("Offset", 0))
        return str(max(0, base + index * step + offset))
    return re.sub(r"\{Increment:([^}]+)\}", replace, text)


def _apply_remap(handle, remap_stack):
    resolved = handle
    for rmap in reversed(remap_stack):
        if not rmap:
            continue
        matched = False
        for key, value in rmap:
            if resolved == key:
                resolved = value
                matched = True
                break
        if matched:
            continue
        for key, value in rmap:
            if "*" in key:
                prefix, suffix = key.split("*", 1)
                if resolved.startswith(prefix) and resolved.endswith(suffix):
                    middle = resolved[len(prefix):len(resolved) - len(suffix) if suffix else None]
                    resolved = value.replace("*", middle)
                    matched = True
                    break
        if matched:
            continue
        if "/" in resolved:
            mod, base = resolved.rsplit("/", 1)
            for key, value in rmap:
                if base == key:
                    resolved = f"{mod}/{value}"
                    break
    return resolved


def find_label_covers(page, sources=None):
    """Flatten every tab in paint order and return passive Label/Image entries overlapping earlier touchables (> 4 px in both axes) without a unshared gate."""
    sources = sources or {}
    definitions = {d["key"]: d["value"] for d in page.get("componentDefinitions", {}).get("localComponentDefinitions", [])}
    covers = []

    for tab in page.get("tabs", []):
        tab_name = tab.get("tabName", "")
        initial = tab.get("initialSize")
        root_rect = _parse_rect(initial) if isinstance(initial, str) else (0.0, 0.0, 1280.0, 628.0)
        flat = []
        counter = [0]

        def walk_entries(entries, parent_rect, gates, remap_stack, source_loc, ancestor_ids, def_stack, repeat_idx=None):
            for entry in entries:
                cd = entry.get("componentData", {})
                ctype = cd.get("type", "")
                cname = cd.get("name", "")
                bounds = entry.get("bounds", {})
                if "bounds" not in bounds:
                    continue
                rect = _resolve_rect(parent_rect, bounds)
                entry_rmap = [(m["key"], m["value"]) for m in entry.get("handle remapping", {}).get("map", [])]
                if repeat_idx is not None:
                    entry_rmap = [(k, _apply_increment(v, repeat_idx)) for k, v in entry_rmap]
                new_remap_stack = remap_stack + [entry_rmap]
                entry_gates = []
                for gate in bounds.get("additionalInvalidatingHandles", []):
                    if repeat_idx is not None:
                        gate = _apply_increment(gate, repeat_idx)
                    entry_gates.append(_apply_remap(gate, new_remap_stack))
                all_gates = gates + entry_gates

                nid = counter[0]
                counter[0] += 1

                is_def = ctype in definitions
                if ctype in ("Button", "Knob", "Slider") and bounds.get("acceptsHWFocus") == "Yes":
                    flat.append((nid, "touchable", cname, ctype, rect, all_gates, source_loc, ancestor_ids))
                elif is_def and definitions[ctype].get("actions"):
                    flat.append((nid, "touchable", cname, ctype, rect, all_gates, source_loc, ancestor_ids))

                if ctype in ("Label", "Image"):
                    flat.append((nid, "passive", cname, ctype, rect, all_gates, source_loc, ancestor_ids))

                if is_def and ctype not in def_stack:
                    dval = definitions[ctype]
                    dloc = f"{sources.get(ctype, 'TUI.json')}:{ctype}"
                    reps = dval.get("repeats")
                    next_stack = def_stack | {ctype}
                    if isinstance(reps, int) and reps > 0:
                        for r in range(reps):
                            for child in dval.get("componentsData", []):
                                cb = child.get("bounds", {})
                                if "bounds" not in cb:
                                    continue
                                _, _, cw, _ = _parse_rect(cb["bounds"])
                                step_x = cw * rect[2] if cb.get("boundsType") == "Proportional" else cw
                                offset_rect = (rect[0] + r * step_x, rect[1], rect[2], rect[3])
                                walk_entries([child], offset_rect, all_gates, new_remap_stack, dloc, ancestor_ids | {nid}, next_stack, repeat_idx=r)
                    else:
                        walk_entries(dval.get("componentsData", []), rect, all_gates, new_remap_stack, dloc, ancestor_ids | {nid}, next_stack, repeat_idx=None)

        walk_entries(tab.get("componentDefinition", {}).get("componentsData", []), root_rect, [], [], f"TUI.json:tab:{tab_name}", set(), set())

        for idx, touchable in enumerate(flat):
            if touchable[1] != "touchable":
                continue
            t_nid, _, t_name, t_type, t_rect, t_gates, t_loc, _ = touchable
            tx, ty, tw, th = t_rect
            t_gate_set = set(t_gates)
            for passive in flat[idx + 1:]:
                if passive[1] != "passive":
                    continue
                _, _, c_name, c_type, c_rect, c_gates, c_loc, c_anc = passive
                if t_nid in c_anc:
                    continue
                cx, cy, cw, ch = c_rect
                if min(tx + tw, cx + cw) - max(tx, cx) <= COVER_OVERLAP_PX:
                    continue
                if min(ty + th, cy + ch) - max(ty, cy) <= COVER_OVERLAP_PX:
                    continue
                if any(gate not in t_gate_set for gate in c_gates):
                    continue
                covers.append({
                    "tab": tab_name,
                    "touchable_name": t_name,
                    "touchable_type": t_type,
                    "touchable_rect": _fmt_rect(t_rect),
                    "touchable_source": t_loc,
                    "cover_name": c_name,
                    "cover_type": c_type,
                    "cover_rect": _fmt_rect(c_rect),
                    "cover_source": c_loc,
                })
    return covers


def check_label_covers(page, findings, sources=None, *, as_error=False):
    report = findings.error if as_error else findings.warn
    for item in find_label_covers(page, sources=sources):
        if (item["cover_source"], item["cover_name"]) in COVER_ALLOWLIST:
            continue
        report(
            f"$.pageData.tabs[{item['tab']!r}]",
            f"passive {item['cover_type']} '{item['cover_name']}' [{item['cover_rect']}] ({item['cover_source']}) "
            f"overlaps earlier {item['touchable_type']} '{item['touchable_name']}' [{item['touchable_rect']}] ({item['touchable_source']}) without an unshared gate",
        )


def _opaque(colour):
    """True when a skin colour string (`aarrggbb` hex, or `0`) has a non-zero alpha."""
    try:
        return (int(str(colour), 16) >> 24) & 0xff != 0
    except ValueError:
        return False


def find_marker_covers(page, sources=None):
    """The plugin finds the shown page by reading the two marker squares (`Overlay Marker ...`) of the tab from the host picture. A component that is later in the
    paint order than a marker, paints an opaque background (a definition's `backgroundData`) and has no gate covers it, and the page reads as 'no view'
    (Key 61: `Screen Top` of LFO 2..RND 4 with the opaque background of `lfoNativeFullEditor`). One entry per (tab, cover, marker)."""
    sources = sources or {}
    from components.native.host_params import host_params
    normal_mod_gate = f"IndexedEnabling/0/8/{host_params.parameter('kModTargets + targets::kView')}"
    definitions = {d["key"]: d["value"] for d in page.get("componentDefinitions", {}).get("localComponentDefinitions", [])}
    covers = []
    for tab in page.get("tabs", []):
        initial = tab.get("initialSize")
        root = _parse_rect(initial) if isinstance(initial, str) else (0.0, 0.0, 1280.0, 628.0)
        markers, opaque = [], []

        def walk(entries, parent_rect, def_stack, source_loc, top):
            for entry in entries:
                cd = entry.get("componentData", {})
                ctype, cname = cd.get("type", ""), cd.get("name", "")
                bounds = entry.get("bounds", {})
                if "bounds" not in bounds:
                    continue
                rect = _resolve_rect(parent_rect, bounds)
                if top and ctype == "Image" and cname.startswith("Overlay Marker "):
                    markers.append((cname, rect, len(opaque)))
                definition = definitions.get(ctype)
                gates = bounds.get("additionalInvalidatingHandles", [])
                # A normal-page ground still covers a marker when its only
                # condition is that the shared modulation editor is closed.
                if definition is not None and (not gates or gates == [normal_mod_gate]):
                    bg = definition.get("backgroundData", {})
                    if any(_opaque(bg.get(side, {}).get("colour", "0")) for side in ("focussed", "unfocussed")):
                        opaque.append((cname, ctype, rect, source_loc))
                    if ctype not in def_stack:
                        walk(definition.get("componentsData", []), rect, def_stack | {ctype}, f"{sources.get(ctype, 'TUI.json')}:{ctype}", False)

        walk(tab.get("componentDefinition", {}).get("componentsData", []), root, set(), f"TUI.json:tab:{tab.get('tabName', '')}", True)
        for marker_name, m, first_later in markers:
            for cname, ctype, rect, loc in opaque[first_later:]:
                if min(m[0] + m[2], rect[0] + rect[2]) - max(m[0], rect[0]) > 0 and min(m[1] + m[3], rect[1] + rect[3]) - max(m[1], rect[1]) > 0:
                    covers.append({"tab": tab.get("tabName", ""), "marker": marker_name, "cover_name": cname, "cover_type": ctype,
                                   "cover_rect": _fmt_rect(rect), "cover_source": loc})
    return covers


def check_marker_covers(page, findings, sources=None):
    for item in find_marker_covers(page, sources=sources):
        findings.error(f"$.pageData.tabs[{item['tab']!r}]",
                       f"'{item['cover_name']}' ({item['cover_type']}, opaque background, [{item['cover_rect']}]) is later in paint order than '{item['marker']}' and covers it: "
                       "the plugin cannot read the page markers and reports no view (move it in front of the markers)")


def find_modulation_editor_covers(page):
    """A full-page ground later in paint order must be mutually exclusive with the shared modulation editor.

    Inherit the visibility gates of every ancestor: hiding the controls inside an opaque definition does not hide its background.
    The editor and competing ground must select disjoint steps of the same view handle. Smaller modal layers (keyboard/list) are not full-page grounds.
    """
    definitions = {d["key"]: d["value"] for d in page.get("componentDefinitions", {}).get("localComponentDefinitions", [])}

    def steps(gates):
        result = {}
        for gate in gates:
            indexed = re.fullmatch(r"IndexedEnabling/(\d+)/(\d+)/(.*)", gate)
            ranged = re.fullmatch(r"RangedEnabling/(\d+)/(\d+)/(\d+)/(.*)", gate)
            if indexed:
                lo, count, handle = indexed.groups()
                hi = lo
            elif ranged:
                lo, hi, count, handle = ranged.groups()
            else:
                continue
            key = (handle, int(count))
            result.setdefault(key, set(range(int(count)))).intersection_update(range(int(lo), int(hi) + 1))
        return result

    covers = []
    for tab in page.get("tabs", []):
        layers = []

        def walk(entries, parent, gates, remaps, stack):
            for entry in entries:
                cd, bounds = entry.get("componentData", {}), entry.get("bounds", {})
                ctype = cd.get("type")
                definition = definitions.get(ctype)
                if definition is None or ctype in stack or "bounds" not in bounds:
                    continue
                rect = _resolve_rect(parent, bounds)
                mapping = remaps + [[(m["key"], m["value"]) for m in entry.get("handle remapping", {}).get("map", [])]]
                inherited = gates + [_apply_remap(g, mapping) for g in bounds.get("additionalInvalidatingHandles", [])]
                bg = definition.get("backgroundData", {})
                if any(_opaque(bg.get(side, {}).get("colour", "0")) for side in ("focussed", "unfocussed")):
                    layers.append((cd.get("name", ""), ctype, rect, steps(inherited)))
                walk(definition.get("componentsData", []), rect, inherited, mapping, stack | {ctype})

        walk(tab.get("componentDefinition", {}).get("componentsData", []), (0, 0, 1280, 628), [], [], set())
        for i, (_, kind, (x, y, w, h), active) in enumerate(layers):
            if kind != "nativeModulationEditor":
                continue
            for name, ctype, (cx, cy, cw, ch), visible in layers[i + 1:]:
                if cx <= x and cy <= y and cx + cw >= x + w and cy + ch >= y + h:
                    if not any(not active[key] & visible[key] for key in active.keys() & visible.keys()):
                        covers.append((tab.get("tabName", ""), name, ctype))
    return covers


def check_modulation_editor_covers(page, findings):
    for tab, name, kind in find_modulation_editor_covers(page):
        findings.error(f"$.pageData.tabs[{tab!r}]", f"'{name}' ({kind}) covers the modulation editor: gate its entire opaque ground off while the modulation page is active")


_MODIFIER_PREFIX_RE = re.compile(
    r"^(?:IndexedEnabling/\d+/\d+/|RangedEnabling/\d+/\d+/\d+/|TabLimited/\d+/\d+/\d+/|"
    r"[A-Za-z][A-Za-z0-9_]*(?:\[[^\]]*\])?/)"
)
# Confirmed harmless B1 modifier-operand pairs: (source_loc, operand) -> reason.
ALIAS_MODIFIER_ALLOWLIST = {
    ("defs_common.json:native keyboard overlay", "Local/3/layer"): "Direct UI-only SDK Local/<range>/<id> handle for the shared keyboard (docs/dsp-knowledge/native-text-entry.md).",
}
# Confirmed harmless B2 non-empty remap instances missing Data: (source_loc, component_type, entry_name) -> reason.
MISSING_DATA_ALLOWLIST = {}


def _split_modifiers(expr):
    """Strip leading `<Word>/...` modifier prefixes; return (modifiers, innermost_operand)."""
    cur = expr
    mods = []
    while True:
        if cur.startswith(("Local/", "Fixed/", "Parameter/")):
            break
        match = _MODIFIER_PREFIX_RE.match(cur)
        if not match:
            break
        mods.append(match.group(0))
        cur = cur[len(match.group(0)):]
    return mods, cur


def find_alias_modifier_violations(page, sources=None):
    """B1: every modifier expression (`FromGesture/`, `IndexedEnabling/`, etc.) must wrap a real `Parameter ...`."""
    sources = sources or {}
    defs_path = ["pageData", "componentDefinitions", "localComponentDefinitions"]
    definitions = page.get("componentDefinitions", {}).get("localComponentDefinitions", [])
    violations = []

    def check_handle(handle, path, loc, entry_name, entry_type, field):
        if not isinstance(handle, str) or not handle:
            return
        mods, operand = _split_modifiers(handle)
        if mods and not operand.startswith("Parameter "):
            violations.append({
                "location": loc,
                "json_path": path,
                "entry_name": entry_name,
                "entry_type": entry_type,
                "field": field,
                "handle": handle,
                "operand": operand,
            })

    def scan_container(node, base, loc):
        for k, action in enumerate(node.get("actions", [])):
            check_handle(action.get("handleName"), json_path([*base, "actions", k, "handleName"]), loc, "<def>", "", "actions")
        for j, entry in enumerate(node.get("componentsData", [])):
            where = [*base, "componentsData", j]
            cd = entry.get("componentData", {})
            ename, etype, data = cd.get("name", ""), cd.get("type", ""), cd.get("data", {})
            if isinstance(data, dict):
                for key, value in data.items():
                    if key.endswith("Handle") or key == "handleName":
                        check_handle(value, json_path([*where, "componentData", "data", key]), loc, ename, etype, f"data.{key}")
                    elif key == "actions" and isinstance(value, list):
                        for k, action in enumerate(value):
                            check_handle(action.get("handleName"), json_path([*where, "componentData", "data", "actions", k, "handleName"]), loc, ename, etype, "data.actions")
            for k, item in enumerate(entry.get("handle remapping", {}).get("map", [])):
                check_handle(item.get("value"), json_path([*where, "handle remapping", "map", k, "value"]), loc, ename, etype, f"remap[{item.get('key', '')}]")
            bounds = entry.get("bounds", {})
            gates = bounds.get("additionalInvalidatingHandles")
            if isinstance(gates, list):
                for k, gate in enumerate(gates):
                    check_handle(gate, json_path([*where, "bounds", "additionalInvalidatingHandles", k]), loc, ename, etype, "gate")

    for i, definition in enumerate(definitions):
        dkey = definition["key"]
        loc = f"{sources.get(dkey, 'TUI.json')}:{dkey}"
        scan_container(definition["value"], [*defs_path, i, "value"], loc)
    for i, tab in enumerate(page.get("tabs", [])):
        tname = tab.get("tabName", "")
        scan_container(tab["componentDefinition"], ["pageData", "tabs", i, "componentDefinition"], f"TUI.json:tab:{tname}")
    return violations


def find_missing_data_remaps(page, sources=None):
    """B2: custom-component instances with a non-empty remap, no `Data` key, and `showWhenDataModelInvalid: \"Hide\"`."""
    sources = sources or {}
    defs_path = ["pageData", "componentDefinitions", "localComponentDefinitions"]
    definitions = page.get("componentDefinitions", {}).get("localComponentDefinitions", [])
    local_keys = {d["key"] for d in definitions}
    violations = []

    def scan_entries(entries, base, loc):
        for j, entry in enumerate(entries):
            cd = entry.get("componentData", {})
            ctype = cd.get("type", "")
            ename = cd.get("name", "")
            rmap = entry.get("handle remapping", {}).get("map", [])
            if ctype not in local_keys or not rmap:
                continue
            keys = [m.get("key", "") for m in rmap]
            if "Data" in keys:
                continue
            has_hide = any(isinstance(node, dict) and node.get("showWhenDataModelInvalid") == "Hide" for node in walk(entry))
            if has_hide:
                gates = entry.get("bounds", {}).get("additionalInvalidatingHandles", [])
                violations.append({
                    "location": loc,
                    "json_path": json_path([*base, "componentsData", j]),
                    "entry_name": ename,
                    "component_type": ctype,
                    "remap_keys": keys,
                    "gates": gates if isinstance(gates, list) else [],
                })

    for i, definition in enumerate(definitions):
        dkey = definition["key"]
        loc = f"{sources.get(dkey, 'TUI.json')}:{dkey}"
        scan_entries(definition["value"].get("componentsData", []), [*defs_path, i, "value"], loc)
    for i, tab in enumerate(page.get("tabs", [])):
        tname = tab.get("tabName", "")
        scan_entries(tab["componentDefinition"].get("componentsData", []), ["pageData", "tabs", i, "componentDefinition"], f"TUI.json:tab:{tname}")
    return violations


def check_alias_rules(page, findings, sources=None, *, as_error=False):
    report = findings.error if as_error else findings.warn
    for item in find_alias_modifier_violations(page, sources=sources):
        if (item["location"], item["operand"]) in ALIAS_MODIFIER_ALLOWLIST:
            continue
        report(
            item["json_path"],
            f"modifier expression '{item['handle']}' in {item['location']} ({item['entry_name']}, {item['field']}) wraps non-Parameter operand '{item['operand']}'",
        )
    for item in find_missing_data_remaps(page, sources=sources):
        if (item["location"], item["component_type"], item["entry_name"]) in MISSING_DATA_ALLOWLIST:
            continue
        report(
            item["json_path"],
            f"instance '{item['entry_name']}' of custom component '{item['component_type']}' in {item['location']} has non-empty remap {item['remap_keys']} without 'Data' and showWhenDataModelInvalid 'Hide'",
        )




def find_unreachable(page, skins):
    """(unreachable definition keys, unreferenced skin pictures). A definition is reached when a string equal to its key (a `type`, a Show Overlay
    `additionalData`, ...) occurs outside the definitions (the tabs) or inside a reached definition, with no exemption. A picture is referenced when a `*.png` string occurs outside the definitions or inside a reached definition."""
    definitions = {d["key"]: d["value"] for d in page["componentDefinitions"]["localComponentDefinitions"]}
    roots = [value for key, value in page.items() if key != "componentDefinitions"]
    reached, pictures, queue = set(), set(), []

    def scan(node):
        for value in walk(node):
            if isinstance(value, str):
                if value in definitions and value not in reached:
                    reached.add(value)
                    queue.append(value)
                if value.lower().endswith(".png"):
                    pictures.add(value)

    for root in roots:
        scan(root)
    while queue:
        scan(definitions[queue.pop()])
    files = {path.name for path in Path(skins).glob("*.png")}
    return sorted(set(definitions) - reached), sorted(files - pictures)



def check_touch_containers(definitions, findings, defs_path):
    """Distinguish a bound native control cell from an actionless wrapper that consumes touches."""
    def_by_key = {d["key"]: d["value"] for d in definitions}

    def has_interactive_descendant(def_val, seen):
        for child in def_val.get("componentsData", []):
            child_type = child.get("componentData", {}).get("type")
            if child_type in ("Button", "Knob") and child.get("bounds", {}).get("acceptsHWFocus") == "Yes":
                return True
            if child_type in def_by_key and child_type not in seen:
                target = def_by_key[child_type]
                if target.get("actions") or has_interactive_descendant(target, seen | {child_type}):
                    return True
        return False

    def is_passive_decoration(child, seen):
        child_type = child.get("type")
        if child_type in ("Focus", "Image", "Indicator", "Label", "Meter"):
            return not child.get("data", {}).get("actions")
        if child_type in seen or child_type not in def_by_key:
            return False
        target = def_by_key[child_type]
        return target.get("ignoreMousePresses") is True and not target.get("actions") and all(
            is_passive_decoration(entry.get("componentData", {}), seen | {child_type})
            for entry in target.get("componentsData", []))

    def is_single_native_cell(value, seen):
        if value.get("repeats", 1) != 1 or value.get("actions"):
            return False
        children = [entry.get("componentData", {}) for entry in value.get("componentsData", [])]
        inputs = [child for child in children if not is_passive_decoration(child, seen)]
        if len(inputs) != 1:
            return False
        child = inputs[0]
        child_type = child.get("type")
        if child_type in ("Button", "Knob", "Slider"):
            return bool(child.get("data", {}).get("handleName"))
        return child_type in def_by_key and child_type not in seen and is_single_native_cell(
            def_by_key[child_type], seen | {child_type})

    for index, definition in enumerate(definitions):
        key, value = definition["key"], definition["value"]
        if value.get("ignoreMousePresses") is not False or value.get("actions"):
            continue
        path = json_path([*defs_path, index, "value", "ignoreMousePresses"])
        if key in HEADER_FORMS:
            if has_interactive_descendant(value, {key}):
                findings.error(path, f"header form '{key}' has ignoreMousePresses false with empty actions and interactive children; container swallows touches")
        elif key not in COMPOSITE_TOUCH_SURFACES and not is_single_native_cell(value, {key}):
            findings.error(path, f"definition '{key}' has ignoreMousePresses false with empty actions and is not a bound native control cell; use ignoreMousePresses true for a wrapper")


def check_mod_live_bounds(entry, dots, path, context, findings):
    """The host clips the live dot at the normal or scrolling row's bounds."""
    _, _, row_width, row_height = _parse_rect(entry["bounds"]["bounds"])
    row_rect = (0, 0, row_width, row_height)
    for dot in dots:
        x, y, width, height = rect = _resolve_rect(row_rect, dot["bounds"])
        if x < 0 or y < 0 or x + width > row_width or y + height > row_height:
            findings.warn(path, "Mod live dot extends outside its row bounds and can be clipped",
                          context=f"{context} / Live dot [{_fmt_rect(rect)}] in row [{_fmt_rect(row_rect)}]")


def tui_semantics(page, schema, skins, findings, sources=None):
    """What a schema cannot say: cross references, files and value relations."""
    proven = re.compile(schema["x-proven-handle-pattern"])
    proven_types = set(schema["x-proven-component-types"])
    unproven_types = set(schema["x-unproven-component-types"])
    defs_path = ["pageData", "componentDefinitions", "localComponentDefinitions"]
    definitions = page["componentDefinitions"]["localComponentDefinitions"]
    keys = [d["key"] for d in definitions]
    for index, key in enumerate(keys):
        if keys.count(key) > 1:
            findings.error(json_path([*defs_path, index, "key"]), f"duplicate component definition key '{key}'")
        if key in proven_types | unproven_types:
            findings.error(json_path([*defs_path, index, "key"]), f"definition key '{key}' shadows a built-in component type")
    local = set(keys)
    mod_live_dots = {
        definition["key"]: [
            entry for entry in definition["value"].get("componentsData", [])
            if entry["componentData"]["name"] == "live"
        ]
        for definition in definitions
        if definition["key"] in ("modNativeRowNormal", "modNativeRowScroll")
    }

    from components.native.host_params import host_params

    keyboard_definition = (
        "definition 'native keyboard overlay'" if keys.count("native keyboard overlay") == 1 else None
    )
    keyboard_key_map = []
    if keyboard_definition:
        keyboard_key_map = [{"key": "Data", "value": host_params.parameter("kTextEditKey", "ResetOnGestureEnd/")}]

    def check_handle(handle, path, owner):
        if not isinstance(handle, str):
            return
        for match in re.finditer(r"\bParameter (\d+)\b", handle):
            if int(match[1]) >= SKIN_PARAM_MAX:
                findings.error(path, f"Parameter {match[1]} is at or above host skin limit {SKIN_PARAM_MAX}: '{handle}'")
        if "NonZero/" in handle:
            findings.error(path, f"NonZero hides nothing on a device (Open MPC SDK-PORTING.md 'Where we differ' row 51, NOTES.md 'SDK claims re-tested on a Key 37'); gate on IndexedEnabling/<i>/<n>/ or RangedEnabling/<min>/<max>/<n>/ with the step count of the handle: '{handle}'")
            return
        if not proven.match(handle):
            return
        rest = handle
        while True:
            step = re.match(r"IndexedEnabling/(\d+)/(\d+)/(.*)$", rest)
            ranged = re.match(r"RangedEnabling/(\d+)/(\d+)/(\d+)/(.*)$", rest)
            if step:
                index, count, rest = int(step[1]), int(step[2]), step[3]
                if index >= count:
                    findings.error(path, f"IndexedEnabling index {index} is not below the step count {count}: '{handle}'")
            elif ranged:
                low, high, count, rest = int(ranged[1]), int(ranged[2]), int(ranged[3]), ranged[4]
                if not low <= high < count:
                    findings.error(path, f"RangedEnabling needs min <= max < steps: '{handle}'")
                if low == high:
                    findings.error(path, f"a gate on one step is IndexedEnabling/{low}/{count}/, not RangedEnabling with min == max "
                                         f"(docs/dsp-knowledge/skin-host-behaviour.md, 'Visibility gates'): '{handle}'")
            else:
                break
            inner = re.fullmatch(r"Local/(\d+)/\w+", rest)
            if inner and int(inner[1]) != count:
                findings.error(path, f"step count {count} differs from the range of {rest} (SDK 7.4: numChoices must equal the steps): '{handle}'")

    sizes, clear = {}, set()

    def check_picture_size(kind, data, key, filename, path, tag):
        if filename not in sizes:
            with Image.open(skins / filename) as picture:
                sizes[filename] = picture.size
        width, height = sizes[filename]
        if kind == "Button" and key in ("onImage", "offImage") and filename not in clear:
            with Image.open(skins / filename) as picture:
                if picture.convert("RGBA").getchannel("A").getextrema()[1] == 0:
                    clear.add(filename)
                    findings.error(path, f"{tag}: Button picture '{filename}' is fully transparent; a fully transparent picture has no touch area, alpha 3 is enough (Open MPC SDK-PORTING.md section 10)")
        if max(width, height) > PICTURE_MAX_PX:
            findings.error(path, f"{tag}: picture '{filename}' is {width} x {height} px; the host draws a picture over {PICTURE_MAX_PX} px wrongly (Open MPC NOTES.md 'Knob filmstrips over 16384 px drift as they turn')")
        elif kind == "Knob" and key == "filmStrip":
            if height > KNOB_STRIP_PROVEN_PX:
                findings.warn(path, f"{tag}: knob strip '{filename}' is {height} px tall; {KNOB_STRIP_PROVEN_PX} px is the largest seen working")
        elif key == "image" and data.get("imageType") == "FilmStrip" and height > OTHER_STRIP_MAX_PX:
            findings.error(path, f"{tag}: filmstrip '{filename}' is {height} px tall; strips over {OTHER_STRIP_MAX_PX} px are drawn wrongly (Open MPC NOTES.md 'reported by other forks')")

    def check_entries(entries, base, owner, source):
        for j, entry in enumerate(entries):
            where = [*base, "componentsData", j]
            data_node = entry.get("componentData", {})
            kind, name, data = data_node.get("type"), data_node.get("name"), data_node.get("data", {})
            tag = f"{owner} / {name}"
            warning_context = f"{source}: {tag}" if source else tag
            if isinstance(kind, str) and kind not in proven_types | unproven_types and kind not in local:
                findings.error(json_path([*where, "componentData", "type"]), f"{tag}: type '{kind}' is neither a built-in nor a local component definition")
            if isinstance(kind, str) and mod_live_dots.get(kind):
                check_mod_live_bounds(entry, mod_live_dots[kind], json_path([*where, "bounds", "bounds"]),
                                      warning_context, findings)
            if not isinstance(data, dict):
                continue
            where_data = json_path([*where, "componentData", "data"])
            if kind == "Label":   # SDK ui-reference 6.3
                if entry.get("bounds", {}).get("acceptsHWFocus") != "No":
                    findings.error(json_path([*where, "bounds", "acceptsHWFocus"]), f"{tag}: a Label takes no focus (SDK 6.3: acceptsHWFocus \"No\")")
                if data.get("type") == "Text" and (not data.get("handleName") or "text" not in data):
                    findings.error(where_data, f"{tag}: a Text Label needs a non-empty handleName (\"Data\"; \"Invalid\" did not render, Open MPC SDK-PORTING.md section 4) and a text key")
                if data.get("type") != "Text" and "text" in data:
                    findings.error(where_data, f"{tag}: only a Text Label has a text key")
                keys = [k for k in LABEL_KEY_ORDER if k in data]
                if list(data) != keys:
                    findings.error(where_data, f"{tag}: Label keys must be written in the SDK order {', '.join(LABEL_KEY_ORDER)} (SDK 6.3, 1.9)")
            if kind == "Button" and isinstance(data.get("buttonId"), int):   # SDK ui-reference 6.4
                group = data.get("numButtonsInGroup", 1)
                if (group == 1 and data["buttonId"] != 1) or (group > 1 and not 0 <= data["buttonId"] < group):
                    findings.error(where_data, f"{tag}: buttonId {data['buttonId']} of {group}: a toggle is buttonId 1 of 1, a radio button 0 .. N-1 (SDK 6.4)")
            remapping = entry.get("handle remapping", {}).get("map", [])
            keyboard_button = (owner == keyboard_definition and kind == "Button"
                               and data.get("handleName") == "Data" and data.get("gestureBehaviour") == "Instant")
            # Key 61 LFO Save As: text, repeated key, three layers, and both code-99 exits.
            keyboard_key = (keyboard_button and remapping == keyboard_key_map
                            and data.get("numButtonsInGroup") == 100
                            and isinstance(data.get("buttonId"), int) and 1 <= data["buttonId"] <= 99)
            for key, value in data.items():
                if key.endswith("Handle") or key == "handleName":
                    check_handle(value, json_path([*where, "componentData", "data", key]), warning_context)
                if key in IMAGE_KEYS and isinstance(value, str) and value and not (skins / value).is_file():
                    findings.error(json_path([*where, "componentData", "data", key]), f"{tag}: image file '{value}' does not exist")
                if key in IMAGE_KEYS and isinstance(value, str) and value and (skins / value).is_file():
                    check_picture_size(kind, data, key, value, json_path([*where, "componentData", "data", key]), tag)
                if (kind == "Button" and not keyboard_key and key in PROVEN_BUTTON_MAX
                        and isinstance(value, int) and value > PROVEN_BUTTON_MAX[key]):
                    findings.warn(json_path([*where, "componentData", "data", key]), f"Button {key}={value} exceeds {PROVEN_BUTTON_MAX[key]} (largest proven on a device)", context=warning_context)
                if key == "actions" and isinstance(value, list):
                    for k, action in enumerate(value):
                        check_handle(action.get("handleName"), json_path([*where, "componentData", "data", "actions", k, "handleName"]), warning_context)
            for k, item in enumerate(remapping):
                check_handle(item.get("value"), json_path([*where, "handle remapping", "map", k, "value"]), warning_context)
            bounds = entry.get("bounds", {})
            for k, handle in enumerate(bounds.get("additionalInvalidatingHandles", []) if isinstance(bounds.get("additionalInvalidatingHandles"), list) else []):
                check_handle(handle, json_path([*where, "bounds", "additionalInvalidatingHandles", k]), warning_context)

    def check_definition(node, base, owner, source=None):
        action_context = f"{source}: {owner}" if source else owner
        for k, action in enumerate(node.get("actions", [])):
            check_handle(action.get("handleName"), json_path([*base, "actions", k, "handleName"]), action_context)
            if action.get("handler") == "Show Overlay" and action.get("additionalData") not in local:
                findings.error(json_path([*base, "actions", k, "additionalData"]), f"{owner}: Show Overlay names '{action.get('additionalData')}', which is not a local component definition")
        check_entries(node.get("componentsData", []), base, owner, source)

    for i, definition in enumerate(definitions):
        key = definition["key"]
        check_definition(definition["value"], [*defs_path, i, "value"], f"definition '{key}'", (sources or {}).get(key))
    seen = {}
    for i, tab in enumerate(page["tabs"]):
        position = (tab.get("fnKeyIndex"), tab.get("fnKeySubIndex"))
        if position in seen:
            findings.error(json_path(["pageData", "tabs", i]), f"tab '{tab.get('tabName')}' uses the same function key and sub-tab {position} as tab {seen[position]}")
        seen[position] = i
        check_definition(tab["componentDefinition"], ["pageData", "tabs", i, "componentDefinition"], f"tab '{tab.get('tabName')}'")
    tab_by_name = {tab.get("tabName"): tab for tab in page["tabs"]}
    for family_keys, tab_names in SCREEN_FAMILIES.items():
        for family_key in family_keys:
            if family_key not in local:
                findings.error(json_path(defs_path), f"screen definition '{family_key}' is missing")
            elif next(d["value"] for d in definitions if d["key"] == family_key).get("ignoreMousePresses") is not True:
                # Key 61 and XL bisect: a screen container that takes mouse presses swallows the touch before its children get it (no control on the screen reacts)
                findings.error(json_path(defs_path), f"screen definition '{family_key}' must set ignoreMousePresses true: the container would take the touch from every control inside it")
        for tab_name in tab_names:
            entries = (tab_by_name.get(tab_name) or {}).get("componentDefinition", {}).get("componentsData", [])
            used = [e["componentData"]["type"] for e in entries if e.get("componentData", {}).get("type") in family_keys]
            if used != list(family_keys):
                findings.error(json_path(["pageData", "tabs", tab_name]), f"tab '{tab_name}' must hold the instances {list(family_keys)} in this order, found {used}: the repeating screens share their definitions")
    check_touch_containers(definitions, findings, defs_path)
    check_choice_lists(page, definitions, findings)
    for k, item in enumerate(page["replacementStrings"]):
        check_handle(item.get("key"), json_path(["pageData", "replacementStrings", k, "key"]), "replacementStrings")
    if len(page["tabs"]) > PROVEN_MAX_TABS:
        findings.warn("$.pageData.tabs", f"{len(page['tabs'])} tabs: the SDK note allows {SDK_MAX_TABS}, the proven skin runs {PROVEN_MAX_TABS} on both devices")
    check_label_covers(page, findings, sources=sources, as_error=True)
    check_alias_rules(page, findings, sources=sources, as_error=True)
    check_marker_covers(page, findings, sources=sources)
    check_modulation_editor_covers(page, findings)
    dead_definitions, dead_pictures = find_unreachable(page, skins)
    for key in dead_definitions:
        findings.error("$.pageData.componentDefinitions", f"definition '{key}' ({(sources or {}).get(key, '?')}) is not reachable from any tab (delete it and the generator that writes it)")
    for name in dead_pictures:
        findings.error("$", f"skin picture '{name}' is named by no reachable definition and no tab (delete it and the generator that writes it)")


def _navigation_handle(field):
    """`Parameter N` of the Mod page navigation handle `field` (the group selectors the host draws replacementStrings on)."""
    from components.native.host_params import host_params
    return host_params.parameter("kModNavigation + mod::" + field)


def choice_list_table():
    """The slot table of the one-tap choice lists (shell-mpc/choice_list_slots.h) through components/native/host_params: ([the Parameter N of the opener handle of every slot],
    [the Parameter N of the Data handle of every slot])."""
    from components.native.host_params import host_params
    return host_params.slot_parameters(), host_params.slot_handles()


# The list container a skin is built for (components/sizes.json token `list.container`): the skin carries the elements of ONE container and none of the other.
PANEL_ONLY_KEYS = ("nativeListPanel", "nativeListRow_426x50", "nativeListPager_prev_213x56", "nativeListPager_next_213x56")
POPUP_ONLY_KEYS = ("nativeListOverlay", "nativeListRow_426x62", "nativeListPager_prev_213x62", "nativeListPager_next_213x62")
EXPECTED_LIST_CONTAINER = None   # set by --list-container: the container the package is built for


def skin_list_container(definitions):
    """"panel" when the skin has the definition `nativeListPanel`, "popup" when it has `nativeListOverlay`, None when it has neither or both."""
    keys = {d["key"] for d in definitions}
    panel, popup = "nativeListPanel" in keys, "nativeListOverlay" in keys
    return "panel" if panel and not popup else "popup" if popup and not panel else None


def check_list_container(page, definitions, findings):
    """The skin declares its list container by the definition it holds (`skin_list_container`); the rules of that container apply and the elements of the other one must be absent
    (no dead definitions, no panel instance in a tab, so the page-load cost is not doubled)."""
    container = skin_list_container(definitions)
    where = "$.pageData.componentDefinitions"
    if container is None:
        findings.error(where, "the skin holds neither or both of nativeListPanel and nativeListOverlay: exactly one list container")
        return
    if EXPECTED_LIST_CONTAINER and container != EXPECTED_LIST_CONTAINER:
        findings.error(where, f"the skin is a {container} skin, the package is built for list container {EXPECTED_LIST_CONTAINER}")
    foreign = POPUP_ONLY_KEYS if container == "panel" else PANEL_ONLY_KEYS
    for i, d in enumerate(definitions):
        if d["key"] in foreign:
            findings.error(json_path(["pageData", "componentDefinitions", "localComponentDefinitions", i, "key"]), f"list container {container}: the definition {d['key']} belongs to the other container")
    if container == "panel":
        check_list_panel(page, definitions, findings)
    else:
        check_list_popup(page, definitions, findings)


def check_list_popup(page, definitions, findings):
    """The list popup: every list opens inside the host's MenuOverlay (`nativeListOverlay`, `Show Overlay` on `Mouse Down` and `Enter Pressed`), with plugin-driven rows. Checks that:
    (1) any `MenuOverlay` opened via `Show Overlay` carries its own rows (direct or nested `Button`s, never a bare host empty menu),
    (2) every `ListOpen` control definition triggers `Show Overlay` -> `nativeListOverlay` (the ONE list popup) on both `Mouse Down` and `Enter Pressed` (directly or via a trigger child),
    (3) no tab holds a `nativeListPanel` instance, (4) `Parameter <Choice List Open>` has replacementStrings (the host closes its popup at a tap beside it only for a handle that has them)."""
    from components.native.host_params import host_params

    open_param = f"Parameter {host_params.parameter_numbers('kChoiceListOpen')['kChoiceListOpen']}"
    def_by_key = {d["key"]: d["value"] for d in definitions}

    def has_button_subtree(def_val, seen=None):
        seen = seen or set()
        for c in def_val.get("componentsData", []):
            ctype = c.get("componentData", {}).get("type")
            if ctype == "Button":
                return True
            if ctype in def_by_key and ctype not in seen and has_button_subtree(def_by_key[ctype], seen | {ctype}):
                return True
        return False

    def has_popup_actions(def_val):
        acts = def_val.get("actions", [])
        return all(
            any(a.get("onAction") == ev and a.get("handler") == "Show Overlay"
                and a.get("handleName") == "Data" and a.get("additionalData") == "nativeListOverlay"
                for a in acts)
            for ev in ("Mouse Down", "Enter Pressed")
        )

    for index, definition in enumerate(definitions):
        dval = definition["value"]
        types = [c.get("componentData", {}).get("type") for c in dval.get("componentsData", [])]
        where = json_path(["pageData", "componentDefinitions", "localComponentDefinitions", index])
        if "MenuOverlay" in types and not has_button_subtree(dval):
            opened = any(a.get("handler") == "Show Overlay" and a.get("additionalData") == definition["key"]
                         for d in definitions for a in d["value"].get("actions", []))
            if opened:
                findings.error(where + ".key", f"MenuOverlay '{definition['key']}' has no own rows: the host shows no item names for a VST2 (use nativeListOverlay + plugin rows)")
        has_list_open_btn = any(
            isinstance(c.get("componentData", {}).get("data"), dict)
            and c["componentData"]["data"].get("handleName") == "ListOpen"
            for c in dval.get("componentsData", [])
        )
        if has_list_open_btn and not has_popup_actions(dval):
            findings.error(where + ".actions", f"definition '{definition['key']}' owns ListOpen without Mouse Down / Enter Pressed -> Show Overlay (nativeListOverlay)")
    if "nativeListOverlay" in def_by_key and not any(c.get("componentData", {}).get("type") == "MenuOverlay" for c in def_by_key["nativeListOverlay"].get("componentsData", [])):
        findings.error("$.pageData.componentDefinitions", "nativeListOverlay holds no MenuOverlay")
    for t, tab in enumerate(page["tabs"]):
        if any(entry["componentData"]["type"] == "nativeListPanel" for entry in tab["componentDefinition"]["componentsData"]):
            findings.error(json_path(["pageData", "tabs", t, "componentDefinition", "componentsData"]), f"tab '{tab['tabName']}' holds a nativeListPanel instance: the list container is the host popup")
    entry = next((r for r in page.get("replacementStrings", []) if r.get("key") == open_param), None)
    if entry is None or len(entry.get("value", [])) != 3:
        findings.error("$.pageData.replacementStrings", f"{open_param} (Choice List Open) needs three replacementStrings: the host closes its popup at a tap beside it only for a handle that has them")


def check_list_panel(page, definitions, findings):
    """The list panel: every list is `nativeListPanel` inside the page, never a host popup.
    (1) no `MenuOverlay` anywhere, no definition `nativeListOverlay`, no `Show Overlay` action that names it; (2) `nativeListPanel` holds a `List Close` Button written through
    `ResetOnGestureEnd/Parameter <List Close>` that comes BEFORE the drawer ground and covers the screen, a `List Title` Label bound to `Parameter <List Title>`, a title bar and a drawer whose
    ground, title bar and every row and pager child lie inside the tab (below the tab offset, 110 px, down to its 628 px height); (3) every tab holds exactly one `nativeListPanel` instance, the
    LAST component of the tab, mapping `Data` to `Parameter <Choice List Open>`, gated on `IndexedEnabling/1/2/Parameter <Choice List Open>` with `showWhenDataModelInvalid: Hide` and
    `boundsType: Absolute` over `0 -110 1280 800`; (4) `Parameter <Choice List Open>` has no `replacementStrings` entry (the host would quantise the flag)."""
    from components.native.host_params import host_params

    numbers = host_params.parameter_numbers("kChoiceListOpen", "kListClose", "kListTitle")
    open_param, close_param, title_param = (f"Parameter {numbers[name]}" for name in ("kChoiceListOpen", "kListClose", "kListTitle"))
    by_key = {d["key"]: (i, d["value"]) for i, d in enumerate(definitions)}
    defs_path = ["pageData", "componentDefinitions", "localComponentDefinitions"]
    if "nativeListOverlay" in by_key:
        findings.error(json_path([*defs_path, by_key["nativeListOverlay"][0], "key"]), "the host popup definition nativeListOverlay is still there: the list is nativeListPanel")
    for i, d in enumerate(definitions):
        if any(c.get("componentData", {}).get("type") == "MenuOverlay" for c in d["value"].get("componentsData", [])):
            findings.error(json_path([*defs_path, i, "key"]), f"'{d['key']}' holds a MenuOverlay: a list is a panel of the page")
        if any(a.get("handler") == "Show Overlay" and a.get("additionalData") == "nativeListOverlay" for a in d["value"].get("actions", [])):
            findings.error(json_path([*defs_path, i, "actions"]), f"'{d['key']}' opens the host popup nativeListOverlay: an opener only writes its handle")
    if "nativeListPanel" not in by_key:
        findings.error("$.pageData.componentDefinitions", "nativeListPanel is missing")
        return
    index, panel = by_key["nativeListPanel"]
    children = panel.get("componentsData", [])
    names = [c["componentData"]["name"] for c in children]
    close = next((c for c in children if c["componentData"]["name"] == "List Close"), None)
    title = next((c for c in children if c["componentData"]["name"] == "List Title"), None)
    ground = next((n for n, c in enumerate(children) if c["componentData"]["name"] == "panel"), None)
    where_children = json_path([*defs_path, index, "value", "componentsData"])
    if close is None or close["componentData"]["type"] != "Button" or {m["key"]: m["value"] for m in close["handle remapping"]["map"]}.get("Data") != f"ResetOnGestureEnd/{close_param}":
        findings.error(where_children, f"nativeListPanel: 'List Close' must be a Button written through ResetOnGestureEnd/{close_param}")
    elif ground is None or names.index("List Close") > ground or close["bounds"]["bounds"] != "0 0 1280 800":
        findings.error(where_children, "nativeListPanel: 'List Close' must cover the screen (0 0 1280 800) and come before the drawer ground")
    if title is None or title["componentData"]["type"] != "Label" or {m["key"]: m["value"] for m in title["handle remapping"]["map"]}.get("Data") != title_param:
        findings.error(where_children, f"nativeListPanel: 'List Title' must be a Label bound to {title_param}")
    for child in children:
        if child["componentData"]["name"] == "List Close":
            continue
        x, y, w, h = (float(v) for v in child["bounds"]["bounds"].split())
        if child["bounds"].get("boundsType") == "Absolute" and (y < 110 or y + h > 110 + 628 or x < 0 or x + w > 1280):
            findings.error(where_children, f"nativeListPanel: '{child['componentData']['name']}' ({child['bounds']['bounds']}) lies outside the tab (screen y 110 .. 738)")
    gate = f"IndexedEnabling/1/2/{open_param}"
    for t, tab in enumerate(page["tabs"]):
        entries = tab["componentDefinition"]["componentsData"]
        where = json_path(["pageData", "tabs", t, "componentDefinition", "componentsData"])
        placed = [n for n, entry in enumerate(entries) if entry["componentData"]["type"] == "nativeListPanel"]
        if placed != [len(entries) - 1]:
            findings.error(where, f"tab '{tab['tabName']}': exactly one nativeListPanel instance, and it must be the LAST component (it paints over the page); found at {placed}")
            continue
        entry = entries[-1]
        bounds = entry["bounds"]
        remap = {m["key"]: m["value"] for m in entry["handle remapping"]["map"]}
        if remap.get("Data") != open_param:
            findings.error(where, f"tab '{tab['tabName']}': the nativeListPanel instance must map Data to {open_param} (an instance without a mapped Data stays hidden)")
        if (bounds.get("showWhenDataModelInvalid") != "Hide" or bounds.get("boundsType") != "Absolute" or bounds.get("bounds") != "0 -110 1280 800"
                or bounds.get("additionalInvalidatingHandles") != [gate]):
            findings.error(where, f"tab '{tab['tabName']}': the nativeListPanel instance must cover 0 -110 1280 800 (the screen, a tab starts 110 px below the screen top) and be gated on {gate} with showWhenDataModelInvalid Hide")
    if any(r.get("key") == open_param for r in page.get("replacementStrings", [])):
        findings.error("$.pageData.replacementStrings", f"{open_param} (Choice List Open) has replacementStrings: the host would quantise the flag to their steps")


def check_choice_lists(page, definitions, findings):
    """The choice and screen lists: every opener is a `ListOpen` Button (or a Toggle Switch cell) that writes its handle; the plugin fills the rows and the list panel (`check_list_panel`) shows them.
    Checks that:
    (1) the skin matches the selected popup or in-page list container,
    (2) each active slot has a skin opener with the matching Data handle, and retired slots are unbound."""
    slot_params, table = choice_list_table()
    param_to_slot = {parameter: s for s, parameter in enumerate(slot_params)}
    if len({t for t in table if t >= 0}) != len([t for t in table if t >= 0]):
        findings.error("$", "shell-mpc/choice_list_slots.h: a Data handle is listed in two slots")
    check_list_container(page, definitions, findings)
    used = set()
    containers = [(f"definition '{d['key']}'", ["pageData", "componentDefinitions", "localComponentDefinitions", i, "value"], d["value"]) for i, d in enumerate(definitions)]
    containers += [(f"tab '{t.get('tabName')}'", ["pageData", "tabs", i, "componentDefinition"], t["componentDefinition"]) for i, t in enumerate(page["tabs"])]
    for owner, base, node in containers:
        for j, entry in enumerate(node.get("componentsData", [])):
            mapping = {m.get("key"): m.get("value") for m in entry.get("handle remapping", {}).get("map", [])}
            for key, value in mapping.items():
                if not isinstance(value, str) or not (key == "ListOpen" or key.endswith("List")):
                    continue
                data = "Data" if key == "ListOpen" else key[:-len("List")]
                slot = re.fullmatch(r"ResetOnGestureEnd/Parameter (\d+)", value)
                where = json_path([*base, "componentsData", j, "handle remapping"])
                name = entry.get("componentData", {}).get("name")
                if slot and int(slot[1]) in param_to_slot:
                    s = param_to_slot[int(slot[1])]
                    if table[s] < 0:
                        findings.error(where, f"{owner} / {name}: {key} opens reserved choice list slot {s}")
                        continue
                    used.add(s)
                    if mapping.get(data) != f"Parameter {table[s]}":
                        findings.error(where, f"{owner} / {name}: {key} opens slot {s} (Parameter {table[s]}) but {data} is {mapping.get(data)!r}")
                elif re.fullmatch(r"\w+", value) and isinstance(mapping.get(data), str) and re.fullmatch(r"\w+", mapping[data]):
                    expect = "ListOpen" if mapping[data] == "Data" else mapping[data] + "List"
                    if value != expect:
                        findings.error(where, f"{owner} / {name}: {key} routes to {value!r} but {data} routes to {mapping[data]!r} (expected {expect!r})")
    header = (ROOT / "shell-mpc/native_choice_list.h").read_text(encoding="utf-8")
    replacements = {r.get("key"): r.get("value") for r in page.get("replacementStrings", [])}
    for name, handle in (("kModSourceGroupNames", _navigation_handle("SourceGroup")), ("kModDestinationGroupNames", _navigation_handle("DestinationGroup"))):
        found = re.search(name + r"\[\]\s*=\s*\{(.*?)\};", header, re.S)
        names = re.findall(r'"([^"]*)"', found[1]) if found else None
        if names != replacements.get(handle):
            findings.error("$.pageData.replacementStrings", f"shell-mpc/native_choice_list.h {name} {names} differs from the replacementStrings of {handle} {replacements.get(handle)}")
    for s, handle in enumerate(table):
        if handle >= 0 and s not in used:
            findings.error("$", f"choice list slot {s} (Parameter {handle}) has no opener in the skin")


def check_skin_schema(skins, label="skin"):
    """Schema + semantic checks of TUI.json and Q-Links.json in `skins`. Returns Findings; prints every finding with its JSON path."""
    findings = Findings()
    sources = {}
    tui = load_skin_tui(skins / "TUI.json", findings, sources=sources)
    qlinks = load_skin_json(skins / "Q-Links.json", findings)
    tui_schema = schema_errors(TUI_SCHEMA, tui, findings)
    schema_errors(QLINKS_SCHEMA, qlinks, findings)
    try:
        tui_semantics(tui["pageData"], tui_schema, skins, findings, sources=sources)
    except (KeyError, TypeError, AttributeError):  # a shape error above broke an assumption; it is already listed
        if not findings.errors:
            raise
        findings.warn("$", "semantic checks stopped early: fix the schema errors first")
    findings.report(label)
    return findings


THEME_LOOKS = ("neon", "aurora", "plasma")
THEME_SCALAR_COLORS = (
    "bg0", "bg1", "panel0", "panel1", "keyline", "keylineHi", "track", "grid",
    "text", "textDim", "textFaint", "onBright", "q", "negative",
)
THEME_ARRAY_COLORS = (
    ("flow", 4), ("inst", 5), ("src", 8), ("env", 2), ("lfo", 2), ("filter", 2),
)
THEME_FLOAT_SIZES = (
    "curve", "curveHi", "curveBack", "hair", "arcTrack", "arcValue", "arcMod",
    "frame", "backGlow", "afterglow", "fTitle", "fValue", "fLabel", "fItem",
    "fSmall", "fMin", "rBlock", "rControl", "rChip",
)
THEME_FACE_SIZES = ("faceTitle", "faceValue", "faceLabel", "faceItem", "faceSmall")
THEME_FACES = ("regular", "bold")
THEME_INT_SIZES = (
    "gap", "pad",
    "waveViewSwitchMs",
)
HEX_RGB_RE = re.compile(r"^#[0-9a-fA-F]{6}$")


def _is_finite_number(val):
    return isinstance(val, (int, float)) and not isinstance(val, bool) and math.isfinite(val)


def validate_theme_json(package):
    content_dir = package / "Content"
    colors_path = content_dir / "colors.json"
    sizes_path = content_dir / "sizes.json"
    if not colors_path.is_file():
        raise ValueError(f"Content/colors.json missing from {package}")
    if not sizes_path.is_file():
        raise ValueError(f"Content/sizes.json missing from {package}")

    colors_doc = json.loads(colors_path.read_bytes())
    sizes_doc = json.loads(sizes_path.read_bytes())
    colors = colors_doc.get("colors") if isinstance(colors_doc, dict) else None
    sizes = sizes_doc.get("sizes") if isinstance(sizes_doc, dict) else None
    if not isinstance(colors, dict):
        raise ValueError("Content/colors.json: missing 'colors' object")
    if not isinstance(sizes, dict):
        raise ValueError("Content/sizes.json: missing 'sizes' object")

    canvas = colors.get("surface.canvas")
    if not isinstance(canvas, str) or not HEX_RGB_RE.match(canvas):
        raise ValueError("Content/colors.json: missing or invalid token 'surface.canvas'")
    if sizes.get("list.container") not in ("panel", "popup"):
        raise ValueError("Content/sizes.json: token 'list.container' must be \"panel\" or \"popup\"")
    title_size = sizes.get("font.page_title")
    if not _is_finite_number(title_size):
        raise ValueError("Content/sizes.json: missing or invalid token 'font.page_title'")

    for look in THEME_LOOKS:
        for field in THEME_SCALAR_COLORS:
            key = f"theme.{look}.{field}"
            val = colors.get(key)
            if not isinstance(val, str) or not HEX_RGB_RE.match(val):
                raise ValueError(f"Content/colors.json: missing or invalid token '{key}'")
        for field, count in THEME_ARRAY_COLORS:
            for idx in range(count):
                key = f"theme.{look}.{field}.{idx}"
                val = colors.get(key)
                if not isinstance(val, str) or not HEX_RGB_RE.match(val):
                    raise ValueError(f"Content/colors.json: missing or invalid token '{key}'")

        look_key = f"theme.{look}"
        look_sizes = sizes.get(look_key)
        if not isinstance(look_sizes, dict):
            raise ValueError(f"Content/sizes.json: missing '{look_key}' object")
        for field in THEME_FLOAT_SIZES:
            if not _is_finite_number(look_sizes.get(field)):
                raise ValueError(f"Content/sizes.json: missing or invalid token '{look_key}.{field}'")
        for field in THEME_FACE_SIZES:
            if look_sizes.get(field) not in THEME_FACES:
                raise ValueError(f"Content/sizes.json: token '{look_key}.{field}' must be one of {', '.join(THEME_FACES)}")
        for field in THEME_INT_SIZES:
            val = look_sizes.get(field)
            if not _is_finite_number(val) or math.floor(val) != val:
                raise ValueError(f"Content/sizes.json: missing or invalid integer token '{look_key}.{field}'")


PLUGIN_NAME_FORBIDDEN = set('"#@,;:<>*^|?\\/')   # the characters the MPC removes when it builds the folder name (SDK plugin-folder-format.md "The folder")


def check_plugin_manifest(package, manifest):
    """The format rules of plugin.json and the folder name (SDK docs/plugin-folder-format.md "The folder", "plugin.json")."""
    if manifest.get("format") != "vst2":
        raise ValueError("plugin.json: format must be \"vst2\"")
    if not isinstance(manifest.get("numOutputs", 2), int) or manifest.get("numOutputs", 2) <= 0:
        raise ValueError("plugin.json: numOutputs must be greater than 0 (the plugin never appears in the browser otherwise)")
    if str(manifest.get("kind", "instrument")).lower() not in ("instrument", "effect"):
        raise ValueError("plugin.json: kind must be \"instrument\" or \"effect\"")
    uid = manifest["uid"]
    if not (isinstance(uid, str) and len(uid) == 4):
        raise ValueError("plugin.json: uid must be a four character code string")
    if package.name != f"{manifest['manufacturer']} - VST - {manifest['name']}" or len(package.name) >= 128 or PLUGIN_NAME_FORBIDDEN & set(package.name):
        raise ValueError("the plugin folder must be '<manufacturer> - VST - <name>', under 128 characters, without the characters the MPC removes")
    binaries = [manifest[key] for key in ("file32", "file64", "file") if key in manifest]
    if not binaries:
        raise ValueError("plugin.json: file32, file64 or file is required")
    for relative in binaries:
        path = (package / relative).resolve()
        if Path(relative).is_absolute() or package.resolve() not in path.parents:
            raise ValueError(f"plugin.json: binary path '{relative}' must stay inside the plugin folder")


def validate_package(package, *, check_live=False, require_theme_json=True):
    manifest = json.loads((package / "plugin.json").read_bytes())
    if (package.name, manifest["uid"], manifest["manufacturer"], manifest["name"]) != (
            "Safian - VST - SynthyBoy", "SfSB", "Safian", "SynthyBoy"):
        raise ValueError("package folder, vendor, instrument name or UID does not match SynthyBoy")
    check_plugin_manifest(package, manifest)
    # the SDK validator and its documentation accept a uiversion up to 0.1.0.0
    if ET.parse(package / "version.xml").findtext("uiversion") != "0.1.0.0":
        raise ValueError("missing or unsupported MPC scripted UI version")
    if require_theme_json:
        validate_theme_json(package)
    skins = package / "Plugin Skins"
    for variant in skins.iterdir():
        if variant.name.casefold().startswith(("tui - ", "q-links - ")) and variant.suffix.casefold() == ".json":
            raise ValueError(f"hardware-specific file shadows the shared native skin: {variant.name}")

    findings = check_skin_schema(skins)
    if findings.errors:
        raise ValueError(f"{len(findings.errors)} schema/semantic errors in TUI.json / Q-Links.json (listed above, with JSON paths)")
    page = read_imports(skins / "TUI.json")["pageData"]
    qlinks = json.loads((skins / "Q-Links.json").read_bytes())
    check_parameter_handles(page)
    check_handle_list_shape(page)
    check_qlink_handles(qlinks)
    if (page["version"], page["componentDefinitions"]["version"], qlinks["version"],
            qlinks["Screen Mode Q-Links"]["version"]) != (1, 2, 4, 4):
        raise ValueError("unsupported native skin or Q-Link version")
    if page["info"] != {"version": 1, "type": "CompleteDescription"} or qlinks["info"] != page["info"]:
        raise ValueError("expected a complete native page description and Q-Link map")
    definitions = page["componentDefinitions"]
    if require_theme_json:
        token = json.loads((package / "Content" / "sizes.json").read_bytes())["sizes"]["list.container"]
        if token != skin_list_container(definitions["localComponentDefinitions"]):
            raise ValueError(f"Content/sizes.json list.container is {token!r} but the skin is the {skin_list_container(definitions['localComponentDefinitions'])} container: the plugin and the skin must agree")
    keys = [item["key"] for item in definitions["localComponentDefinitions"]]
    local = set(keys)
    if len(local) != len(keys) or local & (SDK_TEMPLATES | BUILTINS):
        raise ValueError("duplicate, stock or shadowed component definition")
    tabs = page["tabs"]
    if [tab["tabName"] for tab in tabs] != list(SURFACES):
        raise ValueError("incorrect SynthyBoy page set or order")
    views = json.loads((ROOT / "shell-mpc/overlay/overlay_layout.json").read_bytes())["views"]
    view_names = {v["name"] for v in views}
    detected = set()
    for tab in tabs:
        name = tab["tabName"]
        components = [c["componentData"] for c in tab["componentDefinition"]["componentsData"]]
        types = {c["type"] for c in components}
        # a screen definition (lfoScreen, oscScreen ...) holds the shared items of the page: its types count for the tab
        stack = list(types)
        by_key = {d["key"]: d["value"] for d in definitions["localComponentDefinitions"]}
        while stack:
            definition = by_key.get(stack.pop())
            for child in (definition or {}).get("componentsData", []):
                child_type = child["componentData"]["type"]
                if child_type not in types:
                    types.add(child_type)
                    stack.append(child_type)
        images = {c["name"] for c in components if c["type"] == "Image" and c["data"].get("image")}
        found = {c["name"][len("Overlay Marker "):-len(" left")] for c in components
                 if c["name"].startswith("Overlay Marker ") and c["name"].endswith(" left")}
        if len(found) != 1 or not found <= view_names:
            raise ValueError(f"{name}: expected exactly one known detector view, found {sorted(found)}")
        view = next(iter(found))
        detected.add(view)
        markers = {f"Overlay Marker {view} left", f"Overlay Marker {view} right", f"Overlay Instance {view}"}
        if not any(t == SURFACES[name] for t in types) or not markers <= images or tab["qlinkBoundsData"] != []:
            raise ValueError(f"{name}: missing custom surface, detector images or unexpected stock highlight")

    if detected != view_names:
        raise ValueError(f"detector views without a tab: {sorted(view_names - detected)}")

    positions = {(t["fnKeyIndex"] + 1, t["fnKeySubIndex"] + 1) for t in tabs}
    mappings = qlinks["Screen Mode Q-Links"]["map"]
    if len(mappings) != len(tabs) or {(m["Tab"], m["SubTab"]) for m in mappings} != positions:
        raise ValueError("screen Q-Link mapping does not match the native tabs")
    if any(m["Bank Direction"] != "Row" for m in mappings):
        raise ValueError("unexpected SynthyBoy Q-Link bank layout")
    knob_names = {f"Q-Link {i}" for i in range(1, 17)}
    for knobs in [m["Q-Links"] for m in mappings] + [qlinks["Program Mode Q-Links"]]:
        if set(knobs) != knob_names or not all(type(v) == int and v >= -1 for v in knobs.values()):
            raise ValueError("invalid native Q-Link assignments")
    assets = set()
    for value in walk(page):
        if isinstance(value, str) and value.lower().endswith(".png"):
            assets.add(value)
        if not isinstance(value, dict):
            continue
        if value.get("handler") == "Show Overlay" and value.get("additionalData") not in local:
            raise ValueError(f"unresolved popup: {value.get('additionalData')}")
        if "componentData" not in value:
            continue
        item = value["componentData"]
        kind, data = item["type"], item["data"]
        if kind not in BUILTINS and kind not in local:
            raise ValueError(f"{item['name']}: unresolved or stock control {kind}")
        if kind == "Knob":
            own_strip = data.get("knobType") == "FilmStrip" and data.get("filmStrip") and data["filmStrip"] not in {"knob_uni.png", "knob_bi.png"}
            own_layers = data.get("knobType") == "RotatingImage" and data.get("foregroundImage") and data.get("backgroundImage")
            if not (own_strip or own_layers):
                raise ValueError(f"{item['name']}: custom dial artwork required")
        if kind == "Slider":
            custom_track = data.get("sliderType") == "TrackAndThumb" and data.get("thumbImage")
            custom_bar = data.get("sliderType") == "ColourBar" and all(data.get(key) for key in
                                                                       ("backgroundColour", "outlineColour", "valueColour"))
            if not (custom_track or custom_bar):
                raise ValueError(f"{item['name']}: custom slider appearance required")
        if kind == "Focus" and data.get("outlineColour") == "ffd31145":
            raise ValueError(f"{item['name']}: SDK default focus artwork")
        if kind == "Indicator" and not (data.get("onImage") and data.get("offImage") and data.get("numIndicatorsInGroup", 0) >= 2):
            raise ValueError(f"{item['name']}: Indicator needs its own lamp images and numIndicatorsInGroup >= 2 (SDK ui-reference 6.18)")
        if kind == "Button" and not (data.get("onImage") and data.get("offImage")):
            raise ValueError(f"{item['name']}: custom button artwork required")
    for name in sorted(assets):
        if Path(name).name != name:
            raise ValueError(f"expected local skin artwork: {name}")
        with Image.open(skins / name) as image:
            if image.format != "PNG":
                raise ValueError(f"invalid skin PNG: {name}")
            image.verify()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package_dir", type=Path)
    parser.add_argument("--check-display-bindings", action="store_true")
    parser.add_argument("--skin-only", action="store_true",
                        help="skip Content/{colors,sizes}.json check for skin-only packages without VST/ or Content/")
    parser.add_argument("--schema-only", action="store_true",
                        help="only the JSON Schema and semantic checks of TUI.json / Q-Links.json; package_dir is a package or a folder holding both files")
    parser.add_argument("--list-covers", action="store_true",
                        help="list every passive Label/Image overlapping an earlier touchable control without an unshared gate")
    parser.add_argument("--list-container", choices=("panel", "popup"),
                        help="the list container the package is built for: the skin must be that container's and Content/sizes.json must carry it as the token list.container")
    parser.add_argument("--list-alias-rules", action="store_true",
                        help="list B1 (modifier over non-Parameter operand) and B2 (non-empty remap missing Data with Hide) violations")
    args = parser.parse_args()
    global EXPECTED_LIST_CONTAINER
    EXPECTED_LIST_CONTAINER = args.list_container
    if args.list_covers:
        folder = args.package_dir / "Plugin Skins"
        skins = folder if folder.is_dir() else args.package_dir
        findings = Findings()
        sources = {}
        tui = load_skin_tui(skins / "TUI.json", findings, sources=sources)
        if findings.errors:
            findings.report("skin")
            return 1
        for item in find_label_covers(tui["pageData"], sources=sources):
            print(f"{item['tab']}\t{item['touchable_name']} [{item['touchable_rect']}]\t{item['cover_name']} [{item['cover_rect']}]\t{item['cover_source']}")
        return 0
    if args.list_alias_rules:
        folder = args.package_dir / "Plugin Skins"
        skins = folder if folder.is_dir() else args.package_dir
        findings = Findings()
        sources = {}
        tui = load_skin_tui(skins / "TUI.json", findings, sources=sources)
        if findings.errors:
            findings.report("skin")
            return 1
        page = tui["pageData"]
        for item in find_alias_modifier_violations(page, sources=sources):
            print(f"B1\t{item['location']}\t{item['entry_name']}\t{item['field']}\t{item['handle']}\t{item['operand']}")
        for item in find_missing_data_remaps(page, sources=sources):
            print(f"B2\t{item['location']}\t{item['entry_name']}\t{item['component_type']}\t{','.join(item['remap_keys'])}")
        return 0
    if args.schema_only:
        folder = args.package_dir / "Plugin Skins"
        findings = check_skin_schema(folder if folder.is_dir() else args.package_dir)
        print(f"skin schema: {len(findings.errors)} errors, {len(findings.warnings)} kinds of warnings")
        return 1 if findings.errors else 0
    try:
        validate_package(args.package_dir, check_live=args.check_display_bindings,
                         require_theme_json=not args.skin_only)
    except (OSError, json.JSONDecodeError, ValueError, KeyError, TypeError, AttributeError, ET.ParseError, SyntaxError) as exc:
        print(f"Invalid SynthyBoy skin: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

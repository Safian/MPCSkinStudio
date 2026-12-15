# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Revisioned offline document operations using the shared lossless skin model."""
import copy
from collections import Counter
import hashlib
import importlib.util
import json
import math
from pathlib import Path
import re
import sys
import tempfile

from skin_json import ROOT, Obj, get, read, write, has
from skin_layout import NATIVE, screen_paths, copy_resources, publish, compile_layout

sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "scripts"))
import validate_synthyboy_skin as validator
from components import style
import skin_palette


def revision(source):
    root = Path(source)
    if root.is_symlink() or not root.is_dir():
        raise ValueError("Unsafe or missing document directory")
    digest = hashlib.sha256()
    for path in sorted(root.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"Symlink not supported: {path}")
        if path.is_file():
            name = path.relative_to(root).as_posix().encode("utf-8")
            digest.update(len(name).to_bytes(8, "big") + name)
            digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def layout_format(root, generic=False):
    native = (root / NATIVE[0]).is_file() if generic else all((root / n).is_file() for n in NATIVE)
    modular = (root / "layout.json").is_file()
    if native == modular:
        raise ValueError("Ambiguous or absent layout")
    return "native" if native else "modular"


def selected(root, tab, screen, generic=False):
    """Return authoritative source path, lossless document, tab and Q-Link row."""
    if any(type(i) is not int or i < 0 for i in (tab, screen)):
        raise ValueError("Invalid screen position")
    kind = layout_format(root, generic)
    if kind == "modular":
        for ti, si, path in screen_paths(root):
            if (ti, si) == (tab, screen):
                doc = read(path)
                return path, doc, get(doc, "tui"), path, doc, get(doc, "qlinks")
    else:
        path, qpath = (root / name for name in NATIVE)
        doc = read(path)
        qdoc = read(qpath) if qpath.is_file() or not generic else None
        tabs = get(get(doc, "pageData"), "tabs")
        rows = get(get(qdoc, "Screen Mode Q-Links"), "map") if qdoc is not None else []
        matches = [t for t in tabs if (get(t, "fnKeyIndex"), get(t, "fnKeySubIndex")) == (tab, screen)]
        qmatches = [r for r in rows if (get(r, "Tab"), get(r, "SubTab")) == (tab + 1, screen + 1)]
        if len(matches) == len(qmatches) == 1:
            return path, doc, matches[0], qpath, qdoc, qmatches[0]
        if generic and len(matches) == 1 and not qmatches:
            return path, doc, matches[0], qpath, qdoc, None
    raise ValueError("Missing or ambiguous screen/Q-Link row")


def plain(value):
    """Projection only: the source retains every ordered pair and raw token."""
    if isinstance(value, Obj):
        result = {}
        for key, item in value:
            if key not in result:
                result[key] = plain(item)
        return result
    if isinstance(value, list):
        return [plain(item) for item in value]
    if isinstance(value, bool):
        return value
    if isinstance(value, int):
        return int(value)
    if isinstance(value, float):
        return float(value)
    return value


def replace(obj, key, value):
    positions = [i for i, (k, _) in enumerate(obj) if k == key]
    if len(positions) != 1:
        raise ValueError(f"Missing or ambiguous editable field: {key}")
    index = positions[0]
    obj[index] = (obj[index][0], value)


def owner_rules():
    # The same registry and family tables that the generator uses; no C++ probe.
    from components.native.tabs.tabs import FAMILIES
    registry = json.loads((ROOT / "components/native/skin-sync.json").read_text(encoding="utf-8"))
    generated = {row["tab"] for _, rows in FAMILIES for row in rows}
    instances = {item["type"] for entry in registry["components"]
                 for item in entry.get("instances", [])}
    instances.update(entry["tab_instance"]["type"] for entry in registry["components"]
                     if "tab_instance" in entry and "type" in entry["tab_instance"])
    instances.update(kind for family in validator.SCREEN_FAMILIES for kind in family)
    return generated, instances


def can_clone(entry, rules, allowed=None):
    _, instances = rules
    data = get(entry, "componentData")
    return ((allowed is None or get(data, "type") in allowed) and get(data, "type") not in instances
            and get(get(entry, "bounds"), "boundsType") == "Absolute"
            and not re.search(r"marker|sentinel|overlay instance", get(data, "name"), re.I))


def can_edit(tab, entry, rules, allowed=None):
    return get(tab, "tabName") not in rules[0] and can_clone(entry, rules, allowed)


def screen_documents(root, generic=False):
    if layout_format(root, generic) == "native":
        for tab in get(get(read(root / NATIVE[0]), "pageData"), "tabs"):
            yield int(get(tab, "fnKeyIndex")), int(get(tab, "fnKeySubIndex")), tab
    else:
        for ti, si, path in screen_paths(root):
            yield ti, si, get(read(path), "tui")


def generic_allowed(root):
    from skin_generic import editable_report
    report = editable_report(root)
    return validator.BUILTINS | {d['id'] for d in report['definitions']}


def instance_factory(source, generic=False):
    """Discover actual reusable native instance variants, with their source identity."""
    root = Path(source)
    rev = revision(root)
    rules = (set(), set()) if generic else owner_rules()
    allowed = generic_allowed(root) if generic else None
    variants = {}
    for ti, si, tab in screen_documents(root, generic):
        for index, entry in enumerate(get(get(tab, "componentDefinition"), "componentsData")):
            if not can_clone(entry, rules, allowed):
                continue
            data = get(entry, "componentData")
            rect = validator._parse_rect(get(get(entry, "bounds"), "bounds"))
            if len(rect) != 4 or not all(math.isfinite(v) for v in rect) or min(rect[2:]) <= 0:
                continue
            kind = get(data, "type")
            # The same native definition and dimensions are one variant; retain
            # the representative's real bindings and source occurrence.
            key = (kind, rect[2], rect[3], ti, si, index) if generic else (kind, rect[2], rect[3])
            variants.setdefault(key, {"type": kind, "name": get(data, "name"),
                "tab": ti, "screen": si, "index": index, "page": get(tab, "tabName"),
                "rect": list(rect), "revision": rev,
                **({"bindings": plain(get(entry, "handle remapping")) if has(entry, "handle remapping") else {},
                    "handle": get(get(data, "data"), "handleName") if has(data, "data") and has(get(data, "data"), "handleName") else None} if generic else {})})
    if revision(root) != rev:
        raise ValueError("Document changed while discovering instances")
    return {"revision": rev, "variants": sorted(variants.values(), key=lambda x: (x["type"], x["rect"][2], x["rect"][3]))}


def unique_instance(entry, entries):
    entry = copy.deepcopy(entry)
    data = get(entry, "componentData")
    base = get(data, "name")
    used = {get(get(item, "componentData"), "name") for item in entries}
    number = 1
    name = f"{base} copy {number}"
    while name in used:
        number += 1
        name = f"{base} copy {number}"
    replace(data, "name", name)
    return entry


def parameters():
    """Resolve indices via the existing host list reader, not the DSP index."""
    path = ROOT / "tools/host-param-map/host_param_map.py"
    spec = importlib.util.spec_from_file_location("studio_host_map", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    entries = module.list_entries()
    engine = {p["key"]: p for p in json.loads((ROOT / "docs/params.json").read_text(encoding="utf-8"))["params"]}
    return [{"index": index, "block": block, "symbol": symbol,
             "name": engine[symbol]["name"] if symbol in engine else symbol,
             "metadata": engine.get(symbol)}
            for index, (block, symbol) in enumerate(entries)]


def resolve_parameters(args):
    rows = parameters()
    if "indices" not in args:
        return rows
    indices = args["indices"]
    if not isinstance(indices, list) or any(type(i) is not int or not 0 <= i < len(rows) for i in indices):
        raise ValueError("Unknown host parameter index")
    return [rows[i] for i in indices]


def direct_parameter(handle):
    match = re.fullmatch(r"Parameter (\d+)", handle) if isinstance(handle, str) else None
    return int(match.group(1)) if match else None


def preview_gate(expression):
    indexed = re.fullmatch(r"IndexedEnabling/(\d+)/(\d+)/Parameter (\d+)", expression)
    ranged = re.fullmatch(r"RangedEnabling/(\d+)/(\d+)/(\d+)/Parameter (\d+)", expression)
    if indexed:
        lo, steps, param = map(int, indexed.groups())
        hi = lo
    elif ranged:
        lo, hi, steps, param = map(int, ranged.groups())
    else:
        return None
    if not 1 <= steps or not 0 <= lo <= hi < steps:
        return None
    return {"parameter": param, "min": lo, "max": hi, "steps": steps}


def font_options():
    schema=json.loads(validator.TUI_SCHEMA.read_text(encoding="utf-8"))
    fields=schema["definitions"]["textStyle"]["properties"]["font"]["properties"]
    return {"names":fields["name"]["enum"],"styles":fields["style"]["enum"]}


def qlink_directions():
    schema = json.loads(validator.QLINKS_SCHEMA.read_text(encoding="utf-8"))
    return schema["properties"]["Screen Mode Q-Links"]["properties"]["map"]["items"]["properties"]["Bank Direction"]["enum"]


def native_artboard(tab_data):
    initial = tab_data.get("initialSize")
    return validator._parse_rect(initial) if isinstance(initial,str) else (0,0,1280,628)


def project(source, tab, screen, generic=False, *, _allowed=None):
    root = Path(source)
    rev = revision(root)
    path, _, t, _, _, q = selected(root, tab, screen, generic)
    rules = (set(), set()) if generic else owner_rules()
    allowed = (_allowed if _allowed is not None else generic_allowed(root)) if generic else None
    # Reuse the validator's import resolution and geometry/remapping semantics.
    with tempfile.TemporaryDirectory() as tmp:
        native = root
        if layout_format(root, generic) == "modular":
            native = Path(tmp) / "native"
            compile_layout(root, native)
        findings = validator.Findings()
        sources = {}
        page = validator.load_skin_tui(native / NATIVE[0], findings, sources=sources, require_listed_definitions=not generic)["pageData"]
        if findings.errors:
            raise ValueError(str(findings.errors[0]))
        definitions = {}
        for definition in page["componentDefinitions"]["localComponentDefinitions"]:
            name = definition["key"]
            if name in definitions:
                raise ValueError(f"Duplicate definition {name}")
            definitions[name] = definition["value"]
    # Direct references in native tabs and definitions, without recursively
    # inflating counts for repeated instances.
    uses = Counter()
    for definition in [*definitions.values(), *(tab["componentDefinition"] for tab in page["tabs"])]:
        for entry in definition.get("componentsData", []):
            uses[entry.get("componentData", {}).get("type")] += 1
    tab_data = plain(t)
    rect = native_artboard(tab_data)
    top = get(get(t, "componentDefinition"), "componentsData")
    asset_prefix = "resources/" if layout_format(root, generic) == "modular" else ""
    nodes = []

    def walk(entries, parent, stack, remaps, gates, prefix, top_index=None, repeat=None):
        for index, entry in enumerate(entries):
            if len(nodes) >= 20000:
                raise ValueError("Expanded preview node budget exceeded")
            cd, bounds = entry["componentData"], entry["bounds"]
            name, kind = cd["name"], cd["type"]
            box = validator._resolve_rect(parent, bounds)
            if len(box) != 4 or not all(math.isfinite(v) for v in box):
                raise ValueError("Invalid preview bounds")
            node_id = f"{prefix}/{index}"
            rmap = [(m["key"], m["value"]) for m in entry.get("handle remapping", {}).get("map", [])]
            def increment(value):
                return validator._apply_increment(value, repeat) if repeat is not None else value
            remap = remaps + [[(k, increment(v)) for k, v in rmap]]
            all_gates = gates + [validator._apply_remap(increment(g), remap) for g in bounds.get("additionalInvalidatingHandles", [])]
            data = cd.get("data", {})
            font_height = data.get("textStyle", {}).get("font", {}).get("height")
            font_em = style.native_font_em(font_height) if not generic and isinstance(font_height, (int, float)) else None
            handle = data.get("handleName")
            resolved = validator._apply_remap(increment(handle), remap) if isinstance(handle, str) else None
            preview_gates = [preview_gate(g) for g in all_gates]
            def resolved_parameter(key):
                value = data.get(key)
                return direct_parameter(validator._apply_remap(increment(value), remap)) if isinstance(value, str) else None
            is_top = top_index is None
            owner = index if is_top else top_index
            nodes.append({"id": node_id, "name": name, "type": kind, "rect": list(box),
                          "source": path.relative_to(root).as_posix() if is_top else asset_prefix + sources.get(stack[-1], NATIVE[0]),
                          "topIndex": owner, "editable": is_top and can_edit(t, top[owner], rules, allowed),
                          "localRect": list(validator._parse_rect(bounds["bounds"])) if is_top else None,
                          "data": data, "bounds": bounds, "gates": all_gates, "fontEm": font_em,
                          "directBindingEditable": bool(generic and is_top and can_edit(t, top[owner], rules, allowed) and direct_parameter(handle) is not None),
                          "handle": resolved, "previewParameter": direct_parameter(resolved),
                          "previewMeterPeak": resolved_parameter("peakHandle"), "previewMeterRms": resolved_parameter("rmsHandle"),
                          "previewGates": [g for g in preview_gates if g is not None],
                          "unsupportedGates": sum(g is None for g in preview_gates),
                          "bindings": [{"alias": k, "value": v, "editable": bool(is_top and can_edit(t, top[owner], rules) and re.fullmatch(r"Parameter [0-9]+", v))} for k, v in rmap],
                          "definition": kind if kind in definitions else None,
                          "definitionSource": sources.get(kind),
                          "definitionReferences": uses[kind] if kind in definitions else None,
                          "definitionBackground": definitions[kind].get("backgroundData") if kind in definitions else None,
                          "preview": "group" if kind in definitions else
                          "native-primitive" if kind in validator.BUILTINS else "unsupported"})
            if kind not in definitions:
                continue
            if kind in stack or len(stack) >= 64:
                raise ValueError(f"Cyclic/deep definition {kind}")
            definition = definitions[kind]
            children = definition.get("componentsData", [])
            reps = definition.get("repeats")
            if isinstance(reps, int) and reps > 0:
                if reps > 20000:
                    raise ValueError("Preview repeat budget exceeded")
                for r in range(reps):
                    for i, child in enumerate(children):
                        cb = child["bounds"]
                        _, _, width, _ = validator._parse_rect(cb["bounds"])
                        step = width * box[2] if cb.get("boundsType") == "Proportional" else width
                        walk([child], (box[0]+r*step, box[1], box[2], box[3]), stack+[kind],
                             remap, all_gates, f"{node_id}/repeat{r}/{i}", owner, r)
            else:
                walk(children, box, stack+[kind], remap, all_gates, node_id, owner)
    walk(tab_data["componentDefinition"]["componentsData"], rect, [], [], [], "root")
    coverage = {}
    if generic:
        for node in nodes:
            ids = {node[k] for k in ('previewParameter','previewMeterPeak','previewMeterRms') if node[k] is not None}
            ids.update(g['parameter'] for g in node['previewGates'])
            for index in sorted(ids):
                coverage.setdefault(index, []).append({'node':node['id'],'control':node['name'],'topIndex':node['topIndex']})
    palette = {} if generic else skin_palette.info(root)
    if revision(root) != rev:
        raise ValueError("Document changed while projecting")
    return {"revision": rev, "tab": tab, "screen": screen, "name": get(t, "tabName"),
            "rect": list(rect), "assetRoot": str(root / "resources" if layout_format(root, generic) == "modular" else root),
            "background": tab_data["componentDefinition"].get("backgroundData"),
            "editablePage": get(t, "tabName") not in rules[0],
            "nodes": nodes, "qlinks": plain(q), "qlinkDirections": qlink_directions(),
            "palette": palette, "fidelity": "static-projection",
            **({"functionCoverage":[{"index":index,"controls":controls} for index,controls in sorted(coverage.items())]} if generic else {})}


def apply_edits(source, output, expected, tab, screen, edits, generic=False):
    """Publish a new snapshot only; original is never modified or overwritten."""
    root = Path(source)
    if revision(root) != expected:
        raise ValueError("Stale document revision")
    if not isinstance(edits, list) or not edits or not all(isinstance(e, dict) for e in edits):
        raise ValueError("Expected nonempty edit batch")
    structural = {"duplicateInstance", "removeInstance", "reorderInstance", "insertInstance"}
    if any(e.get("op") in structural for e in edits) and len(edits) != 1:
        raise ValueError("Structural edits require a single operation per revision")
    if generic and any(e.get('op') not in structural | {'setBounds', 'setLabelText', 'setLabelColourValue', 'setLabelFont', 'setQLinkDirection', 'setBackgroundColour', 'setQLink', 'setBinding', 'setDirectBinding'} for e in edits):
        raise ValueError('Operation requires verified plugin metadata')
    rules = (set(), set()) if generic else owner_rules()
    allowed = generic_allowed(root) if generic else None
    needs_host = any(e.get("op") in ("setQLink", "setBinding", "setDirectBinding") for e in edits)
    if generic and needs_host:
        from skin_generic import editable_report
        host = {row['index']:row for row in editable_report(root)['parameters']}
    else:
        host = {row['index']:row for row in parameters()} if needs_host else {}

    def generate(stage):
        copy_resources(root, stage)
        if revision(stage) != expected or revision(root) != expected:
            raise ValueError("Document changed during staging")
        path, doc, t, qpath, qdoc, q = selected(stage, tab, screen, generic)
        entries = get(get(t, "componentDefinition"), "componentsData")
        touched = set()
        palette_ops = {"setPaletteRole", "setPalettePreset", "importPalette"}
        palette_edits = [e for e in edits if e.get("op") in palette_ops]
        if palette_edits:
            skin_palette.apply(stage, palette_edits)
        for edit in edits:
            op = edit["op"]
            if op in palette_ops:
                continue
            if op == 'setBackgroundColour' and generic:
                value = edit['colour']
                if not isinstance(value, str) or not re.fullmatch(r'[0-9a-fA-F]{8}', value):
                    raise ValueError('Expected eight-digit ARGB colour')
                background = get(get(t, 'componentDefinition'), 'backgroundData')
                for state in ('focussed', 'unfocussed'):
                    block = get(background, state)
                    if get(block, 'colour') != value.lower():
                        replace(block, 'colour', value.lower())
                        touched.add(path)
                continue
            if op == "setQLinkDirection":
                if q is None:
                    raise ValueError('Q-Link row unavailable')
                direction = edit["direction"]
                if direction not in qlink_directions():
                    raise ValueError("Invalid Q-Link direction")
                if get(q, "Bank Direction") != direction:
                    replace(q, "Bank Direction", direction)
                    touched.add(qpath)
                continue
            if op == "setQLink":
                slot, value = edit["slot"], edit["parameter"]
                if type(slot) is not int or not 1 <= slot <= 16 or type(value) is not int or (value != -1 and value not in host) or q is None:
                    raise ValueError("Invalid Q-Link assignment")
                links = get(q, "Q-Links")
                key = f"Q-Link {slot}"
                if get(links, key) != value:
                    replace(links, key, value)
                    touched.add(qpath)
                continue
            if op == "insertInstance":
                if get(t, "tabName") in rules[0]:
                    raise ValueError("Generated tab is read-only")
                ref = edit["template"]
                _, _, origin, _, _, _ = selected(stage, ref["tab"], ref["screen"], generic)
                source_entries = get(get(origin, "componentDefinition"), "componentsData")
                index = ref["index"]
                if type(index) is not int or not 0 <= index < len(source_entries) or not can_clone(source_entries[index], rules, allowed):
                    raise ValueError("Invalid or protected factory template")
                entry = unique_instance(source_entries[index], entries)
                # Insert before the first trailing protected layer, preserving
                # the order of all existing generated/protocol-owned nodes.
                position = len(entries)
                while position > 0 and not can_edit(t, entries[position - 1], rules, allowed):
                    position -= 1
                entries.insert(position, entry)
                touched.add(path)
                index = position
            elif op not in structural | {"setBounds", "setBinding", "setLabelText", "setLabelColour", "setLabelColourValue", "setLabelFont", "setDirectBinding"}:
                raise ValueError("Unsupported edit operation")
            if op != "insertInstance":
                index = edit["index"]
            if type(index) is not int or not 0 <= index < len(entries):
                raise ValueError("Invalid component index")
            entry = entries[index]
            if not can_edit(t, entry, rules, allowed):
                raise ValueError("Generated or protocol-owned component is read-only")
            if op == "removeInstance":
                entries.pop(index)
                touched.add(path)
                continue
            if op == "reorderInstance":
                target = edit["target"]
                if type(target) is not int or not 0 <= target < len(entries):
                    raise ValueError("Invalid target index")
                if not all(can_edit(t, item, rules, allowed)
                           for item in entries[min(index, target):max(index, target) + 1]):
                    raise ValueError("Cannot cross a generated or protocol-owned layer")
                if target != index:
                    entries.insert(target, entries.pop(index))
                    touched.add(path)
                continue
            if op == "duplicateInstance":
                entry = unique_instance(entry, entries)
                entries.insert(index + 1, entry)
                touched.add(path)
            if op == "setDirectBinding":
                if not generic:
                    raise ValueError("Direct binding editing requires generic mode")
                value = edit["parameter"]
                data = get(get(entry, "componentData"), "data")
                if type(value) is not int or value not in host or direct_parameter(get(data, "handleName")) is None:
                    raise ValueError("Unknown observed parameter or unsupported direct handle")
                if get(data, "handleName") != f"Parameter {value}":
                    replace(data, "handleName", f"Parameter {value}")
                    touched.add(path)
                continue
            if op == "setBinding":
                alias, value = edit["alias"], edit["parameter"]
                if type(value) is not int or value not in host:
                    raise ValueError("Unknown host parameter")
                mapping = get(get(entry, "handle remapping"), "map")
                matches = [item for item in mapping if get(item, "key") == alias]
                if len(matches) != 1 or not re.fullmatch(r"Parameter [0-9]+", get(matches[0], "value")):
                    raise ValueError("Only direct parameter aliases are editable")
                previous = get(matches[0], "value")
                old_index = int(previous.split()[-1])
                if old_index not in host or (not generic and host[old_index]["block"] != host[value]["block"]):
                    raise ValueError("Cannot change the binding's host parameter block")
                if previous != f"Parameter {value}":
                    replace(matches[0], "value", f"Parameter {value}")
                    touched.add(path)
                continue
            if op in ("setLabelText", "setLabelColour", "setLabelColourValue", "setLabelFont"):
                cd = get(entry, "componentData")
                if get(cd, "type") != "Label":
                    raise ValueError("Only an editable native label owns these properties")
                data = get(cd, "data")
                if op == "setLabelFont":
                    options=font_options()
                    name,style_name,height=edit.get("name"),edit.get("style"),edit.get("height")
                    if not generic or name not in options["names"] or style_name not in options["styles"] or type(height) not in (int,float) or not math.isfinite(height) or not 1<=height<=256:
                        raise ValueError("Invalid generic font properties")
                    font=get(get(data,"textStyle"),"font")
                    for key,val in (("name",name),("style",style_name),("height",height)):
                        if get(font,key)!=val:
                            replace(font,key,val)
                            touched.add(path)
                elif op == "setLabelText":
                    value = edit["text"]
                    if not isinstance(value, str) or len(value) > 256 or not has(data, "text") or get(data, "type") != "Text":
                        raise ValueError("Only existing static text is editable")
                    if get(data, "text") != value:
                        replace(data, "text", value)
                        touched.add(path)
                else:
                    text_style = get(data, "textStyle")
                    if op == 'setLabelColourValue':
                        colour = edit['colour']
                        if not generic or not isinstance(colour, str) or not re.fullmatch(r'[0-9a-fA-F]{8}', colour):
                            raise ValueError('Expected generic eight-digit ARGB colour')
                        colour = colour.lower()
                    else:
                        palette = skin_palette.load(stage)
                        colour = f"{style.opacity('opaque'):02x}" + palette["colors"][edit["role"]][1:]
                    if get(text_style, "colour") != colour:
                        replace(text_style, "colour", colour)
                        touched.add(path)
                continue
            bounds = get(entry, "bounds")
            if get(bounds, "boundsType") != "Absolute":
                raise ValueError("Only absolute bounds are editable at present")
            coords = edit["rect"]
            if not isinstance(coords, list) or len(coords) != 4 or any(type(v) is not int for v in coords) or min(coords[2:]) <= 0:
                raise ValueError("Expected integer x/y/width/height with positive size")
            value = " ".join(map(str, coords))
            if get(bounds, "bounds") != value:
                replace(bounds, "bounds", value)
                touched.add(path)
        if path in touched:
            write(path, doc)
        if qpath in touched and qpath != path:
            write(qpath, qdoc)
        if generic:
            from skin_generic import editable_report
            editable_report(stage)
        if revision(root) != expected:
            raise ValueError("Document changed while editing")
    publish(output, generate, root)
    return {"output": str(output), "revision": revision(output), "installable": False}


def export_document(source, output, expected, mode, generic=False):
    """Export an exact source snapshot or compiled native layout without overwrite."""
    root = Path(source)
    if mode not in ("source", "native"):
        raise ValueError("Unsupported export format")
    if revision(root) != expected:
        raise ValueError("Stale document revision")
    layout_format(root, generic)

    def generate(stage):
        with tempfile.TemporaryDirectory() as tmp:
            snapshot = Path(tmp) / "source"
            snapshot.mkdir()
            copy_resources(root, snapshot)
            if revision(snapshot) != expected or revision(root) != expected:
                raise ValueError("Document changed during export")
            if mode == "native" and (not generic or layout_format(snapshot, generic) == 'modular'):
                compiled = Path(tmp) / "native"
                compile_layout(snapshot, compiled)
                copy_resources(compiled, stage)
            else:
                copy_resources(snapshot, stage)
    publish(output, generate, root)
    return {"output": str(output), "revision": revision(output), "format": layout_format(Path(output), generic)}

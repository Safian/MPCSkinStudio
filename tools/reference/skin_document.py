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
import shutil
import sys
import tempfile

from skin_json import ROOT, Obj, get, read, write, has, put, from_plain
from skin_layout import NATIVE, screen_paths, copy_resources, publish, compile_layout

sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "scripts"))
import validate_synthyboy_skin as validator
from components import style
import skin_palette
import skin_reference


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
        t, qdoc, q = _native_selection(get(get(doc, "pageData"), "tabs"), qpath, tab, screen, generic)
        return path, doc, t, qpath, qdoc, q
    raise ValueError("Missing or ambiguous screen/Q-Link row")


def _native_selection(tabs, qpath, tab, screen, generic):
    qdoc = read(qpath) if qpath.is_file() or not generic else None
    rows = get(get(qdoc, "Screen Mode Q-Links"), "map") if qdoc is not None else []
    matches = [t for t in tabs if (get(t, "fnKeyIndex"), get(t, "fnKeySubIndex")) == (tab, screen)]
    qmatches = [r for r in rows if (get(r, "Tab"), get(r, "SubTab")) == (tab + 1, screen + 1)]
    if len(matches) == len(qmatches) == 1:
        return matches[0], qdoc, qmatches[0]
    if generic and len(matches) == 1 and not qmatches:
        return matches[0], qdoc, None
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
    # Screens the generator emits are editable: the skin file is the source once the owner edits it,
    # and a regeneration overwrites those edits (the shared-definition note says so). Only the
    # protocol-owned instance types below stay read-only.
    generated = set()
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


_PARAMETERS = []


_PLAIN = {"on": False}
PLAIN_COUNT = 4096   # the highest skin parameter index the MPC XL accepts is 4095 (components/AGENTS.md, host parameter numbers)


def plain_parameters(on):
    """A skin of no known plugin: parameters are bare host indices (`Parameter N`), with no name, range or block of any plugin."""
    _PLAIN["on"] = bool(on)
    _PARAMETERS.clear()
    _METADATA.clear()


def parameters():
    """Resolve indices via the existing host list reader, not the DSP index (read once: the host list does not change while the process runs)."""
    if not _PARAMETERS:
        _PARAMETERS.extend([{"index": i, "block": "plugin", "symbol": f"Parameter {i}", "name": f"Parameter {i}", "metadata": None}
                            for i in range(PLAIN_COUNT)] if _PLAIN["on"] else _read_parameters())
    return _PARAMETERS


def _read_parameters():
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


_METADATA = {}


_ENGINE = {}
_OFFSETS = {}


def _template_group(symbol, screen, templates, style="kit"):
    """One native handle group: `symbol` + i edits the engine key templates[i] (None = a pure UI state with no engine parameter) of the instance the open `screen` shows ({n}).
    A template may carry options after `|`: octave (the handle holds the octave of the transpose), int (shown as a whole number), name:TEXT (host name), drawn (LFO shape 12).
    `style` is the host display rule of the group: "kit" = overlay/ui_bind.h formatValue (value with unit), "plain" = synthyboy::valueToText (decimals, no unit)."""
    return {"symbol": symbol, "screen": re.compile(screen), "templates": templates if callable(templates) else tuple(templates), "style": style}


def _suffixes(prefix, suffixes):
    return [f"{prefix}.{s}" if s else None for s in suffixes]


# shell-mpc/overlay/env_ui.h kNativeScalarIds: the native Env editor field n edits this parameter of the selected envelope.
_ENV_FIELDS = ("attack", "decay", "sustain", "release", "attack_curve", "decay_curve", "release_curve", "delay", "hold", "units", "legato_inverted")
# shell-mpc/native_lfo_controls.h kSuffixes: LFO field -> engine suffix of the selected LFO (kAction, kLayout are UI state).
_LFO_SUFFIXES = ("shape", "style", "smooth", "smooth_time", None, None, "rate", "division", "fade_in", "sync", "sync_type", "sync_type", "phase", "delay",
                 "host", "direction", "swing", "stereo", "mono", "stereo", "keytrack_transpose", "keytrack_tune", "sync")   # shell-mpc/native_lfo_controls.h kTiming (22) is the sync value over four
# shell-mpc/native_filter_controls.h FilterSlot order; the slots after FilterStyle are the curve editor (no engine parameter) and the action.
_FILTER_SUFFIXES = ("on", "cutoff", "resonance", "drive", "mix", "keytrack", "env1", "var", "comb_offset", "blend", None,
                    "formant.x", "formant.y", "formant.transpose", "formant.resonance", "formant.spread", "clean_mode", "model", "style") + (None,) * 9
# shell-mpc/native_osc_controls.h AbcSetting order bound by overlay/osc_ui.h abcNativeField / bindFull (Wavetable layout; AbcType and AbcOctave carry
# remapped values, AbcSource/AbcUnisonDetail/AbcOffset are buttons, AbcDirection/AbcPitch are Granular-only panel slots).
_OSC_TYPE_ORDER = (0, 4, 1, 2, 3, 5)
_OSC_ABC_SUFFIXES = ("type|typeorder", "wavetable", "transpose|octave", "tune", None, "unison.voices|int|name:VOICES", "unison.detune", "warp.type", "warp.amount", "warp2.type", "warp2.amount",
                     "frame", "phase", "random_phase", None, None, None, "transpose", "tune", "pitch_coarse", "pitch_track")
# synthyboy_mpc.cpp effGetParamDisplay: kOscSettings/kOscAbcSettings AbcOctave prints "%+d" of the octave (nativeSettingsValue: (octave + 4) / 8), AbcUnisonCount "%d", AbcSource the source label
# (the wavetable name on the Wavetable layout; a file name for the other types is runtime content).
# overlay/osc_ui.h bindExtras: the extras sit on the settings slots of native_osc_controls.h kAbcExtraSlot (page buttons have no parameter).
_OSC_EXTRA_SUFFIXES = (None, "unison.blend", "warp.phase", "warp2.phase", None, None, None, None, None, "multi.vel_track", "unison.voices",
                       "gran.rand_length", "gran.rand_pan", None, None, "gran.rand_level", "multi.vel_override", "gran.loop_grains", "lowest_only")
# overlay/osc_ui.h bindFull (Noise): the settings slots from kSubSettings (7) in bind order, skipping the panel's Filter/Stereo already bound.
_NOISE_SETTING_SUFFIXES = (None,) * 7 + ("type", "sample", "filter", "stereo", "pitch", "fine", "keytrack", "env1", "filter_blend", "phase", "random_phase", "loop")
# native_play_osc.h playoscui::Field (Power, Route, First, Second, Pan, Level) per source, overlay/osc_ui.h compactNativeItems.
_PLAY_OSC = [None] + [t for source in range(1, 6)
                      for t in (_suffixes("osc%d" % source if source < 5 else "noise", ("on", "destination", "sample" if source == 5 else "type",
                                                                                         "filter" if source == 5 else "wavetable", "pan", "level")))]
def _active_mod_slots():
    """The slots the matrix lists right after loading the photo preset: those with a source and a target, in slot order (overlay/mod_ui.h matrix_.setSlotData / activeSlots)."""
    preset = photo_preset()
    return [slot for slot in range(1, 65) if preset.get(f"mod{slot:02d}.source", 0) > 0 and preset.get(f"mod{slot:02d}.destination", 0) > 0]


def _mod_row_templates():
    """native_mod_controls.h: kModFields + row * kRowFields + (Amount, Polarity, Bypass) edit the engine parameters of the slot the row shows (the first seven active slots, "All" mode)."""
    slots = _active_mod_slots()[:7] + [0] * 7
    return [f"mod{slot:02d}.{field}" + ("|modamount" if field == "amount" else "") if slot else None for slot in slots[:7] for field in ("amount", "bipolar", "bypass")]


_FX_MODULES = ("chorus", "compressor", "delay", "distortion", "eq", "fxfilter", "flanger", "phaser", "reverb", "hyperdim", "utility", "bode", "convolve")   # core/src/fx_types.cpp kTypes: type t is module t - 1
_FX_SHORT = {}


def _fx_short_names():
    """core/src/fx_types.cpp kTypes: the short name each chain tile shows."""
    if not _FX_SHORT:
        source = (ROOT / "core/src/fx_types.cpp").read_text(encoding="utf-8")
        for name, short, prefix in re.findall(r'\{ "([^"]+)", "([^"]+)", "([a-z]+)" \}', source[source.index("kTypes["):]):
            _FX_SHORT[prefix] = (name, short)
    return _FX_SHORT


def fx_state():
    """The chain of the FX tab at the photo preset: the modules of instance 0 that are on and in rack Main, in chain order (fx.order.N: the module at position N; core/include/synthyboy/fx_rack.h
    fxRacks), the first one selected (overlay/fx_ui.h selectedSlot_ = 0)."""
    parameter_metadata(-1)
    preset = photo_preset()
    value = lambda key: preset.get(key, _ENGINE[key]["default"])
    cards = []
    for position in range(1, 17):
        module = int(value(f"fx.order.{position}"))
        if module < len(_FX_MODULES) and value(f"{_FX_MODULES[module]}.on") >= 0.5 and int(value(f"{_FX_MODULES[module]}.rack")) == 0:
            name, short = _fx_short_names()[_FX_MODULES[module]]
            cards.append({"item": module, "type": module + 1, "prefix": _FX_MODULES[module], "name": name, "short": short})
    return {"cards": cards, "selected_kind": cards[0]["prefix"] if cards else "distortion"}


# shell-mpc/ui/fx_layout.h Layout "Distortion": the dial slots 0 .. 2 of the panel grid are DRIVE, MIX, LEVEL (shell-mpc/overlay/fx_editor_model.h slotControl); the other effects are not derived yet.
_FX_PANEL = {"distortion": ("distortion.drive|name:DRIVE", "distortion.mix|name:MIX", "distortion.level|name:LEVEL")}


def _fx_panel_templates():
    return list(_FX_PANEL.get(fx_state()["selected_kind"], ()))


_NATIVE_GROUPS = (
    _template_group("kFxValueBase", r"(FX)", _fx_panel_templates),
    _template_group("kModFields", r"(Mod)", _mod_row_templates),
    _template_group("kEnvFields", r"Env (\d+)", ["env{n}.%s" % f for f in _ENV_FIELDS]),
    # synthyboy_mpc.cpp effGetParamDisplay kLfoBase branch: choice names (shape 12 reads "Drawn") or synthyboy::valueToText, never a unit.
    _template_group("kLfoBase", r"LFO (\d+)", [(f"lfo{{n}}.{s}" + ("|drawn" if s == "shape" else "")) if s else None for s in _LFO_SUFFIXES], "plain"),
    _template_group("kLfoBase", r"RND (\d+)", [f"rlfo{{n}}.{s}" if s else None for s in _LFO_SUFFIXES], "plain"),
    # synthyboy_mpc.cpp nativeFilterMenu: kFxDomainBase + kFxModel is the Filter tab's model menu (the style menu names depend on the model: unmapped).
    _template_group("kFxDomainBase", r"Filter (\d+)", ["filter{n}.model"] + [None] * 20 + ["filter{n}.style|stylenames"]),
    _template_group("kFilterValueBase", r"Filter (\d+)", [f"filter{{n}}.{s}" if s else None for s in _FILTER_SUFFIXES]),
    _template_group("kOscAbcSettings", r"Osc ([A-D])", [f"osc{{n}}.{s}" if s else None for s in _OSC_ABC_SUFFIXES]),
    _template_group("kOscSettings", r"Osc ([A-D])", [f"osc{{n}}.{s}" if s else None for s in _OSC_EXTRA_SUFFIXES]),
    _template_group("kOscSettings", r"(Noise)", [f"noise.{s}" if s else None for s in _NOISE_SETTING_SUFFIXES]),
    # native_osc_controls.h Bank::Snapshot::powerValue / routingValue: handle offset = source - 1 (B shows the open Abc source, A only Osc A, 4 is Noise).
    _template_group("kOscPower", r"Osc ([A-D])", [None, "osc{n}.on"]),
    _template_group("kOscPower", r"(Noise)", [None, None, None, None, "noise.on"]),
    _template_group("kOscRoutingBySource", r"Osc ([A-D])", ["osc{n}.destination", "osc{n}.destination"]),
    _template_group("kOscRoutingBySource", r"(Noise)", [None, None, None, None, "noise.destination"]),
    # overlay/osc_ui.h prepareNativeDetail: the Noise root page reuses value cell 0 (oscdetail::kValue) for the FilterBlend dial.
    _template_group("kOscDetail", r"(Noise)", [None, "noise.filter_blend"]),
    _template_group("kPlayOsc", r"(Play)", _PLAY_OSC),
    # native_ui_params.h kPlayOscLevel / kPlayOscPower / kPlayOscPan: the Play page's one Level, Power and Pan dial of the shown source (the page starts on Osc A).
    _template_group("kPlayOscLevel", r"(Play)", ["osc1.level"]),
    _template_group("kPlayOscPower", r"(Play)", ["osc1.on"]),
    _template_group("kPlayOscPan", r"(Play)", ["osc1.pan"]),
    # native_play_env_lfo.h Field: kPlayEnvLfo + 1 + field (Shape, Rate, Style, Sync, Stereo, Choose); StandardSync and Retrig have their own handles. The Play page starts on LFO 1 (standard, Hz).
    _template_group("kPlayEnvLfo", r"(Play)", [None, "lfo1.shape", "lfo1.rate", None, None, None, None], "plain"),   # nativePlayEnvLfoValue handles print valueToText, no unit
    _template_group("kPlayLfoStandardSync", r"(Play)", ["lfo1.sync"], "plain"),
    _template_group("kPlayLfoRetrig", r"(Play)", ["lfo1.sync_type"], "plain"),
)


def _native_entry(index, screen):
    """The group entry of a native handle on the open screen: {"key", "style", "options"}; key None = a handle without an engine parameter; None = not a native handle of this screen."""
    for group in _NATIVE_GROUPS:
        match = group["screen"].fullmatch(str(screen))
        offset = _OFFSETS.get(group["symbol"], {}).get(index, -1)   # handles without a host index are absent from the list, so the index is not base + offset
        if not match or offset < 0:
            continue
        templates = group["templates"]() if callable(group["templates"]) else group["templates"]
        if 0 <= offset < len(templates):
            number = match.group(1)
            number = "ABCD".index(number) + 1 if number in "ABCD" else number
            template = templates[offset]
            if template is None:
                return {"key": None, "style": group["style"], "options": ()}
            key, *options = template.format(n=number).split("|")
            return {"key": key, "style": group["style"], "options": tuple(options)}
    return None


def _filter_style_names(model):
    """shell-mpc/ui/choice_names.h filterStyleNames: the style names of the eight classic filter models, None for the collection models (their engine names are used)."""
    source = (ROOT / "shell-mpc/ui/choice_names.h").read_text(encoding="utf-8")
    arrays = {m.group(1): re.findall(r'"([^"]*)"', m.group(2)) for m in re.finditer(r"const char\* const (\w+)\[\d+\] = \{([^}]*)\}", source)}
    for match in re.finditer(r"((?:case \d+:\s*)+)return (\w+);", source[source.index("filterStyleNames"):]):
        if model in map(int, re.findall(r"case (\d+):", match.group(1))):
            return arrays.get(match.group(2))
    return None


# shell-mpc/play_params.h slots(): the eight knobs of each Play group; a proxy IS the real parameter of the selected instance (the selectors start at Osc A / Env 1 / LFO 1).
_PLAY_SLOTS = (("frame", "unison.voices", "unison.detune", "unison.blend", "phase", "random_phase", "pan", "level"),
               ("attack", "hold", "decay", "sustain", "release", "attack_curve", "decay_curve", "release_curve"),
               ("rate", "fade_in", "delay", "smooth_time", "smooth", "sync", "sync_type", "division"))
_PLAY_PREFIX = ("osc1", "env1", "lfo1")


def _play_proxy_key(index, screen):
    """The engine key behind a host Play proxy (block "play": 3 selectors, then 8 proxies per group; synthyboy_mpc.cpp playProxyOf) on the Play screen."""
    if str(screen) != "Play":
        return None
    row = parameters()[index] if 0 <= index < len(parameters()) else None
    if not row or row["block"] != "play" or not row["symbol"].isdigit() or int(row["symbol"]) < 3:
        return None
    group, slot = divmod(int(row["symbol"]) - 3, 8)
    return f"{_PLAY_PREFIX[group]}.{_PLAY_SLOTS[group][slot]}" if group < 3 else None


def parameter_metadata(index, screen=None):
    """Engine metadata of a host parameter; native UI-state handles resolve through the open screen (`_NATIVE_GROUPS`)."""
    if not _METADATA:
        rows = parameters()
        _METADATA.update({row["index"]: row["metadata"] for row in rows if row["metadata"]})
        _METADATA.setdefault(-1, None)
        _ENGINE.update({q["key"]: q for q in json.loads((ROOT / "docs/params.json").read_text(encoding="utf-8"))["params"]})
        for row in rows:
            match = re.fullmatch(r"(k\w+)(?: \+ (\d+))?", row["symbol"])
            if match:
                _OFFSETS.setdefault(match.group(1), {})[row["index"]] = int(match.group(2) or 0)
    proxy = _play_proxy_key(index, screen)
    if proxy in _ENGINE:
        return {**_ENGINE[proxy], "play": True}   # effGetParamDisplay prints a proxy with synthyboy::valueToText: plain, no unit
    entry = _native_entry(index, screen)
    if not entry or not entry["key"]:
        return _METADATA.get(index)
    meta = _ENGINE.get(entry["key"])
    if meta and "octave" in entry["options"]:
        # the handle value is (octave + 4) / 8 with octave = transpose / 12 truncated (osc_ui.h nativeSettingsValue)
        meta = {**meta, "min": -4, "max": 4, "default": 0, "scale": "stepped", "unit": "none", "decimals": 0,
                "choices": [f"{o:+d}" for o in range(-4, 5)], "from_plain": lambda plain: int(plain / 12)}
    if meta and "typeorder" in entry["options"]:
        # osc_ui.h nativeSettingsValue: the TYPE handle is the position in native_osc_controls.h kTypeChoices (Sub last) over 5
        meta = {**meta, "min": 0, "max": 5, "default": 0, "choices": [meta["choices"][c] for c in _OSC_TYPE_ORDER], "from_plain": lambda plain: _OSC_TYPE_ORDER.index(int(round(plain)))}
    if meta and "stylenames" in entry["options"]:
        names = _filter_style_names(int(photo_preset().get(entry["key"].replace("style", "model"), _ENGINE[entry["key"].replace("style", "model")]["default"])))
        if names:
            meta = {**meta, "choices": names}
    if meta and "drawn" in entry["options"] and meta.get("choices"):
        meta = {**meta, "choices": [*meta["choices"][:-1], "Drawn"]}
    return meta


_LINES = {}


def _text_lines():
    """shell-mpc/native_text.h enum Line: line name -> (host symbol, offset). The lines before kLegacyLines sit at kNativeText + value, the others at kDrawText + (value - kLegacyLines)."""
    if not _LINES:
        source = (ROOT / "shell-mpc/native_text.h").read_text(encoding="utf-8")
        body = re.sub(r"//[^\n]*", "", source[source.index("enum Line"):source.index("kLines")])
        value, legacy = -1, None
        for item in (part.strip() for part in body.split("{", 1)[1].split(",")):
            if not item:
                continue
            name, _, expression = (piece.strip() for piece in item.partition("="))
            value = (legacy if expression == "kLegacyLines" else value + 1) if expression else value + 1
            if name == "kLegacyLines":
                legacy = value
            _LINES[name] = ("kNativeText", value) if legacy is None else ("kDrawText", value - legacy)
    return _LINES


# overlay/filter_ui.h publishNativeTexts: the page title, and the block names (the MAIN group is active right after loading, the others dim); mod_ui.h: "%d / %d SLOTS".
_START_TEXTS = (
    (re.compile(r"Filter (\d+)"), {"FilterTitle": "FILTER {n}", "FilterBlockActive0": "MAIN", "FilterBlock1": "TRACK", "FilterBlock2": "OUT"}),
)


def start_values(screen):
    """Normalized start values of native handles right after the photo preset is loaded: {host index: value}. Derived from the C++ publishers (cited per entry)."""
    parameter_metadata(-1, screen)   # fills _ENGINE
    by_name = {row["symbol"]: row["index"] for row in parameters()}
    out = {}
    # The power handles follow the engine (native_osc_controls.h Bank::Snapshot::powerValue): a key the preset does not store keeps the engine default (noise.on is off), which wins over a stale device-state capture.
    for index, offset in _OFFSETS.get("kOscPower", {}).items():
        meta = parameter_metadata(index, screen)
        if meta and meta.get("key", "").endswith(".on"):
            out[index] = normalized_default(meta, photo_preset().get(meta["key"], meta["default"]))
    if str(screen) == "Mod":
        # native_mod_controls.h: kModRows + row = the slot of the row / 64; kModNavigation + 4 + 3 * row (+1) hold the source / target choice, shown as their names (draw_text)
        for row, slot in enumerate(_active_mod_slots()[:7]):
            for name, value in ((f"kModRows + {row}" if row else "kModRows", slot / 64),):
                if name in by_name:
                    out[by_name[name]] = value
    if str(screen) == "Play":
        # native_play_osc.h Bank::frame: Osc A (source 1) on its wave layout is frame 1 of kLastView (9); native_play_env_lfo.h View: LfoHz (1) of LastView (6)
        for name, value in (("kPlayOsc", 1 / 9), ("kPlayEnvLfo", 1 / 6)):
            if name in by_name:
                out[by_name[name]] = value
        # the fields of source 1 (Osc A) hold the real parameters of osc1 (nativePlayOscValue): the preset value, else the engine default, a stale device capture must not win
        for offset in range(1, 7):
            name = f"kPlayOsc + {offset}"
            meta = parameter_metadata(by_name[name], "Play") if name in by_name else None
            if meta and meta.get("key"):
                stored = photo_preset().get(meta["key"], meta["default"])
                out[by_name[name]] = normalized_default(meta, meta["from_plain"](stored) if "from_plain" in meta else stored)
    if str(screen) == "FX":
        # synthyboy_mpc.cpp: kFxEditorPower is the power of the open panel's effect, kFxCpu + 9 reports a page with one row of controls (native_fx_cpu.h); both are exact 0/1
        for name in ("kFxEditorPower", "kFxCpu + 9"):
            if name in by_name:
                out[by_name[name]] = 1.0
        cards = fx_state()["cards"]
        # native_fx_chain.h State::cell / Bank::value: View = mode / 2 (CanAdd while fewer than eight tiles), Count = n / 8, Select / Selected + slot = 1 for the open tile, Power + slot = on, Icon + slot = type / 16
        values = {"kFxChain": 0.5 if len(cards) < 8 else 1.0, "kFxChain + 1": len(cards) / 8}
        for slot, card in enumerate(cards):
            values.update({f"kFxChain + {2 + slot}": 1.0 if slot == 0 else 0.0, f"kFxChain + {10 + slot}": 1.0, f"kFxChain + {18 + slot}": card["type"] / 16,
                           f"kFxChain + {26 + slot}": 1.0 if slot == 0 else 0.0})
        if cards:
            # native_fx_header.h State::value: Source = (item + 1) / 32, Layout = EffectPanel (1) / 2, Power, the tab count over kTabCountTop, the gates (HasSelection, the two choice gates of the Distortion page);
            # CanMoveLeft / CanMoveRight: the module has a neighbour in the rack order (instance 0 lists all sixteen modules)
            values.update({"kFxHeader": (cards[0]["item"] + 1) / 32, "kFxHeader + 1": 0.5, "kFxHeader + 2": 1.0, "kFxHeader + 16": 0.25, "kFxHeader + 25": 1.0,
                           "kFxHeader + 9": 1.0, "kFxHeader + 10": 1.0})
            if cards[0]["prefix"] == "distortion":
                values.update({"kFxHeader + 26": 1.0, "kFxHeader + 27": 1.0})
                # native_fx_cells.h fxSlotKind: the dial slots of the page report kFxSlotUniDial (1) over kFxSlotKindLast (4)
                values.update({("kFxKindBase" if slot == 0 else f"kFxKindBase + {slot}"): 1 / 4 for slot in range(3)})
        for name, value in values.items():
            if name in by_name:
                out[by_name[name]] = value
    match = re.fullmatch(r"Filter (\d+)", str(screen))
    if match:
        model = int(photo_preset().get(f"filter{match.group(1)}.model", _ENGINE[f"filter{match.group(1)}.model"]["default"]))
        styles = _filter_style_names(model)
        for name, value in (
                # overlay/filter_ui.h publishNativeControls: indicators[0] = dual 0 | power 2 | kFilterDualAvailableBit; the host reads (bits & 3) / 3 on the indicator and bit 4 on kFilterDualAvailable
                ("kFilterIndicatorBase", 2 / 3), ("kFilterDualAvailable", 1.0),
                # synthyboy_mpc.cpp nativeFilterStyleMode: 1.0 selector when the model has several styles, 0.5 passive label
                ("kFxDomainBase + 22", 1.0 if styles is None or len(styles) > 1 else 0.5)):
            if name in by_name:
                out[by_name[name]] = value
    return out


_MOD_SOURCES = []


def _mod_source_names():
    """core/src/modulation.cpp kSources: the display name of the modulation source with choice value i + 1."""
    if not _MOD_SOURCES:
        source = (ROOT / "core/src/modulation.cpp").read_text(encoding="utf-8")
        body = source[source.index("kSources[kNumModSources]"):source.index("int findIndexByKey")]
        _MOD_SOURCES.extend(re.findall(r'\{\s*"[a-z_0-9]+",\s*"([^"]+)",\s*(?:true|false)\s*(?:,\s*(?:true|false)\s*)?\}', body))
    return _MOD_SOURCES


def _mod_source_name(choice):
    """overlay/mod_ui.h sourceName: a macro answers with the name the preset gave it (content.macro_names), the others with the table name."""
    names = _mod_source_names()
    name = names[choice - 1] if 1 <= choice <= len(names) else ""
    macro = re.fullmatch(r"Macro (\d+)", name)
    if macro:
        given = _macro_names()
        index = int(macro.group(1)) - 1
        if index < len(given) and given[index]:
            return given[index]
    return name


def _macro_names():
    path = Path(__file__).with_name("reference_state") / "808_boom.sbpreset"
    return json.loads(path.read_text(encoding="utf-8"))["state"]["content"].get("macro_names", []) if path.is_file() else []


def _mod_destination_name(choice):
    """core/src/modulation.cpp: the k-th modulatable parameter of the table is destination k (overlay/mod_ui.h destName prints its name)."""
    parameter_metadata(-1)
    modulatable = [q for q in _ENGINE.values() if "modulatable" in q.get("flags", [])]
    return modulatable[choice - 1]["name"] if 1 <= choice <= len(modulatable) else ""


def _mod_texts():
    """The texts of the Mod page at its start state: the slot count (mod_ui.h "%d / %d SLOTS") and the source / target name of each of the seven rows (synthyboy_mpc.cpp kModNavigation display)."""
    preset = photo_preset()
    slots = _active_mod_slots()
    out = {("kNativeText", _text_lines()["ModCount"][1]): f"{len(slots)} / 64 SLOTS"}
    for row, slot in enumerate(slots[:7]):
        base = 4 + row * 3   # nativeui::mod::kHeaderNavigation + row * kRowNavigation
        out[("kModNavigation", base)] = _mod_source_name(int(preset[f"mod{slot:02d}.source"]))
        out[("kModNavigation", base + 1)] = _mod_destination_name(int(preset[f"mod{slot:02d}.destination"]))
    return out


def _macro_texts():
    """The Macros page at its start state: kMacroText + m is the card name (overlay/macro_ui.h cardName: the preset's name in capitals, else "MACRO n") and kMacroText + 16 + m the
    target count of the macro (publishTargetCounts: "NO TARGET" / "1 TARGET" / "n TARGETS"; every slot with the macro as its source and a destination counts)."""
    preset = photo_preset()
    given = _macro_names()
    names = _mod_source_names()
    out = {}
    for m in range(16):
        out[("kMacroText", m)] = given[m].upper() if m < len(given) and given[m] else f"MACRO {m + 1}"
        source = names.index(f"Macro {m + 1}") + 1 if f"Macro {m + 1}" in names else 0
        count = sum(1 for slot in range(1, 65) if source and preset.get(f"mod{slot:02d}.source", 0) == source and preset.get(f"mod{slot:02d}.destination", 0) > 0)
        out[("kMacroText", 16 + m)] = "NO TARGET" if count == 0 else f"{count} TARGET{'' if count == 1 else 'S'}"
    return out


def _fx_texts():
    """The texts of the FX tab at its start state: the short name of every chain tile (shell-mpc/native_fx_chain.h Select + slot), the panel title (native_fx_header.h Title) and the two left-column choices of the Distortion page (Choice0 / Choice1: type and filter order, ui/fx_layout.h)."""
    state = fx_state()
    out = {("kFxChain", 2 + i): card["short"] for i, card in enumerate(state["cards"])}
    if state["cards"]:
        out[("kFxHeader", 21)] = state["cards"][0]["name"]
        out[("kFxHeader", 3)] = "MAIN"   # fxheader::Rack: the rack of the selected item (rack 0 = Main, core/include/synthyboy/fx_rack.h)
    if state["selected_kind"] == "distortion":
        preset = photo_preset()
        for offset, key in ((7, "distortion.type"), (11, "distortion.filter_order")):
            out[("kFxHeader", offset)] = _ENGINE[key]["choices"][int(preset.get(key, _ENGINE[key]["default"]))]
    return out


def _master_texts():
    """The Master page at its start state: the voice meter label "%d / %d VOICES" (synthyboy_mpc.cpp effGetParamDisplay kMasterOutput + VoiceCount; no voice sounds, the polyphony is master.polyphony)
    and the pad-pressure amount, printed as the whole percent (the same file, "Pad Pressure Amount" display; shell-mpc/pad_pressure.h kPadPressureDefaultPercent = 35)."""
    poly = int(photo_preset().get("master.polyphony", 16))
    return {("kMasterOutput", 5): f"0 / {poly} VOICES", ("pad", 1): "35"}


def draw_text(index, screen):
    """The text of a native text line on the open screen at its start state, or None."""
    parameter_metadata(index, screen)   # fills _OFFSETS
    lines = _text_lines()
    for pattern, texts in _START_TEXTS:
        match = pattern.fullmatch(str(screen))
        if match:
            for name, text in texts.items():
                symbol, offset = lines[name]
                if _OFFSETS.get(symbol, {}).get(index) == offset:
                    return text.format(n=match.group(1))
    if str(screen) == "FX" and skin_reference.find("FX") is not None:
        parameter_metadata(-1)
        for (symbol, offset), text in _fx_texts().items():
            if _OFFSETS.get(symbol, {}).get(index) == offset or (offset == 0 and False):
                return text
    if str(screen) == "Master" and skin_reference.find("Master") is not None:
        for (symbol, offset), text in _master_texts().items():
            if symbol == "pad":
                if any(row["index"] == index and row["block"] == "pad" and row["symbol"] == str(offset) for row in parameters()):
                    return text
            elif _OFFSETS.get(symbol, {}).get(index) == offset:
                return text
    if str(screen) in ("Mod", "Macros") and skin_reference.find(str(screen)) is not None:
        for (symbol, offset), text in (_mod_texts() if str(screen) == "Mod" else _macro_texts()).items():
            if _OFFSETS.get(symbol, {}).get(index) == offset:
                return text
    return None


_FILTER_FORMATTED = ("cutoff", "resonance", "drive", "mix", "keytrack", "var", "comb_offset", "blend", "formant.x", "formant.y", "formant.transpose",
                     "formant.resonance", "formant.spread", "bus1_send", "bus2_send", "level", "pan")


def _formatted_native_key(key):
    """shell-mpc/synthyboy_mpc.cpp formattedNativeValueByKey: the direct engine parameters of the native Mixer and Filter pages print through uibind::formatValue (with unit)."""
    if key in ("master.volume", "bus1.level", "bus2.level"):
        return True
    match = re.fullmatch(r"(?:osc[1-4]|noise)\.(level|pan|bus1_send|bus2_send)", key)
    if match:
        return True
    match = re.fullmatch(r"filter[12]\.(.+)", key)
    return bool(match and match.group(1) in _FILTER_FORMATTED)


def value_format(index, screen, meta):
    """The host display rule of a Value label (synthyboy_mpc.cpp effGetParamDisplay): the style of its handle group, or the plain engine text of a direct parameter."""
    entry = _native_entry(index, screen)
    style = entry["style"] if entry and entry["key"] else ("kit" if _formatted_native_key(meta.get("key", "")) else "plain")
    if meta.get("play"):
        style = "plain"
    if entry and "int" in entry["options"]:
        style = "int"
    if entry and "modamount" in entry["options"]:
        style = "modamount"
    voice = re.fullmatch(r"voicectl\.s\d+\.(pan|detune|cutoff|env|mod1|mod2)", meta.get("key", ""))
    if voice:   # synthyboy_mpc.cpp: the step cells print through ui/voice_grid.h formatValue (row 0 PAN, 1 DETUNE, 2.. percent)
        return {"style": "voicegrid", "unit": "none", "decimals": 0, "pan": False, "row": ("pan", "detune", "cutoff", "env", "mod1", "mod2").index(voice.group(1))}
    return {"style": style, "unit": meta.get("unit", "none"), "decimals": meta.get("decimals", 0),
            "pan": bool(meta.get("key", "").split(".")[-1] == "pan" and meta.get("unit") == "percent" and meta.get("min", 0) < 0 < meta.get("max", 0))}


def label_spec(data, handle, screen=None, replacement=None):
    """What a Name/Value Label shows (SDK ui-reference 6.3): the parameter name or its display string."""
    kind = data.get("type")
    match = re.fullmatch(r"(?:WithName\[(.*)\]/)?Parameter (\d+)", handle) if isinstance(handle, str) else None
    if kind not in ("Name", "Value") or not match:
        return None
    meta = parameter_metadata(int(match.group(2)), screen)
    text = draw_text(int(match.group(2)), screen) if kind == "Value" else None
    if text is not None:
        return {"kind": "Value", "parameter": int(match.group(2)), "text": text}
    case = (data.get("textStyle") or {}).get("case")
    if kind == "Name":
        entry = _native_entry(int(match.group(2)), screen)
        text = match.group(1) or next((o[5:] for o in (entry or {}).get("options", ()) if o.startswith("name:")), None) or (meta["name"] if meta else None)
        if text is None:
            return None
        return {"kind": "Name", "text": text.upper() if str(case).lower().replace(" ", "") in ("uppercase", "upper") else text}
    if replacement and isinstance(replacement, list) and len(replacement) > 1:
        # The host draws the skin's replacementStrings of a handle instead of its display text: step i of n is value i / (n - 1).
        return {"kind": "Value", "parameter": int(match.group(2)), "min": 0, "max": len(replacement) - 1, "scale": "stepped", "skew": 1, "decimals": 0,
                "unit": "", "choices": list(replacement), "format": {"style": "plain", "unit": "none", "decimals": 0, "pan": False}}
    if not meta:
        return None
    fmt = value_format(int(match.group(2)), screen, meta)
    return {"kind": "Value", "parameter": int(match.group(2)), "min": meta["min"], "max": meta["max"], "scale": meta.get("scale"),
            "skew": meta.get("skew") or 1, "decimals": meta.get("decimals", 0), "unit": "",   # the unit is part of the text under the "kit" rule and absent under "plain" (see `format`)
            "choices": meta.get("choices"), "format": fmt}


def value_text(spec, normalized):
    """Reference of the host display string of a Value label spec (the rule the preview renderers mirror): shell-mpc/kit/param_source.h formatValue for style "kit",
    core/src/params.cpp valueToText for "plain", a whole number for "int"; the name of a stepped choice wins over all three."""
    proportion = min(1.0, max(0.0, normalized))
    if spec.get("scale") == "stepped":
        plain = spec["min"] + round(proportion * (spec["max"] - spec["min"]))
        names = spec.get("choices")
        if names and 0 <= plain - spec["min"] < len(names):
            return names[int(plain - spec["min"])]
    else:
        skew = spec.get("skew") or 1
        plain = spec["min"] + (spec["max"] - spec["min"]) * (proportion ** (1 / skew) if spec.get("scale") == "exp_skew" else proportion)
    fmt = spec["format"]
    if fmt["style"] == "int":
        return str(round(plain))
    if fmt["style"] == "voicegrid":   # shell-mpc/ui/voice_grid.h formatValue (val = plain / 100, std::lround rounds halves away from zero)
        half_up = lambda v: int(math.floor(abs(v) + 0.5)) * (1 if v >= 0 else -1)
        val, row = plain * 0.01, fmt["row"]
        if abs(val) < 0.005:
            return "MID" if row == 0 else "0 c" if row == 1 else "0%"
        amount = half_up(val * 100)
        if row == 0:
            return f"{amount}R" if amount > 0 else f"{-amount}L"
        return f"{amount:+d} c" if row == 1 else f"{amount:+d}%"
    if fmt["style"] == "modamount":   # overlay/ui_bind.h formatModAmount
        tenths = round(plain * 10)
        return f"{tenths // 10:+d}%" if tenths % 10 == 0 else f"{tenths / 10:+.1f}%"
    if fmt["style"] == "plain":
        return f"{plain:.{fmt['decimals']}f}"
    unit, dec = fmt["unit"], min(fmt["decimals"], 2)
    zero = lambda v, d: 0.0 if abs(v) < 0.5 * 10 ** -d else v
    if unit == "percent" and spec["min"] < 0 < spec["max"] and fmt["pan"]:
        return "C" if abs(plain) < 0.5 else f"{'L' if plain < 0 else 'R'} {abs(plain):.0f}"
    if unit == "percent":
        return f"{zero(plain, dec):{'+' if spec['min'] < 0 else ''}.{dec}f}%"
    if unit == "cents":
        return f"{zero(plain, 0):+.0f} ct"
    if unit == "semitone":
        return f"{zero(plain, dec):+.{dec}f} st"
    if unit == "Hz":
        return f"{plain / 1000:.2f} kHz" if plain >= 1000 else f"{plain:.2f} Hz" if plain < 10 else f"{plain:.1f} Hz" if plain < 100 else f"{plain:.0f} Hz"
    if unit == "ms":
        return f"{plain / 1000:.2f} s" if plain >= 1000 else (f"{plain:.1f} ms" if plain < 10 else f"{plain:.0f} ms")
    if unit == "dB":
        return f"{zero(plain, 1):+.1f} dB"
    if unit == "degrees":
        return f"{zero(plain, 0):.0f}\u00b0"
    if unit == "beats":
        return f"{plain:.2f} beat"
    if unit == "voices":
        return f"{plain:.0f} voice" if plain == 1 else f"{plain:.0f} voices"
    return f"{zero(plain, dec):.{dec}f}"


_DEFAULTS = {}


def normalized_default(meta, value=None):
    """Engine default (or the given plain value) as the host's normalized 0..1 value (JUCE skew for `exp_skew`)."""
    lo, hi = meta["min"], meta["max"]
    value = meta["default"] if value is None else value
    if hi == lo:
        return 0.0
    proportion = min(1.0, max(0.0, (value - lo) / (hi - lo)))
    skew = meta.get("skew")
    if meta.get("scale") == "exp_skew" and skew:
        proportion = proportion ** skew
    return proportion


def photo_preset():
    """Plain engine values of the preset that was loaded when the device photos were taken (reference_state/, CC0)."""
    path = Path(__file__).with_name("reference_state") / "808_boom.sbpreset"
    return json.loads(path.read_text(encoding="utf-8"))["state"]["params"] if path.is_file() else {}


def device_state(name):
    """Gate steps that reproduce the captured device photo of a screen (calibrate_device_state.py), as normalized values."""
    path = Path(__file__).resolve().parents[2] / 'app' / 'assets' / "device_state.json"
    table = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}
    return {int(k): v["step"] / (v["steps"] - 1) for k, v in table.get(str(name), {}).items() if v["steps"] > 1}


def parameter_defaults(indices):
    """Normalized default of every host parameter index that has engine metadata."""
    if not _DEFAULTS:
        for row in parameters():
            meta = row["metadata"]
            # Native UI-state parameters (no engine metadata) start at their first step.
            _DEFAULTS[row["index"]] = normalized_default(meta) if meta is not None and "default" in meta else 0.0
    return {index: _DEFAULTS[index] for index in sorted(indices) if index in _DEFAULTS}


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
    # The target is a plugin parameter or a UI-local SDK handle (`Local/<range>/<id>`,
    # e.g. the native keyboard's `Local/3/layer`); the local state is preview-only.
    indexed = re.fullmatch(r"IndexedEnabling/(\d+)/(\d+)/(?:Parameter (\d+)|(Local/\d+/\w+))", expression)
    ranged = re.fullmatch(r"RangedEnabling/(\d+)/(\d+)/(\d+)/(?:Parameter (\d+)|(Local/\d+/\w+))", expression)
    if indexed:
        lo, steps = int(indexed[1]), int(indexed[2])
        hi, param, local = lo, indexed[3], indexed[4]
    elif ranged:
        lo, hi, steps = int(ranged[1]), int(ranged[2]), int(ranged[3])
        param, local = ranged[4], ranged[5]
    else:
        return None
    if not 1 <= steps or not 0 <= lo <= hi < steps:
        return None
    target = {"parameter": int(param)} if param is not None else {"local": local}
    return {**target, "min": lo, "max": hi, "steps": steps}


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


def overlay_names(value, definitions, found=None):
    """Definitions that a `Show Overlay` action opens; the host draws only what their skin art shows."""
    found = set() if found is None else found
    if isinstance(value, dict):
        if value.get("handler") == "Show Overlay" and value.get("additionalData") in definitions:
            found.add(value["additionalData"])
        for item in value.values():
            overlay_names(item, definitions, found)
    elif isinstance(value, list):
        for item in value:
            overlay_names(item, definitions, found)
    return found


PROTECTED_NAME = re.compile(r"marker|sentinel|overlay instance", re.I)


def definition_child(doc, owner, index, root_doc_is_page):
    """Entry `index` of the local definition `owner` inside one lossless source document."""
    holder = get(get(doc, "pageData"), "componentDefinitions") if root_doc_is_page else get(doc, "componentDefinitions")
    for item in get(holder, "localComponentDefinitions"):
        if get(item, "key") == owner:
            children = get(get(item, "value"), "componentsData")
            if type(index) is not int or not 0 <= index < len(children):
                raise ValueError("Invalid definition child index")
            return children[index]
    raise ValueError("Unknown definition")


def project(source, tab, screen, generic=False, *, _allowed=None):
    root = Path(source)
    rev = revision(root)
    if any(type(i) is not int or i < 0 for i in (tab, screen)):
        raise ValueError("Invalid screen position")
    native_layout = layout_format(root, generic) == "native"
    if not native_layout:
        path, _, t, _, _, q = selected(root, tab, screen, generic)
    rules = (set(), set()) if generic else owner_rules()
    allowed = (_allowed if _allowed is not None else generic_allowed(root)) if generic else None
    # Reuse the validator's import resolution and geometry/remapping semantics.
    with tempfile.TemporaryDirectory() as tmp:
        native = root
        if not native_layout:
            native = Path(tmp) / "native"
            compile_layout(root, native)
        findings = validator.Findings()
        sources = {}

        # Projection never writes the TUI. Read it once through the validator's
        # import and duplicate-key policy, still refusing non-JSON constants.
        def invalid_constant(token):
            raise ValueError(f"Invalid JSON constant: {token}")

        def load_preview(text):
            value = json.loads(text, object_pairs_hook=validator._Pairs, parse_constant=invalid_constant)
            return validator.dedupe(value, [], findings)

        page = validator.read_imports(native / NATIVE[0], loader=load_preview, fail=findings.error,
                                      sources=sources, require_listed_definitions=not generic)["pageData"]
        if findings.errors:
            raise ValueError(str(findings.errors[0]))
        if native_layout:
            path = root / NATIVE[0]
            # Materialise ordered pairs only for the requested tab. The other
            # screens are already available in their plain projection form.
            selected_tabs = (from_plain(item) for item in page["tabs"]
                             if (item["fnKeyIndex"], item["fnKeySubIndex"]) == (tab, screen))
            t, _, q = _native_selection(selected_tabs, root / NATIVE[1], tab, screen, generic)
        definitions = {}
        for definition in page["componentDefinitions"]["localComponentDefinitions"]:
            name = definition["key"]
            if name in definitions:
                raise ValueError(f"Duplicate definition {name}")
            definitions[name] = definition["value"]
        choices = {row["key"]: row["value"] for row in page.get("replacementStrings", [])
                   if isinstance(row, dict) and isinstance(row.get("value"), list)}
    # Direct references in native tabs and definitions, without recursively
    # inflating counts for repeated instances.
    uses = Counter()
    for definition in [*definitions.values(), *(tab["componentDefinition"] for tab in page["tabs"])]:
        for entry in definition.get("componentsData", []):
            kind_name = entry.get("componentData", {}).get("type")
            uses[kind_name] += 1
            if isinstance(kind_name, str) and " " in kind_name and kind_name.split()[-1] in definitions:
                uses[kind_name.split()[-1]] += 1   # "NativeActive foo" instances use definition foo
    tab_data = plain(t)
    rect = native_artboard(tab_data)
    top = get(get(t, "componentDefinition"), "componentsData")
    asset_prefix = "" if native_layout else "resources/"
    nodes = []

    def walk(entries, parent, stack, remaps, gates, prefix, top_index=None, repeat=None, base=0):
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
            # A child of a shared local definition: editing it changes every instance of that definition.
            shared = (not is_top and not generic and stack[-1] in definitions and native_layout
                      and bounds.get("boundsType") == "Absolute" and not PROTECTED_NAME.search(name))
            nodes.append({"id": node_id, "name": name, "type": kind, "rect": list(box),
                          "source": path.relative_to(root).as_posix() if is_top else asset_prefix + sources.get(stack[-1], NATIVE[0]),
                          "topIndex": owner, "editable": is_top and can_edit(t, top[owner], rules, allowed),
                          "localRect": list(validator._parse_rect(bounds["bounds"])) if is_top or shared else None,
                          "definitionOwner": stack[-1] if not is_top else None,
                          "definitionIndex": base + index if not is_top else None,
                          "definitionEditable": bool(shared),
                          "definitionInstances": uses[stack[-1]] if shared else None,
                          "data": data, "bounds": bounds, "gates": all_gates, "fontEm": font_em,
                          "directBindingEditable": bool(generic and is_top and can_edit(t, top[owner], rules, allowed) and direct_parameter(handle) is not None),
                          "handle": resolved, "previewParameter": direct_parameter(resolved),
                          "labelSpec": label_spec(data, resolved, get(t, "tabName"), choices.get(resolved)) if kind == "Label" and not generic and not data.get("text") else None,
                          "choices": choices.get(resolved) if kind == "MenuOverlay" else None,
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
                             remap, all_gates, f"{node_id}/repeat{r}/{i}", owner, r, i)
            else:
                walk(children, box, stack+[kind], remap, all_gates, node_id, owner)
    walk(tab_data["componentDefinition"]["componentsData"], rect, [], [], [], "root")
    overlays = {}
    for name in sorted(overlay_names([tab_data, *definitions.values()], definitions)):
        start = len(nodes)
        walk(definitions[name].get("componentsData", []), rect, [name], [], [], f"overlay:{name}", -1)
        overlays[name] = nodes[start:]
        del nodes[start:]
    coverage = {}
    if generic:
        for node in nodes:
            ids = {node[k] for k in ('previewParameter','previewMeterPeak','previewMeterRms') if node[k] is not None}
            ids.update(g['parameter'] for g in node['previewGates'] if 'parameter' in g)
            for index in sorted(ids):
                coverage.setdefault(index, []).append({'node':node['id'],'control':node['name'],'topIndex':node['topIndex']})
    used = set()
    for node in [*nodes, *(n for rows in overlays.values() for n in rows)]:
        used.update(node[k] for k in ("previewParameter", "previewMeterPeak", "previewMeterRms") if node[k] is not None)
        used.update(g["parameter"] for g in node["previewGates"] if "parameter" in g)
    defaults = {} if generic else parameter_defaults(used)
    if not generic:
        name = get(t, "tabName")
        has_photo = skin_reference.find(str(name)) is not None
        preset = photo_preset() if has_photo else {}
        for index in used:
            meta = parameter_metadata(index, name)
            if meta is not None:
                if ("default" in meta and index not in defaults) or (meta and meta is not _METADATA.get(index)):
                    defaults[index] = normalized_default(meta)
                if meta.get("key") in preset and "min" in meta:
                    stored = preset[meta["key"]]
                    defaults[index] = normalized_default(meta, meta["from_plain"](stored) if "from_plain" in meta else stored)
            if draw_text(index, name) is not None:
                defaults[index] = 1.0
        defaults.update(device_state(name))
        if has_photo:
            defaults.update(start_values(name))
    palette = {} if generic else skin_palette.info(root)
    if revision(root) != rev:
        raise ValueError("Document changed while projecting")
    return {"revision": rev, "tab": tab, "screen": screen, "name": get(t, "tabName"),
            "rect": list(rect), "assetRoot": str(root if native_layout else root / "resources"),
            "background": tab_data["componentDefinition"].get("backgroundData"),
            "editablePage": get(t, "tabName") not in rules[0],
            "nodes": nodes, "overlays": overlays, "defaults": {str(k): v for k, v in defaults.items()}, "qlinks": plain(q), "qlinkDirections": qlink_directions(),
            "palette": palette, "fidelity": "static-projection",
            **({"functionCoverage":[{"index":index,"controls":controls} for index,controls in sorted(coverage.items())]} if generic else {})}



def _stage_image(stage, source):
    """Copy a PNG chosen by the user into the staged skin under a content-derived name; returns the file name."""
    path = Path(str(source or ""))
    if not path.is_file() or path.is_symlink() or path.stat().st_size > 8 * 1024 * 1024:
        raise ValueError("Choose a PNG file up to 8 MB")
    data = path.read_bytes()
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ValueError("Only PNG pictures are supported")
    name = "bg_" + hashlib.sha256(data).hexdigest()[:12] + ".png"
    target = Path(stage) / ("resources" if (Path(stage) / "layout.json").is_file() else "") / name
    if not target.exists():
        target.write_bytes(data)
    return name


def apply_edits(source, output, expected, tab, screen, edits, generic=False):
    """Publish a new snapshot only; original is never modified or overwritten."""
    root = Path(source)
    if revision(root) != expected:
        raise ValueError("Stale document revision")
    if not isinstance(edits, list) or not edits or not all(isinstance(e, dict) for e in edits):
        raise ValueError("Expected nonempty edit batch")
    structural = {"duplicateInstance", "removeInstance", "reorderInstance", "insertInstance", "detachInstance", "groupToComponent", "makeUnique"}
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
        extra = {}
        source_map = None

        def definition_sources():
            # A structural edit is always a singleton. All field edits in this
            # batch share the same import graph and lossless source documents.
            nonlocal source_map
            if source_map is None:
                findings = validator.Findings()
                source_map = {}
                validator.load_skin_tui(stage / NATIVE[0], findings, sources=source_map, require_listed_definitions=True)
                if findings.errors:
                    raise ValueError(str(findings.errors[0]))
            return source_map

        palette_ops = {"setPaletteRole", "setPalettePreset", "importPalette"}
        palette_edits = [e for e in edits if e.get("op") in palette_ops]
        if palette_edits:
            skin_palette.apply(stage, palette_edits)
        for edit in edits:
            op = edit["op"]
            if op in palette_ops:
                continue
            if op in ('setBackgroundColour', 'setBackgroundImage'):
                if get(t, "tabName") in rules[0]:
                    raise ValueError("Generated tab is read-only")
                background = get(get(t, 'componentDefinition'), 'backgroundData')
                key, value = (('colour', edit['colour']) if op == 'setBackgroundColour' else ('image', _stage_image(stage, edit.get('path'))))
                if key == 'colour' and (not isinstance(value, str) or not re.fullmatch(r'[0-9a-fA-F]{8}', value)):
                    raise ValueError('Expected eight-digit ARGB colour')
                value = value.lower() if key == 'colour' else value
                for state in ('focussed', 'unfocussed'):
                    block = get(background, state)
                    if get(block, key) != value:
                        replace(block, key, value)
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
            if op == "setDefinitionBounds":
                if generic or layout_format(stage, generic) != "native":
                    raise ValueError("Shared definitions are editable in the native SynthyBoy layout only")
                owner, child_index, coords = edit["definition"], edit["index"], edit["rect"]
                if not isinstance(owner, str) or not isinstance(coords, list) or len(coords) != 4 \
                        or any(type(v) is not int for v in coords) or min(coords[2:]) <= 0:
                    raise ValueError("Expected a definition name and integer x/y/width/height with positive size")
                sources = definition_sources()
                rel = sources.get(owner, NATIVE[0])
                target = stage / rel
                if rel == NATIVE[0]:
                    ddoc = doc
                else:
                    if not target.resolve().is_relative_to(stage.resolve()):
                        raise ValueError("Definition source outside the project")
                    if target not in extra:
                        extra[target] = read(target)
                    ddoc = extra[target]
                entry = definition_child(ddoc, owner, child_index, rel == NATIVE[0])
                dbounds = get(entry, "bounds")
                if get(dbounds, "boundsType") != "Absolute" or PROTECTED_NAME.search(get(get(entry, "componentData"), "name")):
                    raise ValueError("Protected or non-absolute definition child is read-only")
                value = " ".join(map(str, coords))
                if get(dbounds, "bounds") != value:
                    replace(dbounds, "bounds", value)
                    touched.add(path if rel == NATIVE[0] else target)
                continue
            definition_label = None
            if op in ("setLabelText", "setLabelColour", "setLabelColourValue", "setLabelFont") and edit.get("definition") is not None:
                if generic or layout_format(stage, generic) != "native":
                    raise ValueError("Shared definitions are editable in the native SynthyBoy layout only")
                owner = edit["definition"]
                sources = definition_sources()
                rel = sources.get(owner, NATIVE[0])
                target = stage / rel
                if rel == NATIVE[0]:
                    ddoc = doc
                else:
                    if not target.resolve().is_relative_to(stage.resolve()):
                        raise ValueError("Definition source outside the project")
                    if target not in extra:
                        extra[target] = read(target)
                    ddoc = extra[target]
                definition_label = (definition_child(ddoc, owner, edit["index"], rel == NATIVE[0]), path if rel == NATIVE[0] else target)
                if PROTECTED_NAME.search(get(get(definition_label[0], "componentData"), "name")):
                    raise ValueError("Protected definition child is read-only")
            if op == "insertInstance":
                if get(t, "tabName") in rules[0]:
                    raise ValueError("Generated tab is read-only")
                ref = edit["template"]
                used = {get(get(item, "componentData"), "name") for item in entries}
                if isinstance(ref.get("sdk"), str):
                    # A base MPC widget built from the SDK widget catalogue (sdk_widgets.json), not cloned from a page.
                    import skin_kit
                    created = skin_kit.sdk_entries(ref["sdk"], edit.get("rect"), used, edit.get("name"))
                else:
                    _, _, origin, _, _, _ = selected(stage, ref["tab"], ref["screen"], generic)
                    source_entries = get(get(origin, "componentDefinition"), "componentsData")
                    index = ref["index"]
                    if type(index) is not int or not 0 <= index < len(source_entries) or not can_clone(source_entries[index], rules, allowed):
                        raise ValueError("Invalid or protected factory template")
                    created = [unique_instance(source_entries[index], entries)]
                    base = edit.get("name")
                    if isinstance(base, str) and re.fullmatch(r"[A-Za-z0-9 ]{1,32}", base):
                        candidate, number = base, 1
                        while candidate in used:
                            number += 1
                            candidate = f"{base} {number}"
                        replace(get(created[0], "componentData"), "name", candidate)
                entry = created[0]
                # Insert before the first trailing protected layer, preserving
                # the order of all existing generated/protocol-owned nodes.
                position = len(entries)
                while position > 0 and not can_edit(t, entries[position - 1], rules, allowed):
                    position -= 1
                text = edit.get("text")
                label = get(get(entry, "componentData"), "data") if get(get(entry, "componentData"), "type") == "Label" else None
                if isinstance(text, str) and label is not None and has(label, "text") and get(label, "type") == "Text" and 0 < len(text) <= 256:
                    replace(label, "text", text)
                entries[position:position] = created
                touched.add(path)
                index = position
            elif op not in structural | {"setDefinitionBounds", "setBounds", "setBinding", "setLabelText", "setLabelColour", "setLabelColourValue", "setLabelFont", "setElementColour", "setElementImage", "setDirectBinding", "setGates", "renameInstance", "setCaption"}:
                raise ValueError("Unsupported edit operation")
            if definition_label:
                entry = definition_label[0]
            else:
                if op != "insertInstance":
                    index = edit["index"]
                if type(index) is not int or not 0 <= index < len(entries):
                    raise ValueError("Invalid component index")
                entry = entries[index]
                if not can_edit(t, entry, rules, allowed):
                    raise ValueError("Generated or protocol-owned component is read-only")
            if op == "setGates":
                # Which state(s) show this control: the SDK visibility handles (ui-reference 7.3, 7.4). Local/<n>/<id> is a
                # UI-only state of n steps; IndexedEnabling/<i>/<n>/<handle> shows the control only while that handle is at step i.
                gates = edit.get("gates")
                pattern = re.compile(r"(IndexedEnabling/\d+/\d+|RangedEnabling/\d+/\d+/\d+)/(Local/\d+/[A-Za-z][A-Za-z0-9_]{0,31}|Parameter \d+)")
                if not isinstance(gates, list) or len(gates) > 8 or any(not isinstance(g, str) or not pattern.fullmatch(g) for g in gates):
                    raise ValueError("Invalid state conditions")
                gb = get(entry, "bounds")
                replace(gb, "version", 2)
                if has(gb, "additionalInvalidatingHandles"):
                    replace(gb, "additionalInvalidatingHandles", list(gates))
                else:
                    put(gb, "additionalInvalidatingHandles", list(gates))
                touched.add(path)
                continue
            if op == "renameInstance":
                new = edit.get("name")
                used = {get(get(item, "componentData"), "name") for item in entries}
                if not isinstance(new, str) or not 1 <= len(new) <= 100 or new in used:
                    raise ValueError("Name must be unique, 1-100 characters")
                replace(get(entry, "componentData"), "name", new)
                touched.add(path)
                continue
            if op == "removeInstance":
                entries.pop(index)
                touched.add(path)
                continue
            if op == "groupToComponent":
                # The selected controls become one shared component: their bounds are made relative to the group, every
                # distinct parameter handle becomes a local handle (`H1`, `H2`, ...), and one instance with the matching
                # handle remapping takes their place. Detach is the exact reverse.
                if generic or layout_format(stage, generic) != "native":
                    raise ValueError("Grouping is available in the native SynthyBoy layout only")
                picked = edit.get("indices")
                name = edit.get("name")
                if not isinstance(picked, list) or not picked or any(type(i) is not int or not 0 <= i < len(entries) for i in picked) or len(set(picked)) != len(picked):
                    raise ValueError("Select existing controls to group")
                if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]{0,63}", name):
                    raise ValueError("Component name: letters, digits and underscores, starting with a letter")
                if name in validator.BUILTINS or name in validator.SDK_TEMPLATES:
                    raise ValueError("Component name is reserved by the SDK")
                if PROTECTED_NAME.search(name) or name in rules[1]:
                    raise ValueError("Component name is reserved for protected controls")
                picked = sorted(picked)
                for i in picked:
                    if not can_edit(t, entries[i], rules, allowed) or get(get(entries[i], "bounds"), "boundsType") != "Absolute":
                        raise ValueError("A selected control cannot be grouped")
                sources = definition_sources()
                if name in sources:
                    raise ValueError("A component with this name exists")
                holder = get(get(doc, "pageData"), "componentDefinitions")
                known = get(holder, "localComponentDefinitions")
                if any(get(item, "key") == name for item in known):
                    raise ValueError("A component with this name exists")
                # A blank skin has no external definitions to copy.
                skeleton = {
                    "version": 2, "actions": [],
                    "backgroundData": {
                        "version": 1,
                        "focussed": {"version": 1, "colour": "0", "image": ""},
                        "unfocussed": {"version": 1, "colour": "0", "image": ""},
                    },
                    "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": [],
                }
                rects = [[float(v) for v in get(get(entries[i], "bounds"), "bounds").split()[:4]] for i in picked]
                gx, gy = min(r[0] for r in rects), min(r[1] for r in rects)
                gw, gh = max(r[0] + r[2] for r in rects) - gx, max(r[1] + r[3] for r in rects) - gy
                fmt = lambda v: str(int(v)) if v == int(v) else str(v)
                # Detach resolves both handleName and the remap targets. Never
                # capture a child's own local handle such as H1 as a parent alias.
                reserved = {get(row, "key") for i in picked
                            for row in get(get(entries[i], "handle remapping"), "map")}
                aliases = {}
                next_alias = 1

                def alias_for(handle):
                    nonlocal next_alias
                    if handle not in aliases:
                        while f"H{next_alias}" in reserved:
                            next_alias += 1
                        aliases[handle] = f"H{next_alias}"
                        next_alias += 1
                    return aliases[handle]

                children = []
                for i, r in zip(picked, rects):
                    item = copy.deepcopy(entries[i])
                    cdata = get(item, "componentData")
                    cb = get(item, "bounds")
                    replace(cb, "bounds", " ".join(map(fmt, (r[0] - gx, r[1] - gy, r[2], r[3]))))
                    inner = get(cdata, "data") if has(cdata, "data") else None
                    rows = get(get(item, "handle remapping"), "map")
                    # Keep local handles intact so the child still resolves its own remapping.
                    if not rows and has(inner, "handleName") and get(inner, "handleName") != "Invalid":
                        replace(inner, "handleName", alias_for(get(inner, "handleName")))
                    for row in rows:
                        # A wildcard must expand at the child, where its captured text is available.
                        if "*" not in get(row, "key"):
                            replace(row, "value", alias_for(get(row, "value")))
                    children.append(item)
                definition = from_plain(skeleton)
                get(definition, "componentsData").extend(children)
                known.append(from_plain({"key": name, "value": definition}))
                instance = from_plain({
                    "version": 2,
                    "componentData": {"version": 1, "name": name, "type": name, "data": {"version": 1, "handleName": "Data"}},
                    "handle remapping": {"version": 1, "map": [{"key": alias, "value": handle} for handle, alias in aliases.items()]},
                    # The group has no primary Data binding. Each child keeps its own visibility policy.
                    "bounds": {"version": 2, "additionalInvalidatingHandles": [], "acceptsHWFocus": "Yes", "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                               "boundsType": "Absolute", "bounds": " ".join(map(fmt, (gx, gy, gw, gh)))}})
                for i in reversed(picked):
                    entries.pop(i)
                entries.insert(picked[0], instance)
                touched.add(path)
                continue
            if op == "makeUnique":
                # A per-instance override: this one instance gets its own copy of the shared definition (a new name), so its
                # parts can be edited without changing the other instances; it stays a component.
                if generic or layout_format(stage, generic) != "native":
                    raise ValueError("Make unique is available in the native SynthyBoy layout only")
                owner = get(get(entry, "componentData"), "type")
                sources = definition_sources()
                rel = sources.get(owner)
                if rel is None:
                    raise ValueError("This control is not an instance of a shared component")
                ddoc = doc if rel == NATIVE[0] else read(stage / rel)
                source_holder = get(get(ddoc, "pageData"), "componentDefinitions") if rel == NATIVE[0] else get(ddoc, "componentDefinitions")
                definition = next((get(item, "value") for item in get(source_holder, "localComponentDefinitions") if get(item, "key") == owner), None)
                if definition is None:
                    raise ValueError("Component definition not found")
                known = get(get(get(doc, "pageData"), "componentDefinitions"), "localComponentDefinitions")
                taken = set(sources) | {get(item, "key") for item in known}
                number = 1
                while f"{owner}_own{number}" in taken:
                    number += 1
                fresh = f"{owner}_own{number}"
                known.append(from_plain({"key": fresh, "value": copy.deepcopy(definition)}))
                replace(get(entry, "componentData"), "type", fresh)
                touched.add(path)
                continue
            if op == "detachInstance":
                # Turn a shared-component instance into its own plain controls: the definition's children are copied
                # into the page at the instance position, shifted by the instance origin, with the instance's handle
                # remapping resolved into the children, so this one place can then be edited alone.
                if generic or layout_format(stage, generic) != "native":
                    raise ValueError("Detach is available in the native SynthyBoy layout only")
                owner = get(get(entry, "componentData"), "type")
                sources = definition_sources()
                rel = sources.get(owner)
                if rel is None:
                    raise ValueError("This control is not an instance of a shared component")
                ddoc = doc if rel == NATIVE[0] else read(stage / rel)
                holder = get(get(ddoc, "pageData"), "componentDefinitions") if rel == NATIVE[0] else get(ddoc, "componentDefinitions")
                definition = next((get(item, "value") for item in get(holder, "localComponentDefinitions") if get(item, "key") == owner), None)
                if definition is None:
                    raise ValueError("Component definition not found")
                ibounds = get(entry, "bounds")
                if get(ibounds, "boundsType") != "Absolute":
                    raise ValueError("Only absolute instances can be detached")
                ox, oy = [float(v) for v in get(ibounds, "bounds").split()[:2]]
                remap = {get(row, "key"): get(row, "value") for row in get(get(entry, "handle remapping"), "map")}
                base = get(get(entry, "componentData"), "name")
                used = {get(get(item, "componentData"), "name") for item in entries}
                copies = []
                for child in get(definition, "componentsData"):
                    item = copy.deepcopy(child)
                    cdata = get(item, "componentData")
                    name = f"{base} {get(cdata, 'name')}"
                    suffix, final = 1, name
                    while final in used:
                        suffix += 1
                        final = f"{name} {suffix}"
                    used.add(final)
                    replace(cdata, "name", final)
                    cb = get(item, "bounds")
                    kind = get(cb, "boundsType")
                    if kind not in ("Absolute", "Proportional"):
                        raise ValueError("A component child has unsupported bounds")
                    x, y, w, h = [float(v) for v in get(cb, "bounds").split()[:4]]
                    fmt = lambda v: str(int(v)) if v == int(v) else str(round(v, 3))
                    if kind == "Proportional":
                        # fractions of the instance rectangle become absolute page coordinates
                        iw, ih = [float(v) for v in get(ibounds, "bounds").split()[2:4]]
                        x, y, w, h = x * iw, y * ih, w * iw, h * ih
                        replace(cb, "boundsType", "Absolute")
                    replace(cb, "bounds", " ".join(map(fmt, (x + ox, y + oy, w, h))))
                    inner = get(cdata, "data") if has(cdata, "data") else None
                    if inner is not None and has(inner, "handleName") and get(inner, "handleName") in remap:
                        replace(inner, "handleName", remap[get(inner, "handleName")])
                    for row in get(get(item, "handle remapping"), "map"):
                        if get(row, "value") in remap:
                            replace(row, "value", remap[get(row, "value")])
                    if has(ibounds, "additionalInvalidatingHandles"):
                        gates = list(get(ibounds, "additionalInvalidatingHandles"))
                        replace(cb, "version", 2)
                        if has(cb, "additionalInvalidatingHandles"):
                            gates.extend(get(cb, "additionalInvalidatingHandles"))
                            replace(cb, "additionalInvalidatingHandles", gates)
                        else:
                            put(cb, "additionalInvalidatingHandles", gates)
                    copies.append(item)
                entries.pop(index)
                for offset, item in enumerate(copies):
                    entries.insert(index + offset, item)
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
            if op == "setCaption":
                text = edit["text"]
                if not isinstance(text, str) or not 1 <= len(text) <= 40 or any(c in text for c in "[]/"):
                    raise ValueError("Caption must be 1-40 characters without [ ] /")
                mapping = get(get(entry, "handle remapping"), "map")
                matches = [item for item in mapping if get(item, "key") == "Caption"]
                found = re.fullmatch(r"(?:WithName\[.*\]/)?(Parameter [0-9]+)", get(matches[0], "value")) if len(matches) == 1 else None
                if not found:
                    raise ValueError("This control has no editable caption")
                value = f"WithName[{text}]/{found.group(1)}"
                if get(matches[0], "value") != value:
                    replace(matches[0], "value", value)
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
            if op in ("setElementColour", "setElementImage"):
                cd = get(entry, "componentData")
                if get(cd, "type") != "Image":
                    raise ValueError("Only an Image element has a background colour and image")
                data = get(cd, "data")
                key, value = (("colour", edit["colour"]) if op == "setElementColour" else ("image", _stage_image(stage, edit.get("path"))))
                if key == "colour" and (not isinstance(value, str) or not re.fullmatch(r"[0-9a-fA-F]{8}", value)):
                    raise ValueError("Expected eight-digit ARGB colour")
                value = value.lower() if key == "colour" else value
                if get(data, key) != value:
                    replace(data, key, value)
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
                    if name not in options["names"] or style_name not in options["styles"] or type(height) not in (int,float) or not math.isfinite(height) or not 1<=height<=256:
                        raise ValueError("Invalid font properties")
                    font=get(get(data,"textStyle"),"font")
                    for key,val in (("name",name),("style",style_name),("height",height)):
                        if get(font,key)!=val:
                            replace(font,key,val)
                            touched.add(definition_label[1] if definition_label else path)
                elif op == "setLabelText":
                    value = edit["text"]
                    if not isinstance(value, str) or len(value) > 256 or not has(data, "text") or get(data, "type") != "Text":
                        raise ValueError("Only existing static text is editable")
                    if get(data, "text") != value:
                        replace(data, "text", value)
                        touched.add(definition_label[1] if definition_label else path)
                else:
                    text_style = get(data, "textStyle")
                    if op == 'setLabelColourValue':
                        colour = edit['colour']
                        if not isinstance(colour, str) or not re.fullmatch(r'[0-9a-fA-F]{8}', colour):
                            raise ValueError('Expected generic eight-digit ARGB colour')
                        colour = colour.lower()
                    else:
                        palette = skin_palette.load(stage)
                        colour = f"{style.opacity('opaque'):02x}" + palette["colors"][edit["role"]][1:]
                    if get(text_style, "colour") != colour:
                        replace(text_style, "colour", colour)
                        touched.add(definition_label[1] if definition_label else path)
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
        for extra_path, extra_doc in extra.items():
            if extra_path in touched:
                write(extra_path, extra_doc)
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


def definition_catalogue(source):
    """Every shared component definition of the skin: name, source file, children and how many page instances use it."""
    root = Path(source)
    findings = validator.Findings()
    sources = {}
    page = validator.load_skin_tui(root / NATIVE[0], findings, sources=sources, require_listed_definitions=True)["pageData"]
    if findings.errors:
        raise ValueError(str(findings.errors[0]))
    used = Counter()
    for _, _, tab in screen_documents(root):
        for entry in get(get(tab, "componentDefinition"), "componentsData"):
            used[get(get(entry, "componentData"), "type")] += 1
    rows = []
    for item in page["componentDefinitions"]["localComponentDefinitions"]:
        children = item["value"].get("componentsData", [])
        rows.append({"name": item["key"], "file": sources.get(item["key"], NATIVE[0]), "instances": used.get(item["key"], 0),
                     "children": [{"name": c["componentData"].get("name"), "type": c["componentData"].get("type"),
                                   "bounds": c["bounds"].get("bounds")} for c in children]})
    return {"revision": revision(root), "definitions": sorted(rows, key=lambda row: (-row["instances"], row["name"]))}


_REFERENCE = {"root": None}


def set_reference(root):
    """The skin the base kit and the new-skin start come from (the studio-palette build, not the neon default)."""
    _REFERENCE["root"] = Path(root)


def _studio_cache():
    import tempfile
    return Path(tempfile.gettempdir()) / "synthyboy-studio-reference" / "source"


def reference_root():
    """The studio-palette reference once it is built: every bridge request is its own process, so the built copy on disk is the shared state, not `_REFERENCE`."""
    if _REFERENCE["root"]:
        return _REFERENCE["root"]
    cached = _studio_cache()
    return cached if cached.is_dir() and any(cached.iterdir()) else ROOT / "skin"


def build_studio_reference():
    """Build the reference in the studio palette once (artwork recoloured at build time), import it and use it as the base kit."""
    import subprocess, sys, tempfile
    import skin_package
    cached = Path(tempfile.gettempdir()) / "synthyboy-studio-reference" / "source"
    if cached.is_dir() and any(cached.iterdir()):
        set_reference(cached)
        return cached
    directory = Path(tempfile.mkdtemp(prefix="studio-reference-"))
    archive = directory / "studio.zip"
    subprocess.run([sys.executable, str(ROOT / "scripts" / "build-studio-skin.py"), str(archive)], check=True, stdout=subprocess.DEVNULL)
    source = directory / "source"
    skin_package.import_archive(archive, source)
    keep = cached.parent
    if not keep.exists():
        shutil.copytree(directory, keep)
    set_reference(source)
    return source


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

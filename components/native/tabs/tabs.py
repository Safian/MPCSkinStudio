# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The repeating tabs of skin/TUI.json (LFO 1..10, RND 1..4, Env 1..6, Osc A..D, Noise, Filter 1/2, Note, Velo, Mixer): one tab builder per shape, a table of instances each.

scripts/sync-skin-from-components.py writes the tabs built here into skin/TUI.json (registry kind "tabs": a tab is replaced by its `tabName`, the order of the file stays).
A fix to a shape is made once in its builder; an instance differs from its siblings only by a row of its table (name, function key, view id, handles).
The page markers (`Overlay Marker`, `Overlay Instance`, the sentinel) and `Screen Top` stand in the order the host needs (docs/dsp-knowledge/skin-host-behaviour.md):
an opaque `Screen Top` goes in front of the markers.
"""

import re
from pathlib import Path

from components.style import argb
BACKGROUNDS_MANIFEST = Path(__file__).resolve().parents[3] / "shell-mpc" / "overlay" / "backgrounds_manifest.h"
TEXT_COLOUR = "ffaab2d8"

# ---- The handles of the tabs: the C++ symbol of each, resolved to its host index (`Parameter N`) by components/native/host_params ----
OVERLAY_INSTANCE = "hostmap::kOverlayIndex"   # internal parameter id outside the native UI bank
NATIVE_HANDLES = {   # name -> offset expression of shell-mpc/native_ui_params.h
    "lfo_title": "kLfoBase + lfo::kShape", "lfo_layout": "kLfoBase + lfo::kLayout", "lfo_targets": "kLfoTargetsAction",
    "env_view": "kEnvView", "env_targets": "kEnvFields + env::Targets", "env_fit": "kEnvFields + env::Fit",
    "mod_view": "kModTargets + targets::kView",
    "osc_base": "kOscBase", "osc_visibility": "kOscBase + osc::kVisibility", "osc_detail": "kOscDetail", "osc_root_load_view": "kOscRootLoadView",
    "osc_wave_view": "kOscWaveView", "osc_wave_view_shown": "kOscWaveViewShown",
    "osc_missing": "nativeTextHandle (nativetext::OscMissingPage)", "osc_message": "nativeTextHandle (nativetext::OscMessage)",
    "filter_base": "kFilterBase", "filter_model": "kFilterValueBase + FilterModel", "filter_action": "kFilterValueBase + FilterAction",
    "used_more": "nativeTextHandle (nativetext::CurveUsedMore)", "used_empty": "nativeTextHandle (nativetext::CurveUsedEmpty)",
    **{f"{kind}{index}": f"nativeTextHandle (nativetext::{name}{index})" for index in range(4)
       for kind, name in (("used_dest", "CurveUsed"), ("used_faint", "CurveUsedFaint"), ("used_amount", "CurveUsedAmount"))},
    **{f"used_dest_present{index}": f"kTextGate + {4 + index}" for index in range(4)},   # the presence gates (exactly 0 or 1) of the used-by texts
    **{f"used_faint_present{index}": f"kTextGate + {8 + index}" for index in range(4)},
}
ENGINE_HANDLES = {   # name -> engine key (docs/params.json)
    "static": "master.volume",   # the host parameter a text-only Label binds as its (unused) Data handle
    "glide_time": "master.portamento.time",
    "filter1_on": "filter1.on", "filter2_on": "filter2.on",
    "note_legato": "curve.note.legato", "velocity_legato": "curve.velocity.legato",
}
_RESOLVED = {}


def handle(name):
    """The skin handle `Parameter N` of the tab handle `name` (NATIVE_HANDLES / ENGINE_HANDLES / "overlay"); everything is resolved once, with the header probe."""
    if not _RESOLVED:
        from components.native.host_params import host_params
        native = host_params.parameters(*NATIVE_HANDLES.values())
        engine = host_params.engine_parameters(*ENGINE_HANDLES.values())
        _RESOLVED.update({key: native[expression] for key, expression in NATIVE_HANDLES.items()})
        _RESOLVED.update({key: engine[expression] for key, expression in ENGINE_HANDLES.items()})
        _RESOLVED["overlay"] = host_params.internal_parameters(OVERLAY_INSTANCE)[OVERLAY_INSTANCE]
    return _RESOLVED[name]


def _bounds(rect, hw="No", show="Show", gates=None):
    """Image components carry bounds version 1 (no invalidating handles); everything else version 2."""
    if gates is None:
        return {"version": 1, "acceptsHWFocus": hw, "showWhenDataModelInvalid": show, "whenVisible": "Always", "boundsType": "Absolute", "bounds": rect}
    return {"version": 2, "acceptsHWFocus": hw, "showWhenDataModelInvalid": show, "whenVisible": "Always", "boundsType": "Absolute", "bounds": rect,
            "additionalInvalidatingHandles": list(gates)}


def _component(name, type_name, data, remap, bounds):
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": type_name, "data": data},
            "handle remapping": {"version": 1, "map": [{"key": key, "value": value} for key, value in remap]}, "bounds": bounds}


def _layer(name, type_name, remap=(), hw="No", show="Show", gates=(), rect="0 0 1280 628"):
    """A full-page native layer (`...Screen`, `...ScreenTop`, a header or an editor)."""
    return _component(name, type_name, {"version": 1, "handleName": "Data"}, remap, _bounds(rect, hw, show, gates))


def _image(name, image, rect, show="Show", gates=None):
    return _component(name, "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": image}, (), _bounds(rect, show=show, gates=gates))


def _label(name, size, colour, justification, kind, handle, rect, gates, show, text=None):
    style = {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "Bold", "height": size}, "colour": colour,
             "justification": justification, "case": "Original"}
    data = {"version": 1, "textStyle": style, "type": kind, "handleName": "Data"}
    if text is not None:
        data["text"] = text
    return _component(name, "Label", data, [("Data", handle)], _bounds(rect, show=show, gates=gates))


def _marker_left(view, rect):
    return _image(f"Overlay Marker {view} left", f"overlay_marker_{view}_left.png", rect)


def _marker_right(view, rect):
    return _image(f"Overlay Marker {view} right", f"overlay_marker_{view}_right.png", rect)


def _marker_instance(view, rect):
    data = {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": "overlay_instance_6x6.png", "numFrames": 33, "handleName": "Data"}
    return _component(f"Overlay Instance {view}", "Image", data, [("Data", handle("overlay"))], _bounds(rect, show="Hide"))


def sentinel_colours():
    """{view id: "rrggbb"} of every tab with a host background: the sentinel colour the plugin expects (`kBackgroundTabs` of shell-mpc/overlay/backgrounds_manifest.h, the one source)."""
    rows = re.findall(r'\{ "(\w+)", "[^"]*", "[^"]*", \d+, \d+, 0x([0-9a-f]{6})u \}', BACKGROUNDS_MANIFEST.read_text(encoding="utf-8"))
    if not rows:
        raise ValueError(f"no background tab found in {BACKGROUNDS_MANIFEST}")
    return dict(rows)


def sentinel_picture(view):
    """The sentinel picture of a view: `sentinel_<rrggbb>.png`, a 5 x 5 square of the view's sentinel colour. The plugin reads the colour back from the host framebuffer; the views
    that share a colour share the ONE picture (the page is told apart by its marker pictures, never by the sentinel)."""
    return f"sentinel_{sentinel_colours()[view]}.png"


def write_sentinel_pictures(skins_dir):
    """Draws the sentinel picture of every colour of the manifest into `skins_dir` (the hand-kept tabs of skin/TUI.json name them by the same rule)."""
    from PIL import Image
    for colour in sorted(set(sentinel_colours().values())):
        Image.new("RGBA", (5, 5), "#" + colour).save(Path(skins_dir) / f"sentinel_{colour}.png")


def _sentinel(view, rect="900 2 5 5"):
    return _image(f"Overlay Background Sentinel {view}", sentinel_picture(view), rect)


def _header_markers(view, y):
    """The three page markers in the header strip (y = 1 for most tabs, 4 for Filter)."""
    return [_marker_left(view, f"33 {y} 6 6"), _marker_right(view, f"1241 {y} 6 6"), _marker_instance(view, f"45 {y} 6 6")]


def _tab(row, components):
    background = argb("surface.canvas")
    return {"version": 1, "tabName": row["tab"], "fnKeyIndex": row["fn"], "fnKeySubIndex": row["sub"],
            "componentDefinition": {"version": 2, "actions": [],
                                    "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": background, "image": ""},
                                                       "unfocussed": {"version": 1, "colour": background, "image": ""}},
                                    "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": components},
            "qlinkBoundsData": []}


# ---- LFO 1..10 and RND 1..4: the same tab, only the header type, the curve picture and the curve frame height differ ----
# row: tab name, function key / sub key, view id (marker, sentinel and instance names, picture names).
LFO_TABS = [{"tab": f"LFO {n}", "fn": 3 if n <= 8 else 4, "sub": n - 1 if n <= 8 else n - 9, "view": f"lfo{n}", "kind": "lfo"} for n in range(1, 11)]
RND_TABS = [{"tab": f"RND {n}", "fn": 4, "sub": n + 1, "view": f"rnd{n}", "kind": "rnd"} for n in range(1, 5)]
LFO_KINDS = {"lfo": {"curve": "curve_host_lfo.png", "frame": "8 80 956 438"}, "rnd": {"curve": "curve_host_rnd.png", "frame": "8 72 1264 344"}}


def build_lfo_tab(row):
    kind, view, title = row["kind"], row["view"], row["tab"]
    spec = LFO_KINDS[kind]
    header = [("Data", handle("lfo_layout")), ("HdrTitle", f"WithName[{title}]/{handle('lfo_title')}"), ("HdrTargets", f"FromGesture/{handle('lfo_targets')}")]
    # The main editor has an opaque ground. It must be mutually exclusive with
    # the shared TARGETS / MODULATIONS page, not merely hide its child controls.
    controls_gate = [f"IndexedEnabling/0/8/{handle('mod_view')}"]
    controls = (_layer("Screen Top", "lfoScreenTop", [("Data", handle("mod_view"))], hw="Children", show="Hide", gates=controls_gate) if kind == "lfo" else
                _layer("Screen Top", "rndNativeControls", [("Data", handle("lfo_layout"))], hw="Children", show="Hide", gates=controls_gate))
    editor_labels = [_layer("Screen Top 2", "lfoScreenTop2")] if kind == "lfo" else []
    picks = "lfoScreenTop3" if kind == "lfo" else "rndScreenTop3"
    return _tab(row, [
        _image(f"Host Curve Frame {title}", spec["curve"], spec["frame"]),
        _layer("Screen", "lfoScreen", hw="Children"),
        controls,
        *_header_markers(view, 1),
        _layer(f"{title} Header", f"{kind}Header", header, show="Hide", gates=[f"RangedEnabling/1/6/7/{handle('lfo_layout')}"], rect="0 0 1280 56"),
        *editor_labels,
        _sentinel(view),
        _layer("Screen Top 3", picks),
    ])


# ---- Env 1..6 ----
ENV_TABS = [{"tab": f"Env {n}", "fn": 2, "sub": n - 1, "view": f"env{n}"} for n in range(1, 7)]


def build_env_tab(row):
    view, title = row["view"], row["tab"]
    header = [("Data", handle("env_view")), ("HdrTitle", f"WithName[{title.upper()}]/{handle('env_targets')}"), ("HdrTargets", handle("env_targets")), ("HdrFit", handle("env_fit")),
              ("HdrTitleGate", f"IndexedEnabling/0/8/{handle('mod_view')}")]
    return _tab(row, [
        _image(f"Host Curve Frame {title}", "curve_host_env.png", "8 68 1264 332"),
        _layer("Screen", "envScreen", hw="Children"),
        *_header_markers(view, 1),
        _layer(f"{title} Header", "envHeader", header, hw="Yes", show="Hide", rect="0 0 1280 56"),
        _sentinel(view),
        _layer("Screen Top", "envScreenTop"),
    ])


# ---- Osc A..D and Noise: the message labels of Noise stand wider and are gated by the noise type ----
OSC_TABS = [
    {"tab": "Osc A", "fn": 1, "sub": 0, "view": "osca"},
    {"tab": "Osc B", "fn": 1, "sub": 1, "view": "oscb"},
    {"tab": "Osc C", "fn": 1, "sub": 2, "view": "oscc"},
    {"tab": "Osc D", "fn": 1, "sub": 3, "view": "oscd"},
    {"tab": "Noise", "fn": 1, "sub": 4, "view": "oscnoise", "noise": True},
]


def osc_gates():
    return [f"RangedEnabling/0/2/6/{handle('osc_detail')}", f"RangedEnabling/0/6/8/{handle('mod_view')}"]


WAVE_VIEW_DISPLAY = (14, 66, 680, 326)   # the display of the Osc root page (shell-mpc/overlay/osc_model.h abcpage::kDisplay)
WAVE_VIEW_INSET = 12   # the distance of the slot from the display frame (abcpage::kWaveViewInset)


def wave_view_slot():
    """The 56 px slot of the wave view radio group (`osc.wave_view`: oscmodel::abcpage::waveViewSlot, inside the bottom right corner of the display, WAVE_VIEW_INSET px from its frame): (x, y, w, h)."""
    from components.style import size
    row = size("button.skin_radio_rows")["oscWaveViewButtons"]
    width = len(row["texts"]) * row["size"][0]
    x, y, w, h = WAVE_VIEW_DISPLAY
    height = row["hit_twin"]["height"]
    return (x + w - WAVE_VIEW_INSET - width, y + h - WAVE_VIEW_INSET - height, width, height)


def _wave_view_radio(view):
    """The 2D / STACK radio group (`oscWaveViewButtons`, 32 px faces at the bottom of the slot) and its hit twin over the whole slot, both on the handle `kOscWaveView` (exact 0 / 1),
    shown while the plugin publishes `kOscWaveViewShown` = 1 (the root page of a wavetable display) on the root page of the tab."""
    x, y, w, h = wave_view_slot()
    gates = [f"IndexedEnabling/1/2/{handle('osc_wave_view_shown')}", *osc_gates()]
    remap = [("Data", handle("osc_wave_view"))]
    from components.style import size
    face = size("button.skin_radio_rows")["oscWaveViewButtons"]["size"][1]
    return [_component(f"Osc Wave View Buttons {view}", "oscWaveViewButtons", {"version": 1, "handleName": "Data"}, remap, _bounds(f"{x} {y + h - face} {w} {face}", "Yes", "Hide", gates)),
            _component(f"Osc Wave View Hit {view}", "oscWaveViewHit", {"version": 1, "handleName": "Data"}, remap, _bounds(f"{x} {y} {w} {h}", "No", "Hide", gates))]


def _osc_output_dials(row):
    from components.native.host_params import host_params
    from components.style import size

    noise = row.get("noise")
    owner = "noise" if noise else f"osc{row['sub'] + 1}"
    numbers = host_params.engine_parameters(f"{owner}.pan", f"{owner}.level")
    for geometry in size("level.skin_osc_layers").values():
        parameter = geometry["parameter"]
        binding = numbers[f"{owner}.{parameter}"]
        caption = f"WithName[{parameter.upper()}]/{binding}"
        dial = f"oscNativeOutputDial_{parameter}"
        rect = " ".join(map(str, geometry["rect"]))
        for state, prefix, hw in ((1, "NativeInactive ", "No"), (2, "", "Yes")):
            gates = [f"IndexedEnabling/{state}/3/{handle('osc_visibility')}", *osc_gates()]
            name = f"Osc output {parameter}" + (" disabled" if prefix else "")
            yield _layer(name, prefix + dial, [("Data", binding), ("Caption", caption)], hw, "Hide", gates, rect)


def build_osc_tab(row):
    view = row["view"]
    if row.get("noise"):
        noise_page = f"IndexedEnabling/4/5/{handle('osc_base')}"   # the Noise page of the oscillator bank
        graph_x, graph_y, graph_width, _ = WAVE_VIEW_DISPLAY   # the display of the Noise page stands where the one of the oscillators does
        missing = {"rect": f"{graph_x} {graph_y} {graph_width} 48", "gates": osc_gates() + [noise_page]}
        message = {"rect": f"{graph_x} 252 {graph_width} 40", "gates": osc_gates() + [f"IndexedEnabling/0/2/{handle('osc_root_load_view')}", noise_page]}
    else:
        graph_x, graph_y, graph_width, _ = WAVE_VIEW_DISPLAY
        missing = {"rect": f"{graph_x} {graph_y} {graph_width} 48", "gates": osc_gates()}
        message = {"rect": f"{graph_x} 252 {graph_width} 40", "gates": osc_gates()}
    return _tab(row, [
        _layer("Screen", "oscNoiseScreen" if row.get("noise") else "oscScreen", hw="Children"),
        *_osc_output_dials(row),
        _marker_left(view, "12 616 6 6"), _marker_right(view, "1250 616 6 6"), _marker_instance(view, "24 616 6 6"),
        _label("Native Osc Missing Page", 22.0, "ffff5a7a", "horizontallyCentred verticallyCentred", "Value", handle("osc_missing"), missing["rect"], missing["gates"], "Show"),
        _label("Native Osc Message", 24.3, TEXT_COLOUR, "horizontallyCentred verticallyCentred", "Value", handle("osc_message"), message["rect"], message["gates"], "Show"),
        *([] if row.get("noise") else _wave_view_radio(view)),
        _sentinel(view, "1180 2 5 5"),
        *([] if row.get("noise") else [_layer("Screen Top", "oscScreenTop")]),
    ])


# ---- Filter 1 / 2: the filter-on flag (`on`) gates the veil ----
FILTER_TABS = [{"tab": "Filter 1", "fn": 7, "sub": 0, "view": "filter1", "on": "filter1_on"},
               {"tab": "Filter 2", "fn": 7, "sub": 1, "view": "filter2", "on": "filter2_on"}]


def build_filter_tab(row):
    view, title = row["view"], row["tab"]
    return _tab(row, [
        _image(f"Host Curve Frame {title}", "curve_host_filter.png", "8 68 1264 334"),
        # the Formant model draws an XY pad and a dial block instead of the response grid: a plain frame covers the grid and its labels of the picture above
        _image(f"Host Curve Frame Formant {title}", "curve_host_filter_formant.png", "8 68 1264 334", show="Hide", gates=[f"IndexedEnabling/5/27/{handle('filter_model')}"]),
        _layer("Screen", "filterScreen", hw="Children"),
        *_header_markers(view, 4),
        _label(f"Native Caption {view} 1", 13.0, TEXT_COLOUR, "left verticallyCentred", "Text", handle("static"), "1084 412 184 20",
               [f"IndexedEnabling/0/8/{handle('mod_view')}"], "Hide", text="SET ON MIXER"),
        _sentinel(view),
        _layer("Screen Top", "filterScreenTop"),
        _image("Off veil", "osc_off_veil.png", "8 408 1264 216", show="Hide",
               gates=[f"IndexedEnabling/0/2/{handle(row['on'])}", f"IndexedEnabling/0/8/{handle('mod_view')}", f"RangedEnabling/1/2/5/{handle('filter_base')}"]),
    ])


# ---- Note / Velo: the filter curve editors (the "used by" list is four rows) ----
# row: `glide_page` is the page index in the glide gate, `glide_param` the parameter of the glide gate, `dot` the "used by" dot picture.
CURVE_TABS = [
    {"tab": "Note", "fn": 7, "sub": 2, "view": "filternote", "glide": "note", "glide_page": 3, "glide_param": "note_legato", "title": "FILTER NOTE", "dot": "curve_dot_note.png",
     "curve": "curve_host_note.png", "modulation_page": 4},
    {"tab": "Velo", "fn": 7, "sub": 3, "view": "filtervelo", "glide": "velocity", "glide_page": 4, "glide_param": "velocity_legato", "title": "FILTER VELO", "dot": "curve_dot_velo.png",
     "curve": "curve_host_velo.png", "modulation_page": 4},
]
def used_gate():
    return f"RangedEnabling/3/4/5/{handle('filter_base')}"
CURVE_BLOCK_STYLE = (20.0, TEXT_COLOUR, "left verticallyCentred")


def _used_row(index, dot, y):
    dest, amount = (24.3, "ffeef1ff", "left verticallyCentred"), (22.8, TEXT_COLOUR, "right verticallyCentred")
    faint = (24.3, "ff6c76a8", "left verticallyCentred")
    return [
        _image(f"Curve Native Used Dot {index}", dot, f"882 {y + 15} 6 6", show="Hide", gates=[f"IndexedEnabling/1/2/{handle(f'used_dest_present{index}')}"]),
        _image(f"Curve Native Used Dot Faint {index}", "curve_dot_faint.png", f"882 {y + 15} 6 6", show="Hide", gates=[f"IndexedEnabling/1/2/{handle(f'used_faint_present{index}')}"]),
        _label(f"Curve Native Used Dest {index}", *dest, "Value", handle(f"used_dest{index}"), f"894 {y} 250 36", [used_gate()], "Show"),
        _label(f"Curve Native Used Dest Faint {index}", *faint, "Value", handle(f"used_faint{index}"), f"894 {y} 250 36", [used_gate()], "Show"),
        _label(f"Curve Native Used Amount {index}", *amount, "Value", handle(f"used_amount{index}"), f"1150 {y} 114 36", [used_gate()], "Show"),
    ]


def build_curve_tab(row):
    view, title = row["view"], row["tab"]
    gate = [f"IndexedEnabling/0/8/{handle('mod_view')}"]
    header = [("Data", handle("filter_base")), ("HdrTitle", f"WithName[{row['title']}]/{handle('filter_base')}"), ("HdrInit", handle("filter_action")), ("HdrUndo", handle("filter_action")),
              ("HdrDelPoint", handle("filter_action")), ("HdrTargets", handle("filter_action")), ("HdrTitleGate", gate[0])]
    used = []
    for index in range(4):
        used += _used_row(index, row["dot"], 138 + 36 * index)
    return _tab(row, [
        _image(f"Host Curve Frame {title}", row["curve"], "8 68 856 444"),
        _layer("Native Modulation Editor", "nativeModulationEditor", [("Data", handle("mod_view"))], hw="Children", show="Hide",
               gates=[f"IndexedEnabling/{row['modulation_page']}/8/{handle('mod_view')}"]),
        _layer(f"Filter Native Glide {row['glide']}", "filterNativeGlide", [("Data", handle("glide_time")), ("Static", handle("static"))], show="Hide",
               gates=[f"IndexedEnabling/{row['glide_page']}/5/{handle('filter_base')}", f"IndexedEnabling/1/2/{handle(row['glide_param'])}"], rect="874 70 396 36"),
        _layer("Filter Native Curve Surface", "filterNativeCurveSurface", [("Data", handle("filter_base"))], hw="Children", show="Hide", gates=[used_gate()]),
        *_header_markers(view, 1),
        _layer(f"{title} Header", "curveHeader", header, hw="Yes", show="Hide", rect="0 0 1280 56"),
        _label("Curve Native Block 0", *CURVE_BLOCK_STYLE, "Text", handle("static"), "18 521 608 22", gate, "Hide", text="EDIT"),
        _label("Curve Native Block 1", *CURVE_BLOCK_STYLE, "Text", handle("static"), "654 521 618 22", gate, "Hide", text="LEGATO AND GRID"),
        _label("Curve Native Used By", *CURVE_BLOCK_STYLE, "Text", handle("static"), "882 120 380 22", [used_gate()], "Hide", text="USED BY"),
        *used,
        _label("Curve Native Used More", 22.8, TEXT_COLOUR, "left verticallyCentred", "Value", handle("used_more"), "894 282 370 24", [used_gate()], "Show"),
        _label("Curve Native Used Empty", 22.8, TEXT_COLOUR, "horizontallyCentred verticallyCentred", "Value", handle("used_empty"), "880 150 384 72", [used_gate()], "Show"),
        _sentinel(view),
    ])


# ---- Mixer: ten instances of one strip, with four structural variants ----
MIXER_STRIPS = [("A", "osc1", "source"), ("B", "osc2", "source"), ("C", "osc3", "source"),
                ("D", "osc4", "source"), ("NOISE", "noise", "source"), ("F1", "filter1", "filter"),
                ("F2", "filter2", "filter"), ("BUS 1", "bus1", "bus"), ("BUS 2", "bus2", "bus"),
                ("MAIN", "master", "master")]
MIXER_TABS = [{"tab": "Mix", "fn": 6, "sub": 0}]


def build_mixer_tab(row):
    from components.style import size
    from components.native.host_params import host_params as host
    from components.native.button.button import button, TRANSPARENT_HIT
    from components.native.fader.fader import create_fader_instance
    from components.native.meter.meter import meter_data, stereo_meter_assets
    from components.native.solo_mute.solo_mute import ASSET_SOLO_STATES, ASSET_MUTE_STATES, ASSET_FX_STATES

    ground = size("mixer_strip.ground")
    w, h = ground["size"]
    # The native aperture/Q-touch layout and host placement share these constants.
    geometry = (BACKGROUNDS_MANIFEST.parent / "mixer_ui.h").read_text(encoding="utf-8")
    dims = dict((key, int(value)) for key, value in re.findall(r"kStrip(X|Y|W|H|Pitch) = (\d+)", geometry))
    if (w, h) != (dims["W"], dims["H"]):
        raise ValueError("Mixer ground and native aperture sizes differ")
    fields = ("pan", "bus1_send", "bus2_send")
    engine_keys = ["main.fx_bypass"]
    native_keys = []
    count = len(MIXER_STRIPS)
    for i, (_, prefix, kind) in enumerate(MIXER_STRIPS):
        engine_keys.append(prefix + (".volume" if kind == "master" else ".level"))
        if kind != "master":
            engine_keys.append(prefix + ".destination")
            native_keys.append(f"kMixerControl + mixer::kSolo + {i}")
        if kind in ("source", "filter"):
            engine_keys.extend(prefix + "." + field for field in fields)
        if kind == "source":
            engine_keys.append(prefix + ".on")
        native_keys.extend([f"kMixerControl + mixer::kMute + {i}", f"kMixerSoloVisual + {i}", f"kMixerMuteVisual + {i}"])
        native_keys.extend(f"kMixerStereoBase + {f * count + i}" for f in range(6))
    engine = host.engine_parameters(*engine_keys)
    native = host.parameters(*native_keys)
    slot_handles, slots = host.slot_handles(), host.slot_parameters()
    root_gate = [f"RangedEnabling/0/18/33/{handle('overlay')}"]
    components = []
    for i, (title, prefix, kind) in enumerate(MIXER_STRIPS):
        base = f"Mixer Native {title} Strip"
        x, y = dims["X"] + i * dims["Pitch"], dims["Y"]
        source = kind == "source"
        master = kind == "master"
        level = engine[prefix + (".volume" if master else ".level")]
        active = root_gate + ([f"IndexedEnabling/1/2/{engine[prefix + '.on']}"] if source else [])
        inactive = root_gate + ([f"IndexedEnabling/0/2/{engine[prefix + '.on']}"] if source else [])

        def rect(local):
            left, top, width, height = local
            return (x + left, y + top, width, height)

        def rect_text(local):
            return " ".join(map(str, rect(local)))

        def layer(suffix, definition, local, remap, focus="No", gates=root_gate):
            components.append(_layer(base + suffix, definition, remap, hw=focus, show="Hide", gates=gates, rect=rect_text(local)))

        layer("", f"mixerStrip{kind.title()}Frame", (0, 0, w, h), [("Data", level)])
        _, top, _, header_h = ground["header"]
        components.append(_label(base + " name", size("mixer_strip.font.header_host"), argb("text.value"),
                                 "horizontallyCentred verticallyCentred", "Text", level, rect_text((0, 0, w, top + header_h)), root_gate, "Hide", text=title))
        labels = (" FX Enable", " Master Mute") if master else (" Solo", " Mute")
        visuals = (native[f"kMixerSoloVisual + {i}"], native[f"kMixerMuteVisual + {i}"])
        controls = (engine["main.fx_bypass"] if master else native[f"kMixerControl + mixer::kSolo + {i}"], native[f"kMixerControl + mixer::kMute + {i}"])
        for label, image, target, box in zip(labels, (ASSET_FX_STATES if master else ASSET_SOLO_STATES, ASSET_MUTE_STATES), visuals, ground["boxes"]):
            data = {"version": 3, "knobType": "FilmStrip", "filmStrip": image, "invert": False, "dragOrientation": "None", "numFrames": 5, "handleName": "Data"}
            components.append(_component(base + label + " Visual", "Knob", data, [("Data", target)], _bounds(rect_text(box), "No", "Hide", root_gate)))
        for label, target, box in zip(labels, controls, ground["boxes"]):
            components.append(button(base + label + " Button", rect(box), TRANSPARENT_HIT, remaps=[("Data", target)], gates=active))
        if not master:
            destination = engine[prefix + ".destination"]
            slot = slot_handles.index(int(destination.split()[-1]))
            if slots[slot] < 0:
                raise ValueError(f"Mixer destination {prefix} has no exported opener")
            layer(" destination", "mixerDestination56LabelStyle", ground["destination"], [("Data", destination), ("ListOpen", f"ResetOnGestureEnd/Parameter {slots[slot]}")], "Yes", active)
            if source:
                layer(" destination off", "mixerDestination56Inactive", ground["destination"], [("Data", destination)], "No", inactive)
        height = size("mixer_strip.fader.height_source" if kind in ("source", "filter") else "mixer_strip.fader.height_bus")
        level_y = ground["level"][1]
        fader = (*ground["level"], size("mixer_strip.fader.width"), height)
        components.append(create_fader_instance(base + " level", f"mixerSliderLEVEL{height}LabelStyle", rect(fader), level, active, "Yes"))
        if source:
            components.append(create_fader_instance(base + " level off", f"mixerSliderLEVEL{height}Inactive", rect(fader), level, inactive, "No"))
        channel_w, gap = size("meter.stereo.channel_width"), size("meter.stereo.channel_gap")
        cap, cap_gap = size("meter.stereo.clip_height"), size("meter.stereo.clip_gap")
        signal_height = height - cap - cap_gap
        for side, channel in enumerate(("L", "R")):
            meter_x = ground["meter_x"] + side * (channel_w + gap)
            peak, hold, clip = (native[f"kMixerStereoBase + {field * count + i}"] for field in (side, 2 + side, 4 + side))
            data = meter_data(assets=stereo_meter_assets(signal_height))
            data.update(peakHandle="Peak" + channel, peakHoldHandle="Hold" + channel)
            components.append(_component(base + " Meter " + channel, "Meter", data, [("Peak" + channel, peak), ("Hold" + channel, hold)],
                                         _bounds(rect_text((meter_x, level_y + cap + cap_gap, channel_w, signal_height)), "No", "Hide", active)))
            data = meter_data(hold=False, assets=("mixer_meter_clip_idle.png", "mixer_meter_clip_peak.png"))
            data["peakHandle"] = "Clip" + channel
            components.append(_component(base + " Clip " + channel, "Meter", data, [("Clip" + channel, clip)],
                                         _bounds(rect_text((meter_x, level_y, channel_w, cap)), "No", "Hide", active)))
        if kind in ("source", "filter"):
            for field, suffix, caption, definition, local in zip(fields, (" pan", " send1", " send2"),
                    ("PAN" if source else "F-PAN", "B1", "B2"), ("mixerSliderPAN56", "mixerSliderB156", "mixerSliderB156"), ground["slots"]):
                target = engine[prefix + "." + field]
                remap = [("Data", target), ("Caption", f"WithName[{caption}]/{target}")]
                layer(suffix, definition, local, remap, "Yes", active)
                if source:
                    layer(suffix + " off", definition + "Inactive", local, remap, "No", inactive)
    return _tab(row, components + _header_markers("mixer", 1) + [_sentinel("mixer")])


# The tab families this module writes: (builder, table).
FAMILIES = [(build_lfo_tab, LFO_TABS + RND_TABS), (build_env_tab, ENV_TABS), (build_osc_tab, OSC_TABS), (build_filter_tab, FILTER_TABS), (build_curve_tab, CURVE_TABS), (build_mixer_tab, MIXER_TABS)]


def build_tabs(skins_dir=None):
    """{tab name: tab dict} of every generated tab; the sentinel pictures are drawn into `skins_dir`."""
    if skins_dir:
        write_sentinel_pictures(skins_dir)
    built = {}
    for builder, table in FAMILIES:
        for row in table:
            built[row["tab"]] = builder(row)
    return built

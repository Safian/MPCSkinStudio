# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""FX PANEL: shared effect-panel shell, cyan title accent bar, 3-tab switcher, and shaded dropdown faces.

Composes `components/native/panel/panel.py` (flat keylines, zero large panel PNG), `components/native/button/button.py`
(`action_art` for the sub-tabs), `components/native/selector/selector.py` (`render_dropdown_face` /
`render_dropdown_variant` for the 204x44 left choices and 176x40 rack dropdown), and `components/native/fx_dial_pill`
for the catalogue preview. All colours and geometry come from `components/colors.json` and `components/sizes.json`.
"""
import json
import math
import re
from pathlib import Path

from components.native.host_params import host_params
from components.native.button.button import TRANSPARENT_HIT, action_art, button as _button, entry as _entry, bold, write_transparent_hit
from components.native.fx_chain_tile.fx_chain_tile import cpu_pill_name, render_cpu_pill
from components.native.fx_dial_pill.fx_dial_pill import render_dial_pill_cell
from components.native.name_value.name_value import _label_component
from components.native.panel.panel import FILL_KIND, LINE_KIND, _child as _panel_child, render_panel_preview
from components.native.selector.selector import (
    _image_component,
    dropdown_definition,
    render_dropdown_face,
    render_dropdown_variant,
    save_png_filter0,
)
from components.style import (
    list_open_actions,
    argb as _argb,
    color as _color,
    host_font_height as _host_font_height,
    native_color as _native_color,
    native_font_em as _native_font_em,
    rgb as _rgb,
    size as _size,
)

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = ImageDraw = None

COMPONENT_DIR = Path(__file__).resolve().parent
IMG_DIR = COMPONENT_DIR / "img"

FX_LAYOUT_SOURCE = COMPONENT_DIR.parents[2] / "shell-mpc" / "ui" / "fx_layout.h"

SAMPLE_KEYS = {"id", "file", "alt", "caption", "kind"}


def render_accent_bar():
    """Render the 4x32 vertical cyan title accent bar (`accent.cyan`, `fx_panel.accent_radius`)."""
    if Image is None:
        raise RuntimeError("Pillow is required for FxPanel")
    _, _, w, h = _size("fx_panel.accent_rect")
    scale = _size("sampling.standard")
    radius = _size("fx_panel.accent_radius") * scale
    img = Image.new("RGBA", (w * scale, h * scale))
    ImageDraw.Draw(img).rounded_rectangle(
        (0, 0, w * scale - 1, h * scale - 1),
        radius=radius,
        fill=_color("accent.cyan"),
    )
    return img.resize((w, h), Image.Resampling.LANCZOS)


def render_subtab_face(active):
    """Render one sub-tab button face at the size of its place (`fx_panel.subtab`) via `button.action_art` ('active' or 'shaded')."""
    w, h = _size("fx_panel.subtab")
    look = "active" if active else "shaded"
    colour = _color("radio.active.text" if active else "text.icon")
    return action_art(text=" ", width=w, height=h, look=look, colour=colour)


def subtab_image(active):
    """The skin picture name of a sub-tab face: `fx_subtab_<on|off>_<w>x<h>.png` at the size of the tab's place."""
    return "fx_subtab_%s_%dx%d.png" % (("on" if active else "off",) + tuple(_size("fx_panel.subtab")))


def panel_titles():
    """Every title the panel header can show: the effect and splitter names of shell-mpc/ui/fx_layout.h (its `Layout { kind, "title", ...` rows, the source of the plugin's `Title` text)."""
    titles = re.findall(r'Layout \{ [\w:]+, "([^"]+)"', FX_LAYOUT_SOURCE.read_text(encoding="utf-8"))
    if not titles:
        raise ValueError(f"no effect title found in {FX_LAYOUT_SOURCE}")
    return titles


def title_text_width(text):
    """The width in px of a panel title as the host draws it: the shared font at the title em (`fx_panel.title_font`)."""
    font = bold(_size("fx_panel.title_font"))
    if font is None:
        raise FileNotFoundError("Shared Titillium Web Bold font file not found")
    return math.ceil(font.getlength(text))


def header_layout():
    """The layout rule of the panel header, left to right: the title box is as wide as the widest title (`panel_titles`, measured, plus `fx_panel.title_pad` for the host's glyph
    rounding), the first choice dropdown starts one `fx_panel.choice_gap` after it, the four choices follow each other at the choice width plus the gap, and choices 1 .. 3 end one
    `fx_panel.choice_tab_gap` before the first sub-tab: the choice width is what that leaves. No title can reach a dropdown. The fourth choice (only an effect with two sub-tabs has one:
    the Delay's right division) sits right of the sub-tabs, from `fx_panel.tail_choice_x` to one gap before the rack dropdown. Returns the title rect, the choice rects, the choice size
    and the size of the fourth choice."""
    x, y, height = _size("fx_panel.title_place")
    gap = _size("fx_panel.choice_gap")
    title_width = max(title_text_width(text) for text in panel_titles()) + _size("fx_panel.title_pad")
    first = x + title_width + gap
    room = _size("fx_panel.subtab_xs")[0] - _size("fx_panel.choice_tab_gap") - first
    width = (room - 2 * gap) // 3
    if width < _size("fx_panel.choice_min_width"):
        raise ValueError(f"FX panel header: the widest title leaves {width} px for a choice dropdown, below fx_panel.choice_min_width")
    choice_height, choice_y = _size("fx_panel.choice_height"), _size("fx_panel.choice_y")
    tail_x = _size("fx_panel.tail_choice_x")
    tail_width = _size("fx_panel.rack_rect")[0] - gap - tail_x
    choices = [(first + index * (width + gap), choice_y, width, choice_height) for index in range(3)] + [(tail_x, choice_y, tail_width, choice_height)]
    return {"title": (x, y, title_width, height), "choice_size": (width, choice_height), "tail_size": (tail_width, choice_height), "choices": choices}


def render_choice_dropdown_face():
    """Render the shaded dropdown face of a panel choice (the size of `header_layout`)."""
    w, h = header_layout()["choice_size"]
    return render_dropdown_face(w, h, look="shaded", size="selector.dropdown.size.44")


def render_tail_choice_face():
    """Render the shaded dropdown face of the fourth panel choice (the size `header_layout` gives it)."""
    w, h = header_layout()["tail_size"]
    return render_dropdown_face(w, h, look="shaded", size="selector.dropdown.size.44")


def render_rack_dropdown_face():
    """Render the shaded dropdown face (`fx_panel.rack_rect`) for the panel header rack switcher."""
    _, _, w, h = _size("fx_panel.rack_rect")
    return render_dropdown_face(w, h, look="shaded", size="selector.dropdown.size.40")


def choice_dropdown_image():
    """The file name of the choice dropdown face: `fx_dropdown_<w>x<h>.png`."""
    return "fx_dropdown_%dx%d.png" % header_layout()["choice_size"]


def tail_choice_image():
    """The file name of the fourth choice's dropdown face: `fx_dropdown_<w>x<h>.png`."""
    return "fx_dropdown_%dx%d.png" % header_layout()["tail_size"]


def rack_dropdown_image():
    """The file name of the rack dropdown face: `fx_dropdown_<w>x<h>.png`."""
    _, _, w, h = _size("fx_panel.rack_rect")
    return f"fx_dropdown_{w}x{h}.png"


def emit_skin_assets(skins_dir):
    """Write all fx_panel PNGs used by skin/defs_fx.json into `skins_dir`."""
    out = Path(skins_dir)
    out.mkdir(parents=True, exist_ok=True)
    save_png_filter0(render_accent_bar(), out / "fx_panel_accent_4x32.png")
    save_png_filter0(render_subtab_face(True), out / subtab_image(True))
    save_png_filter0(render_subtab_face(False), out / subtab_image(False))
    save_png_filter0(render_choice_dropdown_face(), out / choice_dropdown_image())
    save_png_filter0(render_tail_choice_face(), out / tail_choice_image())
    save_png_filter0(render_rack_dropdown_face(), out / rack_dropdown_image())
    save_png_filter0(render_cpu_pill(), out / cpu_pill_name())
    return {
        "accent": "fx_panel_accent_4x32.png",
        "subtab_on": subtab_image(True),
        "subtab_off": subtab_image(False),
        "choice_dropdown": choice_dropdown_image(),
        "tail_choice_dropdown": tail_choice_image(),
        "rack_dropdown": rack_dropdown_image(),
    }


def _gated(component, gates):
    component["bounds"].update(version=2, showWhenDataModelInvalid="Hide", additionalInvalidatingHandles=list(gates))
    return component


def _dropdown_cell(width, height, face, size_token):
    """A shaded dropdown of the selector recipe (`selector.dropdown_definition`: face picture, value centred, ending `chevron_gap` before the chevron) with the
    transparent `ListOpen` Button (id 1 of 2) over the box, opening the list panel."""
    cell = dropdown_definition(width, height, actions=list_open_actions(button="ListOpen"), value_name="value", filename=face, size=size_token)
    face_part, value = cell["componentsData"]
    face_part["componentData"]["data"]["image"] = face
    parts = [face_part, value]
    list_open = _button("list open", (0, 0, width, height), TRANSPARENT_HIT, count=2)
    list_open["componentData"]["data"]["handleName"] = "ListOpen"
    parts.append(list_open)
    cell["componentsData"] = parts
    return cell


def build_rack_dropdown_definition():
    """`fxPanelRackDropdown`: the RACK (move to rack) dropdown of the panel header (`fx_panel.rack_rect`)."""
    _, _, w, h = _size("fx_panel.rack_rect")
    return _dropdown_cell(w, h, f"fx_dropdown_{w}x{h}.png", "selector.dropdown.size.40")


def build_choice_dropdown_definition():
    """`fxChoiceDropdown`: one choice of the panel header (the size of `header_layout`; the value is the effect's own choice)."""
    w, h = header_layout()["choice_size"]
    return _dropdown_cell(w, h, choice_dropdown_image(), "selector.dropdown.size.44")


def build_tail_choice_dropdown_definition():
    """`fxChoiceDropdownTail`: the fourth choice of the panel header, right of the sub-tabs (the size `header_layout` gives it)."""
    w, h = header_layout()["tail_size"]
    return _dropdown_cell(w, h, tail_choice_image(), "selector.dropdown.size.44")


def _header(field):
    return f"kFxHeader + fxheader::{field}"


def build_effect_panel_definition():
    """`fxEffectPanel`: the shell of one effect's panel inside the FX editor. Flat keyline and ground, the cyan accent bar, the title (`Title`) and the notice
    (`Notice`, gated by `HasNotice`), up to three sub-tabs (face off / on, the label `Tab<i>Label`, a transparent Button writing `Page`; the tab `i` shows while the
    effect has more than `i` tabs: `TabCount`), the RACK dropdown, the four choice dropdowns (each with its exact 0/1 `ChoiceGate`), the `fxPanelControls` slots and the
    empty hint. Every handle is `fxheader::<Field>` of shell-mpc/native_ui_params.h on the native UI base (components/native/host_params/host_params.py); the gates need `HasSelection`."""
    fields = ["HasSelection", "Title", "Notice", "HasNotice", "TabCount", "Page", "Rack"] + [f"Tab{i}Label" for i in range(3)] + [f"Choice{i}" for i in range(4)] \
        + [f"ChoiceGate{i}" for i in range(4)]
    handle = host_params.parameters(*map(_header, fields))
    opener = host_params.list_open(*(_header(f"Choice{i}") for i in range(4)), _header("Rack"))
    h = {field: handle[_header(field)] for field in fields}
    selected = f"IndexedEnabling/1/2/{h['HasSelection']}"

    _, _, width, height = _size("fx_panel.rect")
    layout = header_layout()
    line = _size("panel.keyline")
    parts = [_panel_child("Panel keyline", LINE_KIND, (0, 0, width, height)),
             _panel_child("Panel fill", FILL_KIND, (line, line, width - 2 * line, height - 2 * line))]
    accent = _gated(_image_component("Accent", "fx_panel_accent_4x32.png", _size("fx_panel.accent_rect")), (selected,))
    title = _gated(_label_component("Title", "Value", "Data", layout["title"], _host_font_height(_size("fx_panel.title_font")),
                                    _argb("text.value"), "left verticallyCentred"), (selected,))
    title["handle remapping"]["map"] = [{"key": "Data", "value": h["Title"]}]
    notice = _gated(_label_component("Notice", "Value", "Data", _size("fx_panel.notice_rect"), _host_font_height(_size("fx_panel.notice_font")),
                                     _argb("text.muted"), "left verticallyCentred"), (f"IndexedEnabling/1/2/{h['HasNotice']}",))
    notice["handle remapping"]["map"] = [{"key": "Data", "value": h["Notice"]}]
    parts += [accent, title, notice]

    tab_w, tab_h = _size("fx_panel.subtab")   # the place of a tab and the size of its face pictures (clear of Choice 1..3 and the rack dropdown)
    tab_y = _size("fx_panel.subtab_y")
    for index, tab_x in enumerate(_size("fx_panel.subtab_xs")):
        rect = (tab_x, tab_y, tab_w, tab_h)
        shown = f"RangedEnabling/{max(2, index + 1)}/4/5/{h['TabCount']}"   # five steps, the top one never occurs (`fxheader::State::kTabCountTop`)
        parts.append(_gated(_image_component(f"Tab {index + 1} off", subtab_image(False), rect), (shown,)))
        parts.append(_gated(_image_component(f"Tab {index + 1} on", subtab_image(True), rect), (shown, f"IndexedEnabling/{index}/3/{h['Page']}")))
        label = _gated(_label_component(f"Tab {index + 1} name", "Value", "Data", rect, _size("font.snapped_height")["fx_panel.subtab"],
                                        _argb("text.value"), "horizontallyCentred verticallyCentred"), (shown,))
        label["handle remapping"]["map"] = [{"key": "Data", "value": h[f"Tab{index}Label"]}]
        parts.append(label)
        button = _button(f"Tab {index + 1}", rect, TRANSPARENT_HIT, index=index, count=3, remaps=(("Data", h["Page"]),), gates=(shown,))
        parts.append(button)

    def dropdown(name, kind, rect, data, list_handle, gate):
        part = _entry(name, kind, {"version": 1, "handleName": "Data"}, rect,
                      remaps=(("Data", data), ("ListOpen", list_handle)), gates=(gate,))
        return part

    parts.append(dropdown("Rack move", "fxPanelRackDropdown", _size("fx_panel.rack_rect"), h["Rack"], opener[_header("Rack")], selected))
    for index, rect in enumerate(layout["choices"]):
        parts.append(dropdown(f"Choice {index + 1}", "fxChoiceDropdownTail" if index == 3 else "fxChoiceDropdown", rect, h[f"Choice{index}"],
                              opener[_header(f"Choice{index}")], f"IndexedEnabling/1/2/{h[f'ChoiceGate{index}']}"))
    cpu_flag = host_params.parameters("kFxCpu + fxcpu::kDisplay")["kFxCpu + fxcpu::kDisplay"]   # shell-mpc/native_fx_cpu.h: exact 0/1, the effect of the panel is bypassed by the FX CPU budget
    parts.append(_gated(_image_component("Cpu limit", cpu_pill_name(), _size("fx_panel.cpu_pill_rect")), (f"IndexedEnabling/1/2/{cpu_flag}",)))   # under the controls: no touch
    controls = _entry("Controls", "fxPanelControls", {"version": 1, "handleName": "Data"}, (0, 0, width, height), focus="Children")
    controls["bounds"]["showWhenDataModelInvalid"] = "Show"
    parts.append(controls)
    hint = _gated(_label_component("Empty hint", "Text", "Data", _size("fx_panel.hint_rect"), _host_font_height(_size("fx_panel.hint_font")),
                                   _argb("text.muted"), "horizontallyCentred verticallyCentred"), (f"IndexedEnabling/0/2/{h['HasSelection']}",))
    hint["componentData"]["data"]["text"] = "TAP + IN THE CHAIN TO ADD AN EFFECT"
    hint["handle remapping"]["map"] = [{"key": "Data", "value": h["HasSelection"]}]
    parts.append(hint)
    background = {"version": 1, "colour": _native_color("transparent"), "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(background), "unfocussed": dict(background)},
            "ignoreMousePresses": True, "disableCoarseDataWheel": False, "componentsData": parts}


def expected_instance(entry, index):
    """What the FX editor surface places for the effect panel (`Effect panel`, `fx_panel.rect`, children focus); the generator's `--check` compares the hand-placed entry."""
    part = _entry(entry["componentData"]["name"], "fxEffectPanel", {"version": 1, "handleName": "Data"}, _size("fx_panel.rect"), focus="Children")
    part["bounds"]["showWhenDataModelInvalid"] = "Show"
    return part


def build_skin_definitions(skins_dir):
    """The definitions the skin carries for the FX effect panel (`fxEffectPanel`, `fxPanelRackDropdown`, `fxChoiceDropdown`); the pictures are written into `skins_dir`."""
    emit_skin_assets(skins_dir)
    write_transparent_hit(skins_dir)
    return {"fxEffectPanel": build_effect_panel_definition(), "fxPanelRackDropdown": build_rack_dropdown_definition(),
            "fxChoiceDropdown": build_choice_dropdown_definition(), "fxChoiceDropdownTail": build_tail_choice_dropdown_definition()}


def _draw_reverb_display_mock(w, h):
    """Schematic dark inset window with decaying cyan bars for the catalogue preview only."""
    img = Image.new("RGBA", (w, h))
    pen = ImageDraw.Draw(img)
    r = _size("radius.menu")
    pen.rounded_rectangle((0, 0, w - 1, h - 1), radius=r, fill=_color("surface.control"), outline=_color("panel.border"))
    bars = 26
    pad_x, pad_y = 14, 18
    step = (w - 2 * pad_x) / bars
    bw = max(4, int(step * 0.58))
    cyan = _rgb("accent.cyan")
    for i in range(bars):
        x = round(pad_x + i * step)
        amp = (h - 2 * pad_y) * math.exp(-i * 0.12)
        y0 = round(h - pad_y - amp)
        y1 = h - pad_y
        alpha = round(235 * math.exp(-i * 0.04))
        pen.rectangle((x, y0, x + bw, y1), fill=cyan + (alpha,))
    return img


def render_header_strip_preview():
    """Render the 1264x56 panel header strip (accent bar, the widest title, the first choice dropdown, 3 tabs, MAIN rack dropdown)."""
    _, _, pw, _ = _size("fx_panel.rect")
    hh = _size("fx_panel.header_height")
    canvas = render_panel_preview((pw, hh), title=None).convert("RGBA")
    ax, ay, _, _ = _size("fx_panel.accent_rect")
    canvas.alpha_composite(render_accent_bar(), (ax, ay))
    draw = ImageDraw.Draw(canvas)
    title_font = bold(_size("fx_panel.title_font"))
    sub_font = bold(round(_native_font_em(_size("font.snapped_height")["fx_panel.subtab"])))
    if title_font is None or sub_font is None:
        raise FileNotFoundError("Shared Titillium Web Bold font file not found")
    layout = header_layout()
    tx, ty, _, th = layout["title"]
    draw.text((tx, ty + th / 2), max(panel_titles(), key=title_text_width), font=title_font,
              fill=_color("text.value"), anchor="lm")
    sub_w, sub_h = _size("fx_panel.subtab")
    sub_y = _size("fx_panel.subtab_y")
    for i, (sx, label) in enumerate(zip(_size("fx_panel.subtab_xs"), ("MAIN", "TONE", "MOD"))):
        active = i == 0
        canvas.alpha_composite(render_subtab_face(active), (sx, sub_y))
        draw.text((sx + sub_w / 2, sub_y + sub_h / 2), label, font=sub_font,
                  fill=_color("radio.active.text" if active else "text.value"), anchor="mm")
    rx, ry, rw, rh = _size("fx_panel.rack_rect")
    canvas.alpha_composite(render_dropdown_variant(rw, rh, "MAIN"), (rx, ry))
    cx, cy, cw, ch = layout["choices"][0]
    canvas.alpha_composite(render_dropdown_variant(cw, ch, "4 voices"), (cx, cy))
    return canvas


def render_reverb_panel_preview():
    """Render the full 1264x452 panel preview: the header strip, the display window and one dial row."""
    _, _, pw, ph = _size("fx_panel.rect")
    canvas = render_panel_preview((pw, ph), title=None).convert("RGBA")
    header = render_header_strip_preview()
    canvas.alpha_composite(header, (0, 0))
    dx, dy, dw, dh = _size("fx_panel.display_rect")
    canvas.alpha_composite(_draw_reverb_display_mock(dw, dh), (dx, dy))
    gx = _size("fx_dial_pill.grid_x")
    pitch = _size("fx_dial_pill.col_pitch")
    ry = _size("fx_dial_pill.row_ys")[0]
    dials = (
        ("Pre-Delay", "12 ms", 0.14),
        ("Decay", "2.8 s", 0.42),
        ("Damp", "45 %", 0.45),
        ("Width", "120 %", 0.72),
        ("Mix", "35 %", 0.35),
    )
    for col, (cap, val, norm) in enumerate(dials):
        canvas.alpha_composite(render_dial_pill_cell(cap, val, norm), (gx + col * pitch, ry))
    return canvas


def render_sample(sample):
    kind = sample["kind"]
    if kind == "reverb_panel":
        return render_reverb_panel_preview()
    if kind == "header_strip":
        return render_header_strip_preview()
    raise ValueError(f"unknown fx_panel sample kind: {kind!r}")


def fx_panel_samples(entry):
    if not isinstance(entry, dict) or set(entry) != {"samples"} or not entry["samples"]:
        raise ValueError("fx_panel entry needs a nonempty samples list")
    for item in entry["samples"]:
        if set(item) != SAMPLE_KEYS or item["kind"] not in ("reverb_panel", "header_strip"):
            raise ValueError(f"fx_panel sample invalid: {item!r}")
    return entry["samples"]


def catalog_sections(entry):
    samples = fx_panel_samples(entry)
    return [{"heading": "FX effect panel frame and parts", "images": [
        {"presentation": "sample", "file": s["file"], "alt": s["alt"], "caption": s["caption"]}
        for s in samples]}]


def write_catalog_images(directory=IMG_DIR):
    out = Path(directory)
    out.mkdir(parents=True, exist_ok=True)
    entry = json.loads((COMPONENT_DIR / "catalog.json").read_text(encoding="utf-8"))["fx_panel"]
    for sample in fx_panel_samples(entry):
        render_sample(sample).save(out / sample["file"])


__all__ = [
    "COMPONENT_DIR",
    "IMG_DIR",
    "SAMPLE_KEYS",
    "render_accent_bar",
    "render_subtab_face",
    "render_choice_dropdown_face",
    "render_rack_dropdown_face",
    "emit_skin_assets",
    "build_rack_dropdown_definition",
    "build_choice_dropdown_definition",
    "build_effect_panel_definition",
    "build_skin_definitions",
    "expected_instance",
    "render_header_strip_preview",
    "render_reverb_panel_preview",
    "render_sample",
    "fx_panel_samples",
    "catalog_sections",
    "write_catalog_images",
]


if __name__ == "__main__":
    write_catalog_images()

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The TUNE block of the Osc page: `oscNativeTune` with its caption-above number fields (OCT, SEM, FIN, CRS) and the TRACK button.

The component is the source of the skin definitions (`oscNativeTuneField_138` and its read-only twin, `oscNativeTune`, `NativeInactive oscNativeTune`,
`NativeActive oscNativeTune`) and of the pictures they use (`name_value_box_138x40[_disabled].png`, `tune_track_{on,off}_196x{40,56}[_disabled].png`);
`scripts/sync-skin-from-components.py` writes them (`build_skin_definitions`). The block is laid on the tab: the field places and the TRACK places are
tokens (`tune.osc_page`). Gates and handles are aliases the instance resolves (`TuneOtherGate`, `TrackOtherGate`, `TrackWtGate`,
`Data_<Oct|Sem|Fin|Crs|Track>`, `Caption_<...>`).
- SEM and FIN have a live field (`TuneOtherGate`).
- TRACK: the 40 px button for the sample types (`TrackOtherGate`), the 56 px one at the wavetable place (`TrackWtGate`);
  the read-only faces (`style.veil_artwork`) are the same veil as `osc_off_veil.png`.
- `render_tune_card` / `render_catalog` draw the older compact catalogue card (preview only).
"""

import copy
from pathlib import Path

from components.native.button.button import button, shaded_box
from components.native.name_value import name_value
from components.native.selector.selector import save_png_filter0
from components.native.name_value.name_value import get_height_preset
from components.style import (
    NUMBER_POPUP_BIPOLAR,
    argb as _style_argb,
    color as _style_color,
    control_look as _control_look,
    native_color as _style_native_color,
    opacity as _style_opacity,
    rgba as _style_rgba,
    size as _style_size,
)
from PIL import Image, ImageDraw, ImageFont

BG_CELL = _style_color("field.surface")
BORDER_CELL = _style_color("field.border")
BG_CELL_FOCUS = _style_color("field.focus")
TEXT_LABEL = _style_color("text.label")
TEXT_VALUE = _style_color("field.value")
CYAN_ACCENT = _style_color("tune.accent")

# Approved default geometry on 1280 x 628 tab surface (tab origin y=110)
# 278 x 154 px card (1d6a118b approved minimal layout)
STANDALONE_OSC_TUNE_RECT = tuple(_style_size('tune.standalone_osc_tune_rect'))

DEFAULT_CARD_WIDTH = _style_size('tune.width')
DEFAULT_COL_WIDTH = _style_size('name_value.width')
DEFAULT_BOX_WIDTH = _style_size('name_value.box.width')
DEFAULT_FIELD_HEIGHT = _style_size('tune.field.height')
DEFAULT_FIELD_GAP = _style_size('gap.field')
DEFAULT_BTN_HEIGHT = _style_size('height.medium')

POPUP_NUMBER_MENU = name_value.POPUP_NUMBER_MENU

TRACK_ON_IMAGE = "tune_track_on.png"
TRACK_OFF_IMAGE = "tune_track_off.png"



def _get_font(size, weight="bold"):
    from components.style import shared_font_path
    font = shared_font_path(weight)
    if not font.is_file():
        raise FileNotFoundError(f"Font file not found: {font}")
    return ImageFont.truetype(str(font), size)


# The standalone TUNE fields use the compact height by default.
def render_name_value_box_face(width=DEFAULT_BOX_WIDTH, height=DEFAULT_FIELD_HEIGHT, **options):
    return name_value.render_name_value_box_face(width, height, **options)


def render_name_value_preview(name, value, width=DEFAULT_COL_WIDTH, height=DEFAULT_FIELD_HEIGHT, **options):
    return name_value.render_name_value_preview(name, value, width, height, **options)


def build_name_value_definition(name="sharedNativeNameValue", rect=(0, 0, DEFAULT_COL_WIDTH, DEFAULT_FIELD_HEIGHT),
                                skins_dir=None, **options):
    return name_value.build_name_value_definition(name, rect, skins_dir, **options)


def _bounds(rect, focus="No", relative=False):
    bx, by, bw, bh = rect
    return {
        "version": 1,
        "acceptsHWFocus": focus,
        "showWhenDataModelInvalid": "Show",
        "whenVisible": "Always",
        "boundsType": "Proportional" if relative else "Absolute",
        "bounds": f"{bx} {by} {bw} {bh}",
    }


def _gradient_button_face(size, scale, pad, *, pressed=False):
    """The shared shaded button gradient (button.gradient.*, control.gradient) at the supersampled `size`;
    a pressed face keeps its accent keyline."""
    return shaded_box(size, inset=pad, radius=_style_size('radius.field') * scale, frame=scale,
                      accent="accent.cyan" if pressed else None)


def _track_button_art(active, width, height, scale, font_em):
    """The TRACK button supersampled at `scale` (width * scale x height * scale): the shared shaded face, LED dot and text."""
    w, h = width * scale, height * scale
    im = Image.new("RGBA", (w, h), _style_rgba("ink.black", _style_opacity("transparent")))
    draw = ImageDraw.Draw(im)

    pad = scale // 2
    if _control_look() == "shaded":
        im, draw = _gradient_button_face((w, h), scale, pad)
    else:
        draw.rounded_rectangle(
            (pad, pad, w - pad - _style_size('tune.tune_track_button.rounded_rectangle'), h - pad - _style_size('tune.tune_track_button.rounded_rectangle')),
            radius=_style_size('radius.field') * scale,
            fill=BG_CELL,
            outline=BORDER_CELL,
            width=scale,
        )

    dot_r = _style_size('tune.tune_track_button.dot.r') * scale
    dot_cx = _style_size('tune.tune_track_button.dot.cx') * scale
    dot_cy = h // 2
    dot_col = CYAN_ACCENT if active else _style_color("tune.track.off")
    draw.ellipse(
        (dot_cx - dot_r, dot_cy - dot_r, dot_cx + dot_r, dot_cy + dot_r),
        fill=dot_col,
    )

    font_btn = _get_font(int((font_em or _style_size('font.label')) * scale), "bold" if active else "regular")   # the active state is Bold, the inactive one Regular
    draw.text(
        (dot_cx + dot_r + _style_size('tune.tune_track_button.text') * scale, dot_cy),
        "TRACK",
        fill=TEXT_VALUE,
        font=font_btn,
        anchor="lm",
    )
    return im


def render_tune_track_button(active=True, width=DEFAULT_COL_WIDTH, height=DEFAULT_BTN_HEIGHT, scale=_style_size('tune.tune_track_button.geometry'), font_em=None):
    """Render the TRACK toggle button face image with cyan LED indicator dot. font_em: the text size in px (default font.label)."""
    return _track_button_art(active, width, height, scale, font_em).resize((width, height), Image.Resampling.LANCZOS)


def write_tune_assets(skins_dir, field_h=DEFAULT_FIELD_HEIGHT, box_width=DEFAULT_BOX_WIDTH):
    """Write all rendered button and number box PNG assets into the skin directory."""
    path = Path(skins_dir)
    path.mkdir(parents=True, exist_ok=True)

    preset = get_height_preset(field_h)
    box_im = render_name_value_box_face(box_width, field_h, radius=preset["radius"])
    save_png_filter0(box_im, path / f"name_value_box_{box_width}x{field_h}.png")

    _write_tune_button_assets(path)


def _write_tune_button_assets(path):
    path = Path(path)
    path.mkdir(parents=True, exist_ok=True)
    track_on = render_tune_track_button(active=True)
    save_png_filter0(track_on, path / TRACK_ON_IMAGE)

    track_off = render_tune_track_button(active=False)
    save_png_filter0(track_off, path / TRACK_OFF_IMAGE)


def _header_label(name, text, rect):
    return {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": name,
            "type": "Label",
            "data": {
                "version": 1,
                "textStyle": {
                    "version": 1,
                    "font": {
                        "version": 1,
                        "name": _style_size('font.family'),
                        "style": _style_size('font.style.bold'),
                        "height": _style_size('font.small'),
                    },
                    "colour": _style_argb("text.label"),
                    "justification": "left verticallyCentred",
                    "case": "Original",
                },
                "type": "Text",
                "handleName": "Data",
                "text": text,
            },
        },
        "handle remapping": {"version": 1, "map": []},
        "bounds": _bounds(rect, focus="No"),
    }


TRACK_TEXT = "TRACK ON"   # the Osc page TRACK is an Active Text cell (like SNAP NOTE, SMOOTH): one text, lit when on


def _osc_track_filename(active, width, height, disabled=False):
    return f"tune_track_{'on' if active else 'off'}_{width}x{height}{'_disabled' if disabled else ''}.png"


def write_osc_track_art(skins_dir):
    """The TRACK pictures of the Osc page (196 x 40 and 132 x 56, on / off, and their veiled `_disabled` twins): the Active Text look, `TRACK ON`."""
    from components.native.active_text.active_text import render_active_text_art
    from components.style import veil_artwork
    page = _style_size("tune.osc_page")
    path = Path(skins_dir)
    path.mkdir(parents=True, exist_ok=True)
    for width, height in ((page["track_width"], page["track_height"]), (page["track_wt_width"], page["track_wt_height"])):
        for active in (True, False):
            face = render_active_text_art(TRACK_TEXT, active, width, height, font_size=_style_size("active_text.skin_cell_font"), anchor="mm", dot=False)
            save_png_filter0(face, path / _osc_track_filename(active, width, height))
            save_png_filter0(veil_artwork(face), path / _osc_track_filename(active, width, height, True))


def _tune_field(name, rect, suffix, kind, *, gates=(), focus="Yes"):
    bounds = {"version": 2 if gates else 1, "acceptsHWFocus": focus, "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
              "boundsType": "Absolute", "bounds": " ".join(map(str, rect))}
    if gates:
        bounds["additionalInvalidatingHandles"] = list(gates)
    return {
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": kind, "data": {"version": 1, "handleName": "Data"}},
        "handle remapping": {"version": 1, "map": [{"key": "Data", "value": f"Data_{suffix}"}, {"key": "Caption", "value": f"Caption_{suffix}"}]},
        "bounds": bounds,
    }


def _field_kinds():
    width = _style_size("tune.osc_page")["field_width"]
    return f"oscNativeTuneField_{width}", f"NativeInactive oscNativeTuneField_{width}"


def build_osc_tune_definition(skins_dir=None):
    """`oscNativeTune`: the TUNE block of the Osc page, laid on the tab (the owner of the page places ONE instance at 0 0). OCT and CRS always;
    SEM and FIN (`TuneOtherGate`: the Sub type has no semitone / fine tune, so it shows neither); two TRACK buttons:
    the 40 px one for the sample types (`TrackOtherGate`), the 56 px one for the wavetable place (`TrackWtGate`; the Sub type shows no TRACK).
    The aliases `Data_<OCT|SEM|FIN|CRS|Track>` / `Caption_<...>` are resolved by the instance of the block."""
    page = _style_size("tune.osc_page")
    (x0, x1), (y0, y1), width, height = page["field_x"], page["field_y"], page["field_width"], _style_size("osc.field")["caption_height"] + _style_size("osc.field")["box_height"]
    live, inactive = _field_kinds()
    if skins_dir:
        write_osc_track_art(skins_dir)
    track_w, wt_w = page["track_width"], page["track_wt_width"]
    track_remap = (("Data", "Data_Track"),)
    children = [
        _tune_field("tune_oct", (x0, y0, width, height), "Oct", live, gates=("TuneOtherGate",)),
        _tune_field("tune_oct_sub", (x0, (y0 + y1) // 2, width, height), "Oct", live, gates=("TuneSubGate",)),
        _tune_field("tune_sem", (x1, y0, width, height), "Sem", live, gates=("TuneOtherGate",)),
        _tune_field("tune_fin", (x0, y1, width, height), "Fin", live, gates=("TuneOtherGate",)),
        _tune_field("tune_crs", (x1, y1, width, height), "Crs", live, gates=("TuneOtherGate",)),
        _tune_field("tune_crs_sub", (x1, (y0 + y1) // 2, width, height), "Crs", live, gates=("TuneSubGate",)),
        button("tune_track", (page["track_x"], page["track_y"], track_w, page["track_height"]),
               _osc_track_filename(True, track_w, page["track_height"]), _osc_track_filename(False, track_w, page["track_height"]),
               remaps=track_remap, gates=("TrackOtherGate",)),
        button("tune_track_wt", (page["track_wt_x"], page["track_wt_y"], wt_w, page["track_wt_height"]),
               _osc_track_filename(True, wt_w, page["track_wt_height"]), _osc_track_filename(False, wt_w, page["track_wt_height"]),
               remaps=track_remap, gates=("TrackWtGate",)),
    ]
    background = {"version": 1, "colour": _style_native_color("transparent"), "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(background), "unfocussed": dict(background)},
            "ignoreMousePresses": True, "disableCoarseDataWheel": False, "componentsData": children}


def build_osc_tune_inactive_definition(definition):
    """`NativeInactive oscNativeTune`: the read-only face of the block (no coarse wheel, no focus, the fields' read-only twins, the veiled TRACK pictures)."""
    live, inactive = _field_kinds()
    twin = copy.deepcopy(definition)
    twin["disableCoarseDataWheel"] = True
    for item in twin["componentsData"]:
        item["bounds"]["acceptsHWFocus"] = "No"
        data = item["componentData"]["data"]
        if item["componentData"]["type"] == live:
            item["componentData"]["type"] = inactive
        for key in ("onImage", "offImage"):
            if key in data and not data[key].endswith("_disabled.png"):
                data[key] = data[key].replace(".png", "_disabled.png")
    return twin


def build_skin_definitions(skins_dir):
    """The definitions the skin carries for the TUNE block, with their pictures: the inline number field (name_value recipe, live and read-only),
    `oscNativeTune` and its `NativeInactive` face (its `NativeActive` wrapper is a row of `level.skin_state_pairs`); the TRACK and number box pictures are written into `skins_dir`."""
    width = _style_size("tune.osc_page")["field_width"]
    live, inactive = _field_kinds()
    tune = build_osc_tune_definition(skins_dir)
    return {
        live: name_value.inline_field_definition(width, skins_dir, popup=NUMBER_POPUP_BIPOLAR),
        inactive: name_value.inline_field_definition(width, skins_dir, disabled=True, popup=NUMBER_POPUP_BIPOLAR),
        "oscNativeTune": tune,
        "NativeInactive oscNativeTune": build_osc_tune_inactive_definition(tune),
    }


def render_tune_card(
    values,
    track_active=True,
    scale=_style_size('tune.tune_card.geometry'),
    field_h=DEFAULT_FIELD_HEIGHT,
    field_gap=DEFAULT_FIELD_GAP,
    btn_gap=None,
    btn_h=DEFAULT_BTN_HEIGHT,
):
    """Render a compact OSC TUNE card using real native name-value components."""
    col_w = _style_size('tune.tune_card.col.w') * scale
    gap_x = _style_size('tune.tune_card.gap.x') * scale
    box_w = _style_size('tune.tune_card.box.w') * scale

    gap_y = field_gap * scale
    gap_b = (field_gap if btn_gap is None else btn_gap) * scale
    field_h_s = field_h * scale
    btn_h_s = btn_h * scale

    top_pad = _style_size('tune.tune_card.top.pad') * scale
    bottom_pad = _style_size('tune.tune_card.bottom.pad') * scale

    y_r1 = top_pad
    y_r2 = y_r1 + field_h_s + gap_y
    y_r3 = y_r2 + field_h_s + gap_b

    card_w = _style_size('tune.tune_card.card.w') * scale
    card_h = y_r3 + btn_h_s + bottom_pad

    im = Image.new("RGBA", (card_w, card_h), _style_rgba("ink.black", _style_opacity("transparent")))
    draw = ImageDraw.Draw(im)

    font_header = _get_font(_style_size('font.small') * scale)
    draw.text((_style_size('tune.tune_card.text') * scale, _style_size('tune.tune_card.text.offset1') * scale), "TUNE", fill=TEXT_LABEL, font=font_header)

    x0 = _style_size('tune.tune_card.x0') * scale
    x1 = x0 + col_w + gap_x

    preset = get_height_preset(field_h)

    def draw_cell(x, y, name, val):
        comp_im = render_name_value_preview(
            name,
            val,
            width=_style_size('tune.draw_cell.comp.im.offset1') * scale,
            height=field_h_s,
            box_width=box_w,
            radius=preset["radius"] * scale,
            pad_x=preset["pad_x"] * scale,
            scale=_style_size('tune.draw_cell.comp.im'),
            font_name=_get_font(int(preset["label_size"] * scale)),
            font_value=_get_font(int(preset["value_size"] * scale)),
        )
        im.paste(comp_im, (x, y), comp_im)

    draw_cell(x0, y_r1, "OCT", values["oct"])
    draw_cell(x1, y_r1, "SEM", values["sem"])
    draw_cell(x0, y_r2, "FIN", values["fin"])
    draw_cell(x1, y_r2, "CRS", values["crs"])

    track = _track_button_art(track_active, col_w // scale, btn_h, scale, None)
    im.alpha_composite(track, (x0, y_r3))

    target_h = card_h // scale
    return im.resize((_style_size('tune.tune_card.resize'), target_h), Image.Resampling.LANCZOS)


def render_catalog(output_path=None):
    target = Path(output_path) if output_path is not None else Path(__file__).resolve().parent / "img" / "osc-tune-compact-card.png"
    target.unlink(missing_ok=True)
    target.parent.mkdir(parents=True, exist_ok=True)
    card = render_tune_card(
        {"oct": "+0", "sem": "+7", "fin": "+0.0", "crs": "1.00"},
        track_active=True,
        field_h=DEFAULT_FIELD_HEIGHT,
        field_gap=DEFAULT_FIELD_GAP,
        btn_h=DEFAULT_BTN_HEIGHT,
    )
    save_png_filter0(card, target)
    return target


__all__ = [
    "DEFAULT_BOX_WIDTH",
    "DEFAULT_BTN_HEIGHT",
    "DEFAULT_CARD_WIDTH",
    "DEFAULT_COL_WIDTH",
    "DEFAULT_FIELD_GAP",
    "DEFAULT_FIELD_HEIGHT",
    "POPUP_NUMBER_MENU",
    "STANDALONE_OSC_TUNE_RECT",
    "TRACK_OFF_IMAGE",
    "TRACK_ON_IMAGE",
    "build_osc_tune_definition",
    "build_osc_tune_inactive_definition",
    "build_skin_definitions",
    "write_osc_track_art",
    "render_catalog",
    "render_tune_card",
    "render_tune_track_button",
    "write_tune_assets",
]


if __name__ == "__main__":
    render_catalog()

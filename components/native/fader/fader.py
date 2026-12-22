# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared native Calibrated Fader component, definitions, and scale math.

Conforms strictly to Auto MPC SDK Section 6.1 Slider:
- sliderType: 'TrackAndThumb'
- direction: 'Vertical'
- thumbTrackVisible: True
- thumbImage: 'mixer_fader_cap.png'
- Dynamic value label is placed strictly BENEATH the physical slider track travel,
  guaranteeing that the fader thumb never obscures the readout.
- Three Calibrated Scale Contracts:
  1. SCALE_PERCENT: 0% to 100% linear (Sources: SUB, A, B, C, NOISE), unity at 100%.
  2. SCALE_LINEAR_DB: -60 dB to +12 dB linear (Filters: F1, F2), unity at 0 dB (norm ~0.8333).
  3. SCALE_SKEW_DB: -60 dB to +6 dB with exp skew 2.5 (Bus & Master), unity at 0 dB (norm ~0.7880).
"""

import copy
import math
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple, Union

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = ImageDraw = None

from components.style import (
    argb as _style_argb,
    rgb as _style_rgb,
    size as _style_size,
)
from components.native.button.button import bold
from components.native.hslider.hslider import thumb_face

COMPONENT_DIR = Path(__file__).resolve().parent
IMG_DIR = COMPONENT_DIR / "img"

SCALE_PERCENT = "percent"
SCALE_LINEAR_DB = "linear_db"
SCALE_SKEW_DB = "skew_db"

FADER_CAP_ASSET = "mixer_fader_cap.png"

# Normalization & Unity reference constants
def unity_normalized(scale_mode: str) -> float:
    """Returns the normalized position (0.0 .. 1.0) of unity / 0dB."""
    if scale_mode == SCALE_PERCENT:
        return 1.0
    elif scale_mode == SCALE_LINEAR_DB:
        # 0 dB in -60 .. +12 dB range
        return (0.0 - (-60.0)) / (12.0 - (-60.0))  # 60 / 72 ≈ 0.8333
    elif scale_mode == SCALE_SKEW_DB:
        # 0 dB in -60 .. +6 dB with skew 2.5:
        # linear fraction = (0 - (-60)) / (6 - (-60)) = 60 / 66 ≈ 0.9091
        # with exp_skew 2.5: norm = 0.9091 ^ 2.5 ≈ 0.7880
        lin = 60.0 / 66.0
        return math.pow(lin, 2.5)
    return 1.0


def format_fader_value(raw: float, scale_mode: str) -> str:
    """Formats raw parameter value for display beneath fader."""
    # Match the native host's shared formatValue contract: precision and units
    # describe the actual parameter, including the finite -60 dB endpoint.
    if scale_mode == SCALE_PERCENT:
        return f"{raw:.1f}%"
    elif scale_mode in (SCALE_LINEAR_DB, SCALE_SKEW_DB):
        return f"{0.0 if abs(raw) < 0.05 else raw:+.1f} dB"
    return f"{raw:.1f}"


def _format_param_target(param_handle: Union[int, str]) -> str:
    text = str(param_handle)
    if text.startswith("Parameter ") or "/" in text:
        return text
    return f"Parameter {text}"


def render_fader_cap(
    width: Optional[int] = None,
    height: Optional[int] = None,
) -> Any:
    """The fader thumb: the one shared white/silver thumb of components/native/hslider (`thumb_face`, `fader.thumb.*` tokens) in its
    horizontal-index form, sized by `mixer_strip.fader.cap_*`."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_fader_cap")
    w = _style_size("mixer_strip.fader.cap_width") if width is None else width
    h = _style_size("mixer_strip.fader.cap_height") if height is None else height
    return thumb_face(w, h, "horizontal", radius=min(_style_size("mixer_strip.fader.cap_radius"), h // 2),
                      edge=_style_size("mixer_strip.fader.cap_outline"), line=_style_size("mixer_strip.fader.cap_line"),
                      line_inset=_style_size("mixer_strip.fader.cap_line_inset"))


def write_fader_assets(directory: Path) -> None:
    """Writes the fader cap PNG into directory."""
    directory = Path(directory)
    (directory / FADER_CAP_ASSET).unlink(missing_ok=True)
    directory.mkdir(parents=True, exist_ok=True)
    render_fader_cap().save(directory / FADER_CAP_ASSET, format="PNG")


def build_fader_definition(
    def_name: str,
    height: int,
    scale_mode: str = SCALE_PERCENT,
) -> Dict[str, Any]:
    """Produces the SDK Composite definition for a vertical TrackAndThumb fader slider."""
    width = _style_size("mixer_strip.fader.width")
    is_source = height <= _style_size("mixer_strip.fader.height_source")
    track_h = _style_size(
        "mixer_strip.fader.track_height_source" if is_source else "mixer_strip.fader.track_height_bus"
    )
    val_token = (
        "mixer_strip.rect.slider_value_v_source" if is_source else "mixer_strip.rect.slider_value_v_bus"
    )
    value_rect = tuple(_style_size(val_token))

    clear = {"version": 1, "colour": "00000000", "image": ""}

    slider_data = {
        "version": 3,
        "sliderType": "TrackAndThumb",
        "direction": "Vertical",
        "thumbImage": FADER_CAP_ASSET,
        "thumbTrackVisible": True,
        "revealedImage": "",
        "handleName": "Data",
    }

    slider_entry = {
        "version": 2,
        "componentData": {"version": 1, "name": "Slider", "type": "Slider", "data": slider_data},
        "handle remapping": {"version": 1, "map": []},
        "bounds": {
            "version": 1,
            "acceptsHWFocus": "Yes",
            "showWhenDataModelInvalid": "Hide",
            "whenVisible": "Always",
            "boundsType": "Absolute",
            "bounds": f"0 0 {width} {track_h}",
        },
    }

    value_data = {
        "version": 1,
        "textStyle": {
            "version": 1,
            "font": {
                "version": 1,
                "name": _style_size("font.family"),
                "style": _style_size("font.style.bold"),
                "height": float(_style_size("font.value")),
            },
            "colour": _style_argb("text.value"),
            "justification": "horizontallyCentred verticallyCentred",
            "case": "Original",
        },
        "type": "Value",
        "handleName": "Data",
    }

    value_entry = {
        "version": 2,
        "componentData": {"version": 1, "name": "Value", "type": "Label", "data": value_data},
        "handle remapping": {"version": 1, "map": []},
        "bounds": {
            "version": 1,
            "acceptsHWFocus": "No",
            "showWhenDataModelInvalid": "Hide",
            "whenVisible": "Always",
            "boundsType": "Absolute",
            "bounds": f"{value_rect[0]} {value_rect[1]} {value_rect[2]} {value_rect[3]}",
        },
    }

    return {
        "version": 2,
        "actions": [],
        "backgroundData": {"version": 1, "focussed": clear.copy(), "unfocussed": clear.copy()},
        "ignoreMousePresses": True,
        "disableCoarseDataWheel": False,
        "componentsData": [slider_entry, value_entry],
    }


def create_fader_instance(
    name: str,
    def_name: str,
    rect: Tuple[int, int, int, int],
    param_handle: Union[int, str],
    gates: Sequence[str] = (),
    focus: str = "Children",
) -> Dict[str, Any]:
    """Instantiates a calibrated fader composite with handle remapping."""
    bounds = {
        "version": 2 if gates else 1,
        "acceptsHWFocus": focus,
        "showWhenDataModelInvalid": "Hide",
        "whenVisible": "Always",
        "boundsType": "Absolute",
        "bounds": "%d %d %d %d" % rect,
    }
    if gates:
        bounds["additionalInvalidatingHandles"] = list(gates)

    return {
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": def_name, "data": {"version": 1, "handleName": "Data"}},
        "handle remapping": {
            "version": 1,
            "map": [{"key": "Data", "value": _format_param_target(param_handle)}],
        },
        "bounds": bounds,
    }


def thin_scale_labels(positions: List[int], unity: List[bool], min_gap: int) -> set:
    """Indexes of the scale ticks that get a label: the unity mark first, then the two ends, then the rest from the top; none closer than min_gap pixels to a placed one."""
    order = [i for i, u in enumerate(unity) if u]
    ends = [min(range(len(positions)), key=positions.__getitem__), max(range(len(positions)), key=positions.__getitem__)] if positions else []
    order += [i for i in ends if i not in order]
    order += [i for i in sorted(range(len(positions)), key=positions.__getitem__) if i not in order]
    placed: List[int] = []
    for i in order:
        if all(abs(positions[i] - positions[j]) >= min_gap for j in placed):
            placed.append(i)
    return set(placed)


def thumb_travel(track_height: int) -> Tuple[int, int]:
    """Where the centre of the thumb stands at value 1 and at value 0, as y offsets from the top of a vertical slider of `track_height` (its bounds): the host keeps the whole
    thumb inside the bounds (docs/dsp-knowledge/skin-host-behaviour.md), so the centre travels from half a thumb below the top edge to half a thumb above the bottom edge.
    A scale beside the fader marks exactly this travel."""
    half = _style_size("mixer_strip.fader.cap_height") // 2
    return half, int(track_height) - half


def render_fader_scale(
    draw: Any,
    x: int,
    y: int,
    width: int,
    height: int,
    scale_mode: str,
    font: Optional[Any] = None,
) -> None:
    """Draws the static scale (`draw_scale`) beside a fader track of `height` at (x, y): the ticks end `gap.field` before the right edge of the `width` wide scale column."""
    first, last = thumb_travel(height)
    draw_scale(draw, x + width - _style_size("gap.field"), y + first, y + last, scale_mode, font)


# The marks of the three scales: (value in the unit of the scale, kind). "unity" is the 0 dB / 100 % mark; a "major" mark has a label when it has room; a "minor" mark is a short tick.
SCALE_MARKS = {
    SCALE_PERCENT: ((100, "unity"), (87.5, "minor"), (75, "major"), (62.5, "minor"), (50, "major"), (37.5, "minor"), (25, "major"), (12.5, "minor"), (0, "major")),
    SCALE_LINEAR_DB: ((12, "major"), (9, "minor"), (6, "major"), (3, "minor"), (0, "unity"), (-3, "minor"), (-6, "major"), (-12, "major"), (-18, "minor"), (-24, "major"),
                      (-36, "major"), (-48, "minor"), (-60, "major")),
    SCALE_SKEW_DB: ((6, "major"), (3, "minor"), (0, "unity"), (-3, "minor"), (-6, "major"), (-12, "minor"), (-18, "major"), (-24, "minor"), (-30, "major"), (-36, "minor"),
                    (-42, "minor"), (-48, "minor"), (-60, "major")),
}


def scale_normalized(scale_mode: str, value: float) -> float:
    """The normalized fader position (0.0 .. 1.0) of a scale value: percent / 100, the linear -60 .. +12 dB range, the -60 .. +6 dB range with the exp skew 2.5."""
    if scale_mode == SCALE_PERCENT:
        return value / 100.0
    if scale_mode == SCALE_LINEAR_DB:
        return (value + 60.0) / 72.0
    return math.pow((value + 60.0) / 66.0, 2.5)


def scale_label(scale_mode: str, value: float) -> str:
    return f"{value:g}" if scale_mode == SCALE_PERCENT or value == 0 else f"{value:+g}"


def draw_scale(draw: Any, right: int, top: int, bottom: int, scale_mode: str, font: Optional[Any] = None) -> None:
    """The scale of a fader whose thumb centre travels from `bottom` (0.0) to `top` (1.0): the ticks of `SCALE_MARKS` end at x = `right` (look `mixer_strip.scale`: the tick
    lengths per kind, the unity tick two rows high, the label gap), the labels right aligned left of the ticks; a label too close to a placed one is left out
    (`thin_scale_labels`: unity first, then the ends). Colours: unity tick `text.white` and its label `accent.cyan`, major ticks `text.label`, minor ticks `control.border`,
    labels `text.muted`."""
    look = _style_size("mixer_strip.scale")
    marks = SCALE_MARKS[scale_mode]
    positions = [int(round(bottom - scale_normalized(scale_mode, value) * (bottom - top))) for value, _ in marks]
    named = [index for index, (_, kind) in enumerate(marks) if kind != "minor"]
    labelled = {named[i] for i in thin_scale_labels([positions[i] for i in named], [marks[i][1] == "unity" for i in named], _style_size("mixer_strip.scale.min_label_gap"))} if font else set()
    colours = {"unity": _style_rgb("text.white"), "major": _style_rgb("text.label"), "minor": _style_rgb("control.border")}
    for index, ((value, kind), ty) in enumerate(zip(marks, positions)):
        draw.rectangle((right - look[kind] + 1, ty, right, ty + (1 if kind == "unity" else 0)), fill=colours[kind])
        if index in labelled:
            draw.text((right - look["label_gap"], ty), scale_label(scale_mode, value), font=font, fill=_style_rgb("accent.cyan" if kind == "unity" else "text.muted"), anchor="rm")


# ---- The ground picture of a mixer strip: the strip, its header band, the solo / mute boxes, the destination box, the LEVEL panel with the scale, the meter well, the slot panels ----
STRIP_GROUNDS = {   # strip kind -> (scale, the height token of its LEVEL fader, slot panels below the fader, the destination box is the fixed OUTPUT label)
    "source": (SCALE_PERCENT, "mixer_strip.fader.height_source", True, False),
    "filter": (SCALE_LINEAR_DB, "mixer_strip.fader.height_source", True, False),
    "bus": (SCALE_SKEW_DB, "mixer_strip.fader.height_bus", False, False),
    "master": (SCALE_SKEW_DB, "mixer_strip.fader.height_bus", False, True),
}


# The stepped corner of a strip box of radius r (no antialiasing): per pixel row from the top edge, how many pixels later the box starts. The same steps on every Pillow version.
CORNER_STEPS = {0: (0,), 1: (1, 0), 2: (2, 1, 0), 3: (3, 1, 1, 0), 4: (4, 3, 2, 1, 0), 6: (6, 4, 3, 2, 1, 1, 0)}


def strip_box_mask(width: int, height: int, radius: int) -> Any:
    """The shape of a strip box: `width` x `height` with the stepped corners of `CORNER_STEPS[radius]` (an "L" picture, 255 inside)."""
    mask = Image.new("L", (width, height), 255)
    for row, step in enumerate(CORNER_STEPS[radius]):
        for x in range(step):
            for px, py in ((x, row), (width - 1 - x, row), (x, height - 1 - row), (width - 1 - x, height - 1 - row)):
                mask.putpixel((px, py), 0)
    return mask


def strip_box(width: int, height: int, radius: int, fill: Tuple[int, int, int], line: Tuple[int, int, int]) -> Any:
    """A strip box picture: the flat `fill` with a one pixel keyline `line` (every pixel of the shape that has a pixel outside the shape above, below, left or right of it)."""
    from PIL import ImageChops
    mask = strip_box_mask(width, height, radius)
    padded = Image.new("L", (width + 2, height + 2), 0)
    padded.paste(mask, (1, 1))
    inner = mask
    for dx, dy in ((0, 1), (2, 1), (1, 0), (1, 2)):
        inner = ImageChops.darker(inner, padded.crop((dx, dy, dx + width, dy + height)))
    picture = Image.new("RGBA", (width, height), line + (255,))
    picture.paste(Image.new("RGBA", (width, height), fill + (255,)), (0, 0), inner)
    return picture


def strip_ground_name(strip: str) -> str:
    return f"mixer_strip_{strip}_bg.png"


def render_strip_ground(strip: str) -> Any:
    """The ground picture of a mixer strip (`STRIP_GROUNDS`), drawn at its real size from the geometry `mixer_strip.ground` (components/sizes.json) and colour tokens: every box
    is a one pixel keyline around a flat fill, no antialiasing."""
    scale_mode, height_token, slots, output = STRIP_GROUNDS[strip]
    g = _style_size("mixer_strip.ground")
    width, height = g["size"]
    fader_w, fader_h = _style_size("mixer_strip.fader.width"), _style_size(height_token)
    image = Image.new("RGBA", (width, height))
    draw = ImageDraw.Draw(image)
    draw.fontmode = "L"

    def box(rect, radius, fill, line):
        x, y, w, h = rect
        image.paste(strip_box(w, h, radius, _style_rgb(fill), _style_rgb(line)), (x, y), strip_box_mask(w, h, radius))

    box((0, 0, width, height), g["radius"], "surface.panel", "button.border")
    # Group accents are existing palette colours blended into the header; the rest of
    # each channel stays identical so the signal-flow groups remain subtle.
    tint = {"source": "text.caption", "filter": "accent.cyan", "bus": "meter.peak", "master": "dial.value"}[strip]
    base, accent = _style_rgb("button.surface"), _style_rgb(tint)
    fill = tuple(round(a + (b - a) * g["header_tint"]) for a, b in zip(base, accent))
    x, y, w, h = g["header"]
    image.paste(strip_box(w, h, g["header_radius"], fill, _style_rgb("field.border")), (x, y), strip_box_mask(w, h, g["header_radius"]))
    for rect in g["boxes"]:
        box(rect, g["box_radius"], "surface.control", "field.border")
    if output:
        box(g["destination"], g["box_radius"], "surface.control", "button.border")
        x, y, w, h = g["destination"]
        draw.text((x + w // 2, y + h // 2), "OUTPUT", font=bold(_style_size("font.section")), fill=_style_rgb("text.muted"), anchor="mm")
    else:
        box(g["destination"], g["box_radius"], "field.surface", "field.border")
    left, top = g["level"]
    bottom = top + fader_h
    box((left, top, fader_w, fader_h), g["radius"], "mixer_strip.panel", "mixer_strip.panel.border")
    box((g["meter_x"], top, _style_size("mixer_strip.meter.width"), fader_h), 0, "meter.idle", "field.border")
    draw.text((left + fader_w // 2, top + g["caption_y"]), "LEVEL", font=bold(_style_size("font.section")), fill=_style_rgb("text.caption"), anchor="mm")
    well, value, scale = g["well"], g["value"], g["scale"]
    box((left + well["x"], top + well["top"], well["width"], fader_h - well["top"] - well["bottom"]), well["radius"], "surface.control", "field.border")
    box((left + value["x"], bottom - value["bottom"] - value["height"], value["width"], value["height"]), value["radius"], "surface.control", "field.border")
    first, last = thumb_travel(_style_size(height_token.replace("fader.height_", "fader.track_height_")))   # the slider of the LEVEL cell starts at the panel top
    draw_scale(draw, left + scale["right"], top + first, top + last, scale_mode, bold(_style_size("mixer_strip.font.scale")))
    if slots:
        for rect in g["slots"]:
            box(rect, g["radius"], "mixer_strip.panel", "mixer_strip.panel.border")
    return image


def inactive_fader_definition(enabled):
    """Keep the stored value readable without a Slider, actions, focus or data-wheel writes."""
    inactive = copy.deepcopy(enabled)
    inactive["actions"] = []
    inactive["ignoreMousePresses"] = True
    inactive["disableCoarseDataWheel"] = True
    inactive["componentsData"] = [part for part in inactive["componentsData"] if part["componentData"]["type"] == "Label"]
    for part in inactive["componentsData"]:
        part["bounds"]["acceptsHWFocus"] = "No"
        part["componentData"]["data"]["textStyle"]["colour"] = _style_argb("text.status.off")
    return inactive


def level_faders(skins_dir: Optional[Path], file: str) -> Dict[str, Any]:
    """The LEVEL faders of `fader.skin_level_faders` (key -> file, height) that live in skin/`file`: {definition key: definition}; the four strip ground pictures
    (`render_strip_ground`) are drawn into `skins_dir` with them."""
    cells = {}
    for key, row in _style_size("fader.skin_level_faders").items():
        if row["file"] != file:
            continue
        cells[key] = build_fader_definition(key, row["height"])
        if inactive := row.get("inactive"):
            cells[inactive] = inactive_fader_definition(cells[key])
    if cells and skins_dir:
        Path(skins_dir).mkdir(parents=True, exist_ok=True)
        for strip in STRIP_GROUNDS:
            render_strip_ground(strip).save(Path(skins_dir) / strip_ground_name(strip), format="PNG")
    return cells


def render_catalog(output_path: Optional[Path] = None) -> Path:
    """Render the dark-theme calibrated fader catalogue image with white cap and shared stereo L/R meter."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_catalog")
    from components.native.meter.meter import render_stereo_meter

    title_font = bold(_style_size("font.body"))
    header_font = bold(_style_size("mixer_strip.font.header"))
    value_font = bold(_style_size("mixer_strip.font.value"))
    scale_font = bold(_style_size("mixer_strip.font.scale"))
    if any(f is None for f in (title_font, header_font, value_font, scale_font)):
        raise FileNotFoundError("Shared Titillium Web Bold font file not found")

    pad = _style_size("gap.column") * 2
    gap = _style_size("gap.column") * 3
    fader_h = _style_size("mixer_strip.fader.height_source")
    track_h = _style_size("mixer_strip.fader.track_height_source")
    track_w = _style_size("mixer_strip.fader.track_width")
    cap = render_fader_cap()
    meter_w = _style_size("mixer_strip.meter.width")
    scale_w = _style_size("mixer_strip.design.scale_width")
    col_w = scale_w + cap.width + _style_size("gap.column") + meter_w + pad
    header_h = _style_size("header.height")
    footer_h = _style_size("height.small")

    specs = (
        ("Source (0..100%)", SCALE_PERCENT, 0.75, 75.0, {"PeakL": 0.72, "PeakR": 0.68, "HoldL": 0.80, "HoldR": 0.76}),
        ("Filter (-60..+12 dB)", SCALE_LINEAR_DB, unity_normalized(SCALE_LINEAR_DB), 0.0, {"PeakL": 0.80, "PeakR": 0.76, "HoldL": 0.88, "HoldR": 0.84}),
        ("Bus/Master (-60..+6 dB)", SCALE_SKEW_DB, unity_normalized(SCALE_SKEW_DB), 0.0, {"PeakL": 0.86, "PeakR": 0.82, "HoldL": 0.94, "HoldR": 0.90}),
    )

    canvas_w = pad * 2 + len(specs) * col_w + (len(specs) - 1) * gap
    canvas_h = header_h + fader_h + footer_h + pad
    canvas = Image.new("RGBA", (canvas_w, canvas_h), _style_rgb("surface.canvas") + (255,))
    draw = ImageDraw.Draw(canvas)
    draw.text((pad, pad), "Calibrated Native Fader (Dark Theme · White Cap · Stereo L/R Meter)",
              font=title_font, fill=_style_rgb("text.value"), anchor="lt")

    y0 = header_h
    first, last = thumb_travel(track_h)
    track_top = y0 + first
    track_bottom = y0 + last
    travel = track_bottom - track_top

    for idx, (label, mode, norm, raw, meter_vals) in enumerate(specs):
        x0 = pad + idx * (col_w + gap)
        draw.text((x0 + col_w / 2, y0 - _style_size("gap.column")), label,
                  font=header_font, fill=_style_rgb("text.caption"), anchor="mb")
        render_fader_scale(draw, x0, y0, scale_w, track_h, mode, font=scale_font)
        track_cx = x0 + scale_w + cap.width // 2
        draw.rounded_rectangle(
            (track_cx - track_w // 2, track_top, track_cx + track_w // 2, track_bottom),
            radius=track_w // 2, fill=_style_rgb("theme.neon.track"), outline=_style_rgb("panel.border"), width=1,
        )
        thumb_y = int(round(track_bottom - norm * travel)) - cap.height // 2
        canvas.alpha_composite(cap, (track_cx - cap.width // 2, thumb_y))
        meter_x = x0 + scale_w + cap.width + _style_size("gap.column")
        canvas.alpha_composite(render_stereo_meter(travel, meter_vals), (meter_x, track_top))
        draw.text((track_cx, y0 + track_h + _style_size("gap.field")), format_fader_value(raw, mode),
                  font=value_font, fill=_style_rgb("text.value"), anchor="mt")

    target = Path(output_path) if output_path is not None else IMG_DIR / "catalog-fader.png"
    target.unlink(missing_ok=True)
    target.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(target, format="PNG")
    return target


__all__ = [
    "COMPONENT_DIR",
    "IMG_DIR",
    "SCALE_PERCENT",
    "SCALE_LINEAR_DB",
    "SCALE_SKEW_DB",
    "FADER_CAP_ASSET",
    "unity_normalized",
    "format_fader_value",
    "render_fader_cap",
    "write_fader_assets",
    "build_fader_definition",
    "create_fader_instance",
    "thin_scale_labels",
    "render_fader_scale",
    "render_catalog",
]


if __name__ == "__main__":
    render_catalog()

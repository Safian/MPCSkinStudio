# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""GLIDE CURVE: the picture of the portamento slope, an `Image` of type `FilmStrip` bound to the slope parameter (`master.portamento.slope`, -8 .. +8).

The host shows one frame of a vertical film strip per value of the bound parameter and, on a continuous parameter, the NEAREST frame (docs/dsp-knowledge/skin-host-behaviour.md,
"Rotated-image knob"; SDK docs/ui-reference.md 6.6). Frame `i` of `glide_curve.frames` (33) shows the slope `-range + 2 * range * i / (frames - 1)`: a step of 0.5, four detents of the
Q-Link knob (`binding::kQStep`, 1/128 of the range), so the picture is at most 0.25 slope off and the centre frame is the exact straight line. The curve is the law of the glide
(convex / linear / concave): `y = (exp(k t) - 1) / (exp(k) - 1)`, a straight line below |k| 0.05; `glide_curve.points` segments of `glide_curve.stroke` px in `accent.cyan`, round capped.
One frame is the curve cell of the Master page (`glide_curve.cell`, the frame `masterGlideFrame` of the skin) inset by `glide_curve.margin` minus `glide_curve.pad` (room for the stroke): the strip
stays far below the 16384 px the host drifts at (Open MPC NOTES.md "Knob filmstrips over 16384 px"). The skin entry is hand placed in skin/TUI.json (`Master Glide Curve`, after the frame);
`image_entry` builds what it must be and the tests compare.
"""
import math
from pathlib import Path

from components.native.selector.selector import save_png_filter0
from components.style import rgb as _rgb, size as _size

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = ImageDraw = None

COMPONENT_DIR = Path(__file__).resolve().parent
IMG_DIR = COMPONENT_DIR / "img"
ENGINE_KEY = "master.portamento.slope"
ENTRY_NAME = "Master Glide Curve"


def frame_rect():
    """The image rectangle (x, y, w, h) on the Master tab: the curve cell inset by `margin - pad`."""
    x, y, w, h = _size("glide_curve.cell")
    inset = _size("glide_curve.margin") - _size("glide_curve.pad")
    return (x + inset, y + inset, w - 2 * inset, h - 2 * inset)


def frame_count():
    return _size("glide_curve.frames")


def strip_name():
    _, _, w, h = frame_rect()
    return f"glide_curve_{frame_count()}f_{w}x{h}.png"


def slope_of(index):
    """The slope the frame `index` shows."""
    range_, frames = _size("glide_curve.range"), frame_count()
    return -range_ + 2.0 * range_ * index / (frames - 1)


def curve_y(slope, t):
    """The glide law at `t` (0 .. 1): 0 .. 1, convex for a positive and concave for a negative slope, a straight line for a slope near 0."""
    if abs(slope) < 0.05:
        return t
    return (math.exp(slope * t) - 1.0) / (math.exp(slope) - 1.0)


def render_frame(index):
    """One frame (the size of `frame_rect`), transparent, the curve from the lower left to the upper right corner of the box inside `pad`."""
    if Image is None:
        raise RuntimeError("Pillow is required to render the glide curve")
    _, _, w, h = frame_rect()
    scale, pad, points = _size("sampling.standard"), _size("glide_curve.pad"), _size("glide_curve.points")
    image = Image.new("RGBA", (w * scale, h * scale))
    pen = ImageDraw.Draw(image)
    colour = _rgb("accent.cyan") + (255,)
    width = max(1, round(_size("glide_curve.stroke") * scale))
    slope = slope_of(index)
    x0, y0, span_x, span_y = pad * scale, (h - pad) * scale, (w - 2 * pad) * scale, (h - 2 * pad) * scale
    line = [(x0 + span_x * i / points, y0 - span_y * curve_y(slope, i / points)) for i in range(points + 1)]
    pen.line(line, fill=colour, width=width, joint="curve")
    cap = width / 2
    for px, py in (line[0], line[-1]):
        pen.ellipse((px - cap, py - cap, px + cap, py + cap), fill=colour)
    return image.resize((w, h), Image.Resampling.LANCZOS)


def render_strip():
    """The vertical film strip: frame 0 on top (slope -range), the last frame at the bottom."""
    _, _, w, h = frame_rect()
    strip = Image.new("RGBA", (w, h * frame_count()))
    for index in range(frame_count()):
        strip.paste(render_frame(index), (0, index * h))
    return strip


def write_strip(directory):
    """Writes the strip into `directory` (hardware PNG encoding: scanline filter 0) and returns its file name."""
    Path(directory).mkdir(parents=True, exist_ok=True)
    save_png_filter0(render_strip(), Path(directory) / strip_name())
    return strip_name()


def image_entry(handle):
    """The skin entry on the Master tab: the film strip `Image` over the curve cell, `Data` remapped to `handle` (`Parameter N` of `master.portamento.slope`)."""
    x, y, w, h = frame_rect()
    return {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": ENTRY_NAME,
            "type": "Image",
            "data": {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": strip_name(), "numFrames": frame_count(), "handleName": "Data"},
        },
        "handle remapping": {"version": 1, "map": [{"key": "Data", "value": handle}]},
        "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Hide", "whenVisible": "Always", "boundsType": "Absolute", "bounds": f"{x} {y} {w} {h}"},
    }


def build_skin_definitions(skins_dir):
    """The registry builder: this component owns no local definition, it writes its strip into the skin directory (the Image entry stands in the tab of skin/TUI.json)."""
    write_strip(skins_dir)
    return {}


def write_catalog_images(directory=IMG_DIR):
    return write_strip(directory)


__all__ = ["COMPONENT_DIR", "ENGINE_KEY", "ENTRY_NAME", "IMG_DIR", "build_skin_definitions", "curve_y", "frame_count", "frame_rect", "image_entry", "render_frame", "render_strip",
           "slope_of", "strip_name", "write_catalog_images", "write_strip"]

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native MPC dial composed by the host from two layers instead of a 127-frame film strip per size.

The dial of components/native/level has a static track, a value arc that grows with the value, and a pointer with its thumb that only rotates
about the centre. This component ships them as:

  ring     `rotary_ring_<uni|bi>[_disabled]_<N>f.png`  the track with the value arc, a short film strip shown by an `Image`: the arc changes shape, so it
                                                       cannot be a rotated picture; the thumb covers the step between two frames
  pointer  `rotary_pointer[_disabled].png`             the pointer and the thumb, the `foregroundImage` of a `RotatingImage` knob: the host rotates it with the value
  clear    `rotary_clear.png`                          the knob's `backgroundImage`: nothing, because the knob is painted over the ring (a track there would hide the arc)

Every picture is drawn at ONE reference size (`rotary.reference`, the largest dial of the skin, so the host only ever reduces it) by the level recipe
(`render_dial_frame`, chosen layers). A dial of any size is an instance of the dial type (`rotaryDial_*`): its two layers have proportional bounds and the host
scales the pictures to them. The disabled look is the enabled picture through `style.dim_artwork`, the one disabled look of every control face.

Host facts this relies on (docs/dsp-knowledge/skin-host-behaviour.md, "Rotated-image knob"): the host rotates the foreground about the centre of the knob bounds
through 311 degrees, symmetric about 12 o'clock, unrotated at `rotary.rest.value`: the dial tokens `knob.start.degrees` and `knob.sweep.degrees` hold that range, so the ring fits;
both knob pictures and an `Image` film strip frame are scaled to the bounds; `imageScale` multiplies that fit and stays 1.

SDK: ui-reference.md 6.2 Knob (`RotatingImage`: `foregroundImage`, `backgroundImage`, `imageScale`), 6.6 Image (`FilmStrip`).
"""
from pathlib import Path

from components.style import native_color as _native_color, size as _size

try:
    from PIL import Image
except ImportError:
    Image = None

REFERENCE = _size("rotary.reference")
SWEEP = _size("knob.sweep.degrees")
REST = _size("rotary.rest.value")
RING_FRAMES = _size("rotary.ring.frames")
POLARITIES = ("UniPolar", "BiPolar")
CLEAR_NAME = "rotary_clear.png"


def _family(polarity):
    if polarity not in POLARITIES:
        raise ValueError(f"Unsupported native dial polarity: {polarity}")
    return "bi" if polarity == "BiPolar" else "uni"


def ring_name(polarity="UniPolar", disabled=False):
    return f"rotary_ring_{_family(polarity)}{'_disabled' if disabled else ''}_{RING_FRAMES}f.png"


def pointer_name(disabled=False):
    return f"rotary_pointer{'_disabled' if disabled else ''}.png"


def _layers(value, polarity, parts, disabled):
    from components.native.level.level import render_dial_frame
    from components.style import dim_artwork
    if Image is None:
        raise RuntimeError("Pillow is required to render the dial layers")
    picture = render_dial_frame(REFERENCE, value, bipolar=polarity == "BiPolar", parts=parts)
    return dim_artwork(picture) if disabled else picture


def ring_frame_value(index, lag=None):
    """The value whose arc frame `index` shows. The host shows the frame nearest to the value, so each frame is drawn `rotary.ring.lag.frames` of a step short:
    the arc end never runs ahead of the thumb, it stays under it."""
    lag = _size("rotary.ring.lag.frames") if lag is None else lag
    return min(max((index - lag) / (RING_FRAMES - 1), 0.0), 1.0)


def ring_frame_index(value):
    """The frame the host shows for `value` (the nearest one)."""
    return min(RING_FRAMES - 1, int(min(max(float(value), 0.0), 1.0) * (RING_FRAMES - 1) + 0.5))


def render_ring_frame(index, polarity="UniPolar", disabled=False, lag=None):
    return _layers(ring_frame_value(index, lag), polarity, ("track", "arc"), disabled)


def render_ring_strip(polarity="UniPolar", disabled=False, lag=None):
    """The track with the value arc, RING_FRAMES frames from the minimum (top) to the maximum."""
    strip = Image.new("RGBA", (REFERENCE, REFERENCE * RING_FRAMES))
    for index in range(RING_FRAMES):
        strip.paste(render_ring_frame(index, polarity, disabled, lag), (0, index * REFERENCE))
    return strip


def render_pointer(disabled=False):
    """The rotating layer: the pointer and its thumb, drawn at the value where the host leaves the picture unrotated."""
    return _layers(REST, "UniPolar", ("pointer",), disabled)


def render_clear():
    from components.style import opacity, rgba
    return Image.new("RGBA", (REFERENCE, REFERENCE), rgba("ink.black", opacity("transparent")))


def render_composed(value, polarity="UniPolar", disabled=False, *, diameter=None):
    """What the host shows for `value`: the nearest ring frame and the pointer rotated about the centre; reduced to `diameter` (catalogue and tests)."""
    value = min(max(float(value), 0.0), 1.0)
    out = render_ring_frame(ring_frame_index(value), polarity, disabled)
    out.alpha_composite(render_pointer(disabled).rotate(-(value - REST) * SWEEP, resample=Image.Resampling.BICUBIC))
    if diameter is not None and diameter != REFERENCE:
        out = out.resize((diameter, diameter), Image.Resampling.LANCZOS)
    return out


def write_pictures(skins_dir):
    """Every picture of the component into `skins_dir`: the clear background, the pointer and the two ring strips, enabled and disabled. Returns the file names."""
    render_clear().save(Path(skins_dir) / CLEAR_NAME)
    names = [CLEAR_NAME]
    for disabled in (False, True):
        render_pointer(disabled).save(Path(skins_dir) / pointer_name(disabled))
        names.append(pointer_name(disabled))
        for polarity in POLARITIES:
            render_ring_strip(polarity, disabled).save(Path(skins_dir) / ring_name(polarity, disabled))
            names.append(ring_name(polarity, disabled))
    return names


def knob_data(*, disabled=False, handle="Data"):
    """Knob data of the rotated pointer (SDK 6.2, version 4). A disabled dial does not follow a drag."""
    return {
        "version": 4,
        "knobType": "RotatingImage",
        "foregroundImage": pointer_name(disabled),
        "backgroundImage": CLEAR_NAME,
        "imageScale": 1.0,
        "dragOrientation": "None" if disabled else "Vertical",
        "handleName": handle,
    }


def ring_image_data(polarity="UniPolar", *, disabled=False, handle="Data"):
    """Image data of the ring film strip (SDK 6.6, version 2); it lies under the knob and follows the same handle."""
    return {"version": 2, "imageType": "FilmStrip", "colour": _native_color("transparent"), "image": ring_name(polarity, disabled),
            "numFrames": RING_FRAMES, "handleName": handle}


def definition_key(polarity="UniPolar", disabled=False):
    return f"rotaryDial_{_family(polarity)}{'_disabled' if disabled else ''}"


def dial_definition(polarity="UniPolar", *, disabled=False):
    """The dial as ONE component type that a cell places where a film strip `Knob` would stand: the ring strip and, over it, the rotated pointer knob, both over the
    whole instance (proportional bounds), bound to the instance's `Data`. An instance of any size scales both layers. The focus ring and the labels stay the cell's."""
    def part(name, kind, data, focus):
        return {
            "version": 2,
            "componentData": {"version": 1, "name": name, "type": kind, "data": data},
            "handle remapping": {"version": 1, "map": []},
            "bounds": {"version": 1, "acceptsHWFocus": focus, "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                       "boundsType": "Proportional", "bounds": "0 0 1 1"},
        }

    clear = {"version": 1, "colour": _native_color("transparent"), "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(clear), "unfocussed": dict(clear)},
            "ignoreMousePresses": bool(disabled), "disableCoarseDataWheel": bool(disabled),
            "componentsData": [part("ring", "Image", ring_image_data(polarity, disabled=disabled), "No"),
                               part("knob", "Knob", knob_data(disabled=disabled), "No" if disabled else "Yes")]}


def build_skin_definitions(skins_dir):
    """The four dial types (`rotaryDial_<uni|bi>[_disabled]`) of skin/defs_common.json, with the pictures written into `skins_dir`."""
    if skins_dir is not None:
        write_pictures(skins_dir)
    return {definition_key(polarity, disabled): dial_definition(polarity, disabled=disabled) for polarity in POLARITIES for disabled in (False, True)}


def dial_part(name, rect, polarity="UniPolar", *, disabled=False, handle="Data"):
    """A cell's dial entry at `rect` (x, y, w, h): an instance of the dial type. A `handle` other than Data is passed in as the instance's Data."""
    remap = [] if handle == "Data" else [{"key": "Data", "value": handle}]
    return {
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": definition_key(polarity, disabled), "data": {"version": 1, "handleName": "Data"}},
        "handle remapping": {"version": 1, "map": remap},
        "bounds": {"version": 1, "acceptsHWFocus": "No" if disabled else "Children", "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                   "boundsType": "Absolute", "bounds": "%d %d %d %d" % tuple(rect)},
    }


def render_catalog(path, *, values=(0.0, 0.5, 1.0)):
    """The catalogue picture: the composed dial at the three states, enabled then disabled, unipolar above bipolar, at the reference size."""
    gap = _size("dial.preview.strip.gap")
    columns = [(value, disabled) for disabled in (False, True) for value in values]
    sheet = Image.new("RGBA", (len(columns) * REFERENCE + (len(columns) - 1) * gap, 2 * REFERENCE + gap))
    for row, polarity in enumerate(POLARITIES):
        for column, (value, disabled) in enumerate(columns):
            sheet.alpha_composite(render_composed(value, polarity, disabled), (column * (REFERENCE + gap), row * (REFERENCE + gap)))
    sheet.save(path)


__all__ = [
    "REFERENCE", "SWEEP", "REST", "RING_FRAMES", "POLARITIES", "CLEAR_NAME", "ring_name", "pointer_name", "ring_frame_value", "ring_frame_index",
    "render_ring_frame", "render_ring_strip", "render_pointer", "render_clear", "render_composed", "write_pictures", "knob_data", "ring_image_data",
    "definition_key", "dial_definition", "build_skin_definitions", "dial_part", "render_catalog",
]

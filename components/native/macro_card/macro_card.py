# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native MPC MacroCard component, definitions, and renderer."""
import copy
from pathlib import Path

from components.native.button.button import action_art, action_button, button, entry, in_slot, write_transparent_hit
from components.native.level.level import FRAMES as SUB_DIAL_FRAMES, labelled_dial_definition, value_label, vertical_cell, write_strip
from components.style import (
    argb as _style_argb,
    color as _style_color,
    focus_ring_data,
    opacity as _style_opacity,
    rgba as _style_rgba,
    size as _style_size,
    shared_font_path as _shared_font_path,
)
import tempfile
from types import SimpleNamespace

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    Image = ImageDraw = ImageFont = None

CARD_WIDTH, CARD_HEIGHT = _style_size('macro_card.width'), _style_size('macro_card.height')
# The dial of the card is the standard vertical cell without its caption (the card shows the name in a field of its own below the dial): the knob and the value
# come from `level.vertical_cell`, the name field stands `macro_card.name_gap` px under the cell.
_CELL_RECTS, _CELL_STYLE, _CELL_SIZE = vertical_cell(_style_size('macro_card.width'), caption=False)
DIAL_RECT = (0, 0, *_CELL_SIZE)
KNOB_RECT = _CELL_RECTS["knob"]
NAME_RECT = ((CARD_WIDTH - _style_size('macro_card.name_size')[0]) // 2, DIAL_RECT[3] + _style_size('macro_card.name_gap'), *_style_size('macro_card.name_size'))
NAME_HIT_RECT = (4, NAME_RECT[1] - 16, 144, _style_size('height.high'))
VALUE_RECT = _CELL_RECTS["value"]
TARGET_FACE_SIZE = tuple(_style_size('macro_card.target_face_size'))
# The compact native card uses the shared level definition and an inset target button.
# render_macro_card and the catalogue preview draw the skin layout. DIAL_RECT is the focus rect inside the level definition.
SKIN_DIAL_RECT = DIAL_RECT
SKIN_TARGET_RECT = tuple(_style_size('macro_card.skin_target_rect'))
SUB_DIAL_SIZE = KNOB_RECT[2]
DEFAULT_MACRO_DIAL_RECTS = {
    "focus": DIAL_RECT,
    "knob": KNOB_RECT,
    "name": NAME_RECT,
}

FONT_FILE = _shared_font_path()


def bold(size):
    if ImageFont is None or not FONT_FILE.is_file():
        return None
    return ImageFont.truetype(str(FONT_FILE), size)


def macro_level_definition(skins_dir=None, *, include_name=True):
    """The dial of the MacroCard: the standard vertical cell (`level.vertical_cell`, without its caption); `include_name` adds the name field below it (`NAME_RECT`), as the catalogue preview shows it."""
    rects = {"focus": DIAL_RECT, "knob": KNOB_RECT, "value": VALUE_RECT, **({"name": NAME_RECT} if include_name else {})}
    return labelled_dial_definition(rects, polarity="UniPolar", skins_dir=skins_dir, focus=True, ring_focus="No", justification="horizontallyCentred verticallyCentred", **_CELL_STYLE)


def build_macro_card_definition(skins_dir, *, level_type="macroSubLevel"):
    """Build the card entry. Use build_macro_card_definitions to export the complete standalone skin definitions."""
    level = entry(
        "level",
        level_type,
        {"version": 1, "handleName": "Data"},
        SKIN_DIAL_RECT,
    )
    # The existing shared button art supplies the face; the host Label draws current
    # assignment state, and the shared transparent hit button owns the gesture.
    face_asset = action_button(
        SimpleNamespace(skins_dir=Path(skins_dir)), "target face",
        (SKIN_TARGET_RECT[0], SKIN_TARGET_RECT[1], *TARGET_FACE_SIZE),
        "Target", text=" ", width=TARGET_FACE_SIZE[0], height=TARGET_FACE_SIZE[1],
    )["componentData"]["data"]["onImage"]
    face = entry("target face", "Image", {"version": 2, "imageType": "Regular",
                 "colour": _style_argb("ink.black", 0), "image": face_asset},
                 SKIN_TARGET_RECT, focus="No")
    label = value_label("target text", SKIN_TARGET_RECT,
                        height=_style_size("macro_card.sub_dial_definition.style.font.height"))
    label["componentData"]["data"]["handleName"] = "TargetText"
    label["componentData"]["data"]["textStyle"]["colour"] = _style_argb("text.icon")
    target = button("target", SKIN_TARGET_RECT, write_transparent_hit(skins_dir),
                    remaps=(("Data", "Target"),))
    background = {"version": 1, "colour": _style_argb("ink.black", 0), "image": ""}
    return {
        "version": 2,
        "actions": [],
        "backgroundData": {"version": 1, "focussed": background.copy(), "unfocussed": background},
        "ignoreMousePresses": False,
        "disableCoarseDataWheel": False,
        "componentsData": [level, face, label, target],
    }


def build_macro_card_definitions(
    skins_dir, *, include_name=True, level_type="macroSubLevel"
):
    """Export both SDK definitions and all images required by a standalone MacroCard."""
    return {
        level_type: macro_level_definition(skins_dir, include_name=include_name),
        "macroCard": build_macro_card_definition(skins_dir, level_type=level_type),
    }


def build_skin_definitions(skins_dir):
    """The definitions the skin carries (`macroSubLevel`, `macroCard`): the card shows its name in its own field, so the dial has no caption label."""
    return build_macro_card_definitions(skins_dir, include_name=False)


def build_macro_card_instance(
    name, param_idx, rect, *, target_handle, target_text_handle, caption=None, card_type="macroCard", root_gate=None, gates=()
):
    """Bind the continuous value and target action independently for each card."""
    if not target_handle or not target_text_handle or param_idx < 0:
        raise ValueError("The macro parameter, target action and target text must all be supplied")
    model = f"Parameter {param_idx}"
    handles = (
        ("Data", model),
        ("Caption", f"WithName[{caption}]/" + model if caption else model),
        ("Target", target_handle),
        ("TargetText", target_text_handle),
    )
    return entry(
        name,
        card_type,
        {"version": 1, "handleName": "Data"},
        rect,
        handles,
        gates=tuple(gates) + ((root_gate,) if root_gate else ()),
        focus="Children",
    )


def expected_instance(entry, index):
    """What `build_macro_card_instance` makes of a skin card entry (`entry`, its index among the cards): the entry's own name, type, rect, gates and handles
    (`Data`, the caption name of `Caption`, `Target`, `TargetText`). The generator's `--check` compares the hand-placed skin cards with this."""
    handles = {item["key"]: item["value"] for item in entry["handle remapping"]["map"]}
    caption = handles["Caption"]
    bounds = entry["bounds"]
    return build_macro_card_instance(
        entry["componentData"]["name"], int(handles["Data"].rsplit(" ", 1)[1]), tuple(int(v) for v in bounds["bounds"].split()),
        target_handle=handles["Target"], target_text_handle=handles["TargetText"], card_type=entry["componentData"]["type"],
        caption=caption[len("WithName["):caption.index("]/")] if caption.startswith("WithName[") else None,
        gates=tuple(bounds.get("additionalInvalidatingHandles", ())),
    )


def render_macro_card(
    level_definition,
    strip_image,
    name,
    percent,
    target,
    width=CARD_WIDTH,
    height=CARD_HEIGHT,
    button_width=None,
):
    """Renders one authentic MacroCard reading geometry and assets from level_definition."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_macro_card")
    card = Image.new("RGBA", (width, height), _style_rgba("ink.black", _style_opacity("transparent")))
    draw = ImageDraw.Draw(card)

    # 1. Read knob geometry from level_definition
    knob_comp = next(
        c for c in level_definition["componentsData"] if c["componentData"]["name"] == "knob"
    )
    knob_bounds = [int(v) for v in knob_comp["bounds"]["bounds"].split()]
    knob_data = knob_comp["componentData"]["data"]
    num_frames = knob_data.get("numFrames", SUB_DIAL_FRAMES)

    # Crop knob frame from filmstrip
    norm_val = max(0.0, min(100.0, float(percent))) / 100.0
    frame_idx = round(norm_val * (num_frames - _style_size('macro_card.macro_card.frame.idx')))
    dial_frame = strip_image.crop(
        (0, frame_idx * SUB_DIAL_SIZE, SUB_DIAL_SIZE, (frame_idx + _style_size('macro_card.macro_card.dial.frame')) * SUB_DIAL_SIZE)
    )
    card.alpha_composite(dial_frame, (SKIN_DIAL_RECT[0] + knob_bounds[0], SKIN_DIAL_RECT[1] + knob_bounds[1]))   # the level sits at SKIN_DIAL_RECT in the card

    # 2. Read name geometry from level_definition
    name_comp = next(
        c for c in level_definition["componentsData"] if c["componentData"]["name"] == "name"
    )
    name_bounds = [int(v) for v in name_comp["bounds"]["bounds"].split()]
    name_style = name_comp["componentData"]["data"]["textStyle"]
    name_font_size = round(name_style["font"]["height"])
    name_colour_hex = "#" + name_style["colour"][-6:]
    f_name = bold(name_font_size)
    if f_name is None:
        raise FileNotFoundError(f"Font file not found: {FONT_FILE}")
    y_name = SKIN_DIAL_RECT[1] + name_bounds[1] + name_bounds[3] // 2
    if "horizontallyCentred" in name_style.get("justification", ""):
        draw.text((name_bounds[0] + name_bounds[2] // 2, y_name), name, font=f_name, fill=name_colour_hex, anchor="mm")
    else:
        draw.text((name_bounds[0], y_name), name, font=f_name, fill=name_colour_hex, anchor="lm")

    # 3. Read value geometry from level_definition (frameless percentage)
    val_comp = next(
        c for c in level_definition["componentsData"] if c["componentData"]["name"] == "value"
    )
    val_bounds = [int(v) for v in val_comp["bounds"]["bounds"].split()]
    val_style = val_comp["componentData"]["data"]["textStyle"]
    val_font_size = round(val_style["font"]["height"])
    val_colour_hex = "#" + val_style["colour"][-6:]
    f_val = bold(val_font_size)
    if f_val is None:
        raise FileNotFoundError(f"Font file not found: {FONT_FILE}")
    y_val = SKIN_DIAL_RECT[1] + val_bounds[1] + val_bounds[3] // 2
    if "horizontallyCentred" in val_style.get("justification", ""):
        draw.text((val_bounds[0] + val_bounds[2] // 2, y_val), f"{round(percent)}%", font=f_val, fill=val_colour_hex, anchor="mm")
    else:
        draw.text((val_bounds[0], y_val), f"{round(percent)}%", font=f_val, fill=val_colour_hex, anchor="lm")

    # 4. Preview the actual native face and its separate live Label.
    face = action_art(text=" ", width=button_width or TARGET_FACE_SIZE[0], height=TARGET_FACE_SIZE[1])
    face = in_slot(face, TARGET_FACE_SIZE).resize((SKIN_TARGET_RECT[2], SKIN_TARGET_RECT[3]), Image.Resampling.LANCZOS)
    card.alpha_composite(face, (SKIN_TARGET_RECT[0], SKIN_TARGET_RECT[1]))
    f_target = bold(round(_style_size("macro_card.sub_dial_definition.style.font.height")))
    draw.text((SKIN_TARGET_RECT[0] + SKIN_TARGET_RECT[2] // 2,
               SKIN_TARGET_RECT[1] + SKIN_TARGET_RECT[3] // 2),
              target or "NO TARGET", font=f_target, fill=_style_color("text.icon"), anchor="mm")

    return card


def render_macro_preview(output_path):
    """Renders authentic 3-card comparison preview and saves to output_path."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_macro_preview")
    samples = [
        ("MACRO 1", 50, "1 TARGET"),
        ("MACRO 2", 75, "3 TARGETS"),
        ("MACRO 3", 0, "NO TARGET"),
    ]

    card_w, card_h = CARD_WIDTH, CARD_HEIGHT
    pad_x, pad_y = _style_size('macro_card.macro_preview.pad.x.pad.y'), _style_size('macro_card.macro_preview.pad.x.pad.y')
    total_w = len(samples) * card_w + (len(samples) + _style_size('macro_card.macro_preview.total.w')) * pad_x
    total_h = card_h + _style_size('macro_card.macro_preview.total.h') * pad_y

    canvas = Image.new("RGBA", (total_w, total_h), _style_color("surface.control"))

    with tempfile.TemporaryDirectory() as td:
        skins_dir = Path(td)
        level_def = macro_level_definition(skins_dir)
        strip_path = skins_dir / "play_sub_level_90.png"
        write_strip(strip_path, SUB_DIAL_SIZE)   # the preview's own strip: the skin's dial is the layered type
        with Image.open(strip_path) as strip_im:
            for idx, (name, val, tgt) in enumerate(samples):
                card_im = render_macro_card(
                    level_def, strip_im, name, val, tgt, width=card_w, height=card_h
                )
                x = pad_x + idx * (card_w + pad_x)
                canvas.alpha_composite(card_im, (x, pad_y))

    out_file = Path(output_path)
    out_file.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_file)
    return str(out_file)


class MacroCard:
    """Component namespace and factory class for MacroCard."""
    build_definition = staticmethod(build_macro_card_definition)
    build_instance = staticmethod(build_macro_card_instance)
    level_definition = staticmethod(macro_level_definition)
    render_card = staticmethod(render_macro_card)
    render_preview = staticmethod(render_macro_preview)


def render_catalog(output_path=None):
    """Write catalog-macro-card.png directly into macro_card/img/."""
    target = Path(output_path) if output_path is not None else Path(__file__).resolve().parent / "img" / "catalog-macro-card.png"
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as td:
        level_def = macro_level_definition(Path(td))
        write_strip(Path(td) / "play_sub_level_90.png", SUB_DIAL_SIZE)
        with Image.open(Path(td) / "play_sub_level_90.png") as strip:
            render_macro_card(level_def, strip, "MACRO 1", 50, "1 TARGET", width=CARD_WIDTH, height=CARD_HEIGHT).save(target)
    return target


__all__ = [
    "CARD_WIDTH",
    "CARD_HEIGHT",
    "DIAL_RECT",
    "KNOB_RECT",
    "NAME_RECT",
    "NAME_HIT_RECT",
    "VALUE_RECT",
    "TARGET_FACE_SIZE",
    "SKIN_DIAL_RECT",
    "SKIN_TARGET_RECT",
    "SUB_DIAL_SIZE",
    "DEFAULT_MACRO_DIAL_RECTS",
    "FONT_FILE",
    "bold",
    "macro_level_definition",
    "build_skin_definitions",
    "build_macro_card_definition",
    "build_macro_card_definitions",
    "build_macro_card_instance",
    "expected_instance",
    "render_macro_card",
    "render_macro_preview",
    "render_catalog",
    "MacroCard",
]


if __name__ == "__main__":
    render_catalog()

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared native name-value component for Akai MPC standalone UI.

Layout rules:
- Heights supported: 48 px (base), 40 px (compact), 32 px (minimal)
- Parameter name on the left, OUTSIDE the frame (e.g. SEM, CRS, OCT, FIN)
- ONLY the right-side host-formatted value is inside the frame (e.g. [ 0 ], [ +7 ], [ -12.50 ])
- Visual example: SEM [ +7 ]
- NO Q-Link number or yellow chip is drawn on or inside the component face
- Reuses existing NumberField / Label native definitions and style
- Preserves full Q-Link binding, touch gesture (numeric overlay popup), and coarse data wheel editing
"""

import copy
from pathlib import Path

from components.style import (
    NUMBER_POPUP,
    focus_ring_data,
    number_actions,
    argb as _style_argb,
    color as _style_color,
    opacity as _style_opacity,
    native_color as _style_native_color,
    rgba as _style_rgba,
    size as _style_size,
    inactive_text_style as _inactive_text_style,
)
from PIL import Image, ImageDraw, ImageFont

# Visual theme palette matching the reference image and SynthyBoy MPC dark theme
BG_CELL = _style_color("field.surface")
BORDER_CELL = _style_color("field.border")
BG_CELL_FOCUS = _style_color("field.focus")
TEXT_LABEL = _style_color("text.label")
TEXT_VALUE = _style_color("field.value")

DEFAULT_HEIGHT = _style_size('height.medium')
DEFAULT_WIDTH = _style_size('name_value.width')
DEFAULT_BOX_WIDTH = _style_size('name_value.box.width')
POPUP_NUMBER_MENU = NUMBER_POPUP


HEIGHT_PRESETS = {_style_size(height): {key: _style_size(token) for key, token in preset.items()}
                  for height, preset in _style_size('name_value.presets').items()}


def _get_font(size):
    from components.style import shared_font_path
    font = shared_font_path()
    if not font.is_file():
        raise FileNotFoundError(f"Font file not found: {font}")
    return ImageFont.truetype(str(font), size)


def bold(size):
    """Convenience font helper for callers/previews."""
    return _get_font(size)


def get_height_preset(height):
    """Return the calibrated styling preset for the given height."""
    if height in HEIGHT_PRESETS:
        return HEIGHT_PRESETS[height]
    if height >= _style_size('name_value.get_height_preset.geometry'):
        return HEIGHT_PRESETS[_style_size('height.medium')]
    elif height >= _style_size('name_value.get_height_preset.geometry.offset1'):
        return HEIGHT_PRESETS[_style_size('height.intermediate')]
    else:
        return HEIGHT_PRESETS[_style_size('height.small')]


def render_name_value_box_face(width=DEFAULT_BOX_WIDTH, height=DEFAULT_HEIGHT, *, radius=None, scale=_style_size('name_value.name_value_box_face.geometry')):
    """Render antialiased background cell face (rounded rectangle) for the number box."""
    if radius is None:
        radius = get_height_preset(height)["radius"]
    w, h = width * scale, height * scale
    from components.style import neon_hardware, rgb
    if neon_hardware():
        from components.native.button.button import gradient_face
        face, _ = gradient_face((w, h), inset=scale // 2, radius=radius * scale,
                                frame=scale, span=_style_size("control.gradient"),
                                fill=(rgb("surface.control"), rgb("field.surface")),
                                line=(rgb("field.border"), rgb("selector.dropdown.border.bottom")))
        return face.resize((width, height), Image.Resampling.LANCZOS)
    im = Image.new("RGBA", (w, h), _style_rgba("ink.black", _style_opacity("transparent")))
    draw = ImageDraw.Draw(im)

    pad = scale // 2
    draw.rounded_rectangle(
        (pad, pad, w - pad - _style_size('name_value.name_value_box_face.rounded_rectangle'), h - pad - _style_size('name_value.name_value_box_face.rounded_rectangle')),
        radius=radius * scale,
        fill=BG_CELL,
        outline=BORDER_CELL,
        width=scale,
    )
    return im.resize((width, height), Image.Resampling.LANCZOS)


def render_name_value_preview(
    name,
    value,
    width=DEFAULT_WIDTH,
    height=DEFAULT_HEIGHT,
    *,
    box_width=DEFAULT_BOX_WIDTH,
    radius=None,
    scale=_style_size('name_value.name_value_preview.geometry'),
    pad_x=None,
    font_name=None,
    font_value=None,
    bg_canvas=None,
):
    """Render the real native name-value component visual with given name and value.

    Strictly adheres to:
    - 48 px, 40 px, or 32 px height
    - Parameter name on the left, OUTSIDE the frame
    - ONLY the right-side host-formatted value inside the frame (e.g. SEM [ +7 ])
    - NO yellow Q-Link badge or number
    """
    preset = get_height_preset(height)
    r = radius if radius is not None else preset["radius"]
    px = pad_x if pad_x is not None else preset["pad_x"]

    w, h = width * scale, height * scale
    bw = min(box_width, width - _style_size('name_value.name_value_preview.bw')) * scale
    bx = w - bw

    if bg_canvas:
        im = Image.new("RGBA", (w, h), bg_canvas)
    else:
        im = Image.new("RGBA", (w, h), _style_rgba("ink.black", _style_opacity("transparent")))
    draw = ImageDraw.Draw(im)

    # Right side: Framed rounded cell for the number ONLY
    pad = scale // 2
    draw.rounded_rectangle(
        (bx + pad, pad, w - pad - _style_size('name_value.name_value_preview.rounded_rectangle'), h - pad - _style_size('name_value.name_value_preview.rounded_rectangle')),
        radius=r * scale,
        fill=BG_CELL,
        outline=BORDER_CELL,
        width=scale,
    )

    fn = font_name or _get_font(int(preset["label_size"] * scale))
    fv = font_value or _get_font(int(preset["value_size"] * scale))

    # Left: Short parameter name (outside the frame)
    draw.text((px * scale, h / 2), str(name), fill=TEXT_LABEL, font=fn, anchor="lm")

    # Right: Formatted value centered inside the framed box
    draw.text((bx + bw / 2, h / 2), str(value), fill=TEXT_VALUE, font=fv, anchor="mm")

    return im.resize((width, height), Image.Resampling.LANCZOS)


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


def _label_component(name, kind, handle, rect, font_height, colour, justification):
    """Create a native Label child component."""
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
                        "height": float(font_height),
                    },
                    "colour": colour,
                    "justification": justification,
                    "case": "Original",
                },
                "type": kind,
                "handleName": handle,
            },
        },
        "handle remapping": {"version": 1, "map": []},
        "bounds": _bounds(rect, focus="No"),
    }


def build_name_value_definition(
    name="sharedNativeNameValue",
    rect=(0, 0, DEFAULT_WIDTH, DEFAULT_HEIGHT),
    skins_dir=None,
    *,
    box_width=DEFAULT_BOX_WIDTH,
    box_height=None,
    popup=POPUP_NUMBER_MENU,
    handle="Data",
    caption_handle="Caption",
    caption_kind="Name",
    label_size=None,
    value_size=None,
    label_colour=_style_argb("text.label"),
    value_colour=_style_argb("field.value"),
    pad_x=None,
    radius=None,
    with_face_art=True,
    stacked=False,
    caption_height=None,
    box_top=None,
):
    """Build the Akai MPC native component definition dictionary for a name-value field.

    Supports:
    1. 48 px standard height, 40 px compact height, or 32 px minimal height (or slot-defined height).
    2. Left-aligned Label for short parameter name outside the frame (handleName='Caption', type='Name').
    3. Framed number box on the right enclosing ONLY the host-formatted value (handleName='Data', type='Value').
    4. NO Q-Link number or yellow badge is placed in the component.
    5. Interactive touch and editing via 'Show Overlay' to 'fx editor number menu'
       on Mouse Down and Enter Pressed across the entire control footprint.
    6. Hardware Q-Link and data wheel editing enabled (disableCoarseDataWheel=False).
    7. SDK Focus ring child included for hardware navigation, focused on the number box.
    8. stacked=True: the name centred ABOVE the box (caption_height tall, the caption of a dial
       or a titled selector beside it), the box centred under it at box_top (default: right under
       the name), box_width wide at most.
    """
    w, h = rect[2], rect[3]
    if stacked:
        caption_h = _style_size('active_text.default.height') if caption_height is None else caption_height
        bh = min(h - caption_h, _style_size('height.high') if box_height is None else box_height)
        by = caption_h if box_top is None else box_top
        if bh < _style_size('height.high') or by < caption_h or by + bh > h:
            raise ValueError("A stacked name-value field needs its name and a box of at least 56 px")
    else:
        bh = h if box_height is None else min(h, box_height)
        by = (h - bh) // 2
    preset = get_height_preset(bh)

    r = radius if radius is not None else preset["radius"]
    px = pad_x if pad_x is not None else preset["pad_x"]
    lbl_sz = label_size if label_size is not None else preset["label_size"]
    val_sz = value_size if value_size is not None else preset["value_size"]

    if stacked:
        bw = min(box_width, w)
        bx = (w - bw) // 2
        lbl_sz = label_size if label_size is not None else _style_size('font.caption')
        val_sz = value_size if value_size is not None else _style_size('font.value.large')
    else:
        bw = min(box_width, w - _style_size('name_value.build_name_value_definition.bw'))
        bx = w - bw

    actions = number_actions(handle=handle, popup=popup)

    # Root background is transparent: parameter name sits on the parent panel without a bounding frame
    bg_unfocused = {"version": 1, "colour": _style_native_color("transparent"), "image": ""}
    bg_focused = {"version": 1, "colour": _style_native_color("transparent"), "image": ""}

    # Focus ring surrounds the framed number box
    focus_ring = {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": "focus",
            "type": "Focus",
            "data": focus_ring_data(),
        },
        "handle remapping": {"version": 1, "map": []},
        "bounds": dict(_bounds((bx, by, bw, bh)), whenVisible="WhenFocussed"),
    }

    children = [focus_ring]

    # Optional antialiased background face image decoration for the number box only
    if skins_dir and with_face_art:
        skins_path = Path(skins_dir)
        skins_path.mkdir(parents=True, exist_ok=True)
        suffix = "" if r == preset["radius"] else f"_r{r}"
        filename = f"name_value_box_{bw}x{bh}{suffix}.png"
        face_im = render_name_value_box_face(bw, bh, radius=r)
        face_im.save(skins_path / filename)

        decor = {
            "version": 2,
            "componentData": {
                "version": 1,
                "name": "Face",
                "type": "Image",
                "data": {
                    "version": 2,
                    "imageType": "Regular",
                    "colour": _style_native_color("transparent"),
                    "image": filename,
                },
            },
            "handle remapping": {"version": 1, "map": []},
            "bounds": _bounds((bx, by, bw, bh)),
        }
        children.append(decor)

    # Left (or above, when stacked): parameter name outside the frame
    if stacked:
        label_rect, justification = (0, 0, w, caption_h), "horizontallyCentred verticallyCentred"
    else:
        label_rect, justification = (px, 0, bx - px, h), "left verticallyCentred"
    label_comp = _label_component(
        "name",
        caption_kind,
        caption_handle,
        label_rect,
        lbl_sz,
        label_colour,
        justification,
    )

    # Right: Value centered inside the framed number box
    value_rect = (bx, by, bw, bh)
    value_comp = _label_component(
        "value",
        "Value",
        handle,
        value_rect,
        val_sz,
        value_colour,
        "horizontallyCentred verticallyCentred",
    )

    children.extend([label_comp, value_comp])

    return {
        "version": 2,
        "actions": actions,
        "backgroundData": {
            "version": 1,
            "focussed": bg_focused,
            "unfocussed": bg_unfocused,
        },
        "ignoreMousePresses": False,
        "disableCoarseDataWheel": False,
        "componentsData": children,
    }


def _inline_field_geometry(width, *, cell_height=None, divider_x=None, box_height=None):
    field = _style_size("osc.field")
    style = _style_size("name_value.skin_inline_field")
    height = field["box_height"] if box_height is None else box_height
    cell_height = height + field["caption_height"] if cell_height is None else cell_height
    y = (cell_height - height) // 2
    divider_x = style["divider_x"] if divider_x is None else divider_x
    name_x, value_x = style["name_x"], divider_x + style["value_gap"]
    return ((0, y, width, height),
            (name_x, y, divider_x - name_x, height),
            (value_x, y, width - value_x - style["end_pad"], height))


def _inline_field_face(width, height, divider_x=None):
    style = _style_size("name_value.skin_inline_field")
    face = render_name_value_box_face(width, height)
    x = style["divider_x"] if divider_x is None else divider_x
    inset = style["divider_inset"]
    ImageDraw.Draw(face).line((x, inset, x, height - inset - 1), fill=_style_color("field.border"))
    return face


def render_inline_field_preview(caption="OCT", value="+0", width=None):
    """The rounded TUNE field with the caption and value separated by a rule."""
    width = width if width is not None else _style_size("tune.osc_page")["field_width"]
    face, name_rect, value_rect = _inline_field_geometry(width)
    field = _style_size("osc.field")
    caption_size = _style_size("osc.font_em")["field_caption"]
    value_size = _style_size("name_value.skin_inline_field")["value_font"]
    image = Image.new("RGBA", (width, field["caption_height"] + field["box_height"]))
    image.alpha_composite(_inline_field_face(width, face[3]), face[:2])
    pen = ImageDraw.Draw(image)
    for text, rect, size, colour in ((caption, name_rect, caption_size, "text.label"),
                                     (value, value_rect, value_size, "field.value")):
        pen.text((rect[0], rect[1] + rect[3] / 2), text, font=_get_font(size),
                 fill=_style_color(colour), anchor="lm")
    return image


def _number_list_opener(definition):
    from components.native.selector.selector import button
    from components.style import list_open_actions

    definition["actions"] = list_open_actions(button="ListOpen")
    opener = button("list open", (0, 0, 1, 1), "native_button_hit.png", index=1, count=2)
    opener["componentData"]["data"]["handleName"] = "ListOpen"
    opener["bounds"]["boundsType"] = "Proportional"
    definition["componentsData"].append(opener)


def inline_field_definition(width, skins_dir=None, *, disabled=False, cell_height=None, divider_x=None, caption_font=None, integer_list=False, popup=POPUP_NUMBER_MENU, box_height=None):
    """A full-width number box containing a caption, rule and live value; `popup`: the number menu it opens; `box_height`: a box lower than `osc.field` `box_height`."""
    from components.style import host_font_height, veil_artwork

    face, name, value = _inline_field_geometry(width, cell_height=cell_height, divider_x=divider_x, box_height=box_height)
    height = face[3]
    caption_font = _style_size("osc.font_em")["field_caption"] if caption_font is None else caption_font
    style = _style_size("name_value.skin_inline_field")
    stem = f"name_value_inline_{width}x{height}"
    if divider_x is not None and divider_x != style["divider_x"]:
        stem += f"_divider{divider_x}"
    filename = stem + ".png"
    if skins_dir:
        Path(skins_dir).mkdir(parents=True, exist_ok=True)
        art = _inline_field_face(width, height, divider_x)
        if disabled:
            art = veil_artwork(art)
        art.save(Path(skins_dir) / (stem + ("_disabled.png" if disabled else ".png")))
    definition = number_cell_definition(
        filename, face, value, host_font_height(style["value_font"]),
        name, host_font_height(caption_font), "text.label", "left verticallyCentred", "Name",
        focus_rect=face, value_justification="left verticallyCentred", popup=popup)
    if integer_list:
        _number_list_opener(definition)
    if disabled:
        definition = disabled_cell_definition(definition)
        for part in definition["componentsData"]:
            child = part["componentData"]
            if child["type"] == "Label":
                colour = "smooth.caption.off" if child["name"] == "name" else "active_text.disabled"
                _inactive_text_style(child["data"]["textStyle"], _style_argb(colour))
    return definition


def number_cell_definition(image, face, value, value_height, name, name_height, name_colour, name_justification, name_type, *,
                           handle="Data", caption_handle="Caption", popup=POPUP_NUMBER_MENU, focus_rect=None,
                           value_justification="horizontallyCentred verticallyCentred"):
    """Build the box picture, focus ring, name and value labels of a native number cell;
    the whole cell opens the number menu `popup` (Mouse Down, Enter Pressed). Rects are (x, y, w, h) or "x y w h"; the cells of the skin are the rows of `name_value.skin_number_cells`."""
    rect = lambda r: tuple(int(n) for n in r.split()) if isinstance(r, str) else tuple(r)
    transparent = _style_native_color("transparent")
    focus = {"version": 2, "componentData": {"version": 1, "name": "focus", "type": "Focus", "data": focus_ring_data()},
             "handle remapping": {"version": 1, "map": []}, "bounds": dict(_bounds(rect(focus_rect or value)), whenVisible="WhenFocussed")}
    face_part = {"version": 2, "componentData": {"version": 1, "name": "Face", "type": "Image",
                                                 "data": {"version": 2, "imageType": "Regular", "colour": transparent, "image": image}},
                 "handle remapping": {"version": 1, "map": []}, "bounds": _bounds(rect(face))}
    name_part = _label_component("name", name_type, caption_handle, rect(name), name_height, _style_argb(name_colour), name_justification)
    value_part = _label_component("value", "Value", handle, rect(value), value_height, _style_argb("field.value"), value_justification)
    return {"version": 2, "actions": number_actions(handle=handle, popup=popup),
            "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": transparent, "image": ""},
                               "unfocussed": {"version": 1, "colour": transparent, "image": ""}},
            "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": [focus, face_part, name_part, value_part]}


def number_box_image_name(width, height, *, disabled=False):
    """The one naming rule of the number box pictures: `name_value_box_<w>x<h>[_disabled].png`."""
    return f"name_value_box_{width}x{height}{'_disabled' if disabled else ''}.png"


def write_number_box(skins_dir, width, height, *, disabled=False):
    """Draw the number box picture of the REAL size `width` x `height` (the disabled one is `style.dim_artwork` of it) into `skins_dir`; returns its file name."""
    from components.style import dim_artwork
    filename = number_box_image_name(width, height, disabled=disabled)
    if skins_dir:
        Path(skins_dir).mkdir(parents=True, exist_ok=True)
        face = render_name_value_box_face(width, height, radius=get_height_preset(height)["radius"])
        (dim_artwork(face) if disabled else face).save(Path(skins_dir) / filename)
    return filename


def disabled_cell_definition(enabled):
    """The disabled twin of a generated cell definition (number, list or selector cell), derived from the ENABLED one: same geometry, same text sizes and bounds; no action, no touch, no data
    wheel, no focus ring, no list-open button; every face picture is its `_disabled` twin (same name + `_disabled`, drawn by the recipe of the enabled one); every label has the disabled
    text colour (`text.status.off`)."""
    disabled = copy.deepcopy(enabled)
    disabled["actions"] = []
    disabled["ignoreMousePresses"] = True
    disabled["disableCoarseDataWheel"] = True
    disabled["componentsData"] = [part for part in disabled["componentsData"] if part["componentData"]["type"] not in ("Focus", "Button")]
    for part in disabled["componentsData"]:
        part["bounds"]["acceptsHWFocus"] = "No"
        kind, data = part["componentData"]["type"], part["componentData"]["data"]
        if kind == "Image":
            data["image"] = data["image"].replace(".png", "_disabled.png")
        elif kind == "Label":
            _inactive_text_style(data["textStyle"], _style_argb("text.status.off"))
    return disabled


def number_cells(skins_dir, file):
    """The number cells that live in skin/`file`: {definition key: definition}, each with its disabled twin when the row names one (derived by `disabled_cell_definition`).
    A row of `name_value.skin_number_cells` holds `file`, `variant` (a key of `name_value.skin_number_variants`, which owns every look value), the cell `width` and the placement:
    variants are "above" (caption above the box), "side" (caption beside the box), "inline" (caption and value within the same box) and "side_dial" (caption, dial and readout);
    `inactive` names the twin; `live_caption` shows the caption handle's value. The box picture is drawn at its real size
    (`write_number_box`); the caption colour is `text.muted`, the value colour `field.value`. Variant "header" is the side cell with the text sizes of the 40 px header row."""
    cells = {}
    variants = _style_size("name_value.skin_number_variants")
    for key, row in _style_size("name_value.skin_number_cells").items():
        if row["file"] != file:
            continue
        side_dial = row["variant"] == "side_dial"
        variant, width = variants["side" if side_dial else row["variant"]], row["width"]
        if row["variant"].startswith("inline"):
            layout = {"cell_height": row["height"], "divider_x": variant["divider_x"],
                      "caption_font": variant["caption_font"], "integer_list": row.get("integer_list", False), "box_height": row.get("box_height")}
            cells[key] = inline_field_definition(width, skins_dir, **layout)
            if row.get("inactive"):
                cells[row["inactive"]] = inline_field_definition(width, skins_dir, disabled=True, **layout)
            continue
        if row["variant"] == "above":
            box_w, box_h = min(variant["max_box_width"], width), variant["box_height"]
            face_x, face_y = (width - box_w) // 2, row["y"]
            name, sizes = (0, 0, width, variant["caption_box"]), variant
        else:
            box_w, box_h = row["box_width"], row["box_height"]
            face_x, face_y = width - box_w, (row["height"] - box_h) // 2
            name, sizes = (variant["name_pad"], face_y, face_x - variant["name_pad"], box_h), variant["sizes"][str(box_h)]
        face = (face_x, face_y, box_w, box_h)
        # the side_dial cell drops the picture part below: its box picture is not written (no definition names it)
        image = number_box_image_name(box_w, box_h) if side_dial else write_number_box(skins_dir, box_w, box_h)
        if row.get("inactive"):
            write_number_box(skins_dir, box_w, box_h, disabled=True)
        cells[key] = number_cell_definition(image, face, face, sizes["value_height"], name, sizes["name_height"], "text.muted", variant["name_justification"],
                                            "Value" if row.get("live_caption") else variant["name_type"])
        if row.get("integer_list"):
            _number_list_opener(cells[key])
        if side_dial:
            from components.native.rotary.rotary import dial_definition

            cell = cells[key]
            cell["actions"] = []
            cell["ignoreMousePresses"] = True
            dial_width = min(box_h, box_w // 2)
            cell["componentsData"] = cell["componentsData"][2:]
            cell["componentsData"][-1]["bounds"] = _bounds((face_x + dial_width, face_y, box_w - dial_width, box_h))
            for part in dial_definition()["componentsData"]:
                focus = part["bounds"]["acceptsHWFocus"]
                part["bounds"] = _bounds((face_x, face_y, dial_width, box_h), focus=focus)
                cell["componentsData"].append(part)
        if row.get("inactive"):
            cells[row["inactive"]] = disabled_cell_definition(cells[key])
    return cells


def readout_lists(skins_dir, file):
    """The read-only readout lists of `name_value.skin_readout_lists` (key -> file, height, name, rows, inactive) that live in skin/`file`: one line per row, the static caption
    (`text.muted`) left and the value of handle `Readout<n>` (`text.icon`) right, on the button surface; the lines share the `height` evenly. The look is the one record
    `name_value.skin_readout_list`. `inactive` names the Off twin (derived by `disabled_cell_definition`)."""
    look = _style_size("name_value.skin_readout_list")
    cells = {}
    for key, row in _style_size("name_value.skin_readout_lists").items():
        if row["file"] != file:
            continue
        count, parts = len(row["rows"]), []
        for index, text in enumerate(row["rows"]):
            top, bottom = index * row["height"] // count, (index + 1) * row["height"] // count
            caption = _label_component(f"{row['name']} {text} caption", "Text", "Static", (look["caption"][0], top, look["caption"][1], bottom - top), look["font"],
                                       _style_argb("text.muted"), "left verticallyCentred")
            caption["componentData"]["data"]["text"] = text
            value = _label_component(f"{row['name']} {text} value", "Value", f"Readout{index}", (look["value"][0], top, look["value"][1], bottom - top), look["font"],
                                     _style_argb("text.icon"), "right verticallyCentred")
            parts += [caption, value]
        for part in parts:
            part["bounds"]["showWhenDataModelInvalid"] = "Hide"
        ground = {"version": 1, "colour": _style_argb("button.surface"), "image": ""}
        cells[key] = {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(ground), "unfocussed": dict(ground)},
                      "ignoreMousePresses": True, "disableCoarseDataWheel": True, "componentsData": parts}
        if row.get("inactive"):
            cells[row["inactive"]] = disabled_cell_definition(cells[key])
    return cells


def build_skin_definitions_master(skins_dir):
    return number_cells(skins_dir, "defs_master.json")


def build_skin_definitions_mod(skins_dir):
    return number_cells(skins_dir, "defs_mod.json")


def build_skin_definitions_lfo(skins_dir):
    return number_cells(skins_dir, "defs_lfo.json")


def build_skin_definitions_osc(skins_dir):
    return number_cells(skins_dir, "defs_osc.json")


def build_skin_definitions_tuning(skins_dir):
    return number_cells(skins_dir, "defs_tuning.json")


def build_skin_definitions_voice(skins_dir):
    return number_cells(skins_dir, "defs_voice.json")


def create_name_value_entry(
    name,
    kind,
    rect,
    param=None,
    *,
    data_handle=None,
    caption_handle=None,
    remap=None,
    gates=(),
    focus="Yes",
):
    """Instantiate a native name-value component entry for placement on an MPC tab or parent component."""
    if remap is not None:
        value_map = copy.deepcopy(list(remap))
    elif data_handle is not None or caption_handle is not None:
        value_map = []
        if data_handle is not None:
            value_map.append({"key": "Data", "value": data_handle})
        elif param is not None:
            value_map.append({"key": "Data", "value": f"Parameter {param}"})
        if caption_handle is not None:
            value_map.append({"key": "Caption", "value": caption_handle})
    else:
        value_map = [] if param is None else [{"key": "Data", "value": f"Parameter {param}"}]

    bounds = _bounds(rect, focus=focus)
    if gates:
        bounds["version"] = 2
        bounds["showWhenDataModelInvalid"] = "Hide"
        bounds["additionalInvalidatingHandles"] = list(gates)
    return {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": name,
            "type": kind,
            "data": {"version": 1, "handleName": "Data"},
        },
        "handle remapping": {"version": 1, "map": value_map},
        "bounds": bounds,
    }


__all__ = [
    "BG_CELL",
    "BORDER_CELL",
    "BG_CELL_FOCUS",
    "TEXT_LABEL",
    "TEXT_VALUE",
    "DEFAULT_HEIGHT",
    "DEFAULT_WIDTH",
    "DEFAULT_BOX_WIDTH",
    "POPUP_NUMBER_MENU",
    "HEIGHT_PRESETS",
    "bold",
    "get_height_preset",
    "render_name_value_box_face",
    "render_name_value_preview",
    "render_inline_field_preview",
    "build_name_value_definition",
    "inline_field_definition",
    "create_name_value_entry",
    "number_box_image_name",
    "write_number_box",
    "disabled_cell_definition",
]

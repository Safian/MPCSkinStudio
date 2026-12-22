# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reusable native MPC dropdown (selector) recipe: the dropdown face and definition, the variants of the catalogue and the filter chain / route cells.

Native component using shared family style data.
- Dropdown: `render_dropdown_face` / `dropdown_definition` (face picture, value centred, ending `chevron_gap` before the chevron), `render_dropdown_variant` for the catalogue.
- Filter type 0 PNG encoding (`save_png_filter0`): uncompressed scanline filter 0 PNG assets compliant with Akai MPC hardware decoders (Rule: verified hardware assets).
"""

import copy
from pathlib import Path

from components.native.button.button import action_art, gradient_face, in_slot
from components.native.level.level import value_label
from components.style import (
    dim_artwork,
    list_open_actions,
    number_actions,
    focus_ring_data,
    host_font_height,
    native_font_em as _native_font_em,
    argb as _style_argb,
    color as _style_color,
    control_look as _control_look,
    opacity as _style_opacity,
    native_color as _style_native_color,
    rgb as _style_rgb,
    rgba as _style_rgba,
    size as _style_size,
)
import struct
import tempfile
import zlib
from PIL import Image, ImageDraw, ImageFont


def regular(size):
    from components.style import shared_font_path
    font = shared_font_path("regular")
    if not font.is_file():
        raise FileNotFoundError(f"Font file not found: {font}")
    return ImageFont.truetype(str(font), size)


def bold(size):
    from components.style import shared_font_path
    font = shared_font_path()
    if not font.is_file():
        raise FileNotFoundError(f"Font file not found: {font}")
    return ImageFont.truetype(str(font), size)


def _entry(name, kind, data, rect, remaps=(), gates=(), focus="Yes"):
    bounds = {
        "version": 2 if gates else 1,
        "acceptsHWFocus": focus,
        "showWhenDataModelInvalid": "Hide",
        "whenVisible": "Always",
        "boundsType": "Absolute",
        "bounds": " ".join(map(str, rect)),
    }
    if gates:
        bounds["additionalInvalidatingHandles"] = list(gates)
    return {
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": kind, "data": data},
        "handle remapping": {"version": 1, "map": [{"key": a, "value": b} for a, b in remaps]},
        "bounds": bounds,
    }


def button(name, rect, on, off=None, index=1, count=1, remaps=(), gates=()):
    return _entry(
        name,
        "Button",
        {
            "version": 2,
            "onImage": on,
            "offImage": off or on,
            "buttonId": index,
            "numButtonsInGroup": count,
            "handleName": "Data",
            "gestureBehaviour": "Instant",
        },
        rect,
        remaps,
        gates,
    )


def _value_label(name, rect, height=_style_size('selector._value_label.geometry')):
    return value_label(name, rect, height)


def build_choice_definition(source_def, rect, label, decoration=(), label_height=_style_size('font.value')):
    """Use the project focus ring and let the parent handle touch and wheel input."""
    definition = copy.deepcopy(source_def) if source_def else {"actions": [], "componentsData": []}
    menu_triggers = ("Mouse Down", "Enter Pressed")
    definition["actions"] = [
        action for action in definition.get("actions", [])
        if action.get("handler") != "Show Overlay" and action.get("onAction") not in menu_triggers
    ]
    definition["actions"] += list_open_actions()   # container popup: Show Overlay on Data; container panel: none (the cell's ListOpen Button writes the handle)
    if decoration:
        for state in ("focussed", "unfocussed"):
            if state in definition.get("backgroundData", {}):
                definition["backgroundData"][state].update(colour=_style_native_color("transparent"), image="")
    bounds = (0, 0, rect[2], rect[3])
    children = [child for child in definition.get("componentsData", [])
                if child.get("componentData", {}).get("type") == "Focus"]
    for child in children:
        child["componentData"]["data"] = focus_ring_data()
        child["bounds"]["bounds"] = "%d %d %d %d" % bounds
    definition["componentsData"] = children + list(decoration) + [_value_label(label, bounds, label_height)]
    return definition


def _image_component(name, file, rect):
    return {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": name,
            "type": "Image",
            "data": {"version": 2, "imageType": "Regular", "colour": _style_native_color("transparent"), "image": file},
        },
        "handle remapping": {"version": 1, "map": []},
        "bounds": {
            "version": 1,
            "acceptsHWFocus": "No",
            "showWhenDataModelInvalid": "Show",
            "whenVisible": "Always",
            "boundsType": "Absolute",
            "bounds": "%d %d %d %d" % tuple(rect),
        },
    }


def save_png_filter0(image, path, neutral=False):
    """Encodes and saves an image with strict PNG scanline filter type 0 for Akai MPC hardware."""
    im = image.convert("RGB" if neutral else ("RGBA" if "A" in image.getbands() else "RGB"))
    width, height = im.size
    is_rgba = "A" in im.getbands()
    channels = 4 if is_rgba else 3
    colour_type = 6 if is_rgba else 2
    raw_data = im.tobytes()
    stride = width * channels
    lines = [b"\x00" + raw_data[y * stride:(y + 1) * stride] for y in range(height)]
    raw = b"".join(lines)
    idat = zlib.compress(raw, 9)

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, colour_type, 0, 0, 0))
        + chunk(b"IDAT", idat)
        + chunk(b"IEND", b"")
    )
    Path(path).write_bytes(png)


def build_step_buttons(skins_dir, width, height, hit_width, labels, count, *, neutral=False, handle_name="Data"):
    """Generates previous/next stepping buttons with IndexedEnabling/{index}/{count}/{handle_name} gates."""
    skins_dir = Path(skins_dir)
    color = _style_color("selector.neutral.ink") if neutral else _style_color("text.muted")
    for delta, key in ((-1, "Previous"), (1, "Next")):
        left = 0 if delta < 0 else width - hit_width
        for index in range(max(0, -delta), min(count, count - delta)):
            target = index + delta
            label = labels[target] if labels and 0 <= target < len(labels) else None
            stem = label.lower().replace(" ", "_") if label else key.lower()
            tag = "_neutral" if neutral else ""
            filename = f"selector_step_{stem}_{hit_width}x{height}{tag}.png"
            path = skins_dir / filename
            if not path.is_file():
                scale = _style_size('sampling.standard')
                im = Image.new("RGBA", (hit_width * scale, height * scale), _style_rgba("ink.black", _style_opacity("transparent")))
                draw = ImageDraw.Draw(im)
                if label:
                    try:
                        font = bold(_style_size('font.label') * scale)
                    except Exception:
                        font = ImageFont.load_default()
                    draw.text((im.width // 2, im.height // 2), label, color,
                              font=font, anchor="mm")
                else:
                    cx, cy = im.width // 2, im.height // 2
                    back = cx - delta * _style_size('selector.step.chevron.half_width')
                    tip = cx + delta * _style_size('selector.step.chevron.half_width')
                    draw.line(((back, cy - _style_size('selector.step.chevron.half_height')), (tip, cy), (back, cy + _style_size('selector.step.chevron.half_height'))),
                              fill=color, width=_style_size('stroke.icon') * scale)
                resized = im.resize((hit_width, height), Image.Resampling.LANCZOS)
                save_png_filter0(resized, path)
            gate = f"IndexedEnabling/{index}/{count}/{handle_name}"
            step = button(f"{key} from {index}", (left, 0, hit_width, height),
                          filename, index=target, count=count, gates=(gate,))
            step["bounds"]["acceptsHWFocus"] = "No"
            step["componentData"]["data"]["handleName"] = handle_name
            yield step


def dropdown_asset_name(width, height):
    return f"selector_dropdown_{width}x{height}.png"


# Dropdown face tokens per look: fill top, fill bottom, keyline top, keyline bottom, gradient span (start/end as a
# fraction of the box height: constant above `start`, linear to `end`, constant below). "neon" is the skin's theme
# (mod_row, FX). "shaded" is the Play-panel dropdown with the contrast of the catalogue's Voice selector: fill #141a38 to #0b0f24, keyline #27306a, the same gradient shape as "neon". Only the catalogue and the
# Header ask for "shaded"; other components keep "neon".
DROPDOWN_LOOKS = {
    "neon": ("theme.neon.panel0", "theme.neon.panel1", "theme.neon.keyline", "theme.neon.keyline",
             "selector.dropdown.gradient.neon"),
    "shaded": ("selector.dropdown.top", "selector.dropdown.bottom", "selector.dropdown.border",
               "selector.dropdown.border.bottom", "selector.dropdown.gradient.shaded"),
}


def render_dropdown_face(width, height, *, chevron=True, look="neon", size=None, inset=None, neutral=False, radius=None):
    """Reference MenuButton panel and V glyph, both inside the native touch bounds.

    `size` names a selector.dropdown.size.<height> token whose inset (0: the drawn box fills the slot) and chevron measures replace the default ones.
    `inset` overrides the inset (0: the box fills the slot, as the Play-panel selectors do). `radius` overrides the corner radius (the Play selectors use radius.control). `neutral` is the inactive / read-only
    face (selector.neutral.surface and border, flat grey): the Play OSC source selector and the disabled variants."""
    if look == "neon" and _control_look() == "shaded":
        look = "shaded"   # the skin default follows control.look
    top_token, bottom_token, keyline_token, keyline_bottom_token, gradient_token = DROPDOWN_LOOKS[look]
    span = _style_size(gradient_token)
    geometry = _style_size("selector.dropdown")
    if size:
        geometry.update({k: v for k, v in _style_size(size).items() if k == "inset" or k.startswith("chevron_")})
    theme = _style_size("theme.neon")
    scale = _style_size("sampling.standard")
    size = (width * scale, height * scale)
    inset_px = geometry["inset"] if inset is None else inset
    inset = inset_px * scale
    radius = round((theme["rControl"] if radius is None else radius) * scale)
    fill = (_style_rgb(top_token), _style_rgb(bottom_token))
    line = (_style_rgb(keyline_token), _style_rgb(keyline_bottom_token))
    if neutral:
        fill = (_style_rgb("selector.neutral.surface"),) * 2
        line = (_style_rgb("selector.neutral.border"),) * 2
    face, pen = gradient_face(size, inset=inset, radius=radius, frame=round(theme["frame"] * scale), span=span,
                              fill=fill, line=line)
    if chevron:
        cx = (width - inset_px - geometry["chevron_lane"] / 2) * scale
        cy = height * scale / 2
        dx, dy = geometry["chevron_width"] * scale / 2, geometry["chevron_height"] * scale / 2
        pen.line(((cx - dx, cy - dy), (cx, cy + dy), (cx + dx, cy - dy)),
                 fill=_style_color("selector.neutral.ink" if neutral else "theme.neon.textDim"),
                 width=round(geometry["chevron_stroke"] * scale), joint="curve")
    return face.resize((width, height), Image.Resampling.LANCZOS)


def dropdown_definition(width, height, *, actions, skins_dir=None, value_handle="Data", value_name="Value",
                        remaps=(), filename=None, frame_name="Selector face", look="neon", size=None):
    """A native value selector whose caller owns all commands and value bindings."""
    filename = filename or dropdown_asset_name(width, height)
    if look != "neon":
        filename = filename.replace(".png", f"_{look}.png")
    if size:
        filename = filename.replace(".png", f"_{size.rsplit('.', 1)[-1]}.png")
    if skins_dir is not None:
        directory = Path(skins_dir)
        directory.mkdir(parents=True, exist_ok=True)
        save_png_filter0(render_dropdown_face(width, height, look=look, size=size), directory / filename)
    style = _style_size("selector.dropdown")
    inset = style["inset"]
    left = inset + style["text_inset"]
    if size:
        # A sized dropdown: the value box spans the full height, starts pad_x from the edge and ends chevron_gap before
        # the chevron lane, so the text never reaches the arrow (available = box - pad_x - chevron_lane - chevron_gap).
        from components.style import host_font_height
        size_metrics = _style_size(size)
        pad = size_metrics["pad_x"]
        rect = (pad, 0, width - pad - style["chevron_lane"] - _style_size("selector.dropdown.chevron_gap"), height)
        font_height = host_font_height(size_metrics["font_em"])
    else:
        rect = (left, left, width - left - inset - style["chevron_lane"], height - 2 * left)
        font_height = style["font"]
    value = _value_label(value_name, rect, font_height)
    value["componentData"]["data"]["handleName"] = value_handle
    value["componentData"]["data"]["textStyle"]["colour"] = _style_argb("theme.neon.text")
    value["handle remapping"]["map"] = [{"key": key, "value": target} for key, target in remaps]
    face = _image_component(frame_name, filename, (0, 0, width, height))
    definition = passive_layer([face, value])
    definition.update(ignoreMousePresses=False, actions=copy.deepcopy(list(actions)))
    return definition


def selector_definition(
    template,
    slot,
    skins_dir,
    *,
    icon=None,
    title="Data",
    name=None,
    arrows=False,
    neutral=False,
    frame_name="Selector face",
    filename=None,
    label_height=_style_size('font.selector'),
    justification=None,
    caption_text=None,
    frame=None,
    neighbors=(),
    steps=0,
    play_face=False,
    dropdown_look="neon",
    dropdown_size=None,
):
    """Creates a shared native MPC selector definition with support for all variants."""
    if template is None:
        template = {
            "version": 2,
            "actions": [],
            "backgroundData": {
                "version": 1,
                "focussed": {"version": 1, "colour": _style_native_color("transparent"), "image": ""},
                "unfocussed": {"version": 1, "colour": _style_native_color("transparent"), "image": ""},
            },
            "ignoreMousePresses": False,
            "disableCoarseDataWheel": False,
            "componentsData": [],
        }
    skins_dir = Path(skins_dir)
    skins_dir.mkdir(parents=True, exist_ok=True)
    width, slot_height = slot

    if dropdown_size:
        height = slot_height  # a sized dropdown fills its slot (32 / 40 / 48 px)
    elif frame:
        frame_name, filename = frame
        height = slot_height
    elif play_face:
        height = _style_size('selector.selector_definition.height') if name else _style_size('selector.selector_definition.height.offset1')
    elif name or caption_text:
        height = _style_size('selector.selector_definition.height')
        if slot_height == _style_size('height.medium'):
            height = slot_height
    elif slot_height == _style_size('selector.selector_definition.geometry') and not neutral and not arrows and not neighbors and not steps:
        height = _style_size('selector.selector_definition.height')
    else:
        height = _style_size('selector.selector_definition.height.offset2')

    if slot_height < height:
        raise ValueError(f"the selector face is {height} px high, the slot is only {slot_height} px")
    top = (slot_height - height) // 2
    scale = _style_size('selector.selector_definition.scale')

    navigable = bool(neighbors or steps)

    plain = not (frame or play_face or icon or name or caption_text or arrows or navigable or neutral)
    if plain:
        # Keep the caller's navigation, focus and any explicit typography overrides.
        label_name = "Title" if title == "Data" else title
        popup_definition = build_choice_definition(template, (0, 0, width, slot_height), label_name)
        for action in popup_definition["actions"]:
            if action.get("handler") == "Show Overlay":
                action["handleName"] = title
        native = dropdown_definition(width, height, skins_dir=skins_dir, actions=popup_definition["actions"],
                                    value_handle=title, value_name=label_name, filename=filename, frame_name=frame_name,
                                    look=dropdown_look, size=dropdown_size)
        frame_child, value = native["componentsData"]
        for child in (frame_child, value):
            x, y, w, h = map(int, child["bounds"]["bounds"].split())
            child["bounds"]["bounds"] = f"{x} {y + top} {w} {h}"
        text_style = value["componentData"]["data"]["textStyle"]
        if justification:
            text_style["justification"] = justification
        if label_height != _style_size("font.selector"):
            text_style["font"]["height"] = float(label_height)
        popup_definition["backgroundData"] = native["backgroundData"]
        popup_definition["componentsData"][-1:] = native["componentsData"]
        return popup_definition

    if not frame:
        arrow_col = _style_rgb("selector.neutral.border") if neutral else _style_color("text.muted")

        # The face is the dropdown component's box (shared gradient, control.look); only the arrows are drawn here.
        base = render_dropdown_face(width, height, chevron=not (arrows or navigable), inset=0, neutral=neutral,
                                    radius=_style_size('radius.control'))
        face = Image.new("RGBA", (width * scale, height * scale))
        pen = ImageDraw.Draw(face)

        mid_y = height * scale // 2
        if arrows:
            # Left chevron <
            x_l = _style_size('selector.selector_definition.x.l') * scale
            pen.line(((x_l + _style_size('selector.selector_definition.line') * scale, mid_y - _style_size('selector.selector_definition.line.offset1') * scale),
                      (x_l - _style_size('selector.selector_definition.line') * scale, mid_y),
                      (x_l + _style_size('selector.selector_definition.line') * scale, mid_y + _style_size('selector.selector_definition.line.offset2') * scale)),
                     fill=arrow_col, width=_style_size('stroke.icon') * scale)
            # Right chevron >
            x_r = (width - _style_size('selector.selector_definition.x.r')) * scale
            pen.line(((x_r - _style_size('selector.selector_definition.line') * scale, mid_y - _style_size('selector.selector_definition.line.offset3') * scale),
                      (x_r + _style_size('selector.selector_definition.line') * scale, mid_y),
                      (x_r - _style_size('selector.selector_definition.line') * scale, mid_y + _style_size('selector.selector_definition.line.offset4') * scale)),
                     fill=arrow_col, width=_style_size('stroke.icon') * scale)

        if filename is None:
            tag = ""
            if arrows:
                tag += "_arrows"
            if neutral:
                tag += "_neutral"
            if navigable:
                tag += "_step"
            filename = f"selector_face_{width}x{height}{tag}.png"

        resized = base
        resized.alpha_composite(face.resize((width, height), Image.Resampling.LANCZOS))
        if play_face:
            resized.save(skins_dir / filename)
        else:
            save_png_filter0(resized, skins_dir / filename)

    decorations = [_image_component(frame_name, filename, (0, top, width, height))]

    if navigable:
        left = max(_style_size('selector.hit.minimum'), width // 4) if neighbors else (_style_size('selector.selector_definition.left.offset1') if width >= _style_size('selector.selector_definition.left.offset5') else _style_size('selector.selector_definition.left.offset2'))
    elif icon:
        decorations.append(_image_component("Selector icon", icon, (_style_size('selector.selector_definition._image_component'), top + (height - _style_size('selector.selector_definition._image_component.offset3')) // 2, _style_size('selector.selector_definition._image_component.offset1'), _style_size('selector.selector_definition._image_component.offset2'))))
        left = _style_size('selector.selector_definition.left')
    elif arrows:
        left = _style_size('selector.selector_definition.left.offset3')
    else:
        left = _style_size('selector.selector_definition.left.offset4')

    text_width = width - left - (left if navigable else (_style_size('selector.selector_definition.text.width') if arrows else _style_size('selector.selector_definition.text.width.offset1')))
    title_label = "Title" if play_face or title == "Data" else title
    definition = build_choice_definition(
        template, (0, 0, width, slot_height),
        title_label, decorations, label_height=label_height if label_height != _style_size('selector.selector_definition.definition') else (_style_size('selector.selector_definition.definition.offset1') if neighbors else _style_size('selector.selector_definition.definition'))
    )

    for action in definition["actions"]:
        if action.get("handler") == "Show Overlay":
            action["handleName"] = "Data" if play_face else title
    value = definition["componentsData"][-1]
    value["componentData"]["data"]["handleName"] = title
    val_just = justification or ("horizontallyCentred verticallyCentred" if (navigable or arrows) else "left verticallyCentred")
    value["componentData"]["data"]["textStyle"]["justification"] = val_just
    value_y = _style_size('selector.selector_definition.value.bounds.bounds.offset1') if name or caption_text else 0
    value_h = min(_style_size('selector.selector_definition.value.bounds.bounds'), height - value_y) if name or caption_text else height
    value["bounds"]["bounds"] = f"{left} {top + value_y} {text_width} {value_h}"

    if name or caption_text:
        caption = _value_label("Name", (left, top + _style_size('selector.selector_definition.caption.offset2'), text_width, _style_size('selector.selector_definition.caption.offset1')), _style_size('selector.selector_definition.caption'))
        data = caption["componentData"]["data"]
        if caption_text is not None:
            data.update(type="Text", text=caption_text)
            if name:
                data["handleName"] = name
        else:
            data.update(type="Name", handleName=name)
        data["textStyle"].update(colour=_style_argb("text.muted"), justification=val_just)
        definition["componentsData"].append(caption)

    if navigable:
        count = steps or len(neighbors)
        step_list = list(build_step_buttons(skins_dir, width, slot_height, left, neighbors, count, neutral=neutral, handle_name=title))
        definition["componentsData"].extend(step_list)

    return definition


FILTER_CHAIN_STATES = (
    # id, Filter 1 on, Filter 2 on, picture, caption (shown in the HTML, never in the picture)
    ("f1-on-f2-off", True, False, "filter-selector-f1-on-f2-off.png", "F1 be, F2 ki"),
    ("both-on", True, True, "filter-selector-both-on.png", "F1 be, F2 be"),
    ("both-off", False, False, "filter-selector-both-off.png", "Both filters off"),
    ("f1-off-f2-on", False, True, "filter-selector-f1-off-f2-on.png", "F1 ki, F2 be"),
)

FILTER_ROUTE_STATES = (
    ("route-on", True, "Filter 1", "filter-selector-route-150x40.png", "Active route (Filter 1)"),
    ("route-off", False, "Filter 1", "filter-selector-route-150x40-off.png", "Oscillator off"),
)


def render_filter_chain_face():
    """The 56 x 39 chain face: the dropdown face without a chevron and the centred "CHAIN" label (one static picture)."""
    geometry = _style_size("filter.chain")
    w, h = geometry["width"], geometry["height"] - geometry["face_y"]
    face = render_dropdown_face(w, h, chevron=False)
    draw = ImageDraw.Draw(face)
    font_size = _style_size("selector.dropdown.preview_font")
    room = w - 2 * geometry["label_pad"]
    while font_size > 8 and draw.textlength("CHAIN", font=bold(font_size)) > room:
        font_size -= 1
    draw.text((w / 2, h / 2), "CHAIN", font=bold(font_size), fill=_style_color("theme.neon.text"), anchor="mm")
    return face


def filter_chain_definition(skins_dir):
    """One native tap target that opens the filter routing menu (Parallel, F1 to F2, F2 to F1), with two independent power lamps. The face names the routing ("CHAIN"), not the filter: the edited
    filter is the hardware sub-tab (the page title says which), so nothing on the chip looks like a filter selector."""
    geometry = _style_size("filter.chain")
    w, h = geometry["width"], geometry["height"]
    face_y, gap = geometry["face_y"], geometry["lamp_gap"]
    filename = "filter_chain_selected.png"
    save_png_filter0(render_filter_chain_face(), Path(skins_dir) / filename)
    items = [_entry("Chain face", "Image", {"version": 2, "imageType": "Regular", "image": filename,
                    "colour": _style_native_color("transparent")},
                    (0, face_y, w, h - face_y), focus="No")]
    lamp_w = (w - gap) // 2
    lamp_h = geometry["lamp_height"]
    lamps = Image.new("RGBA", (lamp_w, 2 * lamp_h))
    for frame, colour in enumerate(("theme.neon.track", "accent.cyan")):
        top = frame * lamp_h
        ImageDraw.Draw(lamps).rounded_rectangle((0, top, lamp_w - 1, top + lamp_h - 1),
                                                radius=lamp_h // 2, fill=_style_color(colour))
    lamp_image = "filter_chain_power.png"
    save_png_filter0(lamps, Path(skins_dir) / lamp_image)
    for n in range(2):
        items.append(_entry(f"F{n + 1} power", "Image",
                            {"version": 2, "imageType": "FilmStrip", "image": lamp_image, "colour": _style_native_color("transparent"),
                             "numFrames": 2, "handleName": f"Power{n + 1}"},
                            (n * (lamp_w + gap), geometry["lamp_y"], lamp_w, lamp_h), focus="No"))
    definition = passive_layer(items)
    definition.update(ignoreMousePresses=False, disableCoarseDataWheel=True, actions=list_open_actions())
    return definition


def render_filter_chain_state(f1_on, f2_on):
    """The 56 x 48 chip for one lamp state, composed from the images of the real definition (static face, lamp frames)."""
    geometry = _style_size("filter.chain")
    with tempfile.TemporaryDirectory() as tmp:
        definition = filter_chain_definition(tmp)
        chip = Image.new("RGBA", (geometry["width"], geometry["height"]))
        for child in definition["componentsData"]:
            item = child["componentData"]
            if item.get("type") != "Image" or not item.get("data", {}).get("image"):
                continue
            x, y, w, h = map(int, child["bounds"]["bounds"].split())
            on = {"F1 power": f1_on, "F2 power": f2_on}.get(item["name"], False)
            with Image.open(Path(tmp) / item["data"]["image"]) as picture:
                frame = h if on and item["data"]["imageType"] == "FilmStrip" else 0
                chip.alpha_composite(picture.convert("RGBA").crop((0, frame, w, frame + h)), (x, y))
    return chip


def render_route_face(width, height):
    """The textless face of a route cell: the box fills its slot (inset 0, the corner radius of a control), as the header buttons (SETUP) do."""
    return render_dropdown_face(width, height, chevron=False, inset=0, radius=_style_size("radius.control"))


def render_filter_route_face(*, active=True):
    """The 150 x 40 textless face of the route cell: `render_dropdown_face(..., chevron=False)`, dimmed when inactive."""
    g = _style_size("filter.route")
    face = render_route_face(g["width"], g["height"])
    return face if active else dim_artwork(face)


def render_filter_route_sample(active=True, value="Filter 1"):
    """Catalogue preview of the 150 x 40 route cell (face + centred value text)."""
    g = _style_size("filter.route")
    face = render_filter_route_face(active=active)
    font = (bold if active else regular)(g["font"])   # the active state is Bold, the inactive one Regular
    colour = _style_color("text.value") if active else _style_color("inactive.preview.light")
    ImageDraw.Draw(face).text((g["width"] / 2, g["height"] / 2), value, font=font, fill=colour, anchor="mm")
    return face


def write_filter_catalog_images(directory):
    """Write the filter chain and route catalogue pictures into `directory` (the component's own img/): old pictures first, then the folder, then the new ones."""
    directory = Path(directory)
    for _, _, _, file, _ in FILTER_CHAIN_STATES + FILTER_ROUTE_STATES:
        (directory / file).unlink(missing_ok=True)
    directory.mkdir(parents=True, exist_ok=True)
    for _, f1, f2, file, _ in FILTER_CHAIN_STATES:
        render_filter_chain_state(f1, f2).save(directory / file)
    for _, active, value, file, _ in FILTER_ROUTE_STATES:
        render_filter_route_sample(active=active, value=value).save(directory / file)


# the rows of the Osc source list (oscNativeSourceChoices); the tabs and the selector face keep OSC_INSTANCE_NAMES


def passive_layer(children):
    """Share the active source's widgets across the standalone oscillator tabs."""
    background = {"version": 1, "colour": _style_native_color("transparent"), "image": ""}
    return {
        "version": 2,
        "actions": [],
        "backgroundData": {"version": 1, "focussed": background, "unfocussed": background},
        "ignoreMousePresses": True,
        "disableCoarseDataWheel": False,
        "componentsData": children,
    }


def _ellipsize(draw, text, font, room):
    """`text` cut at the end and closed with an ellipsis until it fits `room` px."""
    while text and draw.textbbox((0, 0), text + "\u2026", font=font)[2] > room:
        text = text[:-1].rstrip()
    return text + "\u2026"


def render_selector_face(width, height, *, name=None, value="Sine", ellipsis=False, **variants):
    """Compose only the images and labels emitted by the actual native definition.

    ellipsis: a value that does not fit its label box is left-aligned and cut with an ellipsis at the end."""
    with tempfile.TemporaryDirectory() as tmp:
        skins = Path(tmp)
        definition = selector_definition(
            None, (width, height), skins,
            caption_text=name, **({"dropdown_look": "shaded"} | variants),
        )
        result = Image.new("RGBA", (width, height))
        for item in definition["componentsData"]:
            component = item["componentData"]
            data = component["data"]
            x, y, w, h = map(int, item["bounds"]["bounds"].split())
            if component["type"] == "Image":
                with Image.open(skins / data["image"]) as art:
                    result.alpha_composite(art.convert("RGBA").resize((w, h)), (x, y))
            elif component["type"] == "Label":
                style = data["textStyle"]
                text = data.get("text", value)
                font_height = style["font"]["height"]
                if font_height == _style_size("selector.dropdown")["font"] and not (
                        name or {k: v for k, v in variants.items() if k not in ("dropdown_look", "dropdown_size")}):
                    font_height = _style_size("selector.dropdown.preview_font")
                font = bold(round(_native_font_em(font_height)))
                draw = ImageDraw.Draw(result)
                bounds = draw.textbbox((0, 0), text, font=font)
                tw, th = bounds[2] - bounds[0], bounds[3] - bounds[1]
                justification = style["justification"]
                if ellipsis and tw > w:
                    text = _ellipsize(draw, text, font, w)
                    bounds = draw.textbbox((0, 0), text, font=font)
                    tw, th = bounds[2] - bounds[0], bounds[3] - bounds[1]
                    justification = "left verticallyCentred"
                assert tw <= w and th <= h, (text, (tw, th), (w, h))
                tx = x + (w - tw) / 2 if "horizontallyCentred" in justification else x
                ty = y + (h - th) / 2 if "verticallyCentred" in justification else y
                draw.text((tx - bounds[0], ty - bounds[1]), text, font=font,
                          fill="#" + style["colour"][-6:])
        return result


DROPDOWN_PLACEMENTS = ("none", "above")
DROPDOWN_ALIGNS = ("center", "left")
# The label above a dropdown has the dial-caption style of the Label component (font, text.muted, upper case).
DROPDOWN_LABEL_FONT = "pan.sub_dial_definition.style.font.height"
DROPDOWN_KEYS = {"id", "file", "alt", "caption", "width", "value", "placement", "align"}


def render_dropdown_variant(width, height, value, *, label=None, placement="none", align="center"):
    """One dropdown from the one selector recipe (render_selector_face); `height` is the box height.

    The value size and the chevron follow the box: selector.dropdown.size.<height> (32 / 40 / 48 px; the value em is
    about half the box height).

    placement: "none"   value only, no label (the old Play-panel look when align is "center");
               "above"  `label` outside and above the box, left-aligned with the box, in the Label dial-caption style;
    align:     "center" or "left" value.
    The "above" picture is taller than the box by the label line and one gap.field. A value that does not fit is
    left-aligned and cut with an ellipsis; it ends selector.dropdown.chevron_gap before the chevron lane.
    """
    if placement not in DROPDOWN_PLACEMENTS or align not in DROPDOWN_ALIGNS:
        raise ValueError(f"placement must be one of {DROPDOWN_PLACEMENTS} and align one of {DROPDOWN_ALIGNS}")
    if (placement == "none") == bool(label):
        raise ValueError("a label is given exactly when the placement is above")
    justification = {"left": "left verticallyCentred", "center": "horizontallyCentred verticallyCentred"}[align]
    size = f"selector.dropdown.size.{height}"
    try:
        font_em = _style_size(size)["font_em"]
    except ValueError:
        size, font_em = None, None
    # The recipe takes a TUI font height; the host draws em = height / font.host.height.per.em.
    tui = font_em * _style_size("font.host.height.per.em") if font_em else _style_size("selector.dropdown.preview_font")
    box = render_selector_face(width, height, value=value, justification=justification, dropdown_look="shaded",
                               dropdown_size=size, label_height=tui, ellipsis=True)
    if placement == "none":
        return box
    from components.native.label.label import render_label
    text = render_label(label, DROPDOWN_LABEL_FONT, "text.muted", case="Upper Case")
    gap = _style_size("gap.field")
    picture = Image.new("RGBA", (width, text.height + gap + height))
    picture.alpha_composite(text, (0, 0))   # the title is left-aligned with the box's left edge
    picture.alpha_composite(box, (0, text.height + gap))
    return picture


def dropdown_variants(entry):
    """The dropdown variants of a selector catalogue "dropdown" entry, validated (label is optional)."""
    if not isinstance(entry, dict) or set(entry) != {"variants"} or not entry["variants"]:
        raise ValueError("dropdown entry needs a nonempty variants list")
    for item in entry["variants"]:
        if not DROPDOWN_KEYS <= set(item) <= DROPDOWN_KEYS | {"label", "height"}:
            raise ValueError(f"dropdown variant needs {sorted(DROPDOWN_KEYS)} (+ optional label, height)")
        if item["placement"] not in DROPDOWN_PLACEMENTS or item["align"] not in DROPDOWN_ALIGNS:
            raise ValueError(f"dropdown variant {item['id']!r}: placement/align out of range")
    if len({v["id"] for v in entry["variants"]}) != len(entry["variants"]):
        raise ValueError("dropdown variant ids must be unique")
    return entry["variants"]


def render_catalog(output_dir=None):
    """Write dropdown and filter selector catalogue pictures directly into selector/img/."""
    import json
    directory = Path(__file__).resolve().parent
    out = Path(output_dir) if output_dir is not None else directory / "img"
    out.mkdir(parents=True, exist_ok=True)
    meta = json.loads((directory / "catalog.json").read_text(encoding="utf-8"))
    for v in dropdown_variants(meta["dropdown"]):
        render_dropdown_variant(_style_size(v["width"]), _style_size(v.get("height", "height.medium")), v["value"],
                                label=v.get("label"), placement=v["placement"], align=v["align"]).save(out / v["file"])
    write_filter_catalog_images(out)


# ---- The list cells of the skin (a face picture, the value as title, a caption and the invisible `list open` button that opens the list panel) ----
def _list_cell_part(name, kind, data, rect, *, hw_focus="No", show="Show", bounds_type="Absolute", when_visible="Always"):
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": kind, "data": data}, "handle remapping": {"version": 1, "map": []},
            "bounds": {"version": 1, "acceptsHWFocus": hw_focus, "showWhenDataModelInvalid": show, "whenVisible": when_visible, "boundsType": bounds_type, "bounds": rect}}


def _list_cell_label(name, height, colour, justification, case, kind, rect, text=None, handle="Data"):
    style = {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "Bold", "height": height}, "colour": colour, "justification": justification, "case": case}
    data = {"version": 1, "textStyle": style, "type": kind, "handleName": handle}
    if text is not None:
        data["text"] = text
    return _list_cell_part(name, "Label", data, rect, bounds_type="Absolute")


def _variant_rect(spec, face, width):
    """A label rect of a list-cell variant (`selector.skin_list_variants`): x = `inset` (+ the face x when anchored on the face), y = `top` (+ the face y when anchored on the face),
    width = the cell width minus `narrow` (or the fixed `box_width`), height = `box` (default: the face height)."""
    face_x, face_y, face_w, face_h = face
    anchor_x, anchor_y = (face_x, face_y) if spec.get("anchor", "face") == "face" else (0, 0)
    return f"{anchor_x + spec['inset']} {anchor_y + spec['top']} {spec.get('box_width', face_w - spec['narrow'])} {spec.get('box', face_h)}"


def list_cell_picture(variant, width, height):
    """The face picture of a list cell: (file name by the one naming rule, drawing function) of the variant's `picture` recipe."""
    kind = _style_size("selector.skin_list_variants")[variant]["picture"]
    if kind == "face":
        return f"selector_face_{width}x{height}.png", lambda: render_dropdown_face(width, height, inset=0, radius=_style_size("radius.control"))
    if kind == "dropdown":
        return f"selector_dropdown_{width}x{height}_40.png", lambda: render_dropdown_face(width, height, size="selector.dropdown.size.40")
    if kind == "route":
        return f"selector_dropdown_{width}x{height}_route.png", lambda: render_route_face(width, height)
    if kind == "flat":
        return f"selector_dropdown_{width}x{height}_flat.png", lambda: render_dropdown_face(width, height, chevron=False)
    raise ValueError(f"unknown list-cell picture recipe {kind!r}")


def list_cell_definition(row, *, skins_dir=None, disabled_picture=False):
    """One list cell of `selector.skin_list_cells` (components/sizes.json). A row holds only what differs between members: `file`, `variant` (a key of `selector.skin_list_variants`, which
    owns every look value: picture recipe, face height, title and caption text sizes / colours / case / boxes, label and button names), the `width` of the face, `x` / `y` of the face
    when it is not the variant's own place, `caption_text` (Text captions), `focus` (a focus ring on the face), `button` = "self" (the cell toggles Data and shows the list) and the
    host binding ids `button_id` / `button_count`. The hit button covers the cell wherever its popup action can fire. `inactive` names the disabled twin (derived by
    `name_value.disabled_cell_definition`, its picture drawn too). The face picture is drawn by the variant's recipe at the face's real size and named by one rule
    (`list_cell_picture`); `disabled_picture`: its disabled twin is drawn as well (a header row shows the cell's Off look, `header_rows`)."""
    variant = _style_size("selector.skin_list_variants")[row["variant"]]
    width, height = row["width"], variant["height"]
    face = (row.get("x", variant.get("x", 0)), row.get("y", variant.get("y", 0)), width, height)
    face_rect = " ".join(str(n) for n in face)
    pictured = variant["picture"] != "none"   # "none": the cell has no face picture of its own (a host-filled `ground` colour, or the face of the cell it lies on)
    if pictured:
        image, draw = list_cell_picture(row["variant"], width, height)
    if skins_dir and pictured:
        Path(skins_dir).mkdir(parents=True, exist_ok=True)
        save_png_filter0(draw(), Path(skins_dir) / image)
        if row.get("inactive") or disabled_picture:
            save_png_filter0(dim_artwork(draw()), Path(skins_dir) / image.replace(".png", "_disabled.png"))
    own_tap = row.get("button") == "self"
    overlay = list_open_actions(toggle=own_tap, button=None if own_tap else variant["button"]["handle"])
    clear = {"version": 1, "colour": _style_argb(variant["ground"]) if "ground" in variant else variant.get("background", "0"), "image": ""}
    parts = []
    if row.get("focus"):
        parts.append(_list_cell_part("focus", "Focus", focus_ring_data(), face_rect, when_visible="WhenFocussed"))
    title = variant["title"]
    if pictured:
        parts.append(_list_cell_part(variant.get("face_name", "Selector face"), "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": image}, face_rect))
    parts.append(_list_cell_label(title.get("name", "Title"), title["height"], _style_argb("text.value"), title["justification"], "Original", "Value", _variant_rect(title, face, width)))
    parts[-1]["bounds"]["showWhenDataModelInvalid"] = title.get("show", "Show")
    caption = variant.get("caption")
    if caption:
        parts.append(_list_cell_label(caption["name"], caption["height"], _style_argb("text.muted"), "left verticallyCentred", caption["case"], caption["kind"],
                                      _variant_rect(caption, face, width), row.get("caption_text"), handle=caption["handle"]))
    if not own_tap:
        button = {"version": 2, "onImage": "native_button_hit.png", "offImage": "native_button_hit.png", "buttonId": row["button_id"], "numButtonsInGroup": row["button_count"],
                  "handleName": variant["button"]["handle"], "gestureBehaviour": "Instant"}
        parts.append(_list_cell_part(variant["button"]["name"], "Button", button, "0 0 1 1", hw_focus="Yes", show="Hide", bounds_type="Proportional"))
    return {"version": 2, "actions": overlay, "backgroundData": {"version": 1, "focussed": dict(clear), "unfocussed": dict(clear)},
            "ignoreMousePresses": False, "disableCoarseDataWheel": variant.get("no_wheel", False), "componentsData": parts}


def list_cells(skins_dir, file):
    """The list cells of `selector.skin_list_cells` that live in skin/`file`, with their disabled twins: {definition key: definition}."""
    from components.native.name_value.name_value import disabled_cell_definition
    cells = {}
    for key, row in _style_size("selector.skin_list_cells").items():
        if row["file"] == file:
            cells[key] = list_cell_definition(row, skins_dir=skins_dir)
            if row.get("inactive"):
                cells[row["inactive"]] = disabled_cell_definition(cells[key])
    return cells


# ---- The header rows of the Osc pages (title, power, the cells of the row with their Off look, the route cell) ----
HEADER_TARGETS = "hdrTargetsButton"                           # the TARGETS button that closes an LFO / RND row
HEADER_TARGETS_GATE = "RangedEnabling/1/6/7/{kLfoBase + 5}"   # the LFO layouts that have targets
HEADER_ALIASES = {"title": "HdrTitle", "power": "HdrPower", "on": "HdrOn", "off": "HdrOff", "page": "HdrOscGate", "targets": "HdrTargets",
                  "route": (("Data", "HdrRoute"), ("NativeActiveGate1", "HdrGate1"), ("NativeActiveGate2", "HdrGate2"), ("ListOpen", "HdrRouteList"))}
HEADER_POWER = ("hdr_power_on_40x40.png", "hdr_power_off_40x40.png")


def write_header_power(skins_dir, size):
    """The header's power button pictures (`HEADER_POWER`, `size` x `size`): the power icon of the button recipe on the shaded face, in the on colour and in the off colour."""
    for filename, token in zip(HEADER_POWER, ("text.status.on", "text.status.off")):
        save_png_filter0(in_slot(action_art(icon="power", colour=_style_color(token), height=size), (size, size)), Path(skins_dir) / filename)
HEADER_PAGE_GATE = "RangedEnabling/1/2/3/{kOscBase + 2}"   # the Osc page shows a source: the visibility `osc::Visibility` (0 hidden, 1 root off, 2 root on) is a three step value
HEADER_VIEW = "kOscSettingsView"              # its value: an `osc::SettingsView` (shell-mpc/native_osc_controls.h)


def _header_part(name, kind, data, rect, *, remaps=(), gates=(), focus="No", show="Show"):
    part = _list_cell_part(name, kind, data, " ".join(str(n) for n in rect), hw_focus=focus, show=show)
    part["handle remapping"]["map"] = [{"key": key, "value": value} for key, value in remaps]
    if gates:
        part["bounds"]["version"] = 2
        part["bounds"]["additionalInvalidatingHandles"] = list(gates)
    return part


def header_member(cell, skins_dir=None, *, off=True):
    """A cell a header row holds, by its definition name: ((width, height), [the parts of its Off look]). The cell is a row of `selector.skin_list_cells` or of
    `button.skin_action_cells` or `button.skin_radio_rows`; the Off look is DERIVED from the enabled definition (`name_value.disabled_cell_definition` / `button.disabled_button_cell`: the disabled face
    picture, every label in the disabled colour; a Button becomes its disabled picture), and its pictures are drawn here (`off`)."""
    from components.native.button.button import action_cell_definition, action_pictures, disabled_button_cell, write_pictures
    from components.native.name_value.name_value import disabled_cell_definition
    from components.native.button.button import radio_row_definition, radio_row_pictures
    radios = _style_size("button.skin_radio_rows")
    if cell in radios:
        row = radios[cell]
        width, height = row["size"]
        count = len(row["texts"])
        gap = _style_size("button.skin_radio_row")["gap"]
        if off:
            for _, pictures in radio_row_pictures(row):
                write_pictures(skins_dir, pictures, disabled=True)
        return (count * width + (count - 1) * gap, height), disabled_button_cell(radio_row_definition(row))["componentsData"]
    lists, buttons = _style_size("selector.skin_list_cells"), _style_size("button.skin_action_cells")
    if cell in lists:
        row = lists[cell]
        size = (row["width"], _style_size("selector.skin_list_variants")[row["variant"]]["height"])
        return size, disabled_cell_definition(list_cell_definition(row, skins_dir=skins_dir, disabled_picture=off))["componentsData"]
    row = buttons[cell]
    pictures = action_pictures(row)
    if off:
        write_pictures(skins_dir, pictures, disabled=True)
    parts = []
    for part in disabled_button_cell(action_cell_definition(row, pictures))["componentsData"]:
        data = part["componentData"]["data"]
        parts.append(_list_cell_part(part["componentData"]["name"], "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": data["offImage"]}, part["bounds"]["bounds"]))
    return tuple(row["size"][-2:]), parts


def header_row_definition(row, *, skins_dir=None):
    """One header row of `selector.skin_header_rows` (components/sizes.json). A row holds only what differs: `file`, `title_width` and `title_kind` (the title shows the Value or
    the Name of its handle), the `slots` from left to right and what closes the row: `route` (an Osc row: the power button after the title and this route cell, a row of
    `selector.skin_list_cells` placed as its `NativeActive` pair, at the end) or `targets` (an LFO / RND row: the TARGETS button at the end). A slot is the list of the cells
    that take the same place (one per settings view): `name`, `cell` (a definition of `selector.skin_list_cells` or `button.skin_action_cells`: its size is the size of the
    slot), `handles` (its aliases -> the aliases of the row, or `{C++ symbol}` for a handle of its own: the `ListOpen` handle of that opener is then looked up,
    `host_params.list_open`), optional `views` (one `osc::SettingsView` name, or the first and the last of a range), `focus` (the hardware focus of the instance, default Yes)
    and `state` = "off" (only the Off look, in every power state).
    Everything else is the builder's: the place of every part (the look record `selector.skin_header_row`: margin, gap, height), the title look, the power button, the gates
    (a cell of an Osc row: `HdrOn` + its views; its Off look: `HdrOff` + its views; power and route: the page gate + `HdrOscGate`; TARGETS: the layouts that have targets)
    and the Off look of every cell of a row with a power button (`header_member`)."""
    from components.native.host_params import host_params
    look = _style_size("selector.skin_header_row")
    alias = HEADER_ALIASES
    margin, gap, height = look["margin"], look["gap"], look["height"]
    members = [member for slot in row["slots"] for member in slot]
    view_names = tuple(dict.fromkeys(f"osc::{name}" for member in members for name in member.get("views", ())))
    views = host_params.offsets(*view_names, "osc::kLastSettings") if view_names else {}
    page_gate, view_handle, targets_gate = host_params.resolve(HEADER_PAGE_GATE, "{%s}" % HEADER_VIEW, HEADER_TARGETS_GATE)
    powered = "route" in row

    def remaps(member):
        """The remap pairs of a member: aliases as they are, `{symbol}` handles as their `Parameter N`, with the `ListOpen` handle of such an opener."""
        pairs = dict(member["handles"])
        own = pairs["Data"][1:-1] if pairs["Data"].startswith("{") else None
        pairs = dict(zip(pairs, host_params.resolve(*pairs.values())))
        if own and "ListOpen" not in pairs:
            pairs["ListOpen"] = host_params.list_open(own)[own]
        return pairs

    def view_gate(member):
        names = member.get("views")
        if not names:
            return []
        values, count = [views[f"osc::{name}"] for name in names], views["osc::kLastSettings"] + 1
        return [f"{'Indexed' if len(values) == 1 else 'Ranged'}Enabling/{'/'.join(str(v) for v in values)}/{count}/{view_handle}"]

    title = _list_cell_label("Title", look["title_height"], _style_argb("text.value"), "left verticallyCentred", "Original", row["title_kind"], f"{margin} {margin} {row['title_width']} {height}")
    title["handle remapping"]["map"] = [{"key": "Data", "value": alias["title"]}]
    x = margin + row["title_width"] + gap
    power = {"version": 2, "onImage": HEADER_POWER[0], "offImage": HEADER_POWER[1], "buttonId": 1, "numButtonsInGroup": 1, "handleName": "Data", "gestureBehaviour": "Instant"}
    page = [page_gate, alias["page"]]
    parts = [title]
    if powered:
        if skins_dir is not None:
            write_header_power(skins_dir, look["power"])
        parts.append(_header_part("Power", "Button", power, (x, margin, look["power"], height), remaps=[("Data", alias["power"])], gates=page, focus="Yes", show="Hide"))
        x += look["power"] + gap
    instance = {"version": 1, "handleName": "Data"}
    for slot in row["slots"]:
        width = 0
        for member in slot:
            off_only = member.get("state") == "off"
            (width, cell_height), off_parts = header_member(member["cell"], skins_dir, off=powered)
            gate = view_gate(member)
            handles = {} if off_only else remaps(member)
            if not off_only:
                parts.append(_header_part(member["name"], member["cell"], dict(instance), (x, margin, width, cell_height), remaps=handles.items(),
                                          gates=[alias["on"]] + gate if powered else gate, focus=member.get("focus", "Yes"), show="Show" if powered else "Hide"))
            for part in off_parts if powered else ():
                px, py, pw, ph = (int(n) for n in part["bounds"]["bounds"].split())
                data = part["componentData"]["data"]
                handle = data.get("handleName")
                parts.append(_header_part(f"{member['name']} off {part['componentData']['name']}", part["componentData"]["type"], data, (x + px, margin + py, pw, ph),
                                          remaps=[(handle, handles[handle])] if handle else (), gates=([] if off_only else [alias["off"]]) + gate))
        x += width + gap
    if powered:
        route = _style_size("selector.skin_list_cells")[row["route"]]
        parts.append(_header_part("Route", f"NativeActive {row['route']}", dict(instance), (row.get("route_x", x), margin, route["width"], height), remaps=alias["route"], gates=page,
                                  focus="Children", show="Hide"))
    if row.get("targets"):
        (width, cell_height), _ = header_member(HEADER_TARGETS, skins_dir, off=False)
        parts.append(_header_part("Targets", HEADER_TARGETS, dict(instance), (x, margin, width, cell_height), remaps=[("Data", alias["targets"])], gates=[targets_gate], show="Hide"))
    clear = {"version": 1, "colour": "0", "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(clear), "unfocussed": dict(clear)},
            "ignoreMousePresses": True, "disableCoarseDataWheel": False, "componentsData": parts}


# ---- The tiles of the Osc detail grid: one definition per row of the grid, every cell kind of that row stacked over the whole tile, shown by its kind gate ----
DETAIL_TILE_KINDS = (("Uni", None, ()), ("Bi", None, ()), ("Toggle", "oscNativeSetting_toggle", ()),
                     ("Action", "oscNativeSetting_action", (("Data", "DataAct"),)))
DETAIL_TILE_MENU = ("oscDetailMenuFace", "oscNativeSetting_menuDetailValue")   # the face every menu kind shares (gate `KindMenu`), the value cell of one menu


def detail_tile_definition(menus, kinds=None, menu_face=True, radios=(), shared_menu_face=False, shared_radio_caption=False):
    """One tile of the Osc detail grid for the `menus` (indices of `oscdetail::kMenuSuffixes`) its row can show: the cell of every plain kind (`oscdetail::Kind`), the menu
    face and one value cell per menu, each gated on the alias `Kind<visual kind>` (a menu's visual kind follows `oscdetail::Action`); a menu binds
    its own handle (`oscDetailMenuOffset (menu)`) and the opener of its list. Radio groups write the tile's Data directly."""
    from components.native.host_params import host_params
    selected_kinds = DETAIL_TILE_KINDS if kinds is None else tuple(k for k in DETAIL_TILE_KINDS if k[0] in kinds)
    kind_names = host_params.offsets(*(f"oscdetail::{name}" for name, _, _ in DETAIL_TILE_KINDS))
    handles = [f"oscDetailMenuOffset ({menu})" for menu in menus]
    data, opener = (host_params.parameters(*handles), host_params.list_open(*handles)) if handles else ({}, {})
    instance = {"version": 1, "handleName": "Data"}

    def layer(name, kind, gate, remaps=(), focus="Yes"):
        part = _list_cell_part(name, kind, dict(instance), "0 0 1 1", hw_focus=focus, show="Hide", bounds_type="Proportional")
        part["handle remapping"]["map"] = [{"key": key, "value": value} for key, value in remaps]
        part["bounds"].update(version=2, additionalInvalidatingHandles=[gate])
        return part

    parts = []
    # Compose the existing labelled-dial recipe directly: both polarities share
    # one dynamic caption/value pair. Avoid duplicating wrappers in the tab tree.
    from components.native.level.level import labelled_dial_definition
    dial_kinds = [name for name, cell, _ in selected_kinds if cell is None]
    if dial_kinds:
        row = _style_size("level.skin_labelled_dials")["oscNativeSetting_dial_uni"]
        rects = {name: tuple(row[name]) for name in ("knob", "name", "value")}
        from components.style import host_font_height
        fonts = _style_size("dial.setup")   # the same caption and value sizes as the Setup dials
        labels = []
        for name in dial_kinds:
            polarity = "UniPolar" if name == "Uni" else "BiPolar"
            dial, caption, value = labelled_dial_definition(rects, polarity=polarity, focus=False, text_height=host_font_height(fonts["value_font"]),
                                                            caption_height=host_font_height(fonts["name_font"]), value_style="bold", caption_style="regular")["componentsData"]
            gate = f"Kind{kind_names[f'oscdetail::{name}']}"
            dial["componentData"]["name"] = name
            dial["bounds"].update(version=2, showWhenDataModelInvalid="Hide", additionalInvalidatingHandles=[gate])
            parts.append(dial)
            if not labels:
                labels = [caption, value]
        for label in labels:
            label["componentData"]["data"]["handleName"] = "Data"
            gate = "KindDial" if len(dial_kinds) == 2 else f"Kind{kind_names[f'oscdetail::{dial_kinds[0]}']}"
            label["bounds"].update(version=2, showWhenDataModelInvalid="Hide", additionalInvalidatingHandles=[gate])
            parts.append(label)
    parts.extend(layer(str(kind_names[f"oscdetail::{name}"]), cell, f"Kind{kind_names[f'oscdetail::{name}']}", remaps)
                 for name, cell, remaps in selected_kinds if cell is not None)
    if menu_face and (not radios or shared_menu_face):
        parts.append(layer("Menu face", DETAIL_TILE_MENU[0], "KindMenu", focus="No"))
    first_menu = kind_names["oscdetail::Action"] + 1
    for menu, handle in zip(menus, handles):
        kind = first_menu + menu
        gate = f"Kind{kind}"
        if menu_face and radios and not shared_menu_face:
            parts.append(layer(f"Menu face {kind}", DETAIL_TILE_MENU[0], gate, focus="No"))
        parts.append(layer(str(kind), DETAIL_TILE_MENU[1], gate, (("Data", data[handle]), ("ListOpen", opener[handle]))))
    if radios:
        layout = _style_size("selector.detail_radio")
        kinds = host_params.offsets(*(f"oscdetail::kind (oscdetail::{raw})" for raw, _, _ in radios))
        for raw, definition, caption in radios:
            gate = f"Kind{kinds[f'oscdetail::kind (oscdetail::{raw})']}"
            label = _list_cell_label(caption, _style_size("font.caption"), _style_argb("text.muted"), "left verticallyCentred",
                                     "Original", "Text", layout["caption"], caption)
            group = _list_cell_part(definition, definition, dict(instance), layout["buttons"], hw_focus="Children", show="Hide")
            if not shared_radio_caption or raw == radios[0][0]:
                caption_gate = "ModeCaption" if shared_radio_caption else gate
                label["bounds"].update(version=2, additionalInvalidatingHandles=[caption_gate])
                parts.append(label)
            group["bounds"].update(version=2, additionalInvalidatingHandles=[gate])
            parts.append(group)
    return passive_layer(parts)


def detail_tiles(skins_dir, file):
    """The detail tiles of `selector.skin_detail_tiles` (key -> file, menus) that live in skin/`file`: {definition key: definition}."""
    return {key: detail_tile_definition(row["menus"], kinds=row.get("kinds"), menu_face=row.get("menu_face", True), radios=row.get("radios", ()),
                                        shared_menu_face=row.get("shared_menu_face", False), shared_radio_caption=row.get("shared_radio_caption", False))
            for key, row in _style_size("selector.skin_detail_tiles").items() if row["file"] == file}


def header_rows(skins_dir, file):
    """The header rows of `selector.skin_header_rows` that live in skin/`file`: {definition key: definition}."""
    return {key: header_row_definition(row, skins_dir=skins_dir) for key, row in _style_size("selector.skin_header_rows").items() if row["file"] == file}


def number_menu_cell_definition(row, *, skins_dir=None):
    """One LFO number cell of `selector.skin_number_menu_cells` (components/sizes.json; a row = file, `width` and `height` of the cell, `caption_text`, optional `inactive` = the name of its
    disabled twin): the number box picture of the face's REAL size (`name_value.write_number_box`) centred in the cell height, the value title above the caption label, both laid out from the
    face rect. The look (text sizes, label boxes, padding) is the one table `selector.skin_number_menu`; the colours are the tokens `text.value` and `text.muted`.
    The whole cell opens the number menu (Mouse Down, Enter Pressed)."""
    from components.native.name_value.name_value import POPUP_NUMBER_MENU, write_number_box
    look = _style_size("selector.skin_number_menu")
    width, height, box = row["width"], row["height"], look["box_height"]
    face_y = (height - box) // 2
    image = write_number_box(skins_dir, width, box)
    if row.get("inactive"):
        write_number_box(skins_dir, width, box, disabled=True)
    clear = {"version": 1, "colour": "0", "image": ""}
    centre = "horizontallyCentred verticallyCentred"
    pad = look["pad"]
    title_rect = f"{pad} {face_y + pad} {width - 2 * pad} {look['title_box']}"
    caption_rect = f"{pad} {face_y + pad + look['title_box']} {width - 2 * pad} {look['caption_box']}"
    actions = number_actions(popup=row.get("popup", POPUP_NUMBER_MENU))
    parts = [_list_cell_part("Selector face", "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": image}, f"0 {face_y} {width} {box}"),
             _list_cell_label("Title", look["title_height"], _style_argb("text.value"), centre, "Original", "Value", title_rect),
             _list_cell_label("Name", look["caption_height"], _style_argb("text.muted"), centre, "Original", "Text", caption_rect, row["caption_text"])]
    return {"version": 2, "actions": actions, "backgroundData": {"version": 1, "focussed": dict(clear), "unfocussed": dict(clear)},
            "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": parts}


def number_menu_cells(skins_dir, file):
    """The LFO number cells of `selector.skin_number_menu_cells` that live in skin/`file`, with their disabled twins (derived by `name_value.disabled_cell_definition`): {definition key: definition}."""
    from components.native.name_value.name_value import disabled_cell_definition
    cells = {}
    for key, row in _style_size("selector.skin_number_menu_cells").items():
        if row["file"] == file:
            cells[key] = number_menu_cell_definition(row, skins_dir=skins_dir)
            if row.get("inactive"):
                cells[row["inactive"]] = disabled_cell_definition(cells[key])
    return cells


def build_skin_definitions_lfo(skins_dir):
    return list_cells(skins_dir, "defs_lfo.json")


def build_skin_definitions_filter(skins_dir):
    return list_cells(skins_dir, "defs_filter.json")


def build_skin_definitions_play(skins_dir):
    return list_cells(skins_dir, "defs_play.json")


if __name__ == "__main__":
    render_catalog()

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reusable host-native MPC ModRow compound component and definitions.

Faithfully preserves our authentic dark blue / white / cyan aesthetic
from the original Mod page:
- Slim bipolar horizontal amount bar with center zero tick, center-origin fill, and signed readout
- Full 56px input rectangle for native Slider (touch target >= 56px)
- Source and destination dropdown selectors with subtle chevron
- Compact UNI/BI polarity and ON/OFF route state toggles
- Dedicated MORE action button
- Arrow separator between source and target
- Shared JSON compound row definition factory with independent handle bindings per row instance
"""

from pathlib import Path

from components.style import (
    action_button_actions,
    list_open_actions,
    toggle_actions,
    argb as _style_argb,
    native_color as _style_native_color,
    color as _style_color,
    control_look as _control_look,
    size as _style_size,
)
from components.native.selector.selector import dropdown_definition, render_dropdown_face, save_png_filter0
from components.native.button.button import action_art, entry as _entry, in_slot

try:
    from PIL import Image, ImageColor, ImageDraw, ImageFont
except ImportError:
    Image = ImageDraw = ImageFont = None

IMG_DIR = Path(__file__).resolve().parent / "img"

# Style semantic dimensions
ROW_HEIGHT = _style_size("mod_row.height")
ROW_FULLWIDTH = _style_size("mod_row.fullwidth")
SOURCE_WIDTH = _style_size("mod_row.source_width")
ARROW_WIDTH = _style_size("mod_row.arrow_width")
TARGET_WIDTH = _style_size("mod_row.target_width")
AMOUNT_WIDTH_NORMAL = _style_size("mod_row.amount_width_normal")
AMOUNT_WIDTH_SCROLL = _style_size("mod_row.amount_width_scroll")
TRACK_HEIGHT = _style_size("mod_row.track_height")
POLARITY_WIDTH = _style_size("mod_row.polarity_width")
ROUTE_WIDTH = _style_size("mod_row.route_width")
MORE_WIDTH = _style_size("mod_row.more_width")
READOUT_WIDTH = _style_size("mod_row.readout_width")
LIVE_SIZE = _style_size("mod_row.live.size")   # the passive live modulation dot
LIVE_GAP = _style_size("mod_row.live.gap")
LIVE_RECT = (SOURCE_WIDTH + LIVE_GAP, (ROW_HEIGHT - LIVE_SIZE) // 2, LIVE_SIZE, LIVE_SIZE)
LIVE_IMAGE = f"mod_live_{LIVE_SIZE}_2f.png"

ROW_FIELDS_NORMAL = [
    ("AMOUNT", "bar", (SOURCE_WIDTH + 26 + TARGET_WIDTH + 6, 0, AMOUNT_WIDTH_NORMAL, ROW_HEIGHT)),
    ("POLARITY", "toggle", (966, 0, POLARITY_WIDTH, ROW_HEIGHT)),
    ("ROUTE", "toggle", (1044, 0, ROUTE_WIDTH, ROW_HEIGHT)),
    ("SOURCE", "list", (0, 0, SOURCE_WIDTH, ROW_HEIGHT)),
    ("TARGET", "list", (SOURCE_WIDTH + 26, 0, TARGET_WIDTH, ROW_HEIGHT)),
    ("MORE", "action", (1122, 0, MORE_WIDTH, ROW_HEIGHT)),
]

ROW_FIELDS_SCROLL = [
    ("AMOUNT", "bar", (SOURCE_WIDTH + 26 + TARGET_WIDTH + 6, 0, AMOUNT_WIDTH_SCROLL, ROW_HEIGHT)),
    ("POLARITY", "toggle", (922, 0, POLARITY_WIDTH, ROW_HEIGHT)),
    ("ROUTE", "toggle", (1000, 0, ROUTE_WIDTH, ROW_HEIGHT)),
    ("SOURCE", "list", (0, 0, SOURCE_WIDTH, ROW_HEIGHT)),
    ("TARGET", "list", (SOURCE_WIDTH + 26, 0, TARGET_WIDTH, ROW_HEIGHT)),
    ("MORE", "action", (1078, 0, MORE_WIDTH, ROW_HEIGHT)),
]


def bold(font_size):
    from components.style import shared_font_path
    font_file = shared_font_path()
    if ImageFont is None or not font_file.is_file():
        return None
    return ImageFont.truetype(str(font_file), int(round(font_size)))


def _label_entry(kind, bounds_rect, justification="horizontallyCentred verticallyCentred", font_size=_style_size("mod_row.font.label")):
    from components.native.name_value.name_value import _label_component
    name_mode = kind == "Name"
    label = _label_component(kind.lower(), kind, "Caption" if name_mode else "Data", bounds_rect,
                             font_size, _style_argb("mod_row.text_label" if name_mode else "mod_row.text_value"),
                             justification)
    label["bounds"]["showWhenDataModelInvalid"] = "Hide"
    return label


def _button_surface_token():
    """The flat toggle cell colour: the shared button gradient's top colour in the shaded control look."""
    return "button.gradient.top" if _control_look() == "shaded" else "mod_row.button_surface"


def caption_alias(caption):
    """The plain alias a row definition binds a cell's Caption to (`CapAmount`, `CapEdit` for MORE); the instance maps it to
    `WithName[<caption>]/Parameter N` (a modifier is never written inside a definition)."""
    return "CapEdit" if caption == "MORE" else f"Cap{caption.title()}"


ACTION_EDIT_IMAGE = "mod_action_edit.png"


def action_face(text, width, height=ROW_HEIGHT):
    """The picture of a row action button: `text` on the shared Button face, in the row's value colour."""
    return in_slot(action_art(text=text, width=width, colour=_style_color("mod_row.text_value")), (width, height))


def write_action_face(directory, filename, width, height):
    """Write the MORE/EDIT face the `modNative_action_76x56` cell shows (the text of `filename` is EDIT)."""
    Path(directory).mkdir(parents=True, exist_ok=True)
    action_face("EDIT", width, height).save(Path(directory) / filename)


def build_cell_definition(kind, width, height, *, image_name=None, skins_dir=None):
    """Factory for standard cell definitions used within a ModRow.
    
    Ensures all interactive components have a touch hitbox of at least 56px.
    """
    actions = []
    bg_unfocussed = {"version": 1, "colour": _style_argb(_button_surface_token()), "image": image_name or ""}
    bg_focussed = {"version": 1, "colour": _style_argb("mod_row.focus"), "image": image_name or ""}

    if kind == "bar":
        left, bar_w = amount_track_geometry(width)
        track_img = image_name or f"mod_slider_track_{bar_w}x{height}.png"
        revealed_img = f"mod_slider_revealed_{bar_w}x{height}.png"
        thumb_img = f"mod_slider_thumb_{height}.png"
        panel = f"mod_amount_{width}x{height}.png"
        if skins_dir is not None:
            write_amount_assets(skins_dir, width, height)

        slider_data = {
            "version": 4,
            "sliderType": "TrackAndThumb",
            "direction": "Horizontal",
            "thumbImage": thumb_img,
            "revealedImage": revealed_img,
            "thumbTrackVisible": False,
            "revealType": "Bipolar",
            "backgroundColour": _style_native_color("transparent"),
            "outlineColour": _style_native_color("transparent"),
            "valueColour": _style_argb("mod_row.amount_fill"),
            "isBipolar": True,
            "handleName": "Data",
        }
        track_bg = _entry(
            "track_bg",
            "Image",
            {"version": 2, "imageType": "Regular", "colour": _style_native_color("transparent"), "image": track_img},
            (left, 0, bar_w, height),
            focus="No",
        )
        control = _entry("amount", "Slider", slider_data, (left, 0, bar_w, height), focus="Yes")
        readout = _label_entry(
            "Value",
            (width - READOUT_WIDTH, 0, READOUT_WIDTH - _style_size("mod_row.amount.readout_inset"), height),
            justification="right verticallyCentred",
            font_size=_style_size("font.snapped_height")["mod_row.amount"],
        )
        children = [track_bg, control, readout]
        bg_unfocussed = {"version": 1, "colour": _style_native_color("transparent"), "image": panel}
        bg_focussed = dict(bg_unfocussed, colour=_style_argb("mod_row.focus"))

    elif kind == "toggle":
        toggle_img = image_name or f"mod_toggle_{width}x{height}.png"
        if skins_dir is not None:
            Path(skins_dir).mkdir(parents=True, exist_ok=True)
            in_slot(action_art(text=" ", width=width), (width, height)).save(Path(skins_dir) / toggle_img)
        bg_unfocussed = {"version": 1, "colour": _style_native_color("transparent"), "image": toggle_img}
        bg_focussed = {"version": 1, "colour": _style_argb("mod_row.focus"), "image": toggle_img}
        if width > _style_size("mod_row.build_cell_definition.split_threshold"):
            name_w = int(width * 0.55)
            val_w = width - name_w
            name_lbl = _label_entry("Name", (_style_size("mod_row.build_cell_definition.double_padding"), 0, name_w - _style_size("mod_row.build_cell_definition.double_padding"), height), justification="left verticallyCentred")
            val_lbl = _label_entry("Value", (name_w, 0, val_w - _style_size("mod_row.build_cell_definition.double_padding"), height), justification="right verticallyCentred")
            children = [name_lbl, val_lbl]
        else:
            children = [_label_entry("Value", (0, 0, width, height), font_size=_style_size("mod_row.font.value"))]
        actions = toggle_actions(touch=True)

    elif kind in ("list", "group"):
        # Toggle Switch on Data first, then Show Overlay: the toggle is what lets ModUi::openList fill the rows, without it the list opens empty
        actions = list_open_actions(toggle=True)

        definition = dropdown_definition(width, height, actions=actions, skins_dir=skins_dir)
        definition["disableCoarseDataWheel"] = True
        return definition

    elif kind == "action":
        # Action button (e.g. MORE). With an image_name the face is that picture (text baked in, the shared Button look) and the
        # cell holds no label; without one the cell draws a flat Name label.
        if image_name:
            if skins_dir is not None:
                write_action_face(skins_dir, image_name, width, height)
            children = []
            bg_unfocussed = {"version": 1, "colour": _style_native_color("transparent"), "image": image_name}
            bg_focussed = {"version": 1, "colour": _style_argb("mod_row.focus"), "image": image_name}
        else:
            children = [_label_entry("Name", (0, 0, width, height), font_size=_style_size("mod_row.font.label"))]
        actions = action_button_actions(touch=True)

    else:
        children = [_label_entry("Value", (0, 0, width, height))]

    return {
        "version": 2,
        "actions": actions,
        "backgroundData": {"version": 1, "focussed": bg_focussed, "unfocussed": bg_unfocussed},
        "ignoreMousePresses": False,
        "disableCoarseDataWheel": kind in ("action", "list", "group"),
        "componentsData": children,
    }


def build_mod_row_definition(skins_dir=None, *, layout="normal", row_type=None):
    """Build canonical host-native ModRow compound component definition.
    
    Contains all 6 interactive controls: AMOUNT, POLARITY, ROUTE, SOURCE, TARGET, MORE.
    Each control has >= 56px height touch hitbox.
    """
    fields = ROW_FIELDS_SCROLL if layout == "scroll" else ROW_FIELDS_NORMAL
    children = []
    for caption, kind, rect in fields:
        w, h = rect[2], rect[3]
        cell_def_name = f"modNative_{kind}_{w}x{h}"
        children.append(
            _entry(
                caption,
                cell_def_name,
                {"version": 1, "handleName": "Data"},
                rect,
                [("Data", caption), ("Caption", caption_alias(caption))],
                focus="Yes",
            )
        )
    # The gap after SOURCE keeps the live dot clear of both selectors in either layout.
    children.append(
        _entry(
            "live",
            "Image",
            {"version": 2, "imageType": "FilmStrip", "colour": _style_native_color("transparent"),
             "image": LIVE_IMAGE, "numFrames": 2, "handleName": "Data"},
            LIVE_RECT,
            [("Data", "Live")],
            focus="No",
        )
    )
    clear = {"version": 1, "colour": _style_native_color("transparent"), "image": ""}
    return {
        "version": 2,
        "actions": [],
        "ignoreMousePresses": True,
        "disableCoarseDataWheel": False,
        "backgroundData": {"version": 1, "focussed": clear, "unfocussed": clear},
        "componentsData": children,
    }


def skin_cells(skins_dir, file):
    """The further cells of `mod_row.skin_cells` (components/sizes.json) that live in skin/`file`: {definition key: definition}; one row = kind (bar / toggle / list) and width.
    """
    cells = {}
    for key, row in _style_size("mod_row.skin_cells").items():
        if row["file"] == file:
            cells[key] = build_cell_definition(row["kind"], row["width"], ROW_HEIGHT, skins_dir=skins_dir)
    return cells


def build_mod_row_definitions(skins_dir=None):
    """Export all localComponentDefinitions required by ModRow compounds."""
    defs = {}
    if skins_dir is not None:
        _write_live_strip(Path(skins_dir))
        save_png_filter0(render_pager_strip(), Path(skins_dir) / PAGER_IMAGE)
    # 1. Base cell definitions
    for w in (AMOUNT_WIDTH_NORMAL, AMOUNT_WIDTH_SCROLL):
        defs[f"modNative_bar_{w}x56"] = build_cell_definition("bar", w, ROW_HEIGHT, skins_dir=skins_dir)
    defs["modNative_toggle_72x56"] = build_cell_definition("toggle", POLARITY_WIDTH, ROW_HEIGHT, skins_dir=skins_dir)
    defs[f"modNative_list_{SOURCE_WIDTH}x56"] = build_cell_definition("list", SOURCE_WIDTH, ROW_HEIGHT, skins_dir=skins_dir)
    defs[f"modNative_list_{TARGET_WIDTH}x56"] = build_cell_definition("list", TARGET_WIDTH, ROW_HEIGHT, skins_dir=skins_dir)
    defs["modNative_action_76x56"] = build_cell_definition("action", MORE_WIDTH, ROW_HEIGHT, image_name=ACTION_EDIT_IMAGE, skins_dir=skins_dir)

    # 2. Compound row definitions
    row_normal = build_mod_row_definition(skins_dir, layout="normal")
    row_scroll = build_mod_row_definition(skins_dir, layout="scroll")
    for row, fields in ((row_normal, ROW_FIELDS_NORMAL), (row_scroll, ROW_FIELDS_SCROLL)):
        bounds = list(_style_size("mod_row.slot_border"))
        bounds[2] = max(x + w for _, _, (x, _, w, _) in fields)
        border = _entry("Slot Border", "nativePanelKeyline", {"version": 1, "handleName": "Data"}, tuple(bounds), focus="No")
        border["bounds"]["showWhenDataModelInvalid"] = "Show"   # a1fe936b7
        row["componentsData"].append(border)
    defs["modNativeRowNormal"] = row_normal
    defs["modNativeRowScroll"] = row_scroll
    return defs


def build_mod_row_instance(
    name,
    row_idx,
    rect,
    *,
    row_type="modNativeRowNormal",
    slot_handle=None,
    amount_handle=None,
    polarity_handle=None,
    route_handle=None,
    source_handle=None,
    target_handle=None,
    more_handle=None,
    edit_handle=None,
    live_handle=None,
    gates=(),
    caption=None,
):
    """Instantiate a single ModRow with independent handle bindings."""
    slot = f"Parameter {slot_handle}" if isinstance(slot_handle, int) else (slot_handle or f"Slot {row_idx + 1}")
    bindings = [
        ("Data", slot),
        ("Caption", f"WithName[{caption}]/{slot}" if caption else slot),
    ]
    caps = []
    if amount_handle is not None:
        amt = f"Parameter {amount_handle}" if isinstance(amount_handle, int) else amount_handle
        bindings.extend([("AMOUNT", amt), ("Amount", amt)])
        caps.append((caption_alias("AMOUNT"), f"WithName[AMOUNT]/{amt}"))
    if polarity_handle is not None:
        pol = f"Parameter {polarity_handle}" if isinstance(polarity_handle, int) else polarity_handle
        bindings.extend([("POLARITY", pol), ("Polarity", pol)])
        caps.append((caption_alias("POLARITY"), f"WithName[POLARITY]/{pol}"))
    if route_handle is not None:
        rt = f"Parameter {route_handle}" if isinstance(route_handle, int) else route_handle
        bindings.extend([("ROUTE", rt), ("Route", rt), ("Bypass", rt)])
        caps.append((caption_alias("ROUTE"), f"WithName[ROUTE]/{rt}"))
    if source_handle is not None:
        src = f"Parameter {source_handle}" if isinstance(source_handle, int) else source_handle
        bindings.extend([("SOURCE", src), ("Source", src)])
        caps.append((caption_alias("SOURCE"), f"WithName[SOURCE]/{src}"))
    if target_handle is not None:
        dst = f"Parameter {target_handle}" if isinstance(target_handle, int) else target_handle
        bindings.extend([("TARGET", dst), ("Target", dst)])
        caps.append((caption_alias("TARGET"), f"WithName[TARGET]/{dst}"))
    action_h = edit_handle if edit_handle is not None else more_handle
    if action_h is not None:
        mr = f"Parameter {action_h}" if isinstance(action_h, int) else action_h
        bindings.extend([("EDIT", mr), ("Edit", mr), ("MORE", mr), ("More", mr), ("OpenMore", mr)])
        caps.append((caption_alias("MORE"), f"WithName[EDIT]/{mr}"))
    if live_handle is not None:
        bindings.append(("Live", f"Parameter {live_handle}" if isinstance(live_handle, int) else live_handle))
    bindings.extend(caps)  # the plain handles first, then the Cap* aliases (the order of the skin's rows)

    entry = _entry(name, row_type, {"version": 1, "handleName": "Data"}, rect, bindings, gates=gates)
    entry["bounds"]["acceptsHWFocus"] = "Children"
    return entry


def expected_instance(entry, index):
    """What `build_mod_row_instance` makes of a skin row entry (`entry`, its index among the instances of its type): the entry's own name, type, rect, gates
    and handles (the `Data` handle, the caption name of `Caption`, and the Amount / Polarity / Route / Source / Target / Edit handles). The generator's
    `--check` compares the hand-placed skin instances with this."""
    handles = {item["key"]: item["value"] for item in entry["handle remapping"]["map"]}
    caption = handles["Caption"]
    bounds = entry["bounds"]
    return build_mod_row_instance(
        entry["componentData"]["name"], index, tuple(int(v) for v in bounds["bounds"].split()),
        row_type=entry["componentData"]["type"],
        slot_handle=handles["Data"],
        caption=caption[len("WithName["):caption.index("]/")] if caption.startswith("WithName[") else None,
        amount_handle=handles.get("AMOUNT"), polarity_handle=handles.get("POLARITY"), route_handle=handles.get("ROUTE"),
        source_handle=handles.get("SOURCE"), target_handle=handles.get("TARGET"), edit_handle=handles.get("EDIT"), live_handle=handles.get("Live"),
        gates=tuple(bounds.get("additionalInvalidatingHandles", ())),
    )


def draw_arrow(width=_style_size("mod_row.draw_arrow.width"), height=_style_size("mod_row.draw_arrow.height")):
    """Draw slim arrow separator -> between source and target."""
    if Image is None:
        return None
    scale = _style_size("mod_row.draw_arrow.unit")
    w, h = width * scale, height * scale
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(im)

    cy = h // 2
    ax = _style_size("mod_row.draw_arrow.unit") * scale
    aw = _style_size("mod_row.draw_arrow.shaft") * scale
    col = _style_color("mod_row.arrow")
    draw.line([(ax, cy), (ax + aw, cy)], fill=col, width=_style_size("mod_row.draw_arrow.stroke") * scale)
    draw.line(
        [(ax + aw - _style_size("mod_row.draw_arrow.head_width") * scale, cy - _style_size("mod_row.draw_arrow.unit") * scale), (ax + aw, cy), (ax + aw - _style_size("mod_row.draw_arrow.head_width") * scale, cy + _style_size("mod_row.draw_arrow.unit") * scale)],
        fill=col,
        width=_style_size("mod_row.draw_arrow.stroke") * scale,
    )

    return im.resize((width, height), Image.Resampling.LANCZOS)


def amount_track_geometry(width):
    left = _style_size("mod_row.amount.track_left")
    return left, width - READOUT_WIDTH - 2 * left


def _slider_art(width, height, *, revealed=False, thumb=False):
    scale = _style_size("mod_row.draw_slider_track.unit")
    w, h = width * scale, height * scale
    art = Image.new("RGBA", (w, h))
    pen = ImageDraw.Draw(art)
    if thumb:
        pen.ellipse((0, (h - w) // 2, w - 1, (h + w) // 2 - 1), fill=_style_color("mod_row.amount_thumb"))
    else:
        inset = _style_size("mod_row.amount.track_inset") * scale
        rail = TRACK_HEIGHT * scale
        pen.rounded_rectangle((inset, (h - rail) // 2, w - inset - 1, (h + rail) // 2 - 1),
                              radius=rail // 2, fill=_style_color("mod_row.amount_fill" if revealed else "theme.neon.track"))
        if revealed:
            colors = [ImageColor.getrgb(_style_color(f"theme.neon.flow.{i}")) for i in range(4)]
            for x in range(inset, w - inset):
                # The host reveals a slice from zero toward either endpoint.
                phase = abs(x - w / 2) / (w / 2 - inset) * (len(colors) - 1)
                index = min(int(phase), len(colors) - 2)
                mix = phase - index
                rgb = tuple(round(a + (b - a) * mix) for a, b in zip(colors[index], colors[index + 1]))
                pen.line((x, (h - rail) // 2, x, (h + rail) // 2 - 1), fill=rgb)
        else:
            tick = _style_size("mod_row.amount.center_height") * scale
            stroke = round(_style_size("mod_row.amount.center_width") * scale)
            pen.rectangle(((w - stroke) // 2, (h - tick) // 2, (w + stroke) // 2 - 1, (h + tick) // 2 - 1),
                          fill=_style_color("theme.neon.textDim"))
    return art.resize((width, height), Image.Resampling.LANCZOS)


def write_amount_assets(directory, width, height):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    _, rail_width = amount_track_geometry(width)
    images = {
        f"mod_amount_{width}x{height}.png": render_dropdown_face(width, height, chevron=False),
        f"mod_slider_track_{rail_width}x{height}.png": _slider_art(rail_width, height),
        f"mod_slider_revealed_{rail_width}x{height}.png": _slider_art(rail_width, height, revealed=True),
        f"mod_slider_thumb_{height}.png": _slider_art(_style_size("mod_row.draw_slider_thumb.width"), height, thumb=True),
    }
    for filename, image in images.items():
        save_png_filter0(image, directory / filename)


def paint_amount_value(canvas, origin, normalized, revealed, thumb):
    x, y = origin
    width, height = revealed.size
    normalized = min(1, max(0, normalized))
    center = width // 2
    handle = round(thumb.width / 2 + normalized * (width - thumb.width))
    start, end = sorted((center, handle))
    if end > start:
        canvas.alpha_composite(revealed.crop((start, 0, end, height)), (x + start, y))
    canvas.alpha_composite(thumb, (x + handle - thumb.width // 2, y))


def render_standalone_mod_row(slot_num="01", source="LFO 1", target="Filter 1 Cutoff",
                              amount=0.65, polarity="BI", route="ON", width=ROW_FULLWIDTH, height=ROW_HEIGHT, selected=False):
    """Compose the catalogue row from its native field layout and actual skin images."""
    from tempfile import TemporaryDirectory
    im = Image.new("RGBA", (width, height), _style_color("mod_row.surface"))
    pen = ImageDraw.Draw(im)
    slot_font = bold(_style_size("mod_row.font.label"))
    if slot_font is None:
        raise FileNotFoundError(f"Font file not found in {IMG_DIR}")
    origin = _style_size("mod_matrix.header_center_source") - SOURCE_WIDTH // 2
    slot_x = _style_size("mod_matrix.slot_num_x")
    if selected:
        theme = _style_size("theme.neon")
        accent = ImageColor.getrgb(_style_color("theme.neon.flow.0"))
        marker = Image.new("RGBA", im.size)
        ImageDraw.Draw(marker).rounded_rectangle(
            (theme["pad"], 0, origin - theme["pad"] - 1, height - 1),
            radius=theme["rChip"], fill=accent + (38,), outline=accent + (220,), width=round(theme["frame"]))
        im.alpha_composite(marker)
    pen.text((slot_x, height // 2), slot_num,
             fill=_style_color("theme.neon.flow.0" if selected else "mod_row.text_label"), font=slot_font, anchor="mm")
    live_token = "mod_row.status_on" if route == "ON" and amount != 0 else "mod_row.status_off"
    im.alpha_composite(_live_dot(live_token), (origin + LIVE_RECT[0], LIVE_RECT[1]))
    values = {"SOURCE": source, "TARGET": target, "AMOUNT": f"{amount * 100:+.1f}".removesuffix(".0") + "%",
              "POLARITY": polarity, "ROUTE": route}
    with TemporaryDirectory() as tmp:
        directory = Path(tmp)
        definitions = build_mod_row_definitions(directory)
        for caption, kind, (offset, y, w, h) in ROW_FIELDS_NORMAL:
            x = origin + offset
            if kind == "action":
                im.alpha_composite(in_slot(action_art(text="EDIT", width=w), (w, h)), (x, y))
                continue
            cell = definitions[f"modNative_{kind}_{w}x{h}"]
            background = cell["backgroundData"]["unfocussed"]
            if background["image"]:
                with Image.open(directory / background["image"]) as face:
                    im.alpha_composite(face, (x, y))
            elif kind == "toggle":
                pen.rectangle((x, y, x + w - 1, y + h - 1), fill=_style_color(_button_surface_token()))
            for child in cell["componentsData"]:
                info = child["componentData"]
                data = info["data"]
                dx, dy, cw, ch = map(int, child["bounds"]["bounds"].split())
                cx, cy = x + dx, y + dy
                if info["type"] == "Image":
                    with Image.open(directory / data["image"]) as frame:
                        im.alpha_composite(frame.convert("RGBA"), (cx, cy))
                elif info["type"] == "Slider":
                    with Image.open(directory / data["revealedImage"]) as fill, Image.open(directory / data["thumbImage"]) as thumb:
                        paint_amount_value(im, (cx, cy), (amount + 1) / 2, fill, thumb)
                elif info["type"] == "Label":
                    style = data["textStyle"]
                    right = "right" in style["justification"]
                    font = {"bar": _style_size("mod_row.font.amount_preview"), "list": _style_size("selector.dropdown.preview_font")}.get(kind, style["font"]["height"])
                    label_font = bold(font)
                    if label_font is None:
                        raise FileNotFoundError(f"Font file not found in {IMG_DIR}")
                    value = values[caption]
                    if label_font.getlength(value) > cw:
                        while value and label_font.getlength(value + "…") > cw:
                            value = value[:-1]
                        value += "…"
                    pen.text((cx + (cw if right else cw // 2), cy + ch // 2), value,
                             fill="#" + style["colour"][-6:], font=label_font, anchor="rm" if right else "mm")
            if route == "OFF" and caption != "ROUTE":
                shade = Image.new("RGBA", (w, h), ImageColor.getrgb(_style_color("mod_row.surface")) + (64,))
                im.alpha_composite(shade, (x, y))
    return im


def _live_dot(token, size=LIVE_SIZE):
    """The 16 px round live modulation dot (anti-aliased by 4x supersampling); the off look is the dimmed status colour."""
    from PIL import Image, ImageDraw
    scale = 4
    canvas = Image.new("RGBA", (size * scale, size * scale), (0, 0, 0, 0))
    inset = 2 * scale
    ImageDraw.Draw(canvas).ellipse((inset, inset, size * scale - inset - 1, size * scale - inset - 1), fill=_style_color(token))
    dot = canvas.resize((size, size), Image.LANCZOS)
    if token == "mod_row.status_off":
        dot.putalpha(dot.getchannel("A").point(lambda a: a * 2 // 5))
    return dot


def _write_live_strip(directory):
    image = Image.new("RGBA", (LIVE_SIZE, 2 * LIVE_SIZE))
    image.paste(_live_dot("mod_row.status_off"), (0, 0))
    image.paste(_live_dot("mod_row.status_on"), (0, LIVE_SIZE))
    save_png_filter0(image, directory / LIVE_IMAGE)


PAGER_IMAGE = "mod_targets_pages.png"


def render_pager_strip():
    """The page selector of the targets page (`Page arrows` of `nativeModulationEditor`), a film strip of four frames over the page state: no pager, the first
    page (previous dimmed), a middle page, the last page (next dimmed). One button box (`mod_row.pager`), the previous arrow in its left half, the next arrow
    in its right half; the page text is a host label over the middle."""
    from components.style import dim_artwork
    width, height = _style_size("mod_row.pager")
    strip = Image.new("RGBA", (width, 4 * height))
    arrows = [action_art(icon=icon, look="ghost", height=height) for icon in ("move_left", "move_right")]
    for frame, dimmed in ((1, (False, True)), (2, (False, False)), (3, (True, False))):
        face = in_slot(action_art(text=" ", width=width, height=height), (width, height))
        for side, arrow in enumerate(arrows):
            art = dim_artwork(arrow) if dimmed[side] else arrow
            x = (0 if side == 0 else width - art.width)
            face.alpha_composite(art, (x, (height - art.height) // 2))
        strip.paste(face, (0, frame * height))
    return strip


def write_assets(dest_dir=IMG_DIR):
    """Export the runtime assets and standalone component catalog artwork; every stale PNG of the folder is deleted first."""
    dest_dir = Path(dest_dir)
    dest_dir.mkdir(parents=True, exist_ok=True)
    for stale in dest_dir.glob("*.png"):
        stale.unlink()
    for width in (AMOUNT_WIDTH_NORMAL, AMOUNT_WIDTH_SCROLL):
        write_amount_assets(dest_dir, width, ROW_HEIGHT)

    # Standalone row at fullwidth (1280px) and its inactive (disabled) look
    row_populated = render_standalone_mod_row(
        slot_num="01", source="Movement Macro", target="Filter 1 Cutoff", amount=0.65, polarity="BI", route="ON", selected=True
    )
    row_populated.save(dest_dir / "catalog-mod-row.png")
    render_standalone_mod_row(
        slot_num="02", source="LFO 2", target="Osc A Volume", amount=-0.35, polarity="UNI", route="OFF"
    ).save(dest_dir / "inactive.png")

    _write_live_strip(dest_dir)

    arr = draw_arrow(ARROW_WIDTH, ROW_HEIGHT)
    if arr:
        arr.save(dest_dir / "mod_arrow_22x56.png")

    # Compact Buttons
    for txt, col_key, filename in (
        ("UNI", "mod_row.text_value", "mod_btn_uni.png"),
        ("BI", "mod_row.text_value", "mod_btn_bi.png"),
        ("ON", "mod_row.status_on", "mod_btn_on.png"),
        ("OFF", "mod_row.status_off", "mod_btn_off.png"),
        ("EDIT", "mod_row.text_value", "mod_action_edit.png"),
        ("MORE", "mod_row.text_value", "mod_action_more.png"),
        ("+ ADD", "mod_row.text_value", "mod_action_add.png"),
    ):
        w = MORE_WIDTH if txt in ("EDIT", "MORE") else (120 if txt == "+ ADD" else POLARITY_WIDTH)
        art = in_slot(action_art(text=txt, width=w, colour=_style_color(col_key)), (w, ROW_HEIGHT))
        art.save(dest_dir / filename)


if __name__ == "__main__":
    import sys
    repo_root = Path(__file__).resolve().parents[3]
    if str(repo_root) not in sys.path:
        sys.path.insert(0, str(repo_root))
    write_assets()
    print("ModRow assets and previews generated successfully.")


__all__ = [
    "IMG_DIR",
    "ROW_HEIGHT",
    "ROW_FULLWIDTH",
    "ROW_FIELDS_NORMAL",
    "ROW_FIELDS_SCROLL",
    "bold",
    "ACTION_EDIT_IMAGE",
    "action_face",
    "write_action_face",
    "caption_alias",
    "build_cell_definition",
    "build_mod_row_definition",
    "build_mod_row_definitions",
    "build_mod_row_instance",
    "expected_instance",
    "draw_arrow",
    "amount_track_geometry",
    "write_amount_assets",
    "paint_amount_value",
    "render_standalone_mod_row",
    "write_assets",
]

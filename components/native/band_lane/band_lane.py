# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native BandLane: one band of an FX splitter (tile, up to 8 effect cards, ADD card), one definition for every lane.

A lane is the band tile (a 9-frame FilmStrip face in the colour of its band + 3 labels: name, range, effect
count), then up to `band_lane.max_cards` (8) effect cards (power toggle, 2-frame FilmStrip face, label, select
hit target, plus a MOVE grip) and the ADD card. One definition (`fxNativeBandLane`) serves every lane of every
splitter mode (L/H 2 lanes, L/M/H 3, M/S 2): each lane is an entry of it with its own handles, so the skin
carries one copy of the lane subtree.
"""
from pathlib import Path

from components.native.button.button import (
    action_art, button as native_button, bold, regular, in_slot, write_transparent_hit)
from components.native.fx_chain_tile.fx_chain_tile import tile_box
from components.native.name_value.name_value import _label_component
from components.native.selector.selector import save_png_filter0
from components.style import (
    argb as _argb, color as _color, native_color as _native_color, rgb as _rgb, size as _size)

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = ImageDraw = None

COMPONENT_DIR = Path(__file__).resolve().parent
IMG_DIR = COMPONENT_DIR / "img"

DEFINITION = "fxNativeBandLane"
FLOW_TOKENS = tuple(f"theme.neon.flow.{index}" for index in range(4))   # the band colours: LOW, MID, HIGH, SIDE look
STATES = _size("band_lane.states")      # State handle: 0 hidden, then 1 + colour * 2 + dim
CARDS = _size("band_lane.max_cards")
LANES = _size("band_lane.max_lanes")
CARD_KEYS = ("Present", "Select", "Power")


# ---- the small JSON builders every FX recipe shares ---------------------------------------------------------------------------------------------------

def _bounds(rect, accepts_focus="No", gates=()):
    bounds = {"version": 2 if gates else 1, "acceptsHWFocus": accepts_focus, "showWhenDataModelInvalid": "Hide",
              "whenVisible": "Always", "boundsType": "Absolute", "bounds": "%d %d %d %d" % tuple(rect)}
    if gates:
        bounds["additionalInvalidatingHandles"] = list(gates)
    return bounds


def native_entry(name, kind, data, rect, param=None, gates=(), focus=False):
    value = [] if param is None else [{"key": "Data", "value": f"Parameter {param}"}]
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": kind, "data": data},
            "handle remapping": {"version": 1, "map": value}, "bounds": _bounds(rect, "Yes" if focus else "No", gates)}


def native_label(kind, rect, height, colour=None):
    child = _label_component(kind.lower(), kind, "Data", rect, height, colour or _argb("text.icon"),
                             "horizontallyCentred verticallyCentred")
    return native_entry(kind.lower(), "Label", child["componentData"]["data"], rect)


def empty_background():
    nocolour = {"version": 1, "colour": _native_color("transparent"), "image": ""}
    return {"version": 1, "focussed": dict(nocolour), "unfocussed": dict(nocolour)}


def transparent_definition(children):
    """A read-only, background-less group: its children carry the interaction."""
    return {"version": 2, "actions": [], "backgroundData": empty_background(), "ignoreMousePresses": True,
            "disableCoarseDataWheel": True, "componentsData": children}


def image_entry(name, filename, rect, gates=()):
    return native_entry(name, "Image", {"version": 2, "imageType": "Regular", "colour": _native_color("transparent"), "image": filename}, rect, gates=gates)


def filmstrip_entry(name, filename, frames, handle, rect, gates=()):
    return {"version": 2,
            "componentData": {"version": 1, "name": name, "type": "Image",
                              "data": {"version": 2, "imageType": "FilmStrip", "colour": _native_color("transparent"),
                                       "image": filename, "numFrames": frames, "handleName": "Data"}},
            "handle remapping": {"version": 1, "map": [{"key": "Data", "value": handle}]},
            "bounds": _bounds(rect, "No", gates)}


# ---- the FX card recipe (the lane's card using fx_tile artwork) ---------------------------------------------------------------------------------------

def _tile_box(size, fill_tokens, border_token, frame_px=1):
    """A lane card face: the shared FX box (fx_chain_tile.tile_box) in the lane's radius and art scale."""
    return tile_box(size, (_rgb(fill_tokens[0]), _rgb(fill_tokens[1])), (_rgb(border_token),) * 2,
                    radius=_size("band_lane.tile_radius"), frame=frame_px, scale=_size("button.art")["scale"])


def _card_art(skins_dir, prefix, name, size, glyph="", active=False, inactive=False, power_height=None):
    if Image is None:
        raise RuntimeError("Pillow is required for BandLane")
    filename = f"{prefix}_{name}.png"
    if glyph == "power":
        face = action_art(icon="power", colour=_color("text.status.off" if inactive else "text.status.on"), height=power_height)
        image = in_slot(face, size)
    elif glyph:
        if active:
            fill = ("fx_tile.selected.top", "fx_tile.selected.bottom")
            border = "fx_tile.selected.border"
        else:
            fill = ("fx_tile.surface", "fx_tile.surface.bottom")
            border = "fx_tile.border"
        image = _tile_box(size, fill, border, frame_px=2 if active else 1)
        if glyph != "box":
            pen = ImageDraw.Draw(image)
            glyph_font = bold(_size("font.caption"))
            if glyph_font is None:
                raise FileNotFoundError("Shared Titillium Web Bold font file not found")
            pen.text((size[0] / 2, size[1] / 2), glyph, font=glyph_font, fill=_color("fx_tile.add.glyph"), anchor="mm")
    else:
        image = Image.new("RGBA", size)
    save_png_filter0(image, Path(skins_dir) / filename)
    return filename


def _card_faces_filmstrip(skins_dir, prefix, size):
    """2-frame FilmStrip for a lane card select face: frame 0 = idle, frame 1 = selected."""
    filename = f"{prefix}_card_faces_2f.png"
    strip = Image.new("RGBA", (size[0], size[1] * 2))
    strip.alpha_composite(_tile_box(size, ("fx_tile.surface", "fx_tile.surface.bottom"), "fx_tile.border", frame_px=1), (0, 0))
    strip.alpha_composite(_tile_box(size, ("fx_tile.selected.top", "fx_tile.selected.bottom"), "fx_tile.selected.border", frame_px=2), (0, size[1]))
    save_png_filter0(strip, Path(skins_dir) / filename)
    return filename


def grip_face(skins_dir, prefix, size):
    """The MOVE grip of a card: the slate button face with three bars (the drag handle the plugin reads a drag on)."""
    filename = f"{prefix}_move.png"
    image = _tile_box(size, ("fx_tile.surface", "fx_tile.surface.bottom"), "fx_tile.border", frame_px=1)
    pen = ImageDraw.Draw(image)
    bar = _size("band_lane.grip_bars")
    for index in range(bar["count"]):
        y = (size[1] - (bar["count"] * bar["height"] + (bar["count"] - 1) * bar["gap"])) // 2 + index * (bar["height"] + bar["gap"])
        pen.rectangle((bar["inset"], y, size[0] - bar["inset"] - 1, y + bar["height"] - 1), fill=_color("text.muted"))
    save_png_filter0(image, Path(skins_dir) / filename)
    return filename


def add_face(skins_dir, prefix, size, label="+ ADD"):
    """The add card's face (`<prefix>_add.png`)."""
    return _card_art(skins_dir, prefix, "add", size, label)


def fx_card_definition(skins_dir, prefix, power_size, select_size, down, labels, power_height=None):
    """The trimmed 5-node definition of one FX lane card: power toggle, 2-frame FilmStrip face, label, select button."""
    power_on = _card_art(skins_dir, prefix, "on", power_size, "power", power_height=power_height)
    power_off = _card_art(skins_dir, prefix, "off", power_size, "power", inactive=True, power_height=power_height)
    card_strip = _card_faces_filmstrip(skins_dir, prefix, select_size)
    toggle = native_button("power", (0, 0) + tuple(power_size), power_on, power_off, index=1, count=1)
    toggle["handle remapping"]["map"] = [{"key": "Data", "value": "Power"}]
    select_rect = (0, down) + tuple(select_size)
    widgets = [
        toggle,
        filmstrip_entry("Selection face", card_strip, 2, "Select", select_rect),
    ]
    for handle, offsets, height in labels:
        left, top, reserved, label_height = offsets
        label = native_label("Value", (left, down + top, select_size[0] - reserved, label_height), height, _argb("text.value"))
        label["handle remapping"]["map"] = [{"key": "Data", "value": handle}]
        widgets.append(label)
    widgets.append(native_button("select", select_rect, write_transparent_hit(skins_dir), index=1, count=2,
                                 remaps=(("Data", "Select"),)))
    return transparent_definition(widgets)


# ---- the band tile (9-frame FilmStrip: frame 0 blank + 8 colour/dim states) ---------------------------------------------------------------------------

def _mix(foreground, background, alpha):
    return tuple(round(b + alpha * (f - b)) for f, b in zip(foreground, background))


def _tile_image(colour, dim, size=None):
    """Render one tile face of band colour `colour` (0 .. 3) and dimmed state `dim`."""
    size = tuple(size or _size("band_lane.tile")[2:])
    ground, flow = _rgb("surface.canvas"), _rgb(FLOW_TOKENS[colour])
    alpha = _size("band_lane.tile_fill_alpha")[1 if dim else 0]
    spread = _size("band_lane.tile_fill_spread")
    border = _mix(flow, ground, _size("band_lane.tile_border_alpha")[1 if dim else 0])
    return tile_box(size, (_mix(flow, ground, alpha + spread), _mix(flow, ground, max(0.0, alpha - spread))), (border, border),
                    radius=_size("band_lane.tile_radius"), frame=1, scale=_size("button.art")["scale"])


def tile_filmstrip(skins_dir, size=None):
    """Render and write the 9-frame FilmStrip `band_lane_tiles_9f.png` (frame 0 blank, frames 1..8 = band states)."""
    w, h = tuple(size or _size("band_lane.tile")[2:])
    filename = "band_lane_tiles_9f.png"
    strip = Image.new("RGBA", (w, h * STATES))
    for state in range(1, STATES):
        strip.alpha_composite(_tile_image((state - 1) // 2, (state - 1) % 2 == 1, size=(w, h)), (0, state * h))
    save_png_filter0(strip, Path(skins_dir) / filename)
    return filename


def emit_skin_assets(skins_dir):
    """Write every picture of the lane into `skins_dir`: `band_lane_tiles_9f.png`, `band_lane_card_faces_2f.png`, `band_lane_on.png` / `band_lane_off.png` (card power), `band_lane_move.png` and `band_lane_add.png`
    (the faces the definition uses; building the definition writes them, the returned tree is dropped)."""
    out = Path(skins_dir)
    out.mkdir(parents=True, exist_ok=True)
    build_band_lane_definition(out)
    return {"tiles": out / "band_lane_tiles_9f.png"}


# ---- the lane definition ---------------------------------------------------------------------------------------------------------------------------

def lane_card_x(index):
    return _size("band_lane.card_x") + index * _size("band_lane.card_pitch")


def build_band_lane_definition(skins_dir):
    """`fxNativeBandLane`: 1 FilmStrip tile, 3 labels, open button, 8 cards with MOVE grips, and ADD card."""
    skins_dir = Path(skins_dir)
    tile = tuple(_size("band_lane.tile"))
    children = [
        filmstrip_entry("Tile face", tile_filmstrip(skins_dir, tile[2:]), STATES, "State", tile),
    ]
    for handle, rect, font, colour in _size("band_lane.tile_labels"):
        label = native_label("Value", tuple(rect), font, _argb(colour))
        label["componentData"]["data"]["textStyle"]["justification"] = "left verticallyCentred"
        label["handle remapping"]["map"] = [{"key": "Data", "value": handle}]
        children.append(label)
    children.append(native_button("open", tile, write_transparent_hit(skins_dir), index=1, count=2, remaps=(("Data", "Open"),)))
    card_size = tuple(_size("band_lane.card"))
    down = _size("band_lane.card_power")[1]
    grip_image = grip_face(skins_dir, "band_lane", tuple(_size("band_lane.grip")[2:]))
    card = fx_card_definition(skins_dir, "band_lane", tuple(_size("band_lane.card_power")), tuple(_size("band_lane.card_select")), down,
                              [(handle, tuple(offsets), font) for handle, offsets, font in _size("band_lane.card_labels")], power_height=_size("band_lane.card_power")[1])
    for index in range(CARDS):
        entry = native_entry(f"Card {index + 1}", "fxNativeBandCard", {"version": 1, "handleName": "Present"},
                             (lane_card_x(index), 0) + card_size, gates=(f"Present{index}",))
        entry["bounds"]["acceptsHWFocus"] = "Children"
        entry["handle remapping"]["map"] = ([{"key": "Data", "value": f"Select{index}"}]
                                            + [{"key": key, "value": f"{key}{index}"} for key in CARD_KEYS])
        children.append(entry)
        grip = _size("band_lane.grip")
        children.append(image_entry(f"Move {index + 1}", grip_image, (lane_card_x(index) + grip[0], grip[1], grip[2], grip[3]),
                                    gates=(f"Present{index}", f"Powered{index}")))
    add = tuple(_size("band_lane.add"))
    add_button = native_button("add", add, add_face(skins_dir, "band_lane", add[2:]), index=1, count=2,
                               remaps=(("Data", "Add"),), gates=("AddAvail",))
    children.append(add_button)
    definition = transparent_definition(children)
    return {DEFINITION: definition, "fxNativeBandCard": card}


def lane_handles(lane):
    """The remap of lane `lane` (0 ..): the host numbers of the lane's handles (fxbands fields of `kFxBandLanes + lane * fxbands::kLaneHandles`), asked of the headers
    (components/native/host_params); only the handles the skin binds are on the host list, so the numbers of a lane are not consecutive."""
    from components.native.host_params import host_params
    fields = _size("band_lane.handles")["fields"]
    place = lambda field, index=0: f"kFxBandLanes + {lane} * fxbands::kLaneHandles + {fields[field]} + {index}"
    wanted = [place(field) for field in ("State", "Range", "Info", "Count", "Open", "Add", "AddAvail")]
    wanted += [place(field, index) for index in range(CARDS) for field in ("Select", "Power")]
    number = host_params.parameter_numbers(*wanted)
    parameter = lambda field: f"Parameter {number[place(field)]}"
    values = {"Data": parameter("State"), "State": parameter("State"), "Open": parameter("Open"), "Add": parameter("Add"),
              "AddAvail": f"IndexedEnabling/1/2/{parameter('AddAvail')}",
              "Shown": f"RangedEnabling/1/{STATES - 1}/{STATES}/{parameter('State')}"}
    count = parameter("Count")
    for index in range(CARDS):
        select, power = number[place("Select", index)], number[place("Power", index)]
        values.update({f"Present{index}": host_params.steps_gate(index + 1, CARDS, CARDS + 1, count),
                       f"Select{index}": f"Parameter {select}",
                       f"Power{index}": f"Parameter {power}", f"Powered{index}": f"IndexedEnabling/1/2/Parameter {power}"})
    values.update({"Range": parameter("Range"), "Info": parameter("Info")})
    return values


def build_band_lane_instance(name, rect, lane):
    """One lane of the skin: an entry of `fxNativeBandLane` bound to lane `lane`'s handles; hidden while its State is 0."""
    values = lane_handles(lane)
    entry = native_entry(name, DEFINITION, {"version": 1, "handleName": "Data"}, rect, gates=(values["Shown"],))
    entry["bounds"]["acceptsHWFocus"] = "Children"
    entry["handle remapping"]["map"] = [{"key": key, "value": value} for key, value in values.items()]
    return entry


def expected_instance(entry, lane):
    """What `build_band_lane_instance` makes of a skin lane entry (`entry`, lane index `lane`): the entry's own name and the lane's rect (`lane_rect`); the handle numbers come from the
    headers. The generator's `--check` compares the hand-placed skin instances with this."""
    return build_band_lane_instance(entry["componentData"]["name"], lane_rect(lane), lane)


def lane_rect(lane):
    return (_size("band_lane.x"), _size("band_lane.y") + lane * _size("band_lane.pitch"),
            _size("band_lane.add")[0] + _size("band_lane.add")[2], _size("band_lane.height"))


# ---- the catalogue picture ----------------------------------------------------------------------------------------------------------------------------

def render_band_lane(path, skins_dir=None):
    """Three lanes of an L/M/H splitter as the skin draws them (faces from the recipes above, sample texts)."""
    if Image is None:
        raise RuntimeError("Pillow is required for BandLane")
    import tempfile
    samples = (("LOW", "below 220 Hz", "1 effect", 0, False, [("Distortion", True)]),
               ("MID", "220 Hz to 2.5 kHz", "2 effects", 1, False, [("Utility", True), ("Chorus", False)]),
               ("HIGH", "above 2.5 kHz", "BYPASS", 2, True, []))
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(skins_dir) if skins_dir else Path(tmp)
        build_band_lane_definition(out)
        width, _ = lane_rect(0)[2:]
        pad, pitch = _size("gap.column"), _size("band_lane.pitch")
        canvas = Image.new("RGBA", (width + 2 * pad, pitch * len(samples) + 2 * pad), _color("surface.canvas"))
        draw = ImageDraw.Draw(canvas)
        strip = Image.open(out / "band_lane_tiles_9f.png")
        tile_w, tile_h = _size("band_lane.tile")[2:]
        card_strip = Image.open(out / "band_lane_card_faces_2f.png")
        sel_w, sel_h = _size("band_lane.card_select")
        idle_face = card_strip.crop((0, 0, sel_w, sel_h))
        for row, (name, span, info, colour, dim, cards) in enumerate(samples):
            top = pad + row * pitch
            state_idx = 1 + colour * 2 + (1 if dim else 0)
            canvas.alpha_composite(strip.crop((0, state_idx * tile_h, tile_w, (state_idx + 1) * tile_h)), (pad, top))
            for text, rect, font, token in _size("band_lane.tile_labels"):
                value = {"State": name, "Range": span, "Info": info}[text]
                lbl_font = bold(font)
                if lbl_font is None:
                    raise FileNotFoundError("Shared Titillium Web Bold font file not found")
                draw.text((pad + rect[0], top + rect[1] + rect[3] / 2), value, font=lbl_font, fill=_color(token), anchor="lm")
            card_font = _size("band_lane.card_labels")[0][2]
            card_label_fonts = {True: bold(card_font), False: regular(card_font)}   # an on card is Bold, an off card Regular
            if None in card_label_fonts.values():
                raise FileNotFoundError("Shared Titillium Web font file not found")
            for index, (label, on) in enumerate(cards):
                x = pad + lane_card_x(index)
                power = _card_art(out, "band_lane", "on" if on else "off", tuple(_size("band_lane.card_power")), "power",
                                  inactive=not on, power_height=_size("band_lane.card_power")[1])
                canvas.alpha_composite(Image.open(out / power), (x, top))
                grip = _size("band_lane.grip")
                canvas.alpha_composite(Image.open(out / "band_lane_move.png"), (x + grip[0], top + grip[1]))
                canvas.alpha_composite(idle_face, (x, top + _size("band_lane.card_power")[1]))
                draw.text((x + sel_w / 2, top + _size("band_lane.card_power")[1] + sel_h / 2), label, font=card_label_fonts[on],
                          fill=_color("text.value" if on else "fx_tile.bypassed.text"), anchor="mm")
            add = _size("band_lane.add")
            canvas.alpha_composite(Image.open(out / "band_lane_add.png"), (pad + add[0], top + add[1]))
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        canvas.save(path)
    return str(path)


class BandLane:
    """Component namespace of the BandLane."""
    build_definitions = staticmethod(build_band_lane_definition)
    build_instance = staticmethod(build_band_lane_instance)
    render_preview = staticmethod(render_band_lane)


__all__ = [
    "COMPONENT_DIR",
    "IMG_DIR",
    "DEFINITION",
    "FLOW_TOKENS",
    "STATES",
    "CARDS",
    "LANES",
    "CARD_KEYS",
    "native_entry",
    "native_label",
    "empty_background",
    "transparent_definition",
    "image_entry",
    "filmstrip_entry",
    "grip_face",
    "add_face",
    "fx_card_definition",
    "tile_filmstrip",
    "emit_skin_assets",
    "lane_card_x",
    "build_band_lane_definition",
    "lane_handles",
    "build_band_lane_instance",
    "expected_instance",
    "lane_rect",
    "render_band_lane",
    "BandLane",
]


if __name__ == "__main__":
    render_band_lane(IMG_DIR / "catalog-band-lane.png")

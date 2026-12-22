# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""FX CHAIN TILE: rounded slate effect tile, + add tile, cyan connector, and 17-frame icon filmstrips.

Used by `fxChainRow` (8 visible tiles + connectors + inline + tile). Every colour, size, radius and
stroke comes from `components/colors.json` and `components/sizes.json` (`fx_chain.*`, `fx_tile.*`).
Tile faces use the shared `button.gradient_face` helper and `selector.save_png_filter0`.
"""
import json
import math
from pathlib import Path

from components.native.host_params import host_params
from components.native.button.button import TRANSPARENT_HIT, entry as _entry, button as _button, gradient_face, bold, write_transparent_hit
from components.native.name_value.name_value import _label_component
from components.native.selector.selector import _image_component, save_png_filter0
from components.style import (
    list_open_actions,
    argb as _argb,
    color as _color,
    host_font_height as _host_font_height,
    native_color as _native_color,
    rgb as _rgb,
    rgba as _rgba,
    size as _size,
)

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = ImageDraw = None

COMPONENT_DIR = Path(__file__).resolve().parent
IMG_DIR = COMPONENT_DIR / "img"

TILE_STATES = ("idle", "selected", "bypassed", "bypassed_sel")
ICON_KINDS = (
    "none",
    "chorus",
    "compressor",
    "delay",
    "distortion",
    "eq",
    "filter",
    "flanger",
    "phaser",
    "reverb",
    "hyperdim",
    "utility",
    "bode",
    "convolve",
    "split_lh",
    "split_lmh",
    "split_ms",
)
SAMPLE_KEYS = {"id", "file", "alt", "caption", "kind"}


def tile_box(size, fill, line, *, radius, frame, scale=None, decorate=None):
    """The one FX box drawer: a rounded gradient box of `size` px (fill = (top, bottom) RGB, line = (top, bottom) RGB, radius and frame in px)
    drawn at `scale` times (default sampling.standard) and reduced; `decorate(pen, scale)` draws on the large canvas before the reduction.
    The chain tile faces and the band lane cards and tiles are all drawn with it."""
    scale = _size("sampling.standard") if scale is None else scale
    face, pen = gradient_face((size[0] * scale, size[1] * scale), inset=0, radius=radius * scale, frame=frame * scale,
                              span=_size("control.gradient"), fill=fill, line=line)
    if decorate is not None:
        decorate(pen, scale)
    return face.resize(tuple(size), Image.Resampling.LANCZOS)


def render_tile_face(state="idle"):
    """Render one 132x84 chain tile face ('idle', 'selected', 'bypassed', 'bypassed_sel')."""
    if state not in TILE_STATES:
        raise ValueError(f"tile state must be one of {TILE_STATES}: {state!r}")
    if state == "idle":
        fill = (_rgb("fx_tile.surface"), _rgb("fx_tile.surface.bottom"))
        line = (_rgb("fx_tile.border"),) * 2
        frame = _size("fx_chain.tile_border")
    elif state == "selected":
        fill = (_rgb("fx_tile.selected.top"), _rgb("fx_tile.selected.bottom"))
        line = (_rgb("fx_tile.selected.border"),) * 2
        frame = _size("fx_chain.tile_selected_border")
    elif state == "bypassed":
        fill = (_rgb("fx_tile.bypassed.surface"), _rgb("fx_tile.bypassed.surface"))
        line = (_rgb("fx_tile.bypassed.border"),) * 2
        frame = _size("fx_chain.tile_border")
    else:
        fill = (_rgb("fx_tile.bypassed.selected.top"), _rgb("fx_tile.bypassed.selected.bottom"))
        line = (_rgb("fx_tile.bypassed.selected.border"),) * 2
        frame = _size("fx_chain.tile_selected_border")
    return tile_box(_size("fx_chain.tile"), fill, line, radius=_size("fx_chain.tile_radius"), frame=frame)


def render_add_tile():
    """Render the 72x84 '+' add tile face."""
    w, h = _size("fx_chain.add")
    glyph = _size("fx_chain.add_glyph")
    colour = _color("fx_tile.add.glyph")

    def plus(pen, scale):
        cx, cy = (w * scale) / 2, (h * scale) / 2
        half = glyph["half"] * scale
        stroke = round(glyph["stroke"] * scale)
        cap = stroke / 2
        for pts in (((cx - half, cy), (cx + half, cy)), ((cx, cy - half), (cx, cy + half))):
            pen.line(pts, fill=colour, width=stroke)
            for px, py in pts:
                pen.ellipse((px - cap, py - cap, px + cap, py + cap), fill=colour)

    return tile_box((w, h), (_rgb("fx_tile.add.surface"), _rgb("fx_tile.surface.bottom")), (_rgb("fx_tile.add.border"),) * 2,
                    radius=_size("fx_chain.tile_radius"), frame=_size("fx_chain.tile_border"), decorate=plus)


def render_connector():
    """Render the 16x6 horizontal cyan connector segment between chain tiles."""
    w, h = _size("fx_chain.connector")
    scale = _size("sampling.standard")
    sw, sh = w * scale, h * scale
    img = Image.new("RGBA", (sw, sh))
    pen = ImageDraw.Draw(img)
    rgb = _rgb("fx_tile.connector")
    cy = sh / 2
    line_w = _size("fx_chain.connector_stroke") * scale
    for x in range(sw):
        t = abs((x / max(1, sw - 1)) * 2.0 - 1.0)
        alpha = round(140 + 115 * (1.0 - 0.45 * t * t))
        pen.line((x, cy - line_w / 2, x, cy + line_w / 2), fill=rgb + (alpha,))
    return img.resize((w, h), Image.Resampling.LANCZOS)


def cpu_marker_name():
    w, h = _size("fx_chain.tile")
    return f"fx_tile_cpu_{w}x{h}.png"


def cpu_pill_name():
    w, h = _size("fx_chain.cpu_pill")
    return f"fx_cpu_pill_{w}x{h}.png"


def _cpu_text(pen, box, text, font_px, colour, scale):
    """`text` centred in `box` (x, y, w, h in px) at `font_px` (the host font of the labels: Titillium Web Bold, the shared file)."""
    font = bold(font_px * scale)
    x, y, w, h = box
    pen.text(((x + w / 2) * scale, (y + h / 2) * scale), text, font=font, fill=colour, anchor="mm")


def render_cpu_marker():
    """The marker of a chain tile that the FX CPU budget bypasses (132x84, transparent): the outline of the tile (`fx_chain.cpu_outline` px, `fx_tile.cpu.accent`) and the CPU badge in the tile's upper
    right corner (`fx_chain.cpu_badge`: accent chip, `fx_tile.cpu.text` letters). It lies over the four faces and under the transparent select Button of `fxChainTile`, gated by the exact 0/1 flag `CpuOn`."""
    w, h = _size("fx_chain.tile")
    scale = _size("sampling.standard")
    accent = _rgb("fx_tile.cpu.accent") + (_size("fx_chain.cpu_alpha"),)
    image = Image.new("RGBA", (w * scale, h * scale))
    pen = ImageDraw.Draw(image)
    stroke = round(_size("fx_chain.cpu_outline") * scale)
    pen.rounded_rectangle((0, 0, w * scale - 1, h * scale - 1), radius=_size("fx_chain.tile_radius") * scale, outline=accent, width=stroke)
    bx, by, bw, bh = _size("fx_chain.cpu_badge")
    pen.rounded_rectangle((bx * scale, by * scale, (bx + bw) * scale - 1, (by + bh) * scale - 1), radius=_size("fx_chain.cpu_badge_radius") * scale, fill=accent)
    _cpu_text(pen, (bx, by, bw, bh), "CPU", _size("fx_chain.cpu_badge_font"), _rgb("fx_tile.cpu.text") + (255,), scale)
    return image.resize((w, h), Image.Resampling.LANCZOS)


def render_cpu_pill():
    """The pill under the display of the effect panel while its effect is bypassed by the FX CPU budget (`fx_chain.cpu_pill`, 240x28): ground `fx_tile.cpu.ground`, outline and text `fx_tile.cpu.accent`."""
    w, h = _size("fx_chain.cpu_pill")
    scale = _size("sampling.standard")
    accent = _rgb("fx_tile.cpu.accent") + (255,)
    image = Image.new("RGBA", (w * scale, h * scale))
    pen = ImageDraw.Draw(image)
    radius = _size("fx_chain.cpu_pill_radius") * scale
    pen.rounded_rectangle((0, 0, w * scale - 1, h * scale - 1), radius=radius, fill=_rgb("fx_tile.cpu.ground") + (_size("fx_chain.cpu_pill_ground_alpha"),))
    pen.rounded_rectangle((0, 0, w * scale - 1, h * scale - 1), radius=radius, outline=accent, width=round(_size("fx_chain.cpu_pill_outline") * scale))
    _cpu_text(pen, (0, 0, w, h), "CPU LIMIT - BYPASSED", _size("fx_chain.cpu_pill_font"), accent, scale)
    return image.resize((w, h), Image.Resampling.LANCZOS)


def write_cpu_pictures(directory):
    """Writes the two CPU marker pictures into `directory` and returns their file names (marker, pill)."""
    out = Path(directory)
    out.mkdir(parents=True, exist_ok=True)
    save_png_filter0(render_cpu_marker(), out / cpu_marker_name())
    save_png_filter0(render_cpu_pill(), out / cpu_pill_name())
    return cpu_marker_name(), cpu_pill_name()


def _draw_stroke(pen, pts, colour, width, scale):
    spts = [(x * scale, y * scale) for x, y in pts]
    w = max(1, round(width * scale))
    pen.line(spts, fill=colour, width=w, joint="curve")
    cap = w / 2
    for px, py in (spts[0], spts[-1]):
        pen.ellipse((px - cap, py - cap, px + cap, py + cap), fill=colour)


def render_icon(frame_index, colour):
    """Render one 48x32 minimalist FX icon frame (0 = blank, 1..13 = pool FX, 14..16 = splitters)."""
    w, h = _size("fx_chain.icon")
    scale = _size("sampling.standard")
    img = Image.new("RGBA", (w * scale, h * scale))
    if frame_index <= 0 or frame_index >= len(ICON_KINDS):
        return img.resize((w, h), Image.Resampling.LANCZOS)
    pen = ImageDraw.Draw(img)
    kind = ICON_KINDS[frame_index]
    sw = 2.0

    if kind == "chorus":
        pts1 = [(6 + i * 1.5, 14 + 5.5 * math.sin(i * math.pi / 6.0)) for i in range(25)]
        pts2 = [(6 + i * 1.5, 18 - 5.5 * math.sin(i * math.pi / 6.0)) for i in range(25)]
        _draw_stroke(pen, pts1, colour, 1.8, scale)
        _draw_stroke(pen, pts2, colour, 1.8, scale)
    elif kind == "compressor":
        for x, top, bot in ((14, 9, 25), (21, 5, 25), (28, 12, 25), (35, 8, 25)):
            _draw_stroke(pen, [(x, top), (x, bot)], colour, 2.4, scale)
    elif kind == "delay":
        for col_i, r in enumerate((2.3, 2.1, 1.8, 1.5)):
            x = (13 + col_i * 7.3) * scale
            for y_base in (11, 21):
                y = y_base * scale
                sr = r * scale
                pen.ellipse((x - sr, y - sr, x + sr, y + sr), fill=colour)
    elif kind == "distortion":
        pts = [(7 + i * 1.4, 16 - 8.0 * math.sin(i * math.pi / 6.0)) for i in range(25)]
        # 16 - 8 * sin(7 * pi / 6) is exactly 20. Libm rounding can move it below Pillow's pixel boundary.
        pts[7] = (pts[7][0], 20.0)
        _draw_stroke(pen, pts, colour, sw, scale)
    elif kind == "eq":
        pts = [(7, 20), (14, 10), (22, 18), (30, 11), (41, 20)]
        _draw_stroke(pen, pts, colour, 1.8, scale)
        for nx, ny in ((14, 10), (22, 18), (30, 11)):
            r = 2.4 * scale
            pen.ellipse((nx * scale - r, ny * scale - r, nx * scale + r, ny * scale + r), fill=colour)
    elif kind == "filter":
        _draw_stroke(pen, [(7, 13), (20, 13), (24, 9), (28, 13), (34, 24), (41, 24)], colour, sw, scale)
    elif kind == "flanger":
        for x in (11, 17, 23, 29, 35):
            _draw_stroke(pen, [(x, 23), (x, 10)], colour, 1.8, scale)
        _draw_stroke(pen, [(8, 23), (40, 23)], colour, 1.6, scale)
    elif kind == "phaser":
        pts = [(7, 15), (13, 15), (16, 25), (19, 15), (29, 15), (32, 25), (35, 15), (41, 15)]
        _draw_stroke(pen, pts, colour, 1.8, scale)
    elif kind == "reverb":
        cx, cy = 24, 16
        rx, ry, rz = 10, 5.2, 6.2
        top = (cx, cy - ry - rz / 2)
        upper_l = (cx - rx, cy - rz / 2)
        upper_r = (cx + rx, cy - rz / 2)
        center = (cx, cy + ry - rz / 2)
        lower_l = (cx - rx, cy + rz / 2)
        lower_r = (cx + rx, cy + rz / 2)
        bot = (cx, cy + ry + rz / 2)
        _draw_stroke(pen, [top, upper_r, lower_r, bot, lower_l, upper_l, top], colour, 1.8, scale)
        _draw_stroke(pen, [upper_l, center, upper_r], colour, 1.6, scale)
        _draw_stroke(pen, [center, bot], colour, 1.6, scale)
    elif kind == "hyperdim":
        _draw_stroke(pen, [(21, 7), (30, 16), (21, 25), (12, 16), (21, 7)], colour, 1.7, scale)
        _draw_stroke(pen, [(27, 7), (36, 16), (27, 25), (18, 16), (27, 7)], colour, 1.7, scale)
    elif kind == "utility":
        _draw_stroke(pen, [(10, 16), (38, 16)], colour, sw, scale)
        _draw_stroke(pen, [(15, 11), (10, 16), (15, 21)], colour, sw, scale)
        _draw_stroke(pen, [(33, 11), (38, 16), (33, 21)], colour, sw, scale)
    elif kind == "bode":
        for x, top in ((11, 10), (17, 14), (24, 8), (31, 15), (37, 11)):
            _draw_stroke(pen, [(x, top), (x, 24)], colour, 2.0, scale)
        _draw_stroke(pen, [(11, 12), (37, 12)], colour, 1.4, scale)
    elif kind == "convolve":
        for i in range(8):
            x = 9 + i * 4.2
            amp = 10.5 * math.exp(-i * 0.28)
            _draw_stroke(pen, [(x, 16 - amp), (x, 16 + amp)], colour, 1.8, scale)
    elif kind == "split_lh":
        _draw_stroke(pen, [(10, 11), (38, 11)], colour, 2.0, scale)
        _draw_stroke(pen, [(10, 21), (38, 21)], colour, 2.0, scale)
        _draw_stroke(pen, [(24, 7), (24, 25)], colour, 1.5, scale)
    elif kind == "split_lmh":
        for y in (9, 16, 23):
            _draw_stroke(pen, [(10, y), (38, y)], colour, 1.9, scale)
    elif kind == "split_ms":
        _draw_stroke(pen, [(11, 22), (11, 10), (16, 17), (21, 10), (21, 22)], colour, 1.8, scale)
        _draw_stroke(pen, [(25, 8), (25, 24)], colour, 1.4, scale)
        _draw_stroke(pen, [(36, 11), (30, 11), (30, 16), (36, 16), (36, 21), (30, 21)], colour, 1.8, scale)

    return img.resize((w, h), Image.Resampling.LANCZOS)


def render_icon_strip(colour_token):
    """Render the 17-frame vertical icon filmstrip (48x544) in the given colour token."""
    frames = _size("fx_chain.icon_frames")
    if frames != len(ICON_KINDS):
        raise ValueError(f"fx_chain.icon_frames ({frames}) != len(ICON_KINDS) ({len(ICON_KINDS)})")
    w, h = _size("fx_chain.icon")
    colour = _color(colour_token)
    strip = Image.new("RGBA", (w, h * frames))
    for i in range(frames):
        strip.alpha_composite(render_icon(i, colour), (0, i * h))
    return strip


def emit_skin_assets(skins_dir):
    """Write all fx_chain_tile PNGs used by skin/defs_fx.json into `skins_dir`."""
    out = Path(skins_dir)
    out.mkdir(parents=True, exist_ok=True)
    files = {}
    for state in TILE_STATES:
        name = f"fx_tile_{state}_132x84.png"
        save_png_filter0(render_tile_face(state), out / name)
        files[state] = name
    save_png_filter0(render_add_tile(), out / "fx_tile_add_72x84.png")
    files["add"] = "fx_tile_add_72x84.png"
    save_png_filter0(render_connector(), out / "fx_tile_connector_16x6.png")
    files["connector"] = "fx_tile_connector_16x6.png"
    save_png_filter0(render_icon_strip("fx_tile.icon.idle"), out / "fx_tile_icons_idle_17f.png")
    files["icons_idle"] = "fx_tile_icons_idle_17f.png"
    save_png_filter0(render_icon_strip("fx_tile.icon.selected"), out / "fx_tile_icons_sel_17f.png")
    files["icons_sel"] = "fx_tile_icons_sel_17f.png"
    save_png_filter0(render_icon_strip("fx_tile.bypassed.text"), out / "fx_tile_icons_bypassed_17f.png")
    files["icons_bypassed"] = "fx_tile_icons_bypassed_17f.png"
    files["cpu_marker"], files["cpu_pill"] = write_cpu_pictures(out)
    return files


def _gated(component, gates):
    component["bounds"].update(version=2, showWhenDataModelInvalid="Hide", additionalInvalidatingHandles=list(gates))
    return component


def _background():
    background = {"version": 1, "colour": _native_color("transparent"), "image": ""}
    return {"version": 1, "focussed": dict(background), "unfocussed": dict(background)}


def _tile_name(name, colour_token, gates):
    x, y, w, h = _size("fx_chain.label_rect")
    label = _label_component(name, "Value", "Data", (x, y, w, h), _host_font_height(_size("fx_chain.label_font")), _argb(colour_token),
                             "horizontallyCentred verticallyCentred")
    return _gated(label, gates)


def build_chain_tile_definition():
    """`fxChainTile`: the face of one chain slot. The four faces (idle, selected, bypassed, bypassed selected), the icon strip frame (`Icon`) and the name are
    gated by the exact 0/1 aliases `SelOn` / `SelOff` (the slot is the selected one) and `PowOn` / `PowOff` (its effect power); the CPU marker (`render_cpu_marker`) shows while the
    alias `CpuOn` is 1 (the FX CPU budget bypasses the effect); one transparent Button over the whole tile, after the marker, selects it (`Data`)."""
    tw, th = _size("fx_chain.tile")
    face_rect = (0, 0, tw, th)
    icon = tuple(_size("fx_chain.icon_rect"))
    faces = (("Face idle", "idle", ("SelOff", "PowOn")), ("Face selected", "selected", ("SelOn", "PowOn")),
             ("Face bypassed", "bypassed", ("SelOff", "PowOff")), ("Face bypassed selected", "bypassed_sel", ("SelOn", "PowOff")))
    parts = [_gated(_image_component(name, f"fx_tile_{state}_{tw}x{th}.png", face_rect), gates) for name, state, gates in faces]
    for name, strip, gate in (("Icon idle", "idle", "SelOff"), ("Icon selected", "sel", "SelOn")):
        part = _gated(_image_component(name, f"fx_tile_icons_{strip}_{_size('fx_chain.icon_frames')}f.png", icon), (gate,))
        part["componentData"]["data"].update(imageType="FilmStrip", numFrames=_size("fx_chain.icon_frames"), handleName="Data")
        part["handle remapping"]["map"] = [{"key": "Data", "value": "Icon"}]
        parts.append(part)
    parts += [_tile_name("Name idle", "fx_tile.text.idle", ("SelOff", "PowOn")), _tile_name("Name selected", "fx_tile.text.selected", ("SelOn", "PowOn")),
              _tile_name("Name bypassed", "fx_tile.bypassed.text", ("PowOff",))]
    parts.append(_gated(_image_component("Cpu marker", cpu_marker_name(), face_rect), ("CpuOn",)))   # under the select Button: the marker takes no touch
    parts.append(_button("select", face_rect, TRANSPARENT_HIT))
    return {"version": 2, "actions": [], "backgroundData": _background(), "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": parts}


def build_add_tile_definition():
    """`fxChainAddTile`: the `+` tile; a tap anywhere (Mouse Down, Enter Pressed, and the transparent `ListOpen` Button) opens the effect list (the list container: panel or popup)."""
    aw, ah = _size("fx_chain.add")
    rect = (0, 0, aw, ah)
    list_open = _button("list open", rect, TRANSPARENT_HIT, count=2)
    list_open["componentData"]["data"]["handleName"] = "ListOpen"
    return {"version": 2, "actions": list_open_actions(button="ListOpen"), "backgroundData": _background(), "ignoreMousePresses": False, "disableCoarseDataWheel": False,
            "componentsData": [_image_component("Face add", f"fx_tile_add_{aw}x{ah}.png", rect), list_open]}


def write_skin_pictures(skins_dir):
    """The pictures the skin's chain definitions reference (the bypassed icon strip is not used by the skin and stays unwritten)."""
    files = emit_skin_assets(skins_dir)
    write_transparent_hit(skins_dir)
    (Path(skins_dir) / "fx_tile_icons_bypassed_17f.png").unlink(missing_ok=True)
    return files


def build_chain_row_definition():
    """`fxChainRow`: the row of the FX editor (`fx_chain.rect`): up to eight `fxChainTile`, the cyan connector after each shown tile, and nine `+` tiles (`fxChainAddTile`),
    one for every place a tile can be added (count 0..8). The handles are `nativeui::fxchain` of shell-mpc/native_fx_chain.h on the native UI base (components/native/host_params/host_params.py):
    the tile `i` binds `Select + i` (Data), `Icon + i`, `Selected + i` (exact 0/1: `SelOn` / `SelOff`), `Power + i` (`PowOn` / `PowOff`) and `kFxCpu + i` (`CpuOn`, shell-mpc/native_fx_cpu.h); it shows while `Count` >= i + 1.
    The `+` tile at place `i` shows while the mode is `CanAdd` and `Count` == i; it opens the effect list of `Menu`."""
    margin, pitch, max_visible = _size("fx_chain.margin_x"), _size("fx_chain.pitch"), _size("fx_chain.max_visible")
    tile_w, tile_h = _size("fx_chain.tile")
    add_w, add_h = _size("fx_chain.add")
    tile_y, conn_w, conn_h, conn_y = _size("fx_chain.tile_y"), _size("fx_chain.connector")[0], _size("fx_chain.connector")[1], _size("fx_chain.connector_y")
    base = "kFxChain + fxchain::"
    expressions = [base + "View", base + "Count"] + [f"{base}{field} + {i}" for i in range(max_visible) for field in ("Select", "Icon", "Selected", "Power")]
    expressions.append(base + "Menu")
    expressions += [f"kFxCpu + {i}" for i in range(max_visible)]   # nativeui::fxcpu (shell-mpc/native_fx_cpu.h): the tile `i` is bypassed by the FX CPU budget
    numbers = host_params.parameters(*expressions)
    modes = host_params.offsets("fxchain::CanAdd", "fxchain::kModes")
    view, count = numbers[base + "View"], numbers[base + "Count"]
    states = max_visible + 1
    parts = []
    for i in range(max_visible):
        remaps = [("Data", numbers[f"{base}Select + {i}"]), ("Icon", numbers[f"{base}Icon + {i}"])]
        for alias, field in (("Sel", "Selected"), ("Pow", "Power")):
            remaps += [(f"{alias}On", f"IndexedEnabling/1/2/{numbers[f'{base}{field} + {i}']}"), (f"{alias}Off", f"IndexedEnabling/0/2/{numbers[f'{base}{field} + {i}']}")]
        remaps.append(("CpuOn", f"IndexedEnabling/1/2/{numbers[f'kFxCpu + {i}']}"))
        parts.append(_entry(f"Tile {i + 1}", "fxChainTile", {"version": 1, "handleName": "Data"}, (margin + i * pitch, tile_y, tile_w, tile_h), remaps=remaps,
                            gates=(host_params.steps_gate(i + 1, max_visible, states, count),)))
    for i in range(max_visible):
        gates = [host_params.steps_gate(i + 1, max_visible, states, count)]
        if i == max_visible - 1:
            gates.append(f"IndexedEnabling/{modes['fxchain::CanAdd']}/{modes['fxchain::kModes']}/{view}")
        connector = _gated(_image_component(f"Connector {i + 1}", f"fx_tile_connector_{conn_w}x{conn_h}.png", (margin + tile_w + i * pitch, conn_y, conn_w, conn_h)), gates)
        parts.append(connector)
    list_open = host_params.list_open(base + "Menu")[base + "Menu"]
    for i in range(max_visible + 1):
        parts.append(_entry(f"Add tile at {i}", "fxChainAddTile", {"version": 1, "handleName": "Data"}, (margin + i * pitch, tile_y, add_w, add_h),
                            remaps=(("Data", numbers[base + "Menu"]), ("ListOpen", list_open)),
                            gates=(f"IndexedEnabling/{modes['fxchain::CanAdd']}/{modes['fxchain::kModes']}/{view}", f"IndexedEnabling/{i}/{states}/{count}")))
    return {"version": 2, "actions": [], "backgroundData": _background(), "ignoreMousePresses": True, "disableCoarseDataWheel": False, "componentsData": parts}


def expected_instance(entry, index):
    """What the FX editor surface places for the chain row (`Chain row`, `fx_chain.rect`, children focus); the generator's `--check` compares the hand-placed entry."""
    part = _entry(entry["componentData"]["name"], "fxChainRow", {"version": 1, "handleName": "Data"}, _size("fx_chain.rect"), focus="Children")
    part["bounds"]["showWhenDataModelInvalid"] = "Show"
    return part


def build_skin_definitions(skins_dir):
    """The definitions the skin carries for the chain (`fxChainTile`, `fxChainAddTile`, `fxChainRow`); their pictures are written into `skins_dir`."""
    write_skin_pictures(skins_dir)
    return {"fxChainTile": build_chain_tile_definition(), "fxChainAddTile": build_add_tile_definition(), "fxChainRow": build_chain_row_definition()}


def render_chain_row_preview():
    """Render the catalogue preview of a 6-effect serial chain + '+' tile matching reverb-target-design."""
    samples = (
        ("DIST", 4, False, False),
        ("FILTER", 6, False, False),
        ("COMP", 2, False, False),
        ("CHOR", 1, False, False),
        ("DELAY", 3, False, False),
        ("REVERB", 9, True, False),
    )
    tw, th = _size("fx_chain.tile")
    aw, ah = _size("fx_chain.add")
    cw, ch = _size("fx_chain.connector")
    pitch = _size("fx_chain.pitch")
    margin = _size("fx_chain.margin_x")
    icon_rect = _size("fx_chain.icon_rect")
    label_rect = _size("fx_chain.label_rect")
    total_w = margin * 2 + len(samples) * pitch + aw
    total_h = th + 24
    canvas = Image.new("RGBA", (total_w, total_h), _rgba("surface.canvas"))
    draw = ImageDraw.Draw(canvas)
    font = bold(_size("fx_chain.label_font"))
    if font is None:
        raise FileNotFoundError("Shared Titillium Web Bold font file not found")
    conn = render_connector()
    idle_face = render_tile_face("idle")
    sel_face = render_tile_face("selected")
    y = 12
    for i, (label, icon_idx, selected, bypassed) in enumerate(samples):
        x = margin + i * pitch
        face = sel_face if selected else idle_face
        canvas.alpha_composite(face, (x, y))
        icon_colour = _color("fx_tile.icon.selected" if selected else "fx_tile.icon.idle")
        text_colour = _color("fx_tile.text.selected" if selected else "fx_tile.text.idle")
        canvas.alpha_composite(render_icon(icon_idx, icon_colour), (x + icon_rect[0], y + icon_rect[1]))
        draw.text((x + label_rect[0] + label_rect[2] / 2, y + label_rect[1] + label_rect[3] / 2),
                  label, font=font, fill=text_colour, anchor="mm")
        canvas.alpha_composite(conn, (x + tw, y + (th - ch) // 2))
    canvas.alpha_composite(render_add_tile(), (margin + len(samples) * pitch, y))
    return canvas


def render_states_preview():
    """Render all 4 tile states + add tile side by side."""
    tw, th = _size("fx_chain.tile")
    aw, ah = _size("fx_chain.add")
    gap = 12
    items = (
        ("REVERB", 9, "idle"),
        ("REVERB", 9, "selected"),
        ("REVERB", 9, "bypassed"),
        ("REVERB", 9, "bypassed_sel"),
    )
    total_w = gap * (len(items) + 2) + len(items) * tw + aw
    canvas = Image.new("RGBA", (total_w, th + 24), _rgba("surface.canvas"))
    draw = ImageDraw.Draw(canvas)
    font = bold(_size("fx_chain.label_font"))
    if font is None:
        raise FileNotFoundError("Shared Titillium Web Bold font file not found")
    icon_rect = _size("fx_chain.icon_rect")
    label_rect = _size("fx_chain.label_rect")
    y = 12
    for i, (label, icon_idx, state) in enumerate(items):
        x = gap + i * (tw + gap)
        canvas.alpha_composite(render_tile_face(state), (x, y))
        if state == "selected":
            ic, tc = _color("fx_tile.icon.selected"), _color("fx_tile.text.selected")
        elif state in ("bypassed", "bypassed_sel"):
            ic, tc = _color("fx_tile.bypassed.text"), _color("fx_tile.bypassed.text")
        else:
            ic, tc = _color("fx_tile.icon.idle"), _color("fx_tile.text.idle")
        canvas.alpha_composite(render_icon(icon_idx, ic), (x + icon_rect[0], y + icon_rect[1]))
        draw.text((x + label_rect[0] + label_rect[2] / 2, y + label_rect[1] + label_rect[3] / 2),
                  label, font=font, fill=tc, anchor="mm")
    canvas.alpha_composite(render_add_tile(), (gap + len(items) * (tw + gap), y))
    return canvas


def render_icons_grid_preview():
    """Render all 16 non-blank FX/splitter icons in a 4x4 grid."""
    iw, ih = _size("fx_chain.icon")
    pad, cols = 12, 4
    rows = 4
    cw, ch = iw + 16, ih + 16
    canvas = Image.new("RGBA", (cols * cw + pad * 2, rows * ch + pad * 2), _rgba("surface.canvas"))
    colour = _color("fx_tile.icon.selected")
    for idx in range(1, len(ICON_KINDS)):
        r, c = divmod(idx - 1, cols)
        canvas.alpha_composite(render_icon(idx, colour), (pad + c * cw + 8, pad + r * ch + 8))
    return canvas


def render_sample(sample):
    kind = sample["kind"]
    if kind == "chain_row":
        return render_chain_row_preview()
    if kind == "states":
        return render_states_preview()
    if kind == "icons":
        return render_icons_grid_preview()
    raise ValueError(f"unknown fx_chain_tile sample kind: {kind!r}")


def fx_chain_tile_samples(entry):
    if not isinstance(entry, dict) or set(entry) != {"samples"} or not entry["samples"]:
        raise ValueError("fx_chain_tile entry needs a nonempty samples list")
    for item in entry["samples"]:
        if set(item) != SAMPLE_KEYS or item["kind"] not in ("chain_row", "states", "icons"):
            raise ValueError(f"fx_chain_tile sample invalid: {item!r}")
    return entry["samples"]


def catalog_sections(entry):
    samples = fx_chain_tile_samples(entry)
    return [{"heading": "Chain tiles and icons", "images": [
        {"presentation": "sample", "file": s["file"], "alt": s["alt"], "caption": s["caption"]}
        for s in samples]}]


def write_catalog_images(directory=IMG_DIR):
    out = Path(directory)
    for stale in out.glob("*.png"):
        stale.unlink()
    out.mkdir(parents=True, exist_ok=True)
    entry = json.loads((COMPONENT_DIR / "catalog.json").read_text(encoding="utf-8"))["fx_chain_tile"]
    for sample in fx_chain_tile_samples(entry):
        render_sample(sample).save(out / sample["file"])


__all__ = [
    "COMPONENT_DIR",
    "IMG_DIR",
    "TILE_STATES",
    "ICON_KINDS",
    "SAMPLE_KEYS",
    "tile_box",
    "render_tile_face",
    "render_add_tile",
    "render_connector",
    "render_cpu_marker",
    "render_cpu_pill",
    "write_cpu_pictures",
    "cpu_marker_name",
    "cpu_pill_name",
    "render_icon",
    "render_icon_strip",
    "emit_skin_assets",
    "write_skin_pictures",
    "build_chain_tile_definition",
    "build_add_tile_definition",
    "build_chain_row_definition",
    "build_skin_definitions",
    "expected_instance",
    "render_chain_row_preview",
    "render_states_preview",
    "render_icons_grid_preview",
    "render_sample",
    "fx_chain_tile_samples",
    "catalog_sections",
    "write_catalog_images",
]


if __name__ == "__main__":
    write_catalog_images()

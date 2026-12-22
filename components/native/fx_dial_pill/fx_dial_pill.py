# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""FX DIAL & TOGGLE: the standard vertical dial cell (caption above, knob, value below) and the ActiveText on/off switch (the parameter name lights up).

Composes `components/native/level/level.py` (`labelled_dial_definition`, `render_dial_frame`) for the dial cell and
`components/native/active_text/active_text.py` (`named_active_text_cell_definition`) for the switch. All colours and geometry come from
`components/colors.json` and `components/sizes.json` (`fx_dial_pill.*`).
"""
import json
from pathlib import Path

from components.native.host_params import host_params
from components.native.level.level import host_template_key_order, labelled_dial_definition, render_dial_labelled, vertical_cell
from components.style import (
    native_color as _native_color,
    rgba as _rgba,
    size as _size,
)

try:
    from PIL import Image
except ImportError:
    Image = None

def cell_size():
    """The cell of a dial or switch slot: `fx_dial_pill.cell_width` wide, as high as the standard vertical dial cell."""
    return vertical_cell(_size("fx_dial_pill.cell_width"))[2]


COMPONENT_DIR = Path(__file__).resolve().parent
IMG_DIR = COMPONENT_DIR / "img"

SAMPLE_KEYS = {"id", "file", "alt", "caption", "kind"}


def build_dial_pill_definition(polarity, skins_dir=None):
    """`fxDialPillUni` / `fxDialPillBi` (`polarity` "UniPolar" / "BiPolar"): the shared labelled dial cell in the standard vertical layout: the caption above the
    knob, the value below it, both centred (`Data` is the parameter, its name is the caption)."""
    rects, style, _ = vertical_cell(_size("fx_dial_pill.cell_width"))
    return host_template_key_order(labelled_dial_definition(rects, polarity=polarity, skins_dir=skins_dir, focus=False,
                                                            justification="horizontallyCentred verticallyCentred", **style))


def build_toggle_pill_definition():
    """`fxTogglePill`: the shared ActiveText switch of a retargeted parameter (`fx_dial_pill.toggle`): the parameter's name is the text, lit while the
    parameter is on. The slot entry maps `StateOff` and `StateOn` to the value handle."""
    from components.native.active_text.active_text import named_active_text_cell_definition
    return named_active_text_cell_definition(_size("fx_dial_pill.toggle"))


FX_SLOT_TYPES = {"UniDial": "fxDialPillUni", "BiDial": "fxDialPillBi", "Toggle": "fxTogglePill"}


def build_panel_controls_definition():
    """`fxPanelControls`: the ten control slots of the effect panel in two rows of five (`fx_dial_pill.grid_x`, `col_pitch`, `row_ys`, cell `fx_dial_pill.cell`).
    A slot holds one definition per kind it may take (`fx_dial_pill.slot_kinds`: the kinds of the skin's slots); the plugin publishes the kind of each slot
    (`kFxKindBase + slot`: 0 hidden, `kFxSlotUniDial`, `kFxSlotBiDial`, `kFxSlotToggle`, `kFxSlotNumber`) and the entry shows only while its kind is the published one
    (`IndexedEnabling/<kind>/<kinds>/`). `Data` is the slot's value handle (`kFxValueBase + slot`). A first-row slot has a second entry in the middle of the
    panel (`fx_dial_pill.one_row_y`), shown instead of the first while the page has one row of controls (`kFxCpu + fxcpu::kOneRow`)."""
    from components.native.button.button import entry
    cols, grid_x, pitch, row_ys = _size("fx_dial_pill.cols"), _size("fx_dial_pill.grid_x"), _size("fx_dial_pill.col_pitch"), _size("fx_dial_pill.row_ys")
    cell_w, cell_h = cell_size()
    slot_kinds = _size("fx_dial_pill.slot_kinds")
    expressions = ["kFxSlotKindLast + 1"] + [f"kFxSlot{kind}" for kind in slot_kinds]
    expressions += [f"kFxValueBase + {slot - 1}" for slot in range(1, _size("fx_dial_pill.slots") + 1)]
    expressions += [f"kFxKindBase + {slot - 1}" for slot in range(1, _size("fx_dial_pill.slots") + 1)] + ["kFxCpu + fxcpu::kOneRow"]
    values = host_params.offsets(*expressions[:1 + len(slot_kinds)])
    numbers = host_params.parameters(*expressions[1 + len(slot_kinds):])
    kinds = values[expressions[0]]
    one_row, one_row_y = numbers["kFxCpu + fxcpu::kOneRow"], _size("fx_dial_pill.one_row_y")
    parts = []
    for kind, slots in slot_kinds.items():
        for slot in slots:
            column, row = (slot - 1) % cols, (slot - 1) // cols
            label = {"UniDial": "Uni", "BiDial": "Bi", "Toggle": "Toggle"}[kind]
            value = numbers[f"kFxValueBase + {slot - 1}"]
            remaps = (("Data", value),)
            if kind == "Toggle":   # its two state labels are gated on the value
                remaps += (("StateOff", f"IndexedEnabling/0/2/{value}"), ("StateOn", f"IndexedEnabling/1/2/{value}"))
            else:   # the dial's caption is the name of its own parameter
                remaps += (("Caption", value),)
            shown = f"IndexedEnabling/{values[f'kFxSlot{kind}']}/{kinds}/{numbers[f'kFxKindBase + {slot - 1}']}"
            # a first-row slot stands twice: in its row, and in the middle of the panel while the page has that one row only (the plugin's `fxcpu::kOneRow` flag)
            places = (("", row_ys[row], (f"IndexedEnabling/0/2/{one_row}",)), (" one row", one_row_y, (f"IndexedEnabling/1/2/{one_row}",))) if row == 0 else (("", row_ys[row], ()),)
            for suffix, y, extra in places:
                rect = (grid_x + column * pitch, y, cell_w, cell_h)
                if kind == "Toggle":   # the switch is centred in the cell
                    tw, th = _size("fx_dial_pill.toggle")
                    rect = (rect[0] + (cell_w - tw) // 2, rect[1] + (cell_h - th) // 2, tw, th)
                parts.append(entry(f"Slot {slot} {label}{suffix}", FX_SLOT_TYPES[kind], {"version": 1, "handleName": "Data"}, rect, remaps=remaps, gates=(shown,) + extra))
    background = {"version": 1, "colour": _native_color("transparent"), "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(background), "unfocussed": dict(background)},
            "ignoreMousePresses": True, "disableCoarseDataWheel": False, "componentsData": parts}


def build_skin_definitions(skins_dir):
    """The definitions the skin carries for the FX dial cells, the switch and the slot grid; the switch's transparent hit picture is written into `skins_dir`."""
    from components.native.button.button import write_transparent_hit
    write_transparent_hit(skins_dir)
    return {"fxDialPillUni": build_dial_pill_definition("UniPolar", skins_dir), "fxDialPillBi": build_dial_pill_definition("BiPolar", skins_dir),
            "fxTogglePill": build_toggle_pill_definition(), "fxPanelControls": build_panel_controls_definition()}


def render_dial_pill_cell(caption, value_text, norm_value, *, bipolar=False):
    """One dial cell for the catalogue: the shared labelled dial picture (`level.render_dial_labelled`, layout "top"), centred in the cell."""
    canvas = Image.new("RGBA", tuple(cell_size()))
    dial = render_dial_labelled(_size("dial.vertical")["diameter"], norm_value, caption.upper(), value_text, "top", bipolar=bipolar, gap=_size("dial.vertical")["gap"])
    canvas.alpha_composite(dial, ((canvas.width - dial.width) // 2, (canvas.height - dial.height) // 2))
    return canvas


def render_toggle_pill_cell(caption, on):
    """One switch for the catalogue: the shared ActiveText picture of the parameter name in its on or off colour."""
    from components.native.active_text.active_text import render_active_text_art
    width, height = _size("fx_dial_pill.toggle")
    return render_active_text_art(caption.upper(), on, width, height, font_size=_size("active_text.skin_cell_font"), anchor="mm", dot=False)


def render_reverb_row_preview():
    """Render the 5 Reverb MAIN dials matching reverb-target-design.webp."""
    dials = (
        ("Pre-Delay", "12 ms", 0.14, False),
        ("Decay", "2.8 s", 0.42, False),
        ("Damp", "45 %", 0.45, False),
        ("Width", "120 %", 0.72, False),
        ("Mix", "35 %", 0.35, False),
    )
    cw, ch = cell_size()
    gap = _size("fx_dial_pill.col_pitch") - cw
    pad = 12
    w = pad * 2 + len(dials) * cw + (len(dials) - 1) * gap
    canvas = Image.new("RGBA", (w, ch + pad * 2), _rgba("surface.panel"))
    for i, (cap, val, norm, bip) in enumerate(dials):
        canvas.alpha_composite(render_dial_pill_cell(cap, val, norm, bipolar=bip), (pad + i * (cw + gap), pad))
    return canvas


def render_variants_preview():
    """The unipolar and the bipolar dial cell side by side, then the switch on and off under each other, everything centred vertically."""
    cells = (
        render_dial_pill_cell("MIX", "35 %", 0.35, bipolar=False),
        render_dial_pill_cell("LEVEL", "+2.4 dB", 0.65, bipolar=True),
    )
    switches = (render_toggle_pill_cell("FORCE ON", True), render_toggle_pill_cell("MONO IN", False))
    cw, ch = cell_size()
    gap, pad = _size("fx_dial_pill.preview_gap") * 2, _size("fx_dial_pill.preview_gap") * 2
    canvas = Image.new("RGBA", (pad * 2 + (len(cells) + 1) * cw + len(cells) * gap, ch + pad * 2), _rgba("surface.panel"))
    for i, cell in enumerate(cells):
        canvas.alpha_composite(cell, (pad + i * (cw + gap), pad))
    stack = sum(switch.height for switch in switches)
    y = pad + (ch - stack) // 2
    for switch in switches:
        canvas.alpha_composite(switch, (pad + len(cells) * (cw + gap) + (cw - switch.width) // 2, y))
        y += switch.height
    return canvas


def render_sample(sample):
    kind = sample["kind"]
    if kind == "reverb_row":
        return render_reverb_row_preview()
    if kind == "variants":
        return render_variants_preview()
    raise ValueError(f"unknown fx_dial_pill sample kind: {kind!r}")


def fx_dial_pill_samples(entry):
    if not isinstance(entry, dict) or set(entry) != {"samples"} or not entry["samples"]:
        raise ValueError("fx_dial_pill entry needs a nonempty samples list")
    for item in entry["samples"]:
        if set(item) != SAMPLE_KEYS or item["kind"] not in ("reverb_row", "variants"):
            raise ValueError(f"fx_dial_pill sample invalid: {item!r}")
    return entry["samples"]


def catalog_sections(entry):
    samples = fx_dial_pill_samples(entry)
    return [{"heading": "Dial with value capsule and switch", "images": [
        {"presentation": "sample", "file": s["file"], "alt": s["alt"], "caption": s["caption"]}
        for s in samples]}]


def write_catalog_images(directory=IMG_DIR):
    out = Path(directory)
    for stale in out.glob("*.png"):
        stale.unlink()
    out.mkdir(parents=True, exist_ok=True)
    entry = json.loads((COMPONENT_DIR / "catalog.json").read_text(encoding="utf-8"))["fx_dial_pill"]
    for sample in fx_dial_pill_samples(entry):
        render_sample(sample).save(out / sample["file"])


__all__ = [
    "COMPONENT_DIR",
    "IMG_DIR",
    "SAMPLE_KEYS",
    "build_dial_pill_definition",
    "build_toggle_pill_definition",
    "build_panel_controls_definition",
    "build_skin_definitions",
    "render_dial_pill_cell",
    "render_toggle_pill_cell",
    "render_reverb_row_preview",
    "render_variants_preview",
    "render_sample",
    "fx_dial_pill_samples",
    "catalog_sections",
    "write_catalog_images",
]


if __name__ == "__main__":
    write_catalog_images()

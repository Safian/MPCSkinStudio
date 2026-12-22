# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native SoloMutePair multi-state faces: the S / M / FX FilmStrips the skin's mixer definitions use. The C++ mixer_routing.h owns presentation state.

The compound component definitions that once wrapped these faces had no caller in the skin and were removed.
Owner feedback the faces follow (Akai MPC Key 61 and XL):
- Width 115 px supports two 56x56 px touch targets with 3 px spacing:
  Solo (S): x=0, y=0, w=56, h=56
  Mute (M): x=59, y=0, w=56, h=56
- Multi-state modeling:
  1. NEUTRAL: normal unselected/inactive state (dark surface, subtle border, white/light text)
  2. EXPLICIT_SOLO: channel solo selected (accent cyan/bright active state, bold 'S')
  3. EXPLICIT_MUTE: channel mute selected (accent red active state, bold 'M')
  4. IMPLICIT_SOLO_MUTE: channel muted by another channel's solo (muted outline and text,
     distinct from user mute, does NOT mutate DSP mute parameter or preset state)
  5. DISABLED: generator source OFF (dim greyed out control; filter and FX bypass are not source OFF)
  6. PRESSED: transient touch feedback
- Master Variant:
  No misleading dead 'S' button; composed of honest MAIN FX Enable button (56x56 px)
  and Master Mute (56x56 px).
- Gating and State Integrity:
  Component renders the frame indices derived by the C++ mixer routing contract.
  Does NOT hold authoritative state or compute routing graphs internally.
"""

from pathlib import Path
from typing import Any, Optional, Tuple

try:
    from PIL import Image
except ImportError:
    Image = None

from components.native.button.button import TRANSPARENT_HIT as ASSET_HIT, action_art, write_transparent_hit
from components.native.selector.selector import save_png_filter0
from components.style import (
    color as _style_color,
    dim_artwork,
    size as _style_size,
)

# Semantic appearance names. render_filmstrip_sheet maps them to the mixer_visual frame ABI.
STATE_NEUTRAL = "neutral"
STATE_SOLO = "solo"
STATE_MUTE = "mute"
STATE_IMPLICIT_SOLO_MUTE = "implicit_solo_mute"
STATE_DISABLED = "disabled"
STATE_PRESSED = "pressed"


# Multi-state FilmStrip asset filenames + transparent 56x56 touch hitbox
ASSET_SOLO_STATES = "solo_mute_s_states.png"
ASSET_MUTE_STATES = "solo_mute_m_states.png"
ASSET_FX_STATES = "solo_mute_fx_states.png"

ALL_ASSETS = (
    ASSET_SOLO_STATES,
    ASSET_MUTE_STATES,
    ASSET_FX_STATES,
    ASSET_HIT,
)


# Per state: (look, text colour token, keyline accent token or None) of the Button recipe (`button.action_art`).
_FACE_LOOKS = {
    STATE_NEUTRAL: ("shaded", "text.icon", None),
    STATE_SOLO: ("shaded", "accent.cyan", "accent.cyan"),
    STATE_MUTE: ("shaded", "accent.red", "accent.red"),
    STATE_IMPLICIT_SOLO_MUTE: ("shaded", "text.muted", "text.muted"),
    STATE_PRESSED: ("active", "radio.active.text", None),
    "fx_on": ("shaded", "dial.value", "dial.value"),
}


def render_button_face(
    text: str,
    state: str,
    width: Optional[int] = None,
    height: Optional[int] = None,
) -> Any:
    """One button face of the multi-state strip, drawn by the Button recipe (`button.action_art`): the shaded gradient box
    with the state's keyline and text colour; PRESSED is the accent (`active`) look; DISABLED is `style.dim_artwork` of NEUTRAL."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_button_face")
    w = _style_size("mixer_strip.button.solo_w") if width is None else width
    h = _style_size("mixer_strip.button.solo_h") if height is None else height
    if state == STATE_DISABLED:
        return dim_artwork(render_button_face(text, STATE_NEUTRAL, w, h))
    if state not in _FACE_LOOKS:
        raise ValueError(f"Unknown solo/mute face state: {state!r}")
    look, colour, accent = _FACE_LOOKS[state]
    return action_art(text=text, width=w, height=h, look=look, colour=_style_color(colour), accent=accent)


def render_filmstrip_sheet(text: str, active_state: str) -> Any:
    """Renders a 5-frame vertical FilmStrip sheet matching mixer_visual ABI (0..4)."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_filmstrip_sheet")
    w = _style_size("mixer_strip.button.solo_w")
    h = _style_size("mixer_strip.button.solo_h")
    states = (STATE_NEUTRAL, active_state, STATE_IMPLICIT_SOLO_MUTE, STATE_DISABLED, STATE_PRESSED)
    sheet = Image.new("RGBA", (w, h * len(states)), (0, 0, 0, 0))
    for i, st in enumerate(states):
        sheet.alpha_composite(render_button_face(text, st, width=w, height=h), (0, i * h))
    return sheet


def write_solo_mute_assets(directory: Path) -> None:
    """Generates multi-state FilmStrip sheets and transparent touch hitbox asset; its own files are deleted first."""
    directory = Path(directory)
    for stale in ALL_ASSETS:
        (directory / stale).unlink(missing_ok=True)
    directory.mkdir(parents=True, exist_ok=True)
    save_png_filter0(render_filmstrip_sheet("S", STATE_SOLO), directory / ASSET_SOLO_STATES)
    save_png_filter0(render_filmstrip_sheet("M", STATE_MUTE), directory / ASSET_MUTE_STATES)
    save_png_filter0(render_filmstrip_sheet("FX", "fx_on"), directory / ASSET_FX_STATES)
    write_transparent_hit(directory)


def render_catalog(output_dir: Optional[Path] = None) -> Tuple[Path, ...]:
    """The component's own img/ folder: the three FilmStrip sheets, the touch hitbox and the catalogue hero (the three
    sheets side by side). Every stale PNG of the folder is deleted first."""
    out = Path(output_dir) if output_dir is not None else Path(__file__).resolve().parent / "img"
    for stale in out.glob("*.png"):
        stale.unlink()
    write_solo_mute_assets(out)
    sheets = [Image.open(out / name).convert("RGBA") for name in (ASSET_SOLO_STATES, ASSET_MUTE_STATES, ASSET_FX_STATES)]
    gap = _style_size("mixer_strip.design.cell_gap")
    hero = Image.new("RGBA", (sum(sheet.width for sheet in sheets) + gap * (len(sheets) - 1), sheets[0].height))
    x = 0
    for sheet in sheets:
        hero.alpha_composite(sheet, (x, 0))
        x += sheet.width + gap
    target = out / "catalog-solo-mute.png"
    save_png_filter0(hero, target)
    return tuple(out / name for name in ALL_ASSETS) + (target,)



__all__ = [
    "STATE_NEUTRAL",
    "STATE_SOLO",
    "STATE_MUTE",
    "STATE_IMPLICIT_SOLO_MUTE",
    "STATE_DISABLED",
    "STATE_PRESSED",
    "ASSET_SOLO_STATES",
    "ASSET_MUTE_STATES",
    "ASSET_FX_STATES",
    "ASSET_HIT",
    "ALL_ASSETS",
    "render_button_face",
    "render_filmstrip_sheet",
    "write_solo_mute_assets",
    "render_catalog",
]

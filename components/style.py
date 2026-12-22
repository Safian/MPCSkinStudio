# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared native-family design data; bundle this module and its two JSON files together."""
from functools import lru_cache
import json
from pathlib import Path
import re

DIRECTORY = Path(__file__).resolve().parent


_color_variant = None


def set_color_variant(name):
    """Choose a package palette before importing any native builders; None is the reference."""
    global _color_variant
    _color_variant = name
    _data.cache_clear()


@lru_cache(maxsize=2)
def _data(filename):
    path = DIRECTORY / filename
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ValueError(f"Cannot load native style data {path}: {error}") from error
    if not isinstance(data, dict) or type(data.get("version")) is not int or data["version"] != 1:
        raise ValueError(f"Expected native style data version 1 in {path}")
    if filename == "colors.json" and _color_variant is not None:
        def resolve(name, seen):
            if name in seen:
                raise ValueError("Cyclic palette inheritance")
            overrides = dict(data["variants"][name])
            parent = overrides.pop("extends", None)
            if not overrides.keys() <= data["colors"].keys():
                raise ValueError("Unknown variant color token")
            return {**(resolve(parent, seen | {name}) if parent else {}), **overrides}
        data["colors"].update(resolve(_color_variant, set()))
    return data


def color_variant():
    return _color_variant


def neon_hardware():
    """The shaped encoder and control-face recipes shared by instrument themes."""
    return color_variant() in ("neon", "neon-light", "ebony", "porcelain")


def light_hardware():
    return color_variant() in ("neon-light", "porcelain")


def color_document():
    """The fully resolved palette shipped in a package."""
    return {key: value for key, value in _data("colors.json").items() if key != "variants"}


def _token(filename, group, name):
    try:
        return _data(filename)[group][name]
    except KeyError as error:
        raise ValueError(f"Missing native style token {name!r} in {DIRECTORY / filename} ({group})") from error


def color(name):
    value = _token("colors.json", "colors", name)
    if not isinstance(value, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
        raise ValueError(f"Native color {name!r} must be #RRGGBB in colors.json")
    return value.lower()


def control_look():
    """The look of the skin's controls (buttons, dropdowns, segmented faces): 'shaded'."""
    return "shaded"


def rgb(name):
    value = color(name)
    return tuple(int(value[index:index + 2], 16) for index in (1, 3, 5))


def rgba(name, alpha=None):
    return rgb(name) + (opacity("opaque") if alpha is None else alpha,)


def argb(name, alpha=None):
    alpha = opacity("opaque") if alpha is None else alpha
    return f"{alpha:02x}" + color(name)[1:]


def size(name):
    def resolve(value, seen):
        if isinstance(value, dict) and set(value) == {"ref"}:
            target = value["ref"]
            if target in seen:
                raise ValueError(f"Cyclic native size token reference: {target}")
            return resolve(_token("sizes.json", "sizes", target), seen | {target})
        if isinstance(value, list):
            return [resolve(item, seen) for item in value]
        if isinstance(value, dict):
            return {key: resolve(item, seen) for key, item in value.items()}
        return value
    return resolve(_token("sizes.json", "sizes", name), {name})


def host_font_height(em):
    """The TUI Font height that makes the MPC host draw glyphs of `em` px (the inverse of native_font_em), one decimal."""
    return round(float(em) * size("font.host.height.per.em"), 1)


def native_font_em(height):
    """The em size in px the MPC host draws for a TUI font `height`.

    The host is JUCE: a Font height is ascent + descent (Titillium Web: 1133 + 388 per 1000
    em = font.host.height.per.em), so a TUI height of 15 draws 9.9 px em glyphs. The GPU
    overlay and Pillow take the size as the em. Previews of native labels use this to show
    the device size; measured on the Key 61.
    """
    return float(height) / size("font.host.height.per.em")


def opacity(name):
    return _token("colors.json", "opacity", name)


def rect(name):
    return " ".join(map(str, size(name)))


def native_color(name):
    return _token("colors.json", "native", name)


def focus_ring_data():
    return {
        "version": 1,
        "backgroundColour": argb("text.white", opacity("focus")),
        "outlineColour": argb("focus.cyan"),
        "backgroundInset": size("focus.ring.inset"),
        "outlineThickness": size("focus.ring.stroke"),
    }


# ---- The list container: ONE token, `list.container` of components/sizes.json ("panel" | "popup"), chooses what every list opener and every list definition is built for ----
LIST_CONTAINERS = ("panel", "popup")
_container_override = None


def set_list_container(name):
    """Overrides the token `list.container` for this process (a package build, scripts/sync-skin-from-components.py --list-container); None takes the token again."""
    global _container_override
    if name is not None and name not in LIST_CONTAINERS:
        raise ValueError(f"list container must be one of {LIST_CONTAINERS}, not {name!r}")
    _container_override = name


def list_container():
    """The list container the skin is generated for: 'panel' (the in-page panel `nativeListPanel`) or 'popup' (the host popup `nativeListOverlay`)."""
    name = _container_override or size("list.container")
    if name not in LIST_CONTAINERS:
        raise ValueError(f"token list.container must be one of {LIST_CONTAINERS}, not {name!r}")
    return name


# ---- The action lists of the skin cells: one function per cell kind; a builder never writes an action record itself ----
LIST_POPUP = "nativeListOverlay"         # the one popup of every list (container popup)
NUMBER_POPUP = "fx editor number menu"   # the number menu of every number cell
NUMBER_POPUP_BIPOLAR = "fx editor number menu bipolar"   # the same for a signed value: the KnobOverlay draws its arc from the centre
CELL_TRIGGERS = ("Mouse Down", "Enter Pressed")   # a tap and the hardware Enter key


def _actions(handler, triggers, handle, data=""):
    return [{"version": 1, "onAction": trigger, "handler": handler, "handleName": handle, "additionalData": data} for trigger in triggers]


def toggle_actions(*, touch=False, handle="Data"):
    """A toggle cell: Enter Pressed toggles the switch; its Button takes the tap. `touch`: the cell has no Button, so the tap toggles too."""
    return _actions("Toggle Switch", CELL_TRIGGERS if touch else CELL_TRIGGERS[1:], handle)


def list_open_actions(*, handle="Data", toggle=False, button=None):
    """A list opener (the cell's actions). `toggle`: the cell has no `ListOpen` Button, a tap or Enter Pressed toggles `handle` (the plugin fills the rows on that write; without it the list opens empty).
    `button`: the handle of the cell's own transparent Button (it takes the tap and writes that handle).
    Container panel: nothing is shown by the cell; the plugin opens the list panel of the page (components/native/choice_list); Enter Pressed toggles the `button` handle (a Button has no Enter of its own).
    Container popup: a tap or Enter Pressed shows the host popup `nativeListOverlay` on `handle`."""
    if list_container() == "popup":
        return (toggle_actions(touch=True, handle=handle) if toggle else []) + _actions("Show Overlay", CELL_TRIGGERS, handle, LIST_POPUP)
    if toggle:
        return toggle_actions(touch=True, handle=handle)
    return toggle_actions(handle=button) if button else []


def number_actions(*, handle="Data", popup=NUMBER_POPUP, double_tap=False):
    """A number cell: a tap or Enter Pressed shows the number menu of `handle`. `double_tap`: a double tap (the cell's single tap belongs to its dial) instead of a tap."""
    return _actions("Show Overlay", ("Double Click", "Enter Pressed") if double_tap else CELL_TRIGGERS, handle, popup)


def focus_lost_actions():
    """The popup's own action: losing the focus closes it (the list overlay's MenuOverlay; container popup)."""
    return _actions("Focus Lost", ("Focus Lost",), "Focus Lost")


def action_button_actions(*, touch=False, handle="Data"):
    """An action button: its Button writes the handle, the cell has no action of its own. `touch`: the cell is the tap target (no Button): a tap or Enter Pressed
    toggles `handle`."""
    return _actions("Toggle Switch", CELL_TRIGGERS, handle) if touch else []


def _dim_artwork(image):
    from PIL import ImageOps
    grey = ImageOps.colorize(image.convert("L"), color("inactive.preview.dark"), color("inactive.preview.light"))
    grey.putalpha(image.convert("RGBA").getchannel("A"))
    return grey


def dim_artwork(image):
    """The disabled look of a rendered control face."""
    return _dim_artwork(image)


def veil_artwork(image):
    """The off look of a face placed on the Osc page: the page ground (`surface.canvas`) laid over its colour at `opacity.veil`, the picture's own alpha kept
    (the same veil as `osc_off_veil.png`, the dimmed TRACK button and number box). A colour (r, g, b[, a]) gets the same treatment."""
    from PIL import Image
    ground, alpha = rgb("surface.canvas"), opacity("veil") / 255
    if isinstance(image, tuple):
        return tuple(round(v * (1 - alpha) + g * alpha) for v, g in zip(image[:3], ground)) + tuple(image[3:])
    image = image.convert("RGBA")
    bands = [band.point([round(v * (1 - alpha) + g * alpha) for v in range(256)]) for band, g in zip(image.split()[:3], ground)]
    return Image.merge("RGBA", (*bands, image.getchannel("A")))


def theme_colors(name):
    """Resolve a named C++ graph theme from the shared color token family."""
    result = {}
    for key, value in _token("colors.json", "themes", name).items():
        result[key] = [color(token) for token in value] if isinstance(value, list) else color(value)
    return result


def inactive_text_style(text_style, colour):
    """The text style of a Label in an inactive / disabled state: the given colour and the Regular style (the active state is Bold). Returns `text_style`."""
    text_style["colour"] = colour
    text_style.setdefault("font", {})["style"] = size("font.style.regular")
    return text_style


def shared_font_path(weight="bold"):
    """Path to the shared Titillium Web font file of `weight` ("bold": an active or plain label, "regular": an inactive one) in the repo."""
    return DIRECTORY.parent / "shell-mpc" / "overlay" / "fonts" / size(f"font.file.{weight}")

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""LABEL: the read-only text styles of the UI, one picture per variant (catalogue only, no screen uses this module).

Every variant is a font token (`font.*`, or `token:key` for a field of a dict token), a colour token (`text.*`) and an
optional case, drawn with the shared Titillium Web Bold exactly as the native Label components write them. Font
tokens are TUI heights (the host draws em = height / font.host.height.per.em); `font.page_title` is an em (the overlay's
page-title size), so a variant states its `unit`. Docs: docs/ui-components/label.md.
"""
import math
from pathlib import Path

from components.native.level.level import DIAL_TEXT_LAYOUTS, render_dial_labelled
from components.style import color as _style_color, native_font_em, size as _style_size

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    Image = ImageDraw = ImageFont = None

UNITS = ("tui", "em")
CASES = ("Original", "Upper Case")
VARIANT_KEYS = {"id", "label", "text", "font", "unit", "colour", "case", "file", "alt"}
DIAL_SIZE_KEYS = {"id", "label", "token"}
DIAL_EXAMPLE_KEYS = {"id", "layout", "state", "file", "alt", "caption"}
DIAL_EXAMPLE_STATES = ("enabled", "disabled")
DIAL_EXAMPLE_TEXT = ("PAN", "L 100")  # the Pan example texts: title, value
DIAL_LAYOUT_STATE = 0.5


def font_value(spec):
    """The number behind a font spec: a scalar size token, or `token:key` for a field of a dict token."""
    token, _, key = spec.partition(":")
    value = _style_size(token)
    if key:
        value = value[key]
    if type(value) not in (int, float):
        raise ValueError(f"font spec is not a number: {spec!r}")
    return value


def _font(em):
    from components.style import shared_font_path
    path = shared_font_path()
    if not path.is_file():
        raise FileNotFoundError(f"Font file not found: {path}")
    return ImageFont.truetype(str(path), max(1, round(em)))


def render_label(text, font, colour, *, unit="tui", case="Original"):
    """The text on a transparent picture of exactly its width (ink box) and line height (ascent + descent)."""
    if Image is None:
        raise RuntimeError("Pillow is required to render labels")
    if unit not in UNITS or case not in CASES:
        raise ValueError(f"label unit must be one of {UNITS} and case one of {CASES}")
    size = font_value(font) if isinstance(font, str) else font
    pen_font = _font(size if unit == "em" else native_font_em(size))
    text = text.upper() if case == "Upper Case" else text
    ascent, descent = pen_font.getmetrics()
    left, _, right, _ = ImageDraw.Draw(Image.new("RGBA", (1, 1))).textbbox((0, 0), text, font=pen_font, anchor="ls")
    image = Image.new("RGBA", (max(1, math.ceil(right - left)), ascent + descent))
    ImageDraw.Draw(image).text((-left, ascent), text, font=pen_font, fill=_style_color(colour), anchor="ls")
    return image


def label_variants(entry):
    """The variants of a catalogue "label" entry, validated; each gains `size` (the resolved font number)."""
    if not isinstance(entry, dict) or not {"variants"} <= set(entry) <= {"variants", "dial_sizes", "dial_examples"} or not entry["variants"]:
        raise ValueError("label entry needs variants and may add dial_sizes and dial_examples")
    result = []
    for variant in entry["variants"]:
        if set(variant) != VARIANT_KEYS or variant["unit"] not in UNITS or variant["case"] not in CASES:
            raise ValueError(f"label variant needs exactly {sorted(VARIANT_KEYS)}, unit in {UNITS}, case in {CASES}")
        result.append(dict(variant, size=font_value(variant["font"])))
    if len({v["id"] for v in result}) != len(result):
        raise ValueError("label variant ids must be unique")
    return result


def dial_sizes(entry):
    """The dial-size series of a catalogue "label" entry: the caption and value sizes (TUI heights) next to each dial.

    A token is {diameter, caption, value, proposal}; `proposal` marks sizes that are a design proposal, not in use yet.
    """
    result = []
    for item in entry.get("dial_sizes", []):
        if set(item) != DIAL_SIZE_KEYS:
            raise ValueError(f"label dial size needs exactly {sorted(DIAL_SIZE_KEYS)}")
        token = _style_size(item["token"])
        if set(token) != {"diameter", "caption", "value", "proposal"} or not isinstance(token["proposal"], bool):
            raise ValueError(f"dial size token needs diameter, caption, value, proposal: {item['token']}")
        result.append(dict(item, **token))
    return result


def dial_examples(entry):
    """The labelled-dial examples of a catalogue "label" entry: [{id, layout, state, file, alt, caption}], validated."""
    result = []
    for item in entry.get("dial_examples", []):
        if set(item) != DIAL_EXAMPLE_KEYS or item["layout"] not in DIAL_TEXT_LAYOUTS or item["state"] not in DIAL_EXAMPLE_STATES:
            raise ValueError(f"label dial example needs exactly {sorted(DIAL_EXAMPLE_KEYS)}, layout in "
                             f"{DIAL_TEXT_LAYOUTS}, state in {DIAL_EXAMPLE_STATES}")
        result.append(dict(item))
    if len({i["id"] for i in result}) != len(result):
        raise ValueError("label dial example ids must be unique")
    return result


def render_dial_example(example, diameter=None):
    """One example: the text-free dial (mid state, `diameter` px) with the Pan title and value in the layout and state."""
    diameter = _style_size("height.medium") if diameter is None else diameter
    return render_dial_labelled(diameter, DIAL_LAYOUT_STATE, *DIAL_EXAMPLE_TEXT, example["layout"],
                                gap=_style_size("gap.column"), disabled=example["state"] == "disabled")


def catalog_sections(entry):
    """The catalogue sections of a "label" entry: the variants, then the sizes next to a dial."""
    sections = [{"images": [
        {"presentation": "sample", "file": v["file"], "alt": v["alt"],
         "caption": f"{v['label']} · {v['font']} = {v['size']} ({v['unit'].upper()}) · {v['colour']}"
                    + (" · upper case" if v["case"] == "Upper Case" else "")}
        for v in label_variants(entry)]}]
    sizes = dial_sizes(entry)
    if sizes:
        sections.append({"heading": "Label and value size beside the dial (marked: proposal)", "table": {
            "head": ["Dial (px)", "Token", "Label (TUI)", "Value (TUI)", "State"],
            "rows": [[str(s["diameter"]), s["token"], str(s["caption"]), str(s["value"]),
                      "PROPOSAL" if s["proposal"] else "in use today"] for s in sizes]}})
    examples = dial_examples(entry)
    if examples:
        sections.append({"heading": f"{_style_size('height.medium')} px dial: three layouts, enabled and disabled", "images": [
            {"presentation": "sample", "file": e["file"], "alt": e["alt"], "caption": e["caption"]} for e in examples]})
    return sections


def render_catalog(output_dir=None):
    import json
    directory = Path(__file__).resolve().parent
    out = Path(output_dir) if output_dir is not None else directory / "img"
    for stale in out.glob("*.png"):
        stale.unlink()
    out.mkdir(parents=True, exist_ok=True)
    entry = json.loads((directory / "catalog.json").read_text(encoding="utf-8"))["label"]
    written = []
    for v in label_variants(entry):
        target = out / v["file"]
        render_label(v["text"], v["font"], v["colour"], unit=v["unit"], case=v["case"]).save(target)
        written.append(target)
    for ex in dial_examples(entry):
        target = out / ex["file"]
        render_dial_example(ex).save(target)
        written.append(target)
    return tuple(written)


__all__ = [
    "UNITS",
    "CASES",
    "VARIANT_KEYS",
    "DIAL_SIZE_KEYS",
    "DIAL_EXAMPLE_KEYS",
    "DIAL_EXAMPLE_STATES",
    "DIAL_EXAMPLE_TEXT",
    "DIAL_LAYOUT_STATE",
    "font_value",
    "render_label",
    "label_variants",
    "dial_sizes",
    "dial_examples",
    "render_dial_example",
    "catalog_sections",
    "render_catalog",
]


if __name__ == "__main__":
    render_catalog()

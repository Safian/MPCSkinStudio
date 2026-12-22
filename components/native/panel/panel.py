# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Shared native PANEL: a titled card that groups the controls of one block.

The card is drawn by the host from flat colours only (no image asset, no texture
memory): the fill is `surface.panel`, the 1 px keyline `panel.border`, the title a
native Text label in `text.caption`. The panel takes no touch and no focus; the
controls of the block are siblings placed above it (the panel is listed first).
"""

from pathlib import Path

from components.style import (
    argb as _style_argb,
    host_font_height as _host_font_height,
    size as _style_size,
)

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    Image = ImageDraw = ImageFont = None

LINE_KIND = "nativePanelKeyline"
FILL_KIND = "nativePanelFill"


def _fill(colour):
    background = {"version": 1, "colour": colour, "image": ""}
    return {"version": 1, "focussed": dict(background), "unfocussed": dict(background)}


def _child(name, kind, rect, data=None):
    return {
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": kind,
                          "data": data if data is not None else {"version": 1, "handleName": "Data"}},
        "handle remapping": {"version": 1, "map": []},
        "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Show",
                   "whenVisible": "Always", "boundsType": "Absolute", "bounds": "%d %d %d %d" % tuple(rect)},
    }


def flat_definition(colour):
    """A passive one-colour rectangle (no picture, no touch, no focus); `colour` is an ARGB string."""
    return {"version": 2, "actions": [], "backgroundData": _fill(colour),
            "ignoreMousePresses": True, "disableCoarseDataWheel": True, "componentsData": []}


def keyline_definition():
    """The one-colour line the four edges of every panel share."""
    return flat_definition(_style_argb("panel.border"))


def fill_definition():
    """The ground rectangle (`surface.panel`) inset by panel.keyline on top of the keyline rectangle."""
    return flat_definition(_style_argb("surface.panel"))


def picture_frame_definition(image):
    """A passive frame that is one picture (`image` of the skin, over a transparent ground; no touch)."""
    background = {"version": 1, "colour": "00000000", "image": image}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(background), "unfocussed": dict(background)},
            "ignoreMousePresses": True, "disableCoarseDataWheel": True, "componentsData": []}


def flat_shapes(skins_dir, file):
    """The flat rectangles of `panel.skin_flat_shapes` (components/sizes.json: key -> file, variant) that live in skin/`file`: {definition key: definition}. The variant names the colour
    token (`panel.skin_flat_variants`)."""
    variants = _style_size("panel.skin_flat_variants")
    return {key: flat_definition(_style_argb(variants[row["variant"]])) for key, row in _style_size("panel.skin_flat_shapes").items() if row["file"] == file}


def picture_frames(skins_dir, file):
    """The picture frames of `panel.skin_picture_frames` (key -> file, strip) that live in skin/`file`: {definition key: definition}. The picture of a mixer strip frame is
    `mixer_strip_<strip>_bg.png` (drawn by `fader.render_strip_ground`, written with the LEVEL faders: `fader.level_faders`)."""
    return {key: picture_frame_definition(f"mixer_strip_{row['strip']}_bg.png") for key, row in _style_size("panel.skin_picture_frames").items() if row["file"] == file}


def build_skin_definitions(skins_dir):
    """The definitions the skin carries: the two flat shapes of `inset_panel_parts` / `framed_definition` (no picture)."""
    return {LINE_KIND: keyline_definition(), FILL_KIND: fill_definition()}


def title_rect(size):
    """The title strip of a panel of `size` (panel coordinates)."""
    geometry = _style_size("panel.title")
    width, _ = size
    return (geometry["x"], geometry["y"], max(0, width - 2 * geometry["x"]), geometry["height"])


def panel_definition(size, title=None, *, subtitle=None, keyline=LINE_KIND, rule=False):
    """A flat card of `size` with a keyline and an optional static title (and right-aligned subtitle); `rule`: a keyline under the title strip, across the card inside its side margins."""
    from components.native.name_value.name_value import _label_component

    width, height = size
    if width < 8 or height < 8:
        raise ValueError("A panel needs at least 8 x 8 px")
    line = _style_size("panel.keyline")
    children = [
        _child("top", keyline, (0, 0, width, line)),
        _child("bottom", keyline, (0, height - line, width, line)),
        _child("left", keyline, (0, 0, line, height)),
        _child("right", keyline, (width - line, 0, line, height)),
    ]
    if rule:
        strip = title_rect(size)
        children.append(_child("rule", keyline, (strip[0], strip[1] + strip[3], strip[2], line)))
    font = _host_font_height(_style_size("osc.font_em")["panel_title"]) if rule else _style_size("panel.title")["font"]   # a ruled card is a page panel: the title of the oscillator panels
    for name, text, justification in (("title", title, "left verticallyCentred"),
                                      ("subtitle", subtitle, "right verticallyCentred")):
        if not text:
            continue
        label = _label_component(name, "Text", "Data", title_rect(size), font,
                                 _style_argb("text.caption"), justification)
        label["componentData"]["data"]["text"] = text
        children.append(label)
    return {"version": 2, "actions": [], "backgroundData": _fill(_style_argb("surface.panel")),
            "ignoreMousePresses": True, "disableCoarseDataWheel": True, "componentsData": children}


def panel_definitions(panels, *, keyline=LINE_KIND):
    """{kind: definition} for [(kind, size, title, subtitle)], plus the keyline they share (one per page:
    a skin registers each definition name once)."""
    definitions = {keyline: keyline_definition()}
    for kind, size, title, subtitle in panels:
        definitions[kind] = panel_definition(size, title, subtitle=subtitle, keyline=keyline)
    return definitions


def group_card_definition(size, title):
    """The header of a control group over a block of `size`: the group caption and, under it, a keyline that ends at the right edge of the block's controls
    (`panel.group_card`: the controls stand `inset` px inside the block, the caption `caption_inset` px inside the first control). No fill and no frame: a group is marked by its header alone."""
    from components.native.name_value.name_value import _label_component
    from components.style import host_font_height

    width, _ = size
    geometry = _style_size("panel.group_card")
    x = geometry["inset"] + geometry["caption_inset"]
    right = width - geometry["inset"]
    caption = _label_component("title", "Text", "Data", (x, 0, right - x, _style_size("panel.group_caption.height")),
                               host_font_height(_style_size("panel.group_caption.font")), _style_argb("text.muted"), "left verticallyCentred")
    caption["componentData"]["data"]["text"] = title
    return {"version": 2, "actions": [], "backgroundData": _fill("0"), "ignoreMousePresses": True, "disableCoarseDataWheel": True,
            "componentsData": [caption, _child("rule", LINE_KIND, (x, geometry["rule_y"], right - x, _style_size("panel.keyline")))]}


def block_cards(skins_dir, file):
    """The block cards (`masterNativeBlock_*`, `voiceNativeBlock_*`, `drawNativeBlock_*`) of `panel.skin_block_cards` (components/sizes.json) that live in skin/`file`:
    {definition key: definition}; one row = size and the title (none: a plain card); `group`: the header of a control group (`group_card_definition`) in place of the card; the four edges use the keyline kind `nativePanelKeyline` (`defs_common.json`)."""
    definitions = {}
    for key, row in _style_size("panel.skin_block_cards").items():
        if row["file"] != file:
            continue
        if row.get("group"):
            definitions[key] = group_card_definition(row["size"], row["title"])
            continue
        if row.get("framed"):
            definition = framed_definition(row["size"], title=row.get("title"))
            definition["ignoreMousePresses"] = True
        else:
            definition = panel_definition(row["size"], row.get("title"), rule=bool(row.get("ruled")))
        definitions[key] = definition
    return definitions


def page_title_definition(title):
    """The title of a page that has no control in its header: one static label on `panel.page_title.rect`, the page title text size (`font.page_title`), `text.value`."""
    from components.native.name_value.name_value import _label_component
    from components.style import host_font_height
    label = _label_component("Title", "Text", "Data", _style_size("panel.page_title")["rect"], host_font_height(_style_size("font.page_title")), _style_argb("text.value"),
                             "left verticallyCentred")
    label["componentData"]["data"]["text"] = title
    label["handle remapping"]["map"] = [{"key": "Data", "value": "HdrTitle"}]   # the alias every page header binds: a label needs a valid model
    clear = {"version": 1, "colour": "0", "image": ""}
    return {"version": 2, "actions": [], "backgroundData": {"version": 1, "focussed": dict(clear), "unfocussed": dict(clear)},
            "ignoreMousePresses": True, "disableCoarseDataWheel": False, "componentsData": [label]}


def page_titles(skins_dir, file):
    """The page titles of `panel.skin_page_titles` (key -> file, title) that live in skin/`file`: {definition key: definition}."""
    return {key: page_title_definition(row["title"]) for key, row in _style_size("panel.skin_page_titles").items() if row["file"] == file}


def group_header_parts(prefix, index, title, x, right, *, caption_y, rule_y, caption_width, gate, gate_index="IndexedEnabling/1/2"):
    """A group header: a caption label and a keyline rule under it that ends at the right edge of the group's last control."""
    caption = _group_caption(prefix, index, title, x, caption_y, caption_width, gate, gate_index)
    rule = _group_rule(prefix, index, x, right, rule_y, gate, gate_index)
    return [caption, rule]


def _group_caption(prefix, index, title, x, caption_y, caption_width, gate, gate_index="IndexedEnabling/1/2"):
    """A group caption label."""
    from components.style import host_font_height
    font_family = _style_size("font.family")
    font_style = _style_size("font.style.bold")
    font_height = host_font_height(_style_size("panel.group_caption.font"))   # the token is the glyph size in px
    caption_height = _style_size("panel.group_caption.height")
    colour = _style_argb("text.muted")
    return {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": f"{prefix} Caption {index}",
            "type": "Label",
            "data": {
                "version": 1,
                "textStyle": {
                    "version": 1,
                    "font": {"version": 1, "name": font_family, "style": font_style, "height": font_height},
                    "colour": colour,
                    "justification": "left verticallyCentred",
                    "case": "Original"
                },
                "type": "Text",
                "handleName": "Data",
                "text": title
            }
        },
        "handle remapping": {"version": 1, "map": [{"key": "Data", "value": gate}]},
        "bounds": {
            "version": 2,
            "acceptsHWFocus": "No",
            "showWhenDataModelInvalid": "Hide",
            "whenVisible": "Always",
            "boundsType": "Absolute",
            "bounds": f"{x} {caption_y} {caption_width} {caption_height}",
            "additionalInvalidatingHandles": [f"{gate_index}/{gate}"]
        }
    }


def _group_rule(prefix, index, x, right, rule_y, gate, gate_index="IndexedEnabling/1/2"):
    """A keyline rule under the group caption."""
    return {
        "version": 2,
        "componentData": {
            "version": 1,
            "name": f"{prefix} Rule {index}",
            "type": LINE_KIND,
            "data": {"version": 1, "handleName": "Data"}
        },
        "handle remapping": {"version": 1, "map": []},
        "bounds": {
            "version": 2,
            "acceptsHWFocus": "No",
            "showWhenDataModelInvalid": "Hide",
            "whenVisible": "Always",
            "boundsType": "Absolute",
            "bounds": f"{x} {rule_y} {right - x} 1",
            "additionalInvalidatingHandles": [f"{gate_index}/{gate}"]
        }
    }


def group_pages(skins_dir, file):
    """The grouped control pages of `panel.skin_group_pages` (key -> file, prefix, gate, caption_y, rule_y, groups) that live in skin/`file`: {definition key: definition}."""
    from components.native.host_params import host_params
    table = _style_size("panel.skin_group_pages")
    result = {}
    for key, row in table.items():
        if row["file"] != file:
            continue
        prefix = row["prefix"]
        gate_expr = row["gate"]
        caption_y = row["caption_y"]
        rule_y = row["rule_y"]
        groups = row["groups"]
        gate_index = "IndexedEnabling/%d/%d" % tuple(row.get("gate_index", (1, 2)))   # the value of the gate handle that shows the page, of how many
        # Collect all handles for one resolve call (resolve expects {expression} format)
        handles = [f"{{{gate_expr}}}"]
        for group in groups:
            for member in group["members"]:
                handles.append(f"{{{member['handle']}}}")
        resolved = host_params.resolve(*handles)
        resolved_gate = resolved[0].strip("{}")
        resolved_handles = dict(zip(handles, resolved))
        frame = {
            "version": 2,
            "actions": [],
            "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "0", "image": ""}, "unfocussed": {"version": 1, "colour": "0", "image": ""}},
            "ignoreMousePresses": True,
            "disableCoarseDataWheel": False
        }
        components_data = []
        for group_index, group in enumerate(groups, start=1):
            title = group["title"]
            x = group["x"]
            caption_width = group["caption_width"]
            members = group["members"]
            right = max(m["bounds"][0] + m["bounds"][2] for m in members)
            caption, rule = group_header_parts(prefix, group_index, title, x, right, caption_y=caption_y, rule_y=rule_y, caption_width=caption_width, gate=resolved_gate, gate_index=gate_index)
            components_data.append(caption)
            components_data.append(rule)
            for member in members:
                resolved_handle = resolved_handles[f"{{{member['handle']}}}"]
                handle_remapping = [{"key": "Data", "value": resolved_handle}]
                if "caption" in member:
                    handle_remapping.append({"key": "Caption", "value": f"WithName[{member['caption']}]/{resolved_handle}"})
                member_instance = {
                    "version": 2,
                    "componentData": {
                        "version": 1,
                        "name": f"{prefix} {member['name']}",
                        "type": member["type"],
                        "data": {"version": 1, "handleName": "Data"}
                    },
                    "handle remapping": {"version": 1, "map": handle_remapping},
                    "bounds": {
                        "version": 2,
                        "acceptsHWFocus": "Yes",
                        "showWhenDataModelInvalid": "Hide",
                        "whenVisible": "Always",
                        "boundsType": "Absolute",
                        "bounds": "%d %d %d %d" % tuple(member["bounds"]),
                        "additionalInvalidatingHandles": [f"{gate_index}/{resolved_gate}"]
                    }
                }
                components_data.append(member_instance)
        frame["componentsData"] = components_data
        result[key] = frame
    return result


def panel_entry(name, kind, rect, *, gates=(), model="Parameter 0"):
    """Place a panel on a tab. The Key 61 needs a valid model even for a passive component."""
    entry = _child(name, kind, rect)
    entry["handle remapping"]["map"] = [{"key": "Data", "value": model}]
    if gates:
        entry["bounds"].update(version=2, showWhenDataModelInvalid="Hide", additionalInvalidatingHandles=list(gates))
    return entry


def inset_panel_parts(rect, title=None, *, title_handle=None, title_case="Upper Case", gates=()):
    """A titled panel as TWO shapes and one label (3 nodes, the page-loading rule: fewer nodes): a border-coloured rectangle (`nativePanelKeyline`,
    panel.border) with the ground (`nativePanelFill`, surface.panel) inset by panel.keyline on top of it, then the title at osc.panel (18 px em,
    text.caption). `title` is a static text; `title_handle` binds the title to a handle of the owner (Name / Value type label, e.g. `Title`);
    neither: no label. Both shapes take no touch and no focus; the controls of the panel come after these parts (paint order).
    The host draws only flat rectangles, so the corners are square (a rounded frame needs a picture per size: the lean-artwork rule forbids it)."""
    from components.native.name_value.name_value import _label_component
    from components.style import host_font_height
    x, y, w, h = rect
    line = _style_size("panel.keyline")
    geometry = _style_size("osc.panel")
    parts = [_child("panel border", LINE_KIND, (x, y, w, h)), _child("panel fill", FILL_KIND, (x + line, y + line, w - 2 * line, h - 2 * line))]
    if title or title_handle:
        label_rect = (x + geometry["title_x"], y + geometry["title_y"], w - 2 * geometry["title_x"], geometry["title_height"])
        label = _label_component("title", "Text" if title else "Name", title_handle or "Data", label_rect,
                                 host_font_height(_style_size("osc.font_em")["panel_title"]), _style_argb("text.caption"), "left verticallyCentred")
        if title:
            label["componentData"]["data"]["text"] = title
        else:
            label["componentData"]["data"]["textStyle"]["case"] = title_case
        parts.append(label)
    if gates:
        for part in parts:
            part["bounds"].update(version=2, showWhenDataModelInvalid="Hide", additionalInvalidatingHandles=list(gates))
    return parts


def framed_definition(size, children=(), title=None, *, title_handle=None, title_case="Upper Case"):
    """A panel that IS its definition (the cheapest form: 2 nodes): the definition's own ground is the border colour (panel.border), the first child
    is the ground (`nativePanelFill`, surface.panel) inset by panel.keyline, then the title (static `title`, or bound to `title_handle`), then `children`
    (the controls of the block, in paint order). Used for the blocks that carry their controls; the placed instance has the size of the panel."""
    parts = inset_panel_parts((0, 0) + tuple(size), title, title_handle=title_handle, title_case=title_case)
    fill, label = parts[1], parts[2:]
    return {"version": 2, "actions": [], "backgroundData": _fill(_style_argb("panel.border")),
            "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": [fill] + label + list(children)}


def render_panel_preview(size=(360, 160), title="OUTPUT", subtitle=None, output_path=None):
    """Catalog picture: the card as the host draws it (fill, keyline, title)."""
    if Image is None:
        raise RuntimeError("Pillow is required for render_panel_preview")
    from components.style import color, rgb
    width, height = size
    line = _style_size("panel.keyline")
    image = Image.new("RGB", (width, height), color("surface.panel"))
    pen = ImageDraw.Draw(image)
    pen.rectangle((0, 0, width - 1, height - 1), outline=rgb("panel.border"), width=line)
    from components.style import shared_font_path
    font_file = shared_font_path()
    if title:
        if not font_file.is_file():
            raise FileNotFoundError(f"Font file not found: {font_file}")
        x, y, w, h = title_rect(size)
        font = ImageFont.truetype(str(font_file), _style_size("panel.title")["font"])
        pen.text((x, y + h / 2), title, font=font, fill=rgb("text.caption"), anchor="lm")
        if subtitle:
            pen.text((x + w, y + h / 2), subtitle, font=font, fill=rgb("text.caption"), anchor="rm")
    if output_path is not None:
        out = Path(output_path)
        out.parent.mkdir(parents=True, exist_ok=True)
        image.save(out)
    return image


__all__ = ["LINE_KIND", "FILL_KIND", "build_skin_definitions", "fill_definition", "inset_panel_parts", "framed_definition", "keyline_definition", "panel_definition", "panel_definitions", "panel_entry",
           "render_panel_preview", "title_rect", "group_header_parts", "group_pages", "group_card_definition"]


if __name__ == "__main__":
    render_panel_preview(output_path=Path(__file__).resolve().parent / "img" / "catalog-panel.png")

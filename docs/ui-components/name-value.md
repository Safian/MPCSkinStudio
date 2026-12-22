# Native name-value field

A shared native component for the MPC touch screen with hardware Q-Link and Data Wheel control. Source: [`components/native/name_value/name_value.py`](../../components/native/name_value/name_value.py).

![The Sub OCT field, 40 px](../../components/native/name_value/img/catalog-name-value-40.png)

## Height variants

The width is 125 px for every height (the touch area is far above the 56 px minimum). On the left a short parameter name without a box (`SEM`, `CRS`, `OCT`, `FIN`), on the right only the number in a rounded box, no Q-Link number.

| Variant | Size | Number box | Radius | Name font | Number font |
|---|---|---|---|---|---|
| 48 px (base) | 125 x 48 | 68 x 48 | 8 px | 14 pt Bold | 16 pt Bold |
| 40 px (compact) | 125 x 40 | 68 x 40 | 6 px | 12 pt Bold | 14 pt Bold |
| 32 px (minimal) | 125 x 32 | 68 x 32 | 5 px | 11 pt Bold | 12 pt Bold |

- Name: native `Label`, `type: "Name"`, data `handleName: "Caption"`, `Titillium Web Bold`, colour `#8fa2c0`, `left verticallyCentred`.
- Value: native `Label`, `type: "Value"`, data `handleName: "Data"`, `Titillium Web Bold`, colour `#ebeffe`, centred; box fill `#12182d`, border `#1c2651`.
- The root background is transparent (`colour: "0"`), so the name lies on the panel without a frame; the box face is the picture `name_value_box_68x{h}.png` or a skin drawing.
- The text fits at every height: the longest signed decimal value (`-12.50`) leaves at least 13 px horizontal and 11 px vertical margin.

## Touch and hardware

- The whole cell is the touch area (`ignoreMousePresses: False`). `Mouse Down` and `Enter Pressed` open the number overlay (a `KnobOverlay`; the popup of a cell is its `popup` argument, `number_menu` or `popup` row key): `handler: "Show Overlay"`, `handleName: "Data"`, `additionalData: "fx editor number menu"`.
- `disableCoarseDataWheel: False`: the data wheel or an encoder steps the parameter directly. The parameter is bound through `handle remapping` (`{"key": "Data", "value": "Parameter <id>"}`).
- The built-in `Focus` layer (`whenVisible: "WhenFocussed"`) highlights the number box on hardware navigation.

## Variants

- `build_name_value_definition(..., stacked=True, caption_height=24, box_height=56, box_top=None, box_width=132)`: the name stands centred ABOVE the field (on one line with the caption row of a neighbouring dial or labelled selector), the boxed value below it, `box_width` wide, in `font.value.large`. The box is at least 56 px high (touch target).
- `name_value.inline_field_definition(width, skins_dir)`: the Osc page TUNE and UNISON VOICES fields. Its rounded box has a left-aligned name, a vertical divider and a left-aligned value. The full field opens the number menu for TUNE or the shared choice list for UNISON VOICES. The disabled variant retains the same geometry.

![Osc TUNE inline field](../../components/native/name_value/img/catalog-name-value-inline.png)

## Functions and check

- `build_name_value_definition(...)`: the MPC skin definition (48 / 40 / 32 px presets).
- `render_name_value_preview(...)`: the preview picture of the component at the chosen height.
- `create_name_value_entry(...)`: the parameter instance for a tab.
- Check: `scripts/tests/test_native_component_isolation.py` (`name_value`).

```python
from components.native.name_value import name_value as nnv

preview = nnv.render_name_value_preview("SEM", "+7", width=125, height=40)
definition = nnv.build_name_value_definition(name="oscTuneSemi40", rect=(0, 0, 125, 40), skins_dir=skins_dir)
entry = nnv.create_name_value_entry("Osc Semi", "oscTuneSemi40", (100, 200, 125, 40), param=3320)
```

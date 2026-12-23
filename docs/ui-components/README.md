# The native component library of the SynthyBoy MPC plugin

Find the [per-screen bindings](screens/README.md), [native component maintenance rules](../../components/AGENTS.md) and [GPU display architecture](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/mpc-display.md).

## Maintaining the picture catalogue

`docs/usermanual/native-components.md` is kept by hand: no script writes or checks it. Add a row there when a component or its documentation page is added or renamed.

The picture catalogue shows only the native skin components of the standalone MPC host. A C++ overlay control, a hand-redrawn component or a separate HTML/SVG/CSS animation does not belong in it. A picture comes only from the native component definition in use, from its real skin asset, or from the MPC hardware; its origin must be named. The C++ class documentation below is the internal developer reference of the plugin-drawn layer, not an external library.

### Dials (Pan, Level): size variants without text

The Pan and Level reference pictures are built from the `dial` entry of `components/native/<name>/catalog.json`. `level.render_dial_preview` renders each variant at its real size without a caption or value. Derive captions from the shared size token or the image dimensions.

To add a size, add an entry to `dial.variants` with `id`, `label`, `diameter` (a shared size token), `file` and `alt`, then regenerate the reference pictures. The variants share `dial.states` and `dial.state_gap`. The checks in `scripts/tests/test_native_dial_catalog.py` cover new entries automatically.

The same entry gives the state pictures (`dial.state_images`: one picture without text per state, at the normal size) and the text variants (`dial.text`: `caption`, `value`, `state`, `diameter` and `variants`). Layout (`layout`): `right` (caption on the right, the value below it), `bottom` (only the value under the dial), `top` (caption above, value below). A new layout: a new item in `dial.text.variants`, and the layout added to `level.DIAL_TEXT_LAYOUTS` and to `render_dial_labelled`. The caption and the value always use the same text style: `level.DIAL_TEXT_STYLE` (`font.value`, `text.value`), changeable in one place. `render_dial_labelled(..., disabled=True)` gives the disabled variant (inactive dial, dimmed text); it is off by default.

### Order, Label, dropdown variants

The catalogue order comes from `components/native/catalog-order.json`. The [label reference](label.md) describes the text variants. The `dropdown` entry in `components/native/selector/catalog.json` defines the approved dropdown previews.

### Button

See the [button reference](button.md) for sizes and states.

### Selector: Filter chain button and route cell

See the [Selector reference](selector.md) for the Filter chain button and the Osc route cell.

Run `python3 scripts/render-component-images.py` to compare the committed catalogue pictures with the component recipes. Use `--write` to update changed images. The report lists any images without a renderer.

Every approved component describes the reference pictures in its `img/` folder through `components/native/<name>/catalog.json`. Skin Studio reads this metadata for its [component library](https://github.com/Safian/MPCSkinStudio/blob/main/docs/studio/preview.md#catalogue).

The metadata has the fields `version: 1`, `approved: true`, a whole `order`, `title` and `sections`. A section takes an optional `heading` and an `images` list. A picture needs `file` (the path relative to `img/`) and `alt`; `caption` and `presentation` (`sample` or `hero`) are optional. A `sample` is a natural-size sample, a `hero` is an overview picture. `display_size: "size.token.name"` shrinks an oversampled picture to its native size: it names the `[width, height]` pair of the shared size file and keeps the aspect ratio. Rejected comparisons and filmstrips are not listed in the metadata. `scripts/tests/test_native_component_isolation.py` and the component catalogue tests check that the picture files and the metadata are in order.

The [component style rules](../../components/AGENTS.md#style-and-distribution) identify the shared colour and size sources. A size can refer to another as `{"ref": "height.medium"}`. In the metadata, `{size:height.medium}` inserts the size value and `{size_label:height.medium}` the shared size name.

When a component is distributed on its own, pack the shared `components/style.py`, `colors.json` and `sizes.json` next to its module and `img/` folder, in the same `components/native/<name>/` layout as the repository. For composite elements that use other native components, pack the used component modules and their pictures too. The public native component APIs can be reused; do not copy their implementation or the shared style data into the composite element.

### Native Selector and icon button

The native components follow the [inMusic MPC Plugin Builder SDK UI reference](https://github.com/inmusic-software/mpc-plugin-builder-sdk/blob/main/docs/ui-reference.md). The parameters of the SynthyBoy Selector: an optional icon, the title that carries the main value and an optional second caption (name). The down arrow is built in. The one-line face is 48 px high, the two-line face 56 px, and it is centred vertically in the available cell. The face of the Power icon button is 48 px high in the existing 64 x 56 px touch cell; the gallery caption lies outside the cell.

## The plugin-drawn layer: contract and Q groups

- See the [display layer contract](../../shell-mpc/ui/AGENTS.md) for the interface, ownership and Q-Link grouping. Gesture thresholds are in [`core.h`](../../shell-mpc/ui/core.h).

- ActiveText (`components/native/active_text/`) is a plain text label whose colour alone shows the state (`active_text.on`, `active_text.off` in `components/colors.json`), with ONE state input, `Active` (0 or 1), and the label and rectangle as configuration. Fixed labels use state artwork; the retargeted cell uses the same state colour and font tokens with the parameter Name, mutually exclusive StateOff/StateOn gates, and the shared transparent hit Button on Data. `build_titled_active_text_group_definition` builds a passive container with a title and independent ActiveText switches, each with its own handle (`Active0`, `Active1`, ...), at least 56 px each, and raises `ValueError` for overlapping rectangles.

# SELECTOR: filter chain chip and route cell (catalogue)

The Filter chain chip and the Osc header route cell live in the Selector component (`components/native/selector/selector.py`, test: `scripts/tests/test_native_selector_filter.py`, pictures: `components/native/selector/img/`).

## Variants and tokens

- **Chain chip (`filter.chain` in `components/sizes.json`)**: `width` 56, `height` 48, `lamp_y` 1, `lamp_height` 5, `lamp_gap` 4, `face_y` 9 (face 56 x 39 below the lamps), `label_pad` 8 (the "CHAIN" label keeps this margin on both sides), built by `selector.filter_chain_definition`: one static `Regular` face image (`filter_chain_selected.png`) plus the two lamp strips (`filterNativeChain` in `skin/defs_filter.json`). Colours: lamp on `accent.cyan`, lamp off `theme.neon.track`; the face is the dropdown face without a chevron (`theme.neon` panel gradient, keyline) with the text `CHAIN` in `theme.neon.text`.
- **Header route cell (`filter.route` in `components/sizes.json`)**: `width` 150, `height` 40 (`height.intermediate`), `pad_x` 4, `font` 22 em (host height 33.5), used by the Osc header (`filterSelectorRoute_150x40` / `NativeInactive filterSelectorRoute_150x40` / `NativeActive filterSelectorRoute_150x40` in `skin/defs_osc.json`). Built by `selector.filter_route_definition`. It uses the same dropdown face without a chevron (`filter_selector_route_150x40.png`, dimmed `filter_selector_route_150x40_off.png`), a centred `Value` Label bound to `Data` (`"Filter 1"`, `"Filter 1+2"`, `"Effects"`, `"Direct Out"`, `4 0 142 40`), a `Focus` ring, and a proportional `list open` Button (`ListOpen`, `acceptsHWFocus: "Yes"`).

## States

- **Chain chip (`56 x 48`)**: the face reads `CHAIN`; the two lamp segments above it show whether Filter 1 and Filter 2 are on (cyan) or off (dim). Tapping its `list open` Button opens the plugin's own one-tap paged routing list per AGENTS.md.
- **Route cell (`150 x 40`)**: active (`filterSelectorRoute_150x40`) shows the route name in `text.value` and opens the route list on tap (`ListOpen`); inactive (`NativeInactive filterSelectorRoute_150x40`) shows the dimmed face and `inactive.preview.light` text with mouse presses disabled.

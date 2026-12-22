# Component catalogue, palette, preview and Q-Links

## Catalogue

The [native component catalogue](../../docs/ui-components/README.md) supplies approved product metadata and pictures. Kit insertions use reusable instances from the open document; the artwork browser also shows catalogue samples without a reusable instance.

## Palette

Edit/import/export shared roles, compare swatches, reset roles or choose presets. The native source stores colors.json at its root; modular source uses resources/. Preview maps unambiguous reference colour literals while preserving alpha; bitmap artwork is unchanged by palette preview.

**Build generated artwork** uses the component recipes and shared style loader, writes a separate folder containing Plugin Skins/, colors.json and render-report.json, verifies the functional fingerprint, preserves protocol assets and lists hand-kept images. It requires reference artwork rather than arbitrary pre-themed assets. See [package rules](formats.md#package-and-compatibility).

## Preview

Canvas labels and preview controls share the same source of names and values.
An explicit local caption takes precedence. Live readings otherwise supply the
display text. In dummy mode the project can override the imported defaults.
An empty plugin name or display string keeps that field hidden even after a dummy edit or drag. Missing metadata does not imply a
zero-percent value. A static catalogue describes only its recorded state.
Live graph timing uses the plugin range. Offline gestures snap to the project
step or the imported control step. Changing pages clears local switches and
overlays while keeping shared parameter values.

The canvas paints ordered native instances with expanded definitions, repeats and remaps. Offline normalized parameter state drives supported controls (including filmstrips) and IndexedEnabling/RangedEnabling gates on plugin parameters and on UI-local SDK handles (`Local/<range>/<id>`, such as the native keyboard layer, chosen by step in the preview bar; no host state is emulated); unsupported/unset gates remain visible. Live preview also follows the MPC SDK widget rules (`ui-reference.md` sections 6.1 Slider, 6.5 Focus, 6.15 Meter, 6.18 Indicator): an Indicator lights when the bound parameter's step index equals `indicatorId` (`numIndicatorsInGroup` steps); a Meter reveals its peak and RMS images up to the level (`Up`, `Down`, `Left`, `Right`, `UpDown`, `LeftRight`; peak-hold and `invert` are not drawn); a TrackAndThumb slider reveals `revealedImage` up to the value (Normal, Inverted, Bipolar); ColourBar and legacy sliders fill from the minimum end or, when bipolar, from the centre; entries with `whenVisible: WhenFocussed` (Focus rings) appear only with **Show focus rings**; and an **Overlay** selector draws a definition that a `Show Overlay` action opens (for example `nativeListOverlay`) over the page, because the host draws those lists from the skin's own artwork. The desktop and web builds share Flutter preview logic in `app/lib/preview_state.dart`. MenuOverlay and NumericOverlay are host runtime popups and are not drawn. Unsupported primitives may lack interactive renderers. No DSP, actual parameter formatting, dynamic Q proxy routing, complete host actions or device connection is emulated.

Build the product C++ fixture from the repository root:

```sh
cmake --preset dev
cmake --build --preset dev --target synthyboy_skin_preview
```

[`skin_gpu_preview.py`](../../tools/reference/skin_gpu_preview.py) uses the existing OSC, LFO, ENV and Filter scene producers with `scene_cpu.h`, selected theme and deterministic sample state (Filter uses the engine's FilterResponse). The FX page's band lanes, chain tiles and panels are skin components that the host draws and the canvas already projects; the only plugin-drawn part is the effect display (`ui::FxDisplay`), which the scene dialog offers as `fx-eq`, `fx-compressor`, `fx-delay`, `fx-distortion`, `fx-reverb`, `fx-chorus`, `fx-flanger`, `fx-phaser`, `fx-hyperdim`, `fx-utility`, `fx-bode` and `fx-convolve` with one headline parameter each and the other parameters at their defaults (the FX filter display needs the engine response and is not offered). The Noise slider selects a built-in noise colour. Convolve draws the wet gain envelope of a fixed one-second example IR. The scene dialog requests PNGs on slider release. The **GPU fixture composition** canvas option composites these scenes into the product layout using the C++ geometry owners and the overlay layout mapping. The fixture uses deterministic sample state; it is not a live DSP feed. It resolves the standard build or `SYNTHYBOY_GPU_PREVIEW`; CTest supplies its build path. This is a desktop CPU reference, not hardware composition. The [plugin display contract](../../shell-mpc/ui/AGENTS.md) owns actual markers, apertures and placement.

Use `SYNTHYBOY_SCREEN_LIBRARY` with [the calibration tool](../../tools/reference/calibrate_device_state.py) to compare the preview with device photos from the matching skin and preset.

### Foreign GPU regions

Import a plugin-owned `studio-gpu.json` (native root or modular resources/) and referenced PNGs through **Foreign GPU**, or include them in the source. The manifest declares rectangles, unique screen names, known parameter IDs and captured samples. Regions are fixed unless the plugin explicitly declares runtime placement support. Invalid manifests disable those regions. Example:

```json
{
  "version": 1,
  "views": [{
    "id": "filter-response",
    "screen": "Filter",
    "rect": [32, 20, 320, 160],
    "parameters": [42],
    "frames": [
      {"values": {"42": 0.0}, "image": "gpu-low.png"},
      {"values": {"42": 1.0}, "image": "gpu-high.png"}
    ]
  }]
}
```

Captured samples use the nearest normalized parameter state. To render actual frames, launch a trusted plugin-owned service separately and enter its explicit loopback HTTP IP, port and path. The session-only connection sends:

```json
{"version":1,"view":"filter-response","screen":"Filter","width":320,"height":160,"values":{"42":0.5}}
```

The POST must return HTTP 200 and `Content-Type: image/png` with a static PNG matching the rectangle dimensions. Empty sample lists require a renderer. No imported endpoint, shader or executable is run, and redirects/external hosts are rejected. [Foreign GPU adapter](../../tools/reference/skin_foreign_gpu.py) validates IDs, bounds, sample states and returned frame data. The canvas coalesces updates with bounded concurrent requests and composites declared regions over the native projection. External output does not establish device compatibility.

### Runtime-declared placement

A plugin that actually reads the exported manifest rectangle for rendering and hit-testing may opt in per view by adding:

```json
"placement": {
  "mode": "runtime-manifest",
  "move": true,
  "resize": true,
  "bounds": [0, 0, 1280, 628],
  "minSize": [120, 80]
}
```

The flags independently permit position and size changes. The bounds (tab-local coordinates) must fit the native artboard and contain the current rectangle; the minimum dimensions must fit the region. In **Edit mode**, drag a movable region, or select it and drag its lower-right handle if resizing is permitted. The arrow keys nudge a selected movable region. **Foreign GPU → Edit bounds** also accepts exact integer values. The bridge rejects stale revisions, fixed regions and changes outside the declared constraints; Undo/Redo, workspace recovery and native/modular export use the normal transaction path. The placement-aware renderer receives the current `rect` in addition to width and height. Existing captures remain unchanged: the adapter records their original `sampleSize` on resizing, and labels a scaled capture as such; the trusted renderer must return the actual new size.

A declaration is a plugin author contract, not proof that an installed binary consumes it. The plugin must use the same rectangle for drawing and touch handling. The editor does not move detector markers, host-native apertures or unknown plugin code. SynthyBoy's current compiled graph geometry remains fixed by the [display contract](../../shell-mpc/ui/AGENTS.md); its preview is not a runtime placement adapter.

## Layout review

**Review layout** checks direct editable controls for bounds, small touch areas, overlapping controls and intersection with known GPU regions. Findings are advisory; intentionally layered or conditional native content still needs visual and hardware review.

## Q-Link editor

The selected screen's existing row exposes logical slots, assigned parameter IDs/names, bank direction and clear/replace actions. In Live preview, simulate the assigned values. [Binding edit contract](formats.md#document-edits) defines indices and validation; Program Mode remains unchanged. Missing rows are not fabricated.

SynthyBoy's [host mapping](../../shell-mpc/host_param_map.h) owns proxy identities and runtime banks; these are not independent DSP assignments. Generic names come from [observed or declared metadata](workflows.md#generic-inspection-and-editing). Logical ordering is not a universal physical knob map. Device behavior requires [validation](delivery.md#deployment).

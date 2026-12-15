# Component catalogue, palette, preview and Q-Links

## Catalogue

The [native component catalogue](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/ui-components/README.md) supplies approved product metadata and pictures. Kit insertions use reusable instances from the open document; the artwork browser also shows catalogue samples without a reusable instance.

## Palette

Edit/import/export shared roles, compare swatches, reset roles or choose presets. The native source stores colors.json at its root; modular source uses resources/. Preview maps unambiguous reference colour literals while preserving alpha; bitmap artwork is unchanged by palette preview.

**Build generated artwork** uses the component recipes and shared style loader, writes a separate folder containing Plugin Skins/, colors.json and render-report.json, verifies the functional fingerprint, preserves protocol assets and lists hand-kept images. It requires reference artwork rather than arbitrary pre-themed assets. See [package rules](formats.md#package-and-compatibility).

## Preview

The canvas paints ordered native instances with expanded definitions, repeats and remaps. Offline normalized parameter state drives supported controls (including filmstrips) and IndexedEnabling/RangedEnabling gates; unsupported/unset gates remain visible. Unsupported primitives may lack interactive renderers. No DSP, actual parameter formatting, dynamic Q proxy routing, complete host actions or device connection is emulated.

Build the product C++ fixture from the repository root:

```sh
cmake --preset dev
cmake --build --preset dev --target synthyboy_skin_preview
```

[`skin_gpu_preview.py`](../skin_gpu_preview.py) uses the existing OSC, LFO, ENV and Filter scene producers with `scene_cpu.h`, selected theme and deterministic sample state (Filter uses the engine's FilterResponse). The scene dialog requests PNGs on slider release. The **GPU fixture composition** canvas option composites these scenes into the product layout using the C++ geometry owners and the overlay layout mapping. The fixture uses deterministic sample state; it is not a live DSP feed. It resolves the standard build or `SYNTHYBOY_GPU_PREVIEW`; CTest supplies its build path. This is a desktop CPU reference, not hardware composition. The [plugin display contract](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/dsp-knowledge/mpc-display.md) owns actual markers, apertures and placement.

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

The POST must return HTTP 200 and `Content-Type: image/png` with a static PNG matching the rectangle dimensions. Empty sample lists require a renderer. No imported endpoint, shader or executable is run, and redirects/external hosts are rejected. [Foreign GPU adapter](../skin_foreign_gpu.py) validates IDs, bounds, sample states and returned frame data. The canvas coalesces updates with bounded concurrent requests and composites declared regions over the native projection. External output does not establish device compatibility.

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

A declaration is a plugin author contract, not proof that an installed binary consumes it. The plugin must use the same rectangle for drawing and touch handling. The editor does not move detector markers, host-native apertures or unknown plugin code. SynthyBoy's current compiled graph geometry remains fixed by the [display contract](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/dsp-knowledge/mpc-display.md); its preview is not a runtime placement adapter.

## Layout review

**Review layout** checks direct editable controls for bounds, small touch areas, overlapping controls and intersection with known GPU regions. Findings are advisory; intentionally layered or conditional native content still needs visual and hardware review.

## Q-Link editor

The selected screen's existing row exposes logical slots, assigned parameter IDs/names, bank direction and clear/replace actions. In Live preview, simulate the assigned values. [Binding edit contract](formats.md#document-edits) defines indices and validation; Program Mode remains unchanged. Missing rows are not fabricated.

SynthyBoy's [host mapping](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/dsp-knowledge/host-parameters.md) owns proxy identities and runtime banks; these are not independent DSP assignments. Generic names come from [observed or declared metadata](workflows.md#generic-inspection-and-editing). Logical ordering is not a universal physical knob map. Device behavior requires [validation](delivery.md#deployment).

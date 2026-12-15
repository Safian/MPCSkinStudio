# Source formats and tools

## Source layout

The native skin directory contains `TUI.json`, `Q-Links.json`, imported definitions and PNGs. [TUI](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/schemas/skin-tui.schema.json) and [Q-Link](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/schemas/skin-qlinks.schema.json) schemas own the grammar. Generic inspection also accepts a TUI file path; editing uses its folder. [Generic scope](workflows.md#generic-inspection-and-editing).

Modular source (formatVersion 1):

```
layout.json
tui-common.json
qlinks-common.json
resources/
tab01/
  screen01.json
  screen02.json
tab03/
  screen01.json
```

`layout.json` declares format `modular`. Common files retain root metadata except tabs and screen Q-Link map; Program Mode assignments and replacement strings stay global. Resources retain native relative paths. Screen files contain exactly `tui` and `qlinks`, excluding native position fields; the title is `tui.tabName`. The compiler sorts tab*/screen* lexically, skips empty groups and gaps, and emits contiguous zero-based native tabs/screens and one-based Q-Link positions. Studio creates zero-padded names. There is no tab.json or separate layout registry.

## Lossless compiler

[`skin_layout.py`](../skin_layout.py) splits complete native descriptions with matching Q-Link maps and compiles modular sources. Missing listed imports fail validation; the product validator also detects unlisted definition files. Ambiguous native/modular source requires explicit format selection for CLI compilation.

[`skin_json.py`](../skin_json.py) uses the repository formatter's ordered pairs and numeric tokens, with the validator's duplicate-key policy; Dart Maps represent projections only. Native passthrough preserves bytes; modular round trips preserve ordered layout data but compact sparse positions. See [snapshot ownership](project-contract.md#workspace-format).

```sh
python3 util/skine_editor/skin_layout.py split SOURCE OUTPUT
python3 util/skine_editor/skin_layout.py compile SOURCE OUTPUT --format auto
```

See [skin generation rules](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/components/AGENTS.md) for recipe-owned definitions.

## Bridge

[`skin_bridge.py`](../skin_bridge.py) exposes its exact operation list through `capabilities`; requests run in isolated trusted Python subprocesses over UTF-8 JSON lines. The v1 request contains `protocolVersion`, `id`, `method`, `args`; the response contains matching protocol/id, `status` and either `result` or `error`. Use `adapter: "generic"` for supported foreign operations. The [checkout guide](../app/README.md) owns executable configuration.

| API group | Implementation |
| --- | --- |
| Product/generic inspection, validation, catalogue | [Bridge](../skin_bridge.py), [generic adapter](../skin_generic.py) |
| Projection, factory, edit and native/source export | [Document engine](../skin_document.py) |
| Screen creation, foreign page restructuring and dashboard | [Screen creator](../skin_screens.py) |
| AI registry, context, drafts | [AI architecture](ai-architecture.md) |
| Palette materialization | [Palette](preview.md#palette) |
| Artwork variants, asset catalogue, filmstrip assembly and missing PNG repair | [Artwork adapter](../skin_artwork.py) |
| Native/GPU preview, foreign catalogue and placement | [Preview contract](preview.md) |
| Archive inspection, import, export | [Package adapter](../skin_package.py) |

### Document edits

`applyEdits` takes source, output, revision, tab, screen and edits. Operations name an exact top-level instance index where applicable:

| Edit | Fields |
| --- | --- |
| setBounds, duplicateInstance | index, rect (integer x/y/w/h) |
| insertInstance | template (tab/screen/index), rect |
| removeInstance, reorderInstance | index; target for reorder |
| setBinding | index, alias, parameter |
| setDirectBinding (generic) | index, parameter |
| setLabelText | index, text |
| setLabelFont (generic) | index, name, style, height |
| setLabelColour (product) | index, role |
| setLabelColourValue (generic) | index, colour (ARGB) |
| setBackgroundColour (generic) | colour (ARGB) |
| setQLink, setQLinkDirection | slot, parameter; or direction |
| setPaletteRole, setPalettePreset, importPalette (product) | role/value, preset, or path |

Geometry requires editable absolute bounds and positive size. Structural edits use one operation per batch; cloning preserves definitions/remaps and assigns a unique instance name. Reorder cannot cross locked layers. Text edits affect static labels. Product aliases stay in the same host parameter block; generic direct bindings/aliases use known catalogue IDs. Q-Link slots are 1–16; parameter IDs are zero-based and `-1` clears a slot. The [document engine](../skin_document.py) owns edit guards and [projection](preview.md#preview). See [approval contract](project-contract.md#command-and-approval-contract).

Foreign page restructuring supports rename, removal and movement of tabs/screens and transfer of eligible instances across screens. It rewrites corresponding Q-Link positions and declared GPU screen names atomically. Positional navigation and actions block restructuring; product-owned pages are not freely reindexed.

## Package and compatibility

The SynthyBoy ZIP `.skin` format uses manifest `formatVersion: 2`, plugin/id/name/version, paletteVersion, sourceCommit, listContainer, uiContractSha256 and per-file hashes. Layout: manifest.json, colors.json, Plugin Skins/, optional preview.png. The order-preserving fingerprint excludes approved colour literals, not functional bindings and geometry; it is not an authenticity signature.

[`skin_switch.py`](../skin_switch.py) owns archive validation and CLI pack/verify/list/switch/recover, including path, link, normalization, collision, resource and size checks. [`skin_package.py`](../skin_package.py) imports native archives into native or modular snapshots, verifies split/compile fingerprints, and exports native archives only. Editor palette provenance is excluded. Materialize palette drafts before packaging. Extract outside live installations; see [deployment gates](delivery.md#deployment).

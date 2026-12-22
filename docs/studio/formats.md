# Source formats and tools

## Source layout

The native skin directory contains `TUI.json`, `Q-Links.json`, imported definitions and PNGs. [TUI](../../schemas/skin-tui.schema.json) and [Q-Link](../../schemas/skin-qlinks.schema.json) schemas own the grammar. Generic inspection also accepts a TUI file path; editing uses its folder. [Generic scope](workflows.md#generic-inspection-and-editing).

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

[`skin_layout.py`](../../tools/reference/skin_layout.py) splits complete native descriptions with matching Q-Link maps and compiles modular sources. Missing listed imports fail validation; the product validator also detects unlisted definition files. Ambiguous native/modular source requires explicit format selection for CLI compilation.

[`skin_json.py`](../../tools/reference/skin_json.py) uses the repository formatter's ordered pairs and numeric tokens, with the validator's duplicate-key policy; Dart Maps represent projections only. Native passthrough preserves bytes; modular round trips preserve ordered layout data but compact sparse positions. See [snapshot ownership](project-contract.md#workspace-format).

```sh
python3 tools/reference/skin_layout.py split SOURCE OUTPUT
python3 tools/reference/skin_layout.py compile SOURCE OUTPUT --format auto
```

See [skin generation rules](../../components/AGENTS.md) for recipe-owned definitions.

## Bridge

The [Dart desktop bridge](../../app/lib/routing_bridge.dart) extends the shared [document core](../../app/lib/core/skin_core.dart) with reference data, generic inspection, artwork and native preview operations. Use `adapter: "generic"` for supported foreign layouts. The [Python reference bridge](../../tools/reference/skin_bridge.py) remains a command-line fixture for compatibility checks.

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

Geometry requires editable absolute bounds and positive size. Structural edits use one operation per batch; cloning preserves definitions/remaps and assigns a unique instance name. Reorder cannot cross locked layers. Text edits affect static labels. Product aliases stay in the same host parameter block; generic direct bindings/aliases use known catalogue IDs. Q-Link slots are 1–16; parameter IDs are zero-based and `-1` clears a slot. The [document engine](../../tools/reference/skin_document.py) owns edit guards and [projection](preview.md#preview). See [approval contract](project-contract.md#command-and-approval-contract).

Foreign page restructuring supports rename, removal and movement of tabs/screens and transfer of eligible instances across screens. It rewrites corresponding Q-Link positions and declared GPU screen names atomically. Positional navigation and actions block restructuring; product-owned pages are not freely reindexed.

## Package and compatibility

Plain skin ZIPs contain the native layout, Q-Link map and skin resources. Studio workspace ZIPs also carry an integrity manifest for editable transfer. The [reference ZIP verifier](../../tools/reference/reference_archive.py) is used by the build tools to check the packaged SynthyBoy reference.

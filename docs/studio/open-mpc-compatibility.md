# Open MPC Skin Studio 2 interoperability

The comparison uses MPC Skin Studio `52787ac` and Open MPC Skin Studio 2 [`v0.1.0-beta.2`](https://github.com/open-mpc/skin-studio-2/releases/tag/v0.1.0-beta.2). It exercises the running web editor's API and the import, edit and build functions used by the Open MPC desktop UI. No hardware installation was part of the comparison.

## SDK layout made in Open MPC

The sample has one screen, two controls named `Cutoff` and `Resonance`, and an original 24 × 16 PNG placed on the screen. In the Open MPC project, Q-Link 1 is assigned to Resonance and Q-Link 2 to Cutoff.

- Open MPC imports the native `TUI.json`, `Q-Links.json` and artwork without warnings. Moving `Cutoff` from `23 45 278 107` to `31 45 278 107` is reflected in the rebuilt TUI. Both PNGs retain their original bytes.
- Rebuilding immediately after opening the native files reassigns the same parameters to Q-Links 9 and 13. The move is unnecessary to reproduce the reassignment. Check the `Q-Links` map in the first entry of `Screen Mode Q-Links` before and after the round trip.
- At `52787ac`, the generic desktop adapter inspected the folder as read-only. Its reference schema rejected the SDK-generated Slider and Knob data used by the sample.

### Generic desktop draft support

Open the native folder as a generic draft. The adapter now checks a second, restricted schema for SDK Slider and Knob v1 handle-only payloads, FilmStrip Knob v2 and GenericLegacy or GenericNoLabel Knob v5. These variants include the [Open MPC generator's knob formats](https://github.com/open-mpc/skin-studio-2/blob/v0.1.0-beta.2/src/core/uiBuilder.ts). The inspector still reports differences from the bundled reference. Named roots and partial layouts remain inspection-only. Generic draft export makes no claim of device installability.

The regression fixture in `tests/test_skin_studio_generic_sdk.py` reconstructs the two controls and artwork. A bounds-only edit must preserve the Q-Link file byte for byte, including the explicit 1 and 2 assignments, and leave the artwork unchanged.

### Open MPC beta.3 comparison

Generate a free-form Cutoff and Resonance skin with Open MPC, assign Q-Link 1 to Resonance and Q-Link 2 to Cutoff, and place a 24 × 16 PNG. In Open MPC beta.3 (`d719d86`), its editor core imports the native files, saves and reopens the project, moves Cutoff from `23 45 278 107` to `31 45 278 107` and rebuilds. All 16 slot values and the original PNG bytes survive.

MPC Skin Studio opens both Open MPC outputs as generic drafts. After moving Cutoff another eight pixels and exporting the native layout, it reopens the new bounds and retains the Q-Link file and every PNG byte-for-byte. Open MPC beta.3 then reopens the MPC Skin Studio export with Cutoff at `39 45 278 107` and rebuilds it with the same Q-Link data and artwork.

The separate regression fixture uses direct SDK `Slider` and `Knob` instances. Open MPC beta.3 reports both as unrecognized and leaves both controls out. The two Q-Link slots consequently have no mapped parameters in that import. MPC Skin Studio preserves both controls and their assignments.

### Foreign plugin samples

The Open MPC fixtures for Dexed, MPC VST Acid, Cratedigger, DX7 and Welle open for inspection. Each fixture omits artwork referenced by its TUI. Acid and Welle pass the generic schema. Dexed, DX7 and Cratedigger also have widget payload variants outside that schema. Editing, foreign GPU placement and hardware installation still require complete plugin folders.

## SynthyBoy reference layout

The starting point is the native reference vendored in this repository ([`REFERENCE_SOURCE`](../../REFERENCE_SOURCE) names the plugin state it came from).

- MPC Skin Studio Web changes the `Play Osc Select` bounds from `62 10 288 56` to `70 10 288 56` and exports a ZIP archive. All 720 PNG paths and file contents match the input. The parsed Q-Links document also matches the input.
- Open MPC reads the 37 tab records and reports 542 import warnings. `Play Osc Select` (`playOscHeaderSelectorRoutedW288`) is among the controls it does not recognize. Rebuilding the unedited import also fails on a visibility gate whose parameter is inferred as a float (`Param 737`). The matching position edit and export are unavailable in this run.

## Native SynthyBoy follow-up

Use the SynthyBoy reference vendored here (`REFERENCE_SOURCE`). In the Open MPC branch `codex/preserve-indexed-visibility`, open the reference `TUI.json`, save and reopen the Studio project, and build to a fresh plugin folder. The 735 files round-trip byte-for-byte, including both root JSON files, all 13 external definitions and all 720 PNGs, including the nested artwork. This preserves all 816 top-level TUI entries, the 37 tab records and their original Q-Link data. Native indexed conditions retain explicit state counts even without choice labels.

The bundled Electron app produces the same file comparison. With a single edit, moving **Play Env Attack** eight pixels right changes only its bounds string from `446 422 190 94` to `454 422 190 94` in `TUI.json`. Every other exported byte matches the source. Reopening the exported skin shows the new bounds.

The editor resolves in-package definitions when it can map them to its own controls. It renders all 37 tab previews but still reports 356 unrecognized entries. The preview approximates device-specific actions, complex custom widgets, and combined visibility rules. These remain in the native files. The supported native edits are moves and resizes for controls recognized by the preview. The editor blocks other edits, export with missing external definitions, and creation of a multi-interface skin set from a native import.

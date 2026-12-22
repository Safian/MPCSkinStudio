# FX screen

**Tab:** FX (`fx`, function key FX): one tab body. **Picture:** `../../screens/fx.jpg`.

## What it shows

The screen is three stacked bands on the 1280 x 628 tab (the skin file is the source; this page describes what the plugin and the components provide):

1. **Header `EFFECT`** (`fxHeader`, the standard 1280 x 56 header): the title `EFFECT`, the rack view switch `MAIN | BUS 1 | BUS 2` (the chain below shows that one serial rack; `nativeui::fxheader::ActiveRack`), and on the right four 40 x 40 icon buttons for the selected effect: `<` and `>` (move one place earlier or later in its rack, a bypassed effect too; enabled only when `CanMoveLeft` / `CanMoveRight` is 1), power and trash (`fxheader::Remove`: a pool slot is freed, a module of the fixed chain is switched off). Inside the chain of a splitter band the rack switch is replaced by `< SPLITTER` (`ExitBand`) and the band path, including an empty band. Long chains also show the visible card range and total in the header; the same text handle provides the range on top-level racks. One header serves every effect: the plugin retargets its handles to the selected effect (no 32 per-effect copies).
2. **Chain row** (`fxChainRow`, `0 64 1280 96`): up to eight effect tiles of the viewed rack ([../fx_chain_tile.md](../fx_chain_tile.md)) with cyan connectors and the `+` tile. A tap on a tile selects it (the window of eight slides with the selection: `FxUi::windowStart`). The `+` tile (`fxchain::Menu`, slot of the choice list (`kSlotTable`)) opens the list panel `nativeListPanel` (AGENTS.md); the chosen type is added at the end of the viewed rack (a band: at the end of the band) by `FxUi::addEffect`. There is no gallery any more: the 16 effect types are rows of that list.
3. **Effect panel** (`fxEffectPanel`, [../fx_panel.md](../fx_panel.md)): title bar, up to three sub-tabs (`fxheader::Page`, labels from `Tab0Label..Tab2Label`), the rack dropdown (moves the effect to another rack, the view follows: `FxUi::moveToRack`), up to four choice dropdowns (`Choice0..3`, each opens the list panel), the display window (drawn by the plugin: [../fx-display.md](../fx-display.md)) and up to ten dial or toggle slots in two rows of five ([../fx_dial_pill.md](../fx_dial_pill.md)). The kinds of a slot: Uni dial, Bi dial, Toggle, Number (`kFxSlotUniDial`, `kFxSlotBiDial`, `kFxSlotToggle`, `kFxSlotNumber`). A veil dims the panel while the effect is off (`kFxEditorPower`).

A splitter selects layout 2 (`SplitterLanes`): the panel body shows two or three band lanes (`band_lane`, `nativeui::fxbands`, [../../../components/native/band_lane/catalog.json](../../../components/native/band_lane/catalog.json)) instead of the display; a lane tile or its ADD opens the chain of that band (engine racks 3 .. 9).

Racks: Main, Bus 1, Bus 2 (`synthyboy::kNumPoolRacks` = 3); an effect of the fixed chain can also sit in a band rack (`kNumFxRacks` = 10).

## Definitions

`skin/defs_fx.json` Which cells exist for an effect is a table: `shell-mpc/ui/fx_layout.h` (`kFxLayoutLast` layouts in `native_ui_params.h`: 0 empty, 1 effect panel, 2 splitter lanes); a cell's kind is `kFxHidden`, `kFxDial`, `kFxToggle` or a domain choice (`FxDomain`). The whole tab has 497 expanded nodes (every instance counted with the nodes of its definition, read from `skin/TUI.json` and `skin/defs_*.json`).

## What the plugin still draws on this page

Only the effect displays (`ui::FxDisplay`: EQ, compressor, delay, filter, distortion, reverb, chorus, flanger, phaser, hyper dimension, utility, bode shifter, convolve; `fx_display.h`) in the window of the effect panel (`FxEditorModel::displayRect_`, 530 x 340). The CPU markers are skin Images: the tile outline with its `CPU` badge (one gated `Image` in each `fxChainTile`) and the `CPU LIMIT - BYPASSED` pill (an `Image` of `fxEffectPanel` in the strip under the display window), gated by the nine exact 0/1 flags `kFxCpu + 0 .. 8` (`shell-mpc/native_fx_cpu.h`, published by `FxUi::cpuMarkers` through `IInstanceView::setNativeFxCpu`).

## Data

Blocks of `shell-mpc/native_ui_params.h`: `kFxCpu` (the nine CPU marker flags), `kFxValueBase`, `kFxKindBase`, `kFxLayout`, `kFxDomainBase`, `kFxBipolar`, `kFxHeader` (`fxheader`, `native_fx_header.h`: Source, Layout, Power, Rack, Page, Remove, MoveLeft, MoveRight, CanMoveLeft, CanMoveRight, ActiveRack, InBand, ExitBand, TabCount, tab labels, Choice0..3 with their gates, Title, Notice, BandPath, HasSelection), `kFxChain` (`native_fx_chain.h`: View, Count, Select, Power, Icon, Selected, Menu; 8 visible slots, 16 chain slots, 16 types), `kFxBandLanes` (`fxbands`, `native_fx_bands.h`), `kFxEditorPower`. The handle contract of the redesign: plan section 3.3.

## Tab exit and page loading

Leaving the tab (`FxUi::leftTab`, `shell-mpc/overlay/fx_ui.h`) calls `suspendNativeFx()` and `setUiFullOpen(false)`: the four banks (cells, header, chain, bands) disarm their writes but keep the published values, kinds, texts and icons readable (page-load pattern rule 6); nothing is reset to 0 or empty. The next publish renews the input revisions (`renewInputRevisions()`) so a gesture of the previous visit cannot be applied.

Cold pre-population (rule 7): `FxUi::prepareSnapshot` builds the Main rack with its first effect selected (or the empty chain with its `+` tile) and publishes it read-only through a private view; `prepareFxPresentation()` (`shell-mpc/synthyboy_mpc_native_report.inc`, called from `preparePlayPresentation()` at start, on `effSetProgram` and on chunk restore) runs it under `fxPresentationMutex`. It claims no gesture, no Q group and no root frame, and leaves a live FX tab alone.

Names (rule 9): a change of `kFxLayout` or `kFxHeader` calls `requestNativeControlNames()`, and the Q-name refresh of the FX card follows in the next display tick. Device timing of the new tab: not measured, UNSURE.

## Q groups

All live Q-Link rows of the selected effect, ordered by functional panel; the other panels remain reachable through Q-Links. View-local choices such as the compressor Band take no Q slot. Bypassed effects publish no Q-Link targets.

## C++ owners

`shell-mpc/overlay/fx_ui.h`, `fx_editor_model.h`; `shell-mpc/native_fx_cells.h`, `native_fx_header.h`, `native_fx_chain.h`, `native_fx_bands.h`; `shell-mpc/ui/fx_layout.h`, `fx_display.h`.

The native FX CPU marker poll reads one published bitmask for the entire tile and panel report; a concurrent publication is picked up on the next poll rather than mixing two snapshots (`fx_panel_props_host`).

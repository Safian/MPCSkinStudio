# Mod screen

**Tab:** Mod (`mod`, function key Mod): one tab body. **Picture:** `../../screens/mod.jpg`.

## What it shows

- **Matrix page**: the header (the hand-kept header, instance `Mod Header`, `modHeader*` in `defs_mod.json`: title, the mode switch ALL / BY SOURCE / BY DEST, count and ADD; AGENTS.md) and seven rows (`modNativeRowNormal`, or `modNativeRowScroll` with the scrollbar) with their column headers. The Source Group and Target Group selectors are direct tab instances of the same `modHeaderGroupSource` component, with concrete `Data` / `ListOpen` bindings and mutually exclusive mode gates. They use the shared list container, as do row `SOURCE`, `TARGET` and slot-detail `AUX SOURCE`; a leaf row applies and ends the list.
- The source and target cells are 220 and 288 px wide; their amount rail adjusts in the scrolling layout. The selected route number is highlighted and bypass dims the source, target, amount and polarity without disabling input.
- The live dot sits between SOURCE and TARGET in both matrix layouts. Its two-frame image reads the row’s `kModLive` handle. It lights when the enabled route’s live source and amount produce a modulation above the dead zone. The seven handles are checked during the Mod display poll and reported to the host only when their values change. [Key 61 poll measurement](https://github.com/Safian/SynthyBoy/blob/main/docs/measurements/README.md#m-677).
- **Slot page** (one slot): BACK, DELETE, SOURCE, TARGET, AUX SOURCE lists (the list panel), AMOUNT bar, POLARITY and ROUTE toggles, SCALE, INVERT, AUX CURVE, SHAPE CURVE, STEREO, RISE, FALL, DELAY / BEATS, SYNC (`modNative_*` dials, toggles, bars).
- **Source board** (add a modulation): chips for ENV 1 .. 3, LFO 1 .. 4, MACRO 1 .. 4, WHEEL, VELO, AT, KEY, PITCH, FIXED and `ALL SOURCES` (`modBoardAllSourcesOpener`, handle `kModBoardControl + 1`, opening the list panel through its Button). From a used matrix the targets page of a source opens from the source list of a row: its first row is `TARGETS OF <source>` (`shell-mpc/overlay/mod_ui.h`, `showTargets`).
- The modulation editor and targets keyline (shared), the texts (count, detail title, empty lines, block labels).

## Definitions

`skin/defs_mod.json` (31: `modNative_*` controls, `modNativeRowNormal`, `modNativeRowScroll`, `modHeader*`, `filterNativeGlide`, `curveEditNumber_132x56`, `filterNativeCurveSurface`), and the picker rows and the modulation editor in `defs_common.json`. The view is gated by `kModView` (`mod::View`: Hidden, Matrix, MatrixScroll, DetailDelay, DetailBeats).

## Page-loading / suspend

On `leftTab` (`ModUi::leftTab` / `suspendNative`), `ModUi` disarms touch/wheel/Q input (`suspended_ = true`), invalidates in-flight gestures (`dropGesture`), clears `setUiFullOpen(false)`, hides modal `nativeTargets_` (`TargetsTitle`/`Count`/`Empty`), and clears `nativeModBoard` only when the shared modal picker (`kPageList`, `ListGate`) was open—keeping the last published Matrix rows, navigation, detail, quick-add board, and `Mod*` `nativeText` lines readable for the host without clearing other screens' `nativeText` lines. On return (`ModUi::update`), pending native writes are drained (`drainNativePending`) before re-arming (`suspended_ = false`) and republishing. The host Matrix, navigation, and slot detail banks suspend writes and renew input revisions on exit. The last published values remain readable. The navigation opener ignores events while the bank is suspended.

## Data

Blocks of `shell-mpc/native_ui_params.h`: `kModView`, `kModRows`, `kModFields`, `kModNavigation`, `kModDetailControl` (`moddetail`), `kModBoardControl` (`modboard`), `kModTargets`, `kNativeText`. The slots are the engine parameters `modNN.*` (64 slots).

The shared TARGETS editor binds external slots even though their engine destination is NONE. Captions are produced by the same destination-label helper for every source page, and reflect armed, off, busy and cycle-blocked status. The ADD opener and its hit area are gated by free slot capacity in both TARGETS and MODULATIONS. All remove actions use the same scalar and content reset as the matrix.

## Q groups

Matrix: four groups, [ROW, SOURCE, TARGET, AMOUNT] of the selected slot, [UNI / BI, ON / OFF, AUX SOURCE, AUX SCALE], and the two next visible rows as [SOURCE, TARGET, AMOUNT, UNI / BI] (`q_publish_mod.h`). Slot page: AUXILIARY SOURCE, SHAPE, TIME. Targets list: one group per row.

## C++ owners

`shell-mpc/overlay/mod_ui.h`, `mod_model.h`, `mod_rows_page.h`, `mod_rows_loader.h` (the one loader of its rows), `native_mod_targets_ui.h`, `q_publish_mod.h`; `shell-mpc/native_mod_controls.h`, `native_mod_targets.h`.

**External MPC targets:** the existing native target list gains a hierarchical track/type/pad/parameter branch for supported control-rate sources. Its rows are supplied by the optional bridge catalog and explicitly identified local SynthyBoy endpoints; the same popup/panel and navigation handles are used, with no skin asset or new host parameter. External destinations use a reserved NONE engine destination plus `StateContent.externalTargets`; native row text, detail title and the source target list identify the external destination and whether it is armed, busy or cycle-blocked. The BY DEST filter includes EXTERNAL MPC. The external detail binds the supported auxiliary sources, their power and output scale, main power, rise/fall and note-relative delay; stereo remains disabled. See the [external modulation contract](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/modulation.md#external-mpc-destinations).

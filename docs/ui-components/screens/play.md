# Play screen

**Tab:** Play (`play1`, function key Play, first sub-tab): one tab body, no screen family. **Picture:** `../../screens/play.jpg`.

## What it shows

Three panels side by side (`shell-mpc/overlay/play_view.h` draws the oscillator cycle, the envelope curve with the live dot and the LFO shape with the live cursor of the instances the three selectors name; the controls are native components):

- **Oscillator panel** (left third): the header selector (`playOscHeaderSelectorRoutedW288` beside `playOscRouteHeader`), per source (Osc A, Osc B, Osc C, Osc D, Noise) a power button, the type / noise sound field, the LEVEL and PAN dials from left to right (`playOscLevelDial`, `playOscPanDial`), the source / waveform / filter field, and the route header (`playOscRouteHeader`). The A–D source selector face is centred on the ATTACK dial’s horizontal line. The controls of the five sources occupy the same place; the plugin publishes the set of the source `Play Osc` selects, and each field is a `NativeActive` / `NativeInactive` pair gated by that source's power handle (`IndexedEnabling` on the power parameter). The power button and the LEVEL and PAN dials are one instance each for all five sources: they are bound to `kPlayOscPower`, `kPlayOscLevel` and `kPlayOscPan`, which read and write the same field of the shown source, and the dial pairs are gated by `kPlayOscPower` (m-683).
- **Envelope panel** (middle): the header selector (`playEnvHeaderSelectorW388`) and the Attack, Decay, Sustain and Release dials (`playEnvelopeDial`). These dials and the oscillator PAN and LEVEL share the standard `dial.diameter` and the side-mounted `level.play_dial_fonts`. The overlay uses the same standard diameter to align the output dials’ live markers with the native rings. See [Play output modulation](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/mpc-display.md#play-output-modulation) for the readout path.
- **LFO panel** (right): the header selector (`playLfoHeaderSelectorW396`), the shape / style, rate, division, sync (a vertical [LED radio group](../button.md#radio-groups) with HZ, BPM and KEY centred between RATE and SMOOTH for shape LFOs, or a dropdown for random LFOs), stereo, rise and smoothing controls; the LFO display frame (`drawNativeBlock_396x328`, 864 74 396 328). The set of controls depends on the LFO kind (LFO or random) and on the sync mode (rate or division); the SMOOTH switch is the title above its standard Osc-sized dial, with the time below. Its `Off` readout keeps the title tappable.

Texts: `Native Osc Missing Compact` (a source that is missing) and `Native Osc Message`.

## Definitions

`skin/defs_play.json` (the header selectors and the titled `play*Titled` fields (the oscillator's ONE dropdown is `playOscSourceTitled`, 408 px: the source name large, the type name as the caption above it, bound by the instance alias `TypeName` to the type's handle; the former `playOscTypeTitled` is gone), each list field opening the list panel (`nativeListPanel` in `defs_common.json`) through a "list open" Button (`ListOpen`, `buttonId` = list code, isolated in `playOctaveListTrigger` on `playOscNumberField116`), the Play dials `playEnvelopeDial`, `compactNativeRiseDial56`, `compactNativeSmoothWithIndicator56`, `compactNativeSmoothReadout56` and their NativeActive/NativeInactive pairs).

## Data

The three selector parameters `Play Osc`, `Play Env`, `Play LFO` and the 24 Play proxies (`shell-mpc/host_param_map.h`, `shell-mpc/play_params.h`); blocks of `shell-mpc/native_ui_params.h`: `kPlayOsc` (`native_play_osc.h`), `kPlayEnvLfo` (`native_play_env_lfo.h`), `kPlayLfoStandard`, `kPlayLfoStandardSync`, `kOscPower`, `kNativeText`, `kPlayList` ("Play List"), the list cells (`kModBoardControl`, `nativeui::modboard`), list flags (`kListState`, `kListCurrent`) and the list names (`setNativeListText`). The Play page keeps its own selection, independent of the Env, LFO and Osc tabs.

### Lists: the list panel

Every Play choice list opens in the list panel of the page (`nativeListPanel` in `skin/defs_common.json`: 426 px drawer, a title bar with the display text of the title handle, 10 rows a page (9 on a deeper level, below the back arrow row), row arrows, the current row in Bold, the pager row (`‹ PREVIOUS` / `NEXT ›`) below the rows, each half only when that page exists; see AGENTS.md). The opener is a radio Button that writes the list code into "Play List" (`shell-mpc/native_choice_list.h`: stepped integer 0..`kPlayListLastCode`, not automatable, never stored, getParameter 0, empty display; 250 ms debounce). `PlayView` (`openList`, `publishList`, `applyListRow`) opens the list on the page of the current row and stays active while the panel hides the display plane: a final row tap writes the value at once and ends the list (`listend::request`); a tap beside the drawer (`List Close`) or a tab change ends it too, the plugin reports the flag back to 0.

| Code | List (title) | Rows, names from | Applied through |
|---|---|---|---|
| 1 | Source (the ONE list of the oscillator: TYPE and SOURCE are one dropdown) | three levels: level 1 the six types (every row opens a level), level 2 the wavetable categories, the content roots / folders, or (Sub) the six waveforms, level 3 the tables of a category or the files of a folder; the title is TYPE, the type name, the category or folder | `OscUi::openCompactSourceList` / `chooseCompactSourceRow` / `compactSourceUp`: a type, category or folder row only navigates; a final row writes `oscN.type` first (only when it differs), then the table, the file request or the Sub waveform (`OscUi::selectPickedType`) |
| 2 | LFO / RND (SELECT LFO) | LFO 1..10, RND 1..4 (fixed names) | `uibind::chooseLfo` |
| 3 | NOISE SOUND | `noise.sample` choices | `OscUi::applyCompactNativeField` (Noise First) |
| 4 | LFO SHAPE | the shape choices of the standard LFO | `LfoUi::applyCompactNative` (Shape) |
| 5 | SELECT LFO | LFO 1..10 (fixed names) | `uibind::chooseLfo` |
| 6 | OSCILLATOR | Osc A, Osc B, Osc C, Osc D, Noise (fixed names: "Play Osc" has no choice list) | `IInstanceView::setPlaySelection (0, row + 1)` = `playSetSelector`, the selector write of `setParameter` |
| 7 | ENVELOPE | Env 1..6 (fixed names) | `uibind::chooseEnv` = `playSetSelector (1, ...)` |
| 8 | ROUTE | the seven `oscN.destination` / `noise.destination` choices | `OscUi::applyCompactNativeField` (Route: destination index) |
| 9 | LFO STYLE | `rlfoN.style` choices | `LfoUi::applyCompactNative` (Style) |
| 10 | LFO SYNC | `rlfoN.sync` choices | `LfoUi::applyCompactNative` (Sync) |
| 11 | LFO RETRIG | the `sync_type` choices of the shown LFO | `LfoUi::applyCompactNative` (Retrig) |

The codes are `ChoiceList::PlayCode` (`shell-mpc/native_choice_list.h`); the opener rows of `selector.skin_list_cells` carry them as `button_id` of `button_count` = the last code + 1. The division of an LFO in BPM mode has no list: the RATE dial sets it (`LfoUi::applyCompactNative`, Rate).

A list of a field opens only while that field is active (`PlayView::fieldListParam`, the NativeActive gates of the compact cells): the oscillator fields (`OscUi::compactFieldParam`) need the shown oscillator ON and the field present (Source, the one list of Type and Source: A..D; Route: A..D and Noise; Noise sound: Noise), Style and Sync need a random LFO (a standard LFO's mode is its HZ / BPM / KEY cells), Shape a standard LFO. The host's own handles of these fields only show the value: a host write to them is refused (`playoscui::Bank::listOnly`, `playenvlfo::listOnly`). A tap on a final row applies the choice immediately (the Source list: the type and the source in one gesture) and ends the list; in a category or folder, the header back arrow goes up one level and restores the page holding the row just left; tapping beside the drawer ends the list (and any open list also ends on a preset change, when the Play oscillator or shown LFO changes, or when the tab changes). While the list is open its panel covers the page and the plugin display plane is off.

## Tab exit and page loading

Play uses a read-only suspension pattern on exit (`suspendNativePlayOsc`, `suspendNativePlayEnvLfo`), disarming input while keeping compact oscillator, envelope, and LFO parameter bindings valid for host paint. On startup and after every program or chunk restore, `preparePlayPresentation` (`synthyboy_mpc_native_report.inc`) pre-populates these read-only bindings before host exposure, eliminating cold-load widget arrival lag.

## Q groups

Four groups published together (`PlayView::publishQ`): the oscillator's Basic, the envelope's ADSR, the LFO's RATE, and a fourth [LFO SYNC, OSC POWER, LFO MONO, none] of the shown LFO and oscillator. All are stepped targets. The header dropdowns are not Q members.

## C++ owners

`shell-mpc/overlay/play_view.h`, `play_osc.h`, `play_env_lfo.h`, `osc_ui.h` / `env_ui.h` / `lfo_ui.h` (their compact views), `shell-mpc/play_params.h`, `shell-mpc/native_play_osc.h`, `native_play_env_lfo.h`, `native_choice_list.h` (the Play List codes 1..12, their titles, the fixed row names and the request port; `IInstanceView::takePlayListRequest`), `shell-mpc/native_choice_list.h` (the list cells), `play_osc_native_contract.h`.

# LFO screen (`lfoScreen`, `lfoScreenTop`, `lfoScreenTop2`, `lfoScreenTop3`)

**Tabs:** LFO 1 .. LFO 10 (`lfo1` .. `lfo10`) and RND 1 .. RND 4 (`rnd1` .. `rnd4`); the view index is 1 .. 14 (RND m is 10 + m). They are the sub-tabs of two function keys (LFO: LFO 1 .. 8; `LFO 9`: LFO 9, LFO 10, RND 1 .. 4). Each tab holds its control layers, the markers, the instance picture, the header (title, WAVEFORM or STYLE dropdown, TARGETS button) and the sentinel. **Pictures:** `../../screens/lfo.jpg`, `rnd.jpg`.

## What it shows

- `lfoScreen`: the modulation editor and targets title and keyline (shared).
- `lfoScreenTop`: stands in the tab list before the page markers in paint order (its `lfoNativeFullEditor` has an opaque background; after the markers it hides them and the plugin reports no view, see `docs/dsp-knowledge/skin-host-behaviour.md`). The entire opaque layer is gated off while the shared TARGETS / MODULATIONS editor is active, not just its child controls. `lfoNativeFullEditor` (0 0 1280 628; the top row WAVEFORM / STYLE / TARGETS is the tab's Header instance): the field groups of the LFO (rate, timing HZ / BPM / KEY, phase, delay, mode, motion, key follow, shape), the shape editor controls (BACK, the seven tools, SHAPES, MORE, UNDO, REDO, DELETE, SNAP, LOOP, SMOOTH, CYCLE LINK, LOOP LINK, POINT, X, Y, CURVE, SCALE, GRID X, GRID Y, PHASE, BEND ALL, MODE), the point modulation cells (MODULATE, SOURCE, AMOUNT, REMOVE) and the detail rows of the menus.
- `lfoScreenTop2`: the text lines of the editor (selected, hint, grid, trigger, info, status, marker hint, point modulation summary).
- `lfoScreenTop3`: `lfoNativePicks` (ADD SOURCE and ADD TARGET, using the configured list container) and the native keyboard (`native keyboard overlay`) for the shape name.

The LFO shape and the live cursor are drawn by the plugin. An LFO page (not RND) is one page: the curve (956x438, `curve_host_lfo.png`, written by `scripts/curve-host-frame.py`) is always the editor canvas (Point tool); a PLAY | EDIT toggle in the top row (`lfoeditor` `kBack` is the PLAY end, `lfo` `kView` the EDIT end, `LfoUi::editMode_`) swaps the control sets around it. PLAY: right column TIMING radio (the Play LED radio with five rows: HZ, BPM, DOTTED, TRIPLET, KEY; `LFO Timing`, the sync values 0 .. 4), MODE, HOST, KEY TRANSPOSE and TUNE, MOTION (DIRECTION, MONO, SWING, STEREO, SMOOTH with its time); bottom row RATE or DIVISION, PHASE, DELAY, RISE (Play dial cells). EDIT: top row the editor actions; the right column has two columns: on the left TRIGGER (the MODE radio column, PHASE, BEND ALL) or, while points are selected, MODULATION (MODULATE, SOURCE, AMOUNT, REMOVE: the `lfodetail` PointMod cells, published by `LfoUi::inlineMod`), on the right GRID (GRID X, GRID Y, SNAP) and LOOP, SHAPE SMOOTH and the two links; bottom row POINT, X, Y, CURVE (inline name-value cells). The editor page push and the Expand button do not exist; SHAPES, MORE and TARGETS are pushed pages with their BACK.

The three radio groups of the PLAY state (TIMING, MODE, MOTION) carry a group header: the caption in the group caption style and a keyline under it that ends at the right edge of the group's radio (`LFO 1 Native Group *`, `LFO 1 Native Timing Rule` / `Mode Rule` / `Motion Rule` in `lfoNativeFullEditor`; test `scripts/tests/test_group_page.py`).

## LFO and RND

RND uses `rndNativeControls` for RATE, HZ / BPM / KEY, STEREO, MODE and KEY FOLLOW. Its entire opaque layer uses the same modulation-view exclusion gate as LFO. Its `rndScreenTop3` holds the same ADD SOURCE and ADD TARGET openers used by LFO. Shape editing, its labels and its keyboard are instantiated on LFO tabs only. Both families share the modulation editor and the per-source Q-Link binding. In the standard LFO, HOST is shown only in Free-run outside KEY sync and MONO only in the envelope and loop trigger modes (the engine ignores them otherwise, so they are not drawn and the Motion Q group has no MONO slot); RISE (FADE IN) stays editable in every mode, because the engine applies it in Free-run too. A hidden field retains its parameter value. Point-modulation SOURCE includes NONE (index zero); ADD SOURCE retains its existing 69 choices without a NONE action. The shape COPY menu covers oscillators A–D.

ADD TARGET opens the shared drawer at the destination groups. A group opens its destinations without creating a route. A leaf adds a route from the current LFO or RND. The picker's binding revision identifies the editor that opened the list, including while the host popup covers the page.

## Definitions

`skin/defs_lfo.json` contains both tab families.

## Data

Blocks: `kLfoBase` (per-LFO values), `kLfoEditor` (`lfoeditor::kView`, `kValues`, `kAvailability`, `kScale`; `shell-mpc/native_lfo_editor.h`), `kLfoDetail` (`native_lfo_detail.h`), `kLfoPick` (`native_lfo_pick.h`), `kLfoTargetsAction`, `kModTargets`, the text lines `kNativeText` / `kDrawText`, the keyboard handles `kTextEdit` (`native_text_entry.h`), the field cells `native_lfo_controls.h`. The screen's handles are the same for all 14 tabs.

## Tab exit and page loading

On leaving the tab (`LfoUi::leftTab`; it also resets the toggle to PLAY), `hideNativeTargets` hides targets, and `publishNativeEditor/Detail` and `setNativeLfoState({})` reset the layout to 0 (no read-only cache on tab exit yet). A layout change, including a visible-to-visible switch between LFO and RND, calls `requestNativeControlNames()`; the name refresh follows in the next display tick.

## Q groups

LFO, PLAY state (at most four groups of four, hidden controls close up): RATE (RATE or DIVISION, PHASE, DELAY, RISE), TIMING (HZ / BPM / DOTTED / TRIPLET / KEY, MODE; with key follow also TRANSPOSE and TUNE), MOTION (DIRECTION, MONO, SWING, STEREO), SHAPE (shape, SMOOTH, its time). EDIT state: EDIT (POINT, X, Y, CURVE), GRID (GRID X, GRID Y, SNAP), TRIGGER (MODE, PHASE, BEND ALL). SMOOTH is a bottom-row cell like RATE: its dial cell has no caption (`play_nameless` variant of `level.skin_labelled_dial_variants`), the SMOOTH switch stands where the other cells show their caption. TIMING and MODE are two radio columns (`lfoTimingButtons`, `lfoModeButtons`), DIRECTION is a radio column (`lfoDirectionButtons`); SWING and STEREO use the `font_value` variant (caption and value in the value font). RND: RANDOM (style grid, RATE, HZ / BPM / KEY, STEREO) and TRIGGER (MODE), KEY FOLLOW. Shape editor: see the EDIT state above. The targets and modulations pages: one group per row.

## C++ owners

`shell-mpc/overlay/lfo_ui.h`, `lfo_layout.h`, `lfo_shape_files.h`, `native_marker_covers.h`; `native_lfo_controls.h`, `native_lfo_editor.h`, `native_lfo_detail.h`, `native_lfo_pick.h`.

The existing MORE → COPY menu also offers [native clip import](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/en/lfos.md) through the instance’s asynchronous worker; the editor consumes only a matching ticket in the unchanged LFO/preset/shape context. There are no new skin handles.

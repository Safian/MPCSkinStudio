# Macros screen

**Tab:** Macros (`macros`, function key Play, second sub-tab): one tab body. **Hardware capture:** pending; see the [Macros control reference](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/controls/macros.md) and its four linked subviews.

## What it shows

- The sixteen macro cards in two rows of eight, two Q-Link banks per row (`macroCard`, 152 x 274: the vertical dial cell without its caption (`dial.vertical`: 96 px dial, 28 px Bold value), the card name field under it, the target action) with the card name and its underline (`macroNameLine`) under each. Tap the displayed card name to open the native rename keyboard. Its touch area surrounds the label, between the dial value and the target button.
- The targets page of a macro: the shared targets page of every source page (Env, LFO, Filter): the modulation editor `nativeModulationEditor` (owner `Macros`), the shared Labels `Native Targets Title / Count / Empty` and the keyline `Native Targets Keyline` (gated on `kTextGate` 0). ADD TARGET is the shared list button `modSourceAddButton` in the first unused row (the same button as ADD SOURCE of a control's modulation page; LFO and RND keep their own opener in the toolbar). It opens the shared two-level list (destination groups, then their parameters) in the list panel `nativeListPanel`: a parameter row adds the target and ends the list, a tap beside the drawer ends it too (AGENTS.md). The native keyboard (`native keyboard overlay`) renames a macro. The sub pages are gated by the macro sub-page handle.

## Header

The title `MACROS` is the hand-kept header (`Macro Header`, form `macroHeader`).

## Definitions

`skin/defs_macro.json` (4: `macroHeader` (the title, Header form), `macroCard`, `macroSubLevel`, `macroNameLine`); the list modal, the modulation editor and the keyline in `defs_common.json` and `defs_mod.json`.

## Data

Blocks of `shell-mpc/native_ui_params.h`: `kMacroText` (the sixteen card names; `nativetext::MacroLine`), `kMacroSubpage` (exactly 0 on the cards page, 1 while the targets, add-target list or keyboard is open), `kMacroTarget` (sixteen targets), `kModTargets` (the targets page through `NativeModTargets`), `kModBoardControl` + `kListState` (the list through `ChoiceList`), the shared `nativetext::TargetsTitle / TargetsCount / TargetsEmpty`, `kTextEdit` (keyboard context, key, text; `native_text_entry.h`), `kTextGate`. The macro parameters are `macro.1` .. `macro.16`.

## Tab exit and page loading

On leaving the tab (`MacroUi::leftTab`), `publishNativeMacroTargets(false)` disarms the card TARGETS buttons, the targets page (`NativeModTargets::hide`) and the list (`ChoiceList::hide`) are hidden, and `setUiFullOpen(false)` ensures Frame 24 is never asserted on exit. Macro card values, names (`kMacroText`), target counts, and subpage state (`kMacroSubpage = 0`) stay valid in host parameter memory.

## Q groups

MACROS 1-4, 5-8, 9-12 and 13-16 (fixed hardware banks); the targets list: one group per row.

## C++ owners

`shell-mpc/overlay/macro_ui.h`, `macro_names.h`, `mod_rows_page.h` (`ModRowsPage`), `mod_rows_loader.h` (the one loader of its rows), `native_mod_targets_ui.h` (`NativeModTargets`), `native_choice_list.h` (`ChoiceList`); `shell-mpc/ui/macro_card_contract.h`, `shell-mpc/native_text.h`, `native_text_entry.h`, `native_mod_targets.h`.

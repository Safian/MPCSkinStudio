# Screen components of the SynthyBoy skin

One page per screen component. A screen component is what a tab (or a family of tabs) shows: it is built from the shared native components ([../README.md](../README.md)), defined once in `skin/defs_<family>.json` and instantiated by the tabs of `skin/TUI.json`. The skin has 37 tabs and 14 screen components: four repeat over several tabs, ten are one tab body each.

The repeating screens are ONE component each. The tab holds an instance (`Screen`, `Screen Top`, ...) plus the per-tab items (the marker squares, the instance picture, the captions, the background sentinel). The plugin binds the shown oscillator, envelope or LFO to the screen by the view index of the tab (`page::Input::instance`, `shell-mpc/overlay/overlay_layout.json`), so the screen's Parameter handles are the same for every tab of the family. `scripts/validate_synthyboy_skin.py` (`SCREEN_FAMILIES`) checks that each tab of a family holds its screen instances in order.

All choice and content lists use the [shared list contract](https://github.com/Safian/SynthyBoy/blob/main/.agents/skills/synthyboy-skin-lists-ui/SKILL.md#lists).

| Screen component | Tabs (view names) | Definitions file | Picture | Page logic (`shell-mpc/overlay/`) | Q groups (reading order) | Page |
|---|---|---|---|---|---|---|
| `oscScreen` + `oscScreenTop`, two forms | Osc A, Osc B, Osc C, Osc D (`osca`, `oscb`, `oscc`, `oscd`), Noise (`oscnoise`) | `defs_osc.json` | `osc_a.jpg`, `osc_b.jpg`, `osc_c.jpg`, `osc_d.jpg`, `noise.jpg` | `osc_ui.h`, `osc_model.h`, `osc_page.h`, `osc_spec_page.h` | Basic, then the blocks of the bottom band | [osc.md](osc.md) |
| `envScreen` + `envScreenTop` | Env 1 .. Env 6 (`env1` .. `env6`) | `defs_env.json` | `env.jpg` | `env_ui.h` | ADSR, SHAPE, TIME | [env.md](env.md) |
| `lfoScreen` with `lfoScreenTop*` for LFO or `rndNativeControls` and `rndScreenTop3` for RND | LFO 1 .. LFO 10 (`lfo1` .. `lfo10`), RND 1 .. RND 4 (`rnd1` .. `rnd4`) | `defs_lfo.json` | `lfo.jpg`, `rnd.jpg` | `lfo_ui.h`, `lfo_layout.h` | RATE, TIMING, MOTION, KEY FOLLOW, SHAPE; RANDOM, TRIGGER | [lfo.md](lfo.md) |
| `filterScreen` + `filterScreenTop` | Filter 1, Filter 2 (`filter1`, `filter2`) | `defs_filter.json` | `filter.jpg` | `filter_ui.h`, `filter_geometry.h` | MAIN, TRACK, OUT, FORMANT | [filter.md](filter.md) |
| Note and Velo curve screens (tab bodies) | Note, Velo (`filternote`, `filtervelo`) | `defs_filter.json`, `defs_mod.json` | none | `filter_ui.h`, `scalar_curve_ui.h` | EDIT, LEGATO AND GRID | [filter.md](filter.md) |
| Play (tab body) | Play (`play1`) | `defs_play.json` | `play.jpg` | `play_view.h`, `play_osc.h`, `play_env_lfo.h` | oscillator Basic, envelope ADSR, LFO RATE, a fourth group | [play.md](play.md) |
| Macros (tab body) | Macros (`macros`) | `defs_macro.json` | `macros.jpg` | `macro_ui.h` | MACROS 1-4, 5-8, 9-12, 13-16 | [macros.md](macros.md) |
| Mixer (tab body) | Mix (`mixer`) | `defs_mixer.json` | `mixer.jpg` | `mixer_ui.h` | the ten LEVEL faders, banks of four | [mixer.md](mixer.md) |
| FX (tab body) | FX (`fx`) | `defs_fx.json` | `fx.jpg` | `fx_ui.h`, `fx_editor_model.h` | the rows of four values of the open effect | [fx.md](fx.md) |
| Mod (tab body) | Mod (`mod`) | `defs_mod.json` | `mod.jpg` | `mod_ui.h`, `mod_model.h`, `mod_rows_page.h` | matrix groups, slot page, targets rows | [mod.md](mod.md) |
| Master (tab body) | Master (`master`) | `defs_master.json` | `master.jpg` | `master_ui.h` | OUTPUT, PITCH, VOICES, GLIDE | [master.md](master.md) |
| Tuning (tab body) | Tuning (`tuning`) | `defs_tuning.json` | none | `master_ui.h` | SCALE, TUNING, MPE, MPE Y | [master.md](master.md) |
| Voice (tab body) | Voice (`voice`) | `defs_voice.json` | `voice.jpg` | `voice_ui.h` | STEP, RANDOM, SCALING, TARGETS | [voice.md](voice.md) |

The tab names are the `tabName` values of `skin/TUI.json`; view IDs, `tabOriginY`, the marker squares and the region of every view are in `shell-mpc/overlay/overlay_layout.json`. Pictures are `docs/screens/<name>.jpg` (relative to this folder: `../../screens/<name>.jpg`); a page listed as `none` has no current capture yet. Definitions used by several families (the modulation editor, the targets title and keyline, the compact Play dial family, the picker list rows) are in `defs_common.json`.

## What every page of this folder states

- **Handles by role**: the screen binds named native UI handles from `shell-mpc/native_ui_params.h`. Resolve their indices through the [host parameter map](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/host-parameters.md).
- **Q-Link mapping**: the [display contract](../../../shell-mpc/ui/AGENTS.md#rules-that-must-hold) defines device policy. Each screen lists the values its model maps to the 16 slots through `q_router.h` and `q_publish.h`.
- **Gates and paint order**: see the [skin rules](https://github.com/Safian/SynthyBoy/blob/main/.agents/skills/synthyboy-skin-lists-ui/SKILL.md#skin-rules-measured-on-the-device).

- **The page model**: the C++ files `shell-mpc/overlay/*_ui.h` and `*_model.h` hold the parameter rows, the Q tables, the geometry and the native bridge; the controls themselves are native components.
- **Page-loading and tab exit**: whether leaving the tab retains a read-only display cache (`suspend()`, e.g. Osc, Mod, Voice, Master) or tears down native handles on exit.

## Shared modulation editor and list opener contract

- The main page and the shared `nativeModulationEditor` select mutually exclusive steps of `kModTargets + targets::kView` whenever their opaque grounds overlap. Gate the entire main-page layer, not just the individual controls inside it. Page markers stay above the main-page ground. The skin validator checks the expanded paint order and inherited gates of every tab (`find_modulation_editor_covers`).
- Keep one list recipe and one list container. Bind both `Data` and `ListOpen` to their matching concrete handles at the singleton instance; use remapped handles only for reusable instances that need them. Put the list opener at the tab level when a one-off header would otherwise add an unnecessary remapping layer. Both Mod group selectors follow this pattern.
- An acceptance test for a subpage checks its real header/controls in the host image, not only its page ID. An acceptance test for a list checks the published rows **and** the visible drawer, then dismisses it without changing engine parameters. The XL cases in `scripts/xl-ui-test/cases.json` cover the LFO, RND, Env and Mod group flows.

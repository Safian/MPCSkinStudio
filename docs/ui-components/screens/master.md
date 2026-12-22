# Master and Tuning screens

Two tab bodies of the Master function key (third sub-tab: [voice.md](voice.md)). The sub-tab Master is the MAIN side and Tuning the TUNING & MPE side of the page model (view `master`, index 1 and `tuning`, index 2; no side buttons). **Picture:** `../../screens/master.jpg` (Master); Tuning has none.

## Master (`master`)

**Header:** the header's title `MASTER` (`Master Header`, form `masterHeader`).

Four control groups (each a group header: the caption and a keyline to the right edge of the group's controls, no card; `group` rows of `panel.skin_block_cards`): OUTPUT (`masterNativeBlock_output`, 8 66 756 252: VOLUME, STEREO SPREAD, STEREO ROUTING, voice override selector, NO SMOOTHING, OVERSAMPLE 4X, output limiter, clip indicator buttons, peak meters `masterNativeOutputMeters`, QUALITY caption), PITCH (`..._pitch`: TUNE, TRANSPOSE, BEND RANGE up / down or the linked single range, LINK), VOICES (`..._voices`: POLYPHONY, LEGATO, POLY LEGATO, PHASE LEGATO, VELOCITY TRACK, SAME NOTE, STEAL PRIORITY, PAD PRESS with PAD amount, voice meter `masterNativeVoiceMeter`), GLIDE (`..._glide`: TIME, SLOPE, ALWAYS, SCALED, curve frame `masterGlideFrame` with the film strip `Image` `Master Glide Curve` over it, bound to `master.portamento.slope`: [../voice-displays.md](../voice-displays.md), component `components/native/glide_curve`). The plugin draws nothing on this page: no element of it is plugin-drawn, so `MasterUi::draw` is empty (as `MixerUi::draw`) and the page keeps only its marker covers, Q groups and native bridge. Hidden controls: BEND DOWN while LINK is on (the linked range replaces the pair), the PAD amount while PAD PRESS is off. Definitions: `skin/defs_master.json` (32).

## Tuning (`tuning`)

**Header:** the hand-kept header (`Tuning Header`, form `tuningHeader`): the title `TUNING & MPE` and the scale-input toggle (cell `tuningHeaderScale`).

Three control groups (group headers as on the Master side): SCALE (`masterNativeBlock_scale`: type, key, mode selectors and the scale input button), TUNING (A tuning, scale selector, MTS-ESP, MTS NOTE-ON), MPE (MPE on, bend range, XYZ to Macros, Y to wheel, BEND to X, Y bipolar: gated off while MPE is off, with `NativeInactive` twins). Definitions: `skin/defs_tuning.json` (28).

## Data

Blocks of `shell-mpc/native_ui_params.h`: `kMasterOutput` (`master::kOutputFields`), `kMasterScaleInput`, and `kMasterView` (`master::View`: Hidden, Main, Tuning; `native_master_controls.h`; it has no host index, the skin cannot bind it). Both `Master` and `Tuning` tabs bind their root controls directly to always-valid engine, shell, meter, and scale-input handles without a cross-tab view gate (`Tuning Header` `HdrView` binds to the root frame gate `RangedEnabling/0/18/33/` on the host parameter `Overlay Instance`). On the plugin side, `MasterUi` still calls `setNativeMasterView` / `leaveNativeMasterView` so the plugin (`nativeMasterView`, `synthyboy_mpc_param_write.inc` and `synthyboy_mpc_native_report.inc`) gates `Limiter`/`ClearClip`/`scaleInput` writes and `PeakL..VoiceCount` output updates only when the corresponding tab is active.

## Tab exit and page loading

Both `Master` and `Tuning` tabs bind their root controls directly to always-valid engine, shell, meter, and scale-input parameters without a cross-tab `kMasterView` gate, preventing blank intermediate frames on entry. On `leftTab` (`shell-mpc/overlay/master_ui.h:187-191`), `leaveNativeMasterView` preserves `nativeMasterSkinPanel` in `synthyboy_mpc_instance_state.inc` (`publishMasterView`) (retaining the read-only panel state for host paint) while setting `nativeMasterView = Hidden` to disarm writes.

## Q groups

Master side: OUTPUT, PITCH, VOICES, GLIDE (VOICE OPTS and LINK are touch only). Tuning side: SCALE, TUNING, MPE, MPE Y. Hidden controls are no members.

## C++ owners

`shell-mpc/overlay/master_ui.h` (rows, nine Q groups, rules, native bridge, meters); `shell-mpc/ui/master_native_layout.h`, `shell-mpc/native_master_controls.h`.

# FxDisplay

> Bound to SynthyBoy's effect types: `fx_display.h` includes `synthyboy/fx_types.h` (`kFxTypeEq`, `kFxTypeCompressor`, `kFxTypeDelay`, `kFxTypeFilter`, `kFxTypeDistortion`, `kFxTypeReverb` ...). To reuse it, replace `kindOfType()` (the map from your effect type to a `Kind`) and the types the models know; the models themselves (`bandDb`, `compOut`, `shape` ...) are plain functions.

## What it is
The picture of what an effect does, from the parameters of the selected slot, drawn with thin smooth lines: the EQ frequency response, the compressor transfer curves, the echoes of a delay, the response of an FX filter, the waveshaper curve of a distortion (thick curve, dashed faint identity diagonal, and the area between them with a faint fill, so a curve at 0 dB drive still shows what it does). Effects without a display (and the splitters) get none: the editor gives their knobs the room. Every effect type of the pool now has one: `kindOfType()` maps all 13 (`Eq`, `Compressor`, `Delay`, `Filter`, `Distortion`, `Reverb`, `Chorus`, `Flanger`, `Phaser`, `HyperDim`, `Utility`, `Bode`, `Convolve`); the splitters map to `Kind::None`.

The graphs are parameter-driven models, not live audio measurements. Utility displays the native digital Butterworth HP/LP cascade, including the precise bypass thresholds and complex dry/wet blend, before stereo effects and level. The mono-bass marker, width/pan bar and polarity indicator are separate illustrations; they are not included in the filter curve. The filter-only response is checked against native impulse responses in the FX display tests; the classic imported Utility variant is not modelled. Bode illustrates the native direct sidebands of a fixed harmonic input: frequencies shift by SHIFT × RANGE, while DIRECTION and WIDTH distribute their gains across the two channels. BALANCE changes the feedback path, not the direct sidebands; feedback, blur, folded negative frequencies and classic imported variants are not drawn. Flanger and Phaser instead show frozen-phase native small-signal response models evaluated at one eighth of an LFO cycle. Their left and right curves reflect the stereo phase offset, and the sample rate follows the engine. A moving LFO, native gain compensation, nonlinear saturation and classic imported effect variants are outside these models.

Response-model details:
- EQ: `bandDb (band, EqBand, f, law, fs)` is the response of the engine's equalizer (`core/engine/fx/fx_eq.h`) in both laws: STATE VARIABLE (the trapezoidal section, exactly the analog section at s = j tan (pi f / fs) / tan (pi fc / fs), Q = 0.5 + 15.5 r^3, the shelf / bell weights from A = 10^(gain / 20)) and COOKBOOK (Q = 0.4 + 1.7417 r^3 for a shelf, 0.1 + 18.9053 r^4 for the others). Measured against the engine's impulse response: within 0.05 dB for every mode. A band's dot stands at its gain in a gain mode (shelf, peak) and on the curve otherwise.
- Compressor: `compOut (band, x, mode, mix)`: the upward stage under the lower threshold (lowerRatio of the distance), the downward stage above the upper one (upperRatio of it; both at once where the thresholds cross), Limit: the ceiling at the upper threshold, then the make-up gain and the linear dry / wet mix; thresholds clamped to -120 .. +12 dB like the engine. The axis is the PEAK of a steady tone: the limiter holds the peak, and the envelope of the Compress mode (a mean square with a faster attack than release) holds a 1 kHz sine 2.4 dB above its RMS at the default times (measured; an RMS axis was 0.7 to 1.5 dB off). Measured: within 0.36 dB (Compress and Limit, one band, -60 to -3 dB).
- Reverb: the relative wet decay target uses the native algorithm's actual decay law, pre-delay and nominal onset; the low/high curves estimate shelf attenuation per mean tank circulation and the markers locate the native early-reflection taps. It shares the engine's model constants in `synthyboy/reverb_model.h`. The time axis scales to the decay, the vertical scale is dB, and inaudible wet curves are omitted. Imported Hall uses the existing fitted fall target; imported Vintage has a separate tank and is explicitly shown as model unavailable. This is not a measured impulse response: modulation, diffusion, tone cuts, width, gain compensation and exact waveform are outside the target.
- Chorus: the upper plot shows native stereo tap delay trajectories (two taps per channel per voice pair), including the extra read-before-write sample, base delays, phase offsets, depth and tempo-resolved rate. The lower plot shows the fixed-phase native small-signal frequency response, with independent cubic delay loops, signed feedback, band filtering and equal-power dry/wet blend. The native sample rate is used. It omits the moving LFO, level and rack gain compensation, nonlinear limiter, fast-sine approximation and classic imported variant (explicitly marked unavailable); the native frozen response is checked against DSP impulses.
- Hyper/Dimension: native nominal tap timing and signed stereo gains on a common 0–40 ms axis, with 0–7 Hyper voices and their actual detune excursion, four Dimension taps and the dry coefficient. Shared DSP timing and gain helpers drive the graph; zero mix omits the corresponding taps. It is the mono-input basis before level/rack gain compensation, not live modulation: Dimension's amplitude movement is outside the model; the classic imported variant is explicitly marked unavailable.
- Convolve: the loaded IR's actual stretched and capped duration determines the time axis, with tempo-resolved pre-delay. The graph shows the scalar wet gain from the quantised attack/decay laws, IR gain and native/classic mix, at the engine rate. It shares the shaping and frame-count model in `synthyboy/convolve_shape.h` with the engine. With no IR selected or no loaded content it displays that state instead. It is not the selected waveform: tone, damping, minimum phase, peak normalisation and output LEVEL trim are outside the model.
- Flanger: the fractional native delay is the Catmull-Rom read with the engine's extra sample of read-before-write latency, recirculated through the signed feedback and combined with the native half-range equal-power mix. At zero feedback the dry/delayed sum still has comb notches.
- Phaser: the cascade of twelve trapezoidal all-pass sections uses the real semitone sweep and spread; BLEND crossfades the taps after 4, 8 and 12 sections. The small-signal model includes the one-sample feedback path and its bandpass. Both models are compared to frozen native DSP impulse responses in `test_fxopt_display_response.cpp`, at two sample rates, multiple feedback and blend settings. Feedback magnitude is bounded below unity to keep the graph finite at the ends of its knob.
- Delay: `delayEchoes (state, span, out)`: the echoes of a click on both inputs through the engine's network of the style (Mono and Stereo: each line into itself; Ping pong: the right input and line into the left line, the left input and the fed back left line into the right one; Mid ping pong: the mono sum into the right line, the right line into the left one, whose time is the sum of both; Tap -> delay: the tap of the mono sum feeds a delay that repeats itself, both on both outputs), the times scaled by OFFSET L / R. Measured: every echo of the five styles in time, side and strength (the loop band wide open), and no other.

## Header and types
`shell-mpc/ui/fx_display.h`: `FxDisplay`, `FxDisplay::Kind { None, Eq, Compressor, Delay, Filter, Distortion, Reverb, Chorus, Flanger, Phaser, HyperDim, Utility, Bode, Convolve }`, `EqBand`, `EqState`, `CompBand`, `CompState`, `DelayState`, `FilterState`, `DistState`, `ReverbState`, `ChorusState`, `FlangerState`, `PhaserState`, `HyperDimState`, `UtilityState`, `BodeState`, `ConvolveState`.

## State fields
Public members of `FxDisplay`:
| Member | Content (defaults) |
|---|---|
| `kind` | `Kind::None` |
| `eq` | `EqState { low, mid, mid2, high, law 0, sampleRate 48000 }`, each `EqBand { used true, mode 0, freq 1000, gainDb 0, resonance 30 }` |
| `comp` | `CompState { band[3], bands 0 (multiband), activeBand 1, mode 0 (Compress / Limit / Peak), mix 1 }`, `CompBand { lowerThr -40, upperThr -20, lowerRatio 0, upperRatio 0.5, gainDb 0 }` |
| `delay` | `DelayState { timeMs1 300, timeMs2 300, feedback 0.4, style 1, offsetL 1, offsetR 1 }` (0 mono, 1 stereo, 2 ping pong, 3 mid ping pong, 4 tap to delay) |
| `filter` | `FilterState { db (const float*), n, cutoffHz 1000 }` (dB at 20 Hz to 20 kHz, log axis) |
| `dist` | `DistState { type, driveDb, mix 1, inLevel -1 }` (`inLevel` < 0 = not known) |
| `reverb` | `ReverbState { predelayMs 0, decayMs 1500, dampDb -1, size 0.5, mix 0.25, erSize 0.5, feedback 0.5, lowDampDb 0, lowCutHz 20, sampleRate 48000, type 0, room 2, classic false }` |
| `chorus` | `ChorusState { voices 4, rateHz 0.4, depth 0.5, feedback 0.4, delay1Ms 2, delay2Ms 8, cutoffHz 260, spread 1, mix 0.5, sampleRate 48000, classic false }` |
| `flanger` | `FlangerState { centerHz 330, depth 0.5, feedback 0.5, phaseDeg 120, mix 0.5, sampleRate 48000 }` |
| `phaser` | `PhaserState { centerHz 2000, depthSt 24, depth2St 0, blend 0.5, feedback 0.5, phaseDeg 120, mix 0.5, sampleRate 48000 }` |
| `hyperDim` | `HyperDimState { unison 4, detune 0.5, hyperMix 0.5, dimSize 0.5, dimMix 0, classic false }` |
| `utility` | `UtilityState { width 1, pan 0, hpfHz 20, lpfHz 20000, monoFreqHz 120, mix 1, sampleRate 48000, monoBass, polL, polR }` |
| `bode` | `BodeState { shift 0, rangeHz 100, dir 1, balance 0, feedback 0, mix 0.5, width 1 }` |
| `convolve` | `ConvolveState { predelayMs 0, attackMs 0, decay 1, size 0.5, irGainDb 0, mix 0.3, sourceFrames 0, sourceRate 0, sampleRate 48000, irSelected false, classicLaw false, classicMix false }` |
| `title` | `char[24]` |
Set the kind with `setKind (kind, name)` or `setKindFromType (fxType)` (uses `kindOfType`). Static helpers: `bandDb (band, EqBand, f, law, fs)`, `compOut (CompBand, x, mode, mix)`, `delayLines (DelayState, left, right)`, `delayEchoes (DelayState, spanMs, Echo*)`, `shape (type, driveDb, x)`; `kPoints` 192, `kMaxDelayEchoes` (`fx_displays/delay.h`).

## Size
`minSize()` 200 x 120. The FX editor places the graph in the shared aperture described by [FX PANEL](fx_panel.md). Splitters use band lanes instead.

## Touch and knob behaviour
None (a state in, a picture out). The knobs around it edit the values.

## Q-Link
Not a Q member.

## Options and variants
Kinds as above. Drawing paths: Reverb has its own framed plot; Chorus, HyperDim, Bode and Convolve draw into a `compact` rect (inset 14 px, title line on top); Eq, Compressor, Delay, Filter, Distortion, Flanger, Phaser and Utility use `plotRect()` (44 px left for the dB / Hz labels). The Flanger and Phaser draw the bounded logarithmic magnitude of their frozen native response from centre, depth, feedback, mix, stereo phase and sample rate; the Utility draws the HPF / LPF passband above a width and pan bar. The compressor draws three bands in three colours in the multiband case. Draw Distortion input-level marks with `drawLive(sb)` after the page’s cached cells. The transfer curve stays in `draw(sb)`.

## Minimal example
```cpp
FxDisplay d;
d.place ({ 20, 200, 1240, 176 });
d.setKind (FxDisplay::Kind::Delay, "DELAY");
d.delay.timeMs1 = leftMs;  d.delay.timeMs2 = rightMs;   // tempo sync already turned into ms
d.delay.feedback = fb;     d.delay.style = style;
d.draw (sb);
```

## Used on
`FxEditorModel::display` (`shell-mpc/overlay/fx_editor_model.h`), filled in `shell-mpc/overlay/fx_ui.h` (`plainOfKey` reads the native controls; `displayParamOfKey` also reads hidden algorithm flags from the fixed module or selected pool descriptor; Convolve uses the prepared content snapshot for IR duration). It draws inside the FX effect panel ([fx_panel.md](fx_panel.md), [screens/fx.md](screens/fx.md)). It draws in one `ui::Cell`, so the overlay can skip redraws while the parameters are static (plan 4.3; only the Distortion `drawLive` marks tick). Picture: `docs/screens/fx.jpg`.

## Limits and pitfalls
- The filter response comes from the engine: the owner computes it (`synthyboy::FilterResponse`) and passes `db`; it must stay valid during `draw`.
- A tempo-synced delay time must be turned into milliseconds by the owner.
- The EQ, compressor and delay models are this engine's (see above); with another engine, replace them, or the picture lies.
- The delay display leaves out the loop band pass and the soft limit of the feedback path: with a narrow loop band a bright sound decays faster than the dots show (the timing and the first echo stay exact).
- The compressor curve is static: the attack and release, and the crossovers of the multiband mode, are not in it.

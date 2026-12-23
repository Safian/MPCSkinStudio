# Multiwave engine implementation

The engine implements [`IEngine`](../include/synthyboy/engine.h). See [architecture](../../docs/ARCHITECTURE.md) for signal flow, state and real-time contracts.

| Directory | Ownership |
| --- | --- |
| `dsp/` | Control grid, power and pan laws, smoothing, random numbers and math |
| `osc/` | Wavetable bank, unison, warp, morph, decoded content and adapters for the sample-based oscillator types |
| `env_lfo/` | Six-stage envelopes and standard/random LFO evaluation |
| `matrix/` | Slot and auxiliary-source evaluation, destination laws and modulation |
| `voice/` | Voice lifecycle, tuning, parameter setup, oscillators, filters and routing |
| `fx/` | Effect modules, shared instance pool, racks, splitters and latency compensation |
| `engine.*` | Instance events, voice allocation, control grid and master output |
| `engine_support.*` | Parameters implemented by the engine |

## Timing

Control events use the absolute sample grid. Envelopes, LFOs and matrix advance every 32 samples and interpolate audio-rate pitch, level, pan and cutoff between updates. Host block subdivision does not change this grid. The engine reads the parameter snapshot at the start of `process()`. See `output_does_not_depend_on_the_block_size` and the [time, allocation and parity tests](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/testing.md).

## Content and effect processing

Use the [content store contract](../../docs/ARCHITECTURE.md#5-content-packs) for state and decode. The audio thread announces the immutable content it reads; reclamation waits until a set is neither current nor announced. A type change of a sample-based `LibOsc` fades between players. Voice pool allocation and wavetable storage are described in [platform memory](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/platform-key61.md).

Every `FxModule` uses the same DSP from the fixed chain slot or the shared `FxPool`. Convolve builds on the helper thread from an installed impulse. Compensation delays in `fx_latency.h` align the mixer paths for Bode and the limiter. See the [FX budget](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/fx-budget.md) and [effect tests](https://github.com/Safian/SynthyBoy/blob/main/core/tests/test_fx_common.h) (`test_fx_*.cpp`).

## Engine readouts for display

- [FilterResponse](../include/synthyboy/filter_response.h) measures an impulse through the actual `FilterUnit` with `fillFilterSettings`, then FFT. Subscribe with `readoutIndices` and `IEngine::setReadoutTargets`, read the latest live cutoff and resonance with `copyReadout`, and pass optional live values plus the parameter snapshot to `compute()` on the display thread. Unset optional values use the knob. Without an active voice the values reflect sources available at rest. CLI: `synthyboy_filter_response PRESET.sbpreset [--filter 2] [--points N]`.
- [LfoDisplay](../include/synthyboy/lfo_display.h) uses the same `lfoShapeAt` as the voice. Use note-relative time on the graph and `LiveValues::lfoPhase` for the cursor. Env stage and progress are `envFineStage` and `envFineFraction`.
- [OscCycle](../include/synthyboy/osc_cycle.h) renders a cycle with `WtOsc`. Subscribe to its targets for live frame, warp and morph. See [display parity tests](https://github.com/Safian/SynthyBoy/blob/main/core/tests/test_displays.cpp).

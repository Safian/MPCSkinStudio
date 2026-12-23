# Audio quality gates

What is current for the MPC product: the tier table (what each quality tier caps or bypasses). The measurements of earlier engines are not kept here; the DSP facts are in [dsp-knowledge](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/README.md), the numbers in [PERFORMANCE.md](PERFORMANCE.md).

## Tiers and the modules

The core has three per-instance tiers defined by [`qualityForTier`](../core/include/synthyboy/quality.h). The MPC shell applies a [device profile](https://github.com/Safian/SynthyBoy/blob/main/docs/MPC.md#quality-profile-per-device) on top. Tiers cap or bypass processing without changing saved parameters. The low tier uses the [FX cost budget](https://github.com/Safian/SynthyBoy/blob/main/docs/dsp-knowledge/fx-budget.md).

### Tier defaults

| Module | low (Key 61) | medium (between) | high (XL) | Test |
|--------|-----------------|----------------|----------------|------|
| Voices / unison per oscillator | 8 / 4 | 16 / 8 | 32 / 16 | `test_engine`, `test_synth_engine` |
| Oversampling, wavetable interpolation | 1x, linear | 2x, linear | 2x, spectral | `test_engine` |
| Sample oscillator | 4-tap, oversampling 1 | 8-tap | 16-tap with mip blending | `synthyboy_test_sampleosc` |
| Filter models (27 models, classic + wavetable-synth class) | runs | runs | runs | `test_synth_engine`, `synthyboy_test_filters_extra` |
| Mix routing (buses and DIRECT) | runs | runs | runs | `test_synth_engine` |
| Effects (all 16 enabled, including racks and splitters) | chain-order budget | unlimited | unlimited | `test_fx`, `test_synth_engine` |
| Tuning, key scale, MPE, curves, custom LFO shapes, oscillator mapping | no tier dependence | | | `test_engine` |

For the economy algorithms and how they affect sound, see [low-tier sound differences](https://github.com/Safian/SynthyBoy/blob/main/docs/MPC.md#sound-differences-at-tier-low).

// SynthyBoy - engine: wavetable oscillator with unison and warps (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "../dsp/util.h"
#include "../dsp/simd.h"
#include "../dsp/section_timing.h"
#include "classic_wt_output.h"
#include "classic_unison_opening.h"
#include "classic_unison_law.h"
#include "morph.h"
#include "warp.h"
#include "warp_adaa.h"
#include "wavetable_bank.h"
#include "synthyboy/aa_switch.h"
#include "synthyboy/measure_switch.h"

namespace synthyboy
{
namespace synth
{
/** The effective (modulated) values of an oscillator at the end of a control period. */
struct OscTick
{
    // The fields are ordered so that the struct has no padding bytes (pointers, then the 4 byte fields, then the bools and explicit padding): a byte compare of two ticks then
    // compares exactly their fields (WtOsc::update ()).
    const Wavetable* wt = nullptr;
    const float* remap = nullptr;         // the drawn remap curve of the oscillator for the warps Remap 1 .. 4 (257 points) or null (identity)
    float semis = 69.0f;                  // pitch in MIDI semitones (fractional) without the unison offsets
    float frame = 0.0f, frameSpread = 0.0f; // 0 .. 1, -1 .. 1
    float level = 0.0f, pan = 0.0f, panRight = 0.0f; // amplitude (linear), -1 .. 1 (left lane, right lane of the pan)
    int voices = 1;
    float detuneSemis = 0.0f;             // offset of the outermost voice (range * detune)
    float curve = 0.0f;                   // detune curve (power scale parameter)
    int mode = 0;                         // unison mode
    int stack = 0, stackRepeat = 0;       // stack style
    float blendShape = 0.0f;
    float spread = 1.0f, blend = 1.0f;    // 0 .. 1
    int law = 0;                          // unison law: 0 modern wavetable synth, 1 classic wavetable synth
    int warp[2] = { 0, 0 };
    int warpSrc[2] = { -1, -1 };          // index in the cross list of the modulator of each slot (set by update ())
    float warpAmount[2] = { 0, 0 }, warpPhase[2] = { 0, 0 }, warpSpread[2] = { 0, 0 };
    float startPhase = 0.0f;              // only used when a note starts
    int morphType = 0;                    // oscN.morph.type
    float morphAmount = 0.0f, morphSpread = 0.0f; // 0 .. 1, -1 .. 1
    bool active = false;
    bool jump = false;                    // quality.no_smoothing: the period's values apply at once (no ramp from the previous period)
    bool oversample = false;              // run 4x oversampled even without a warp (ultra quality)
    bool smooth = false;                  // oscN.smooth_interp: blend the neighbouring frames (off: the frame steps, with a short cross-fade)
    bool shareMorph = false;              // tier low only: all unison voices share one morph cycle (no morph spread across them)
    bool lowWarp = false;                 // economy group Warp (tier low): a warp runs 2x oversampled with a 32 tap decimator instead of 4x with the two stage decimator
    bool lowMorph = false;                // economy group Morph (tier low): the spectral morph is rebuilt every 512 samples, from a transform of half the size
    bool fastMath = false;                // economy group Math (tier low): the warps use the cheaper forms of dsp/fastmath.h
    bool scalarWarp = false;              // measurements (setSavingsOff, kSavingVectorWarp): the oversampled samples one by one also where the four lane form exists
    bool blendLevels = false;             // tier high: an unwarped, unmorphed table read cross-fades the two adjacent band limit levels (Wavetable::levelBlend) instead of switching
    bool exactBand = false;               // imported plain table (tier high): the cycle read is built to the exact harmonic count of the pitch (buildBandCycle), not taken from a mip level
    bool padding[5] = {};                 // explicit: 11 bools + 5 = 16 bytes, so that the size is the sum of the fields on 32 and 64 bit
};
static_assert (sizeof (OscTick) == 2 * sizeof (void*) + 30 * 4 + 16, "OscTick must not have padding bytes (WtOsc::update compares ticks as bytes)");

/** True if every field of the two ticks is equal (floats compared as values: a NaN is never equal, which only costs the shortcut). */
inline bool sameOscTick (const OscTick& a, const OscTick& b) noexcept
{
    return a.wt == b.wt && a.semis == b.semis && a.frame == b.frame && a.frameSpread == b.frameSpread && a.level == b.level && a.pan == b.pan && a.panRight == b.panRight
        && a.voices == b.voices && a.detuneSemis == b.detuneSemis && a.curve == b.curve && a.mode == b.mode && a.stack == b.stack && a.stackRepeat == b.stackRepeat
        && a.blendShape == b.blendShape && a.spread == b.spread && a.blend == b.blend && a.law == b.law && a.warp[0] == b.warp[0] && a.warp[1] == b.warp[1]
        && a.warpSrc[0] == b.warpSrc[0] && a.warpSrc[1] == b.warpSrc[1] && a.warpAmount[0] == b.warpAmount[0] && a.warpAmount[1] == b.warpAmount[1]
        && a.warpPhase[0] == b.warpPhase[0] && a.warpPhase[1] == b.warpPhase[1] && a.warpSpread[0] == b.warpSpread[0] && a.warpSpread[1] == b.warpSpread[1]
        && a.startPhase == b.startPhase && a.active == b.active && a.remap == b.remap && a.morphType == b.morphType && a.morphAmount == b.morphAmount
        && a.morphSpread == b.morphSpread && a.oversample == b.oversample && a.smooth == b.smooth && a.lowWarp == b.lowWarp && a.lowMorph == b.lowMorph && a.fastMath == b.fastMath && a.scalarWarp == b.scalarWarp && a.shareMorph == b.shareMorph
        && a.blendLevels == b.blendLevels && a.exactBand == b.exactBand;
}

/** Hermite interpolation of the four samples x[-1], x[0], x[1], x[2] at x[0] + f. */
inline float hermite (const float* x, float f) noexcept
{
    const float c1 = 0.5f * (x[1] - x[-1]);
    const float c2 = x[-1] - 2.5f * x[0] + 2.0f * x[1] - 0.5f * x[2];
    const float c3 = 0.5f * (x[2] - x[-1]) + 1.5f * (x[0] - x[1]);
    return ((c3 * f + c2) * f + c1) * f + x[0];
}
inline float hermite (const float* x, float f, float /*scale*/) noexcept { return hermite (x, f); }

/** Hermite interpolation of four int16 samples x[-1], x[0], x[1], x[2] at x[0] + f, converting to float and multiplying by `scale` once. */
inline float hermite (const int16_t* x, float f, float scale) noexcept
{
    const float xm1 = static_cast<float> (x[-1]);
    const float x0  = static_cast<float> (x[0]);
    const float x1  = static_cast<float> (x[1]);
    const float x2  = static_cast<float> (x[2]);
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return (((c3 * f + c2) * f + c1) * f + x0) * scale;
}

/** Kaiser windowed sinc low pass of N taps, `cutoff` in cycles per sample of the oversampled signal, normalised to unity gain at DC. */
template <int N>
struct DecimatorTaps
{
    float c[N];
    DecimatorTaps (double cutoff, double beta)
    {
        auto bessel0 = [] (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        double total = 0.0;
        double tmp[N];
        for (int i = 0; i < N; ++i)
        {
            const double x = i - 0.5 * (N - 1);
            const double sinc = std::fabs (x) < 1.0e-9 ? 2.0 * cutoff : std::sin (2.0 * 3.14159265358979323846 * cutoff * x) / (3.14159265358979323846 * x);
            const double r = 2.0 * i / (N - 1) - 1.0;
            tmp[i] = sinc * bessel0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / bessel0 (beta);
            total += tmp[i];
        }
        for (int i = 0; i < N; ++i)
            c[i] = static_cast<float> (tmp[i] / total);
    }
};

struct WtOscLaneTest; // core/tests/test_warp_lanes.cpp
struct WtOscOptTest;  // core/tests/test_wt_osc_opt.cpp
struct WtOscSavingsTest; // core/tests/test_wt_osc_savings.cpp
struct WtOscStorageTest; // core/tests/test_wavetable_storage.cpp

class WtOsc
{
    friend struct WtOscLaneTest;
    friend struct WtOscOptTest; // core/tests/test_wt_osc_opt.cpp
    friend struct WtOscSavingsTest; // core/tests/test_wt_osc_savings.cpp
    friend struct WtOscSharedDecimTest; // core/tests/test_wt_osc_shared_decim.cpp
    friend struct WtOscStorageTest; // core/tests/test_wavetable_storage.cpp

public:
    static constexpr int kMaxVoices = 16;
    /** Tests only: run the code as it was before the optimisations (the same output, slower). */
    void setReference (bool on) noexcept { reference_ = on; }
    /** Tests and measurements: off = tier low reads both morph cycles also where the weight of the new one is exactly 1 (the bit identical form; on, the default, is within 3 * 2^-24 of the sample, see render ()). */
    void setLowMorphSingleCycle (bool on) noexcept { lowMorphSingle_ = on; }
    /** Tests only: the length of the crossfade of a table switch in samples, a multiple of kControlPeriod (default kTableSwitchFadeSamples); 0 = the tables switch at the period boundary without a crossfade. */
    void setTableFadeSamples (int samples) noexcept { tableFadeSamples_ = std::max (0, samples / kControlPeriod) * kControlPeriod; }
    /** Tests only: off = every unison voice of the oversampled (warped) path runs its own decimator, the code before the shared decimation (docs/dsp-knowledge/antialiasing.md). */
    void setSharedDecimator (bool on) noexcept { sharedDecimator_ = on; }
    /** Tests and measurements only: 0 = a voice whose gain ramps inside the call keeps its own decimator (the form before the second step), 1 = the product (ramping
        voices are shared where the plan of the render call says it is less work), 2 = shared whenever a voice ramps (to measure where the plans cross). */
    void setSharedDecimatorRamps (int mode) noexcept { sharedDecimatorRamps_ = static_cast<uint8_t> (mode); }
    /** Tests and measurements only: off = the exact 4x decimator (tiers medium / high) runs its sequential sums per output also where the transposed runs exist (pre19Run (), post64Run ()). The same bits. */
    void setDecimatorRuns (bool on) noexcept { decimatorRuns_ = on; }
    /** Tests and measurements only: the band limit of the table read of the 4x form as a factor of the host rate (0: the product's, warpBandLimit ()). */
    void setBandLimitFactorForTest (double factor) noexcept { bandLimitTest_ = factor; }
    /** Fast path (kSavingOscSimple): off = single-voice, unwarped, unmorphed, static-frame oscillators take the general renderPlain path. */
    void setSimpleFast (bool on) noexcept { simpleFast_ = on; }
    bool isMorphActive() const noexcept { return morphActive; }
    void clearMorphInactive() noexcept { morphAge = 0; }
    uint64_t simpleRenderCalls() const noexcept { return simpleCalls_; }
    uint64_t nonSimpleRenderCalls() const noexcept { return nonSimpleCalls_; }
    /** The shared decimation of a warped render call pays from this many voices with a constant gain (two decimations replace one per voice). */
    static constexpr int kSharedDecimatorMin = 3;
    static constexpr int kOversample = 4, kTaps = 128;
    static constexpr int kOversampleLow = 2, kTapsLow = 32;
    static inline const DecimatorTaps<128> kDecimator4 { 0.105, 7.5 }; // cycles per sample of the 4x signal
    static inline const DecimatorTaps<32> kDecimator2 { 0.21, 7.5 };   // cycles per sample of the 2x signal
    /** The taps of the 2x decimator in reversed order, so that the dot product with the newest samples runs forwards through memory. */
    struct ReversedTaps
    {
        float c[kTapsLow];
        ReversedTaps()
        {
            for (int i = 0; i < kTapsLow; ++i)
                c[i] = kDecimator2.c[kTapsLow - 1 - i];
        }
    };
    static inline const ReversedTaps kDecimator2Rev {};
    /** The same for the 128 taps of the 4x decimator (used when the warp runs 4x and the Math economy group is on). */
    struct ReversedTaps4
    {
        float c[kTaps];
        ReversedTaps4()
        {
            for (int i = 0; i < kTaps; ++i)
                c[i] = kDecimator4.c[kTaps - 1 - i];
        }
    };
    static inline const ReversedTaps4 kDecimator4Rev {};
    /** sum of taps[i] * x[i] over the 32 taps of the low cost decimator, as four interleaved partial sums (lane j takes the taps 4k + j) added as (s0 + s1) + (s2 + s3): the
        NEON and the scalar version do the same additions in the same order. */
    static float dot32 (const float* x, const float* taps) noexcept { return dotLanes (x, taps, kTapsLow); }
    /** out[k] = dot32 (x + k * stride, taps) for k = 0 .. n - 1: the NEON version does four outputs at a time, so each tap vector is loaded once for four windows and the four horizontal
        sums are one transposed reduction (vpadd: (s0 + s1), (s2 + s3), then their sum, the very additions of dot32 (), in the same order). The same bits as n calls of dot32 (). */
    static void dot32Run (const float* x, int stride, int n, const float* taps, float* out) noexcept
    {
        int k = 0;
#if SB_NEON
        for (; k + 4 <= n; k += 4)
        {
            const float* const x0 = x + k * stride;
            const float* const x1 = x0 + stride;
            const float* const x2 = x1 + stride;
            const float* const x3 = x2 + stride;
            float32x4_t t = vld1q_f32 (taps);
            float32x4_t a0 = vmulq_f32 (vld1q_f32 (x0), t), a1 = vmulq_f32 (vld1q_f32 (x1), t), a2 = vmulq_f32 (vld1q_f32 (x2), t), a3 = vmulq_f32 (vld1q_f32 (x3), t);
            for (int i = 4; i < kTapsLow; i += 4)
            {
                t = vld1q_f32 (taps + i);
                a0 = vaddq_f32 (a0, vmulq_f32 (vld1q_f32 (x0 + i), t));
                a1 = vaddq_f32 (a1, vmulq_f32 (vld1q_f32 (x1 + i), t));
                a2 = vaddq_f32 (a2, vmulq_f32 (vld1q_f32 (x2 + i), t));
                a3 = vaddq_f32 (a3, vmulq_f32 (vld1q_f32 (x3 + i), t));
            }
            const float32x2_t r0 = vpadd_f32 (vget_low_f32 (a0), vget_high_f32 (a0)), r1 = vpadd_f32 (vget_low_f32 (a1), vget_high_f32 (a1));
            const float32x2_t r2 = vpadd_f32 (vget_low_f32 (a2), vget_high_f32 (a2)), r3 = vpadd_f32 (vget_low_f32 (a3), vget_high_f32 (a3));
            vst1q_f32 (out + k, vcombine_f32 (vpadd_f32 (r0, r1), vpadd_f32 (r2, r3)));
        }
#endif
        for (; k < n; ++k)
            out[k] = dot32 (x + k * stride, taps);
    }
    /** The same four partial sums over the 128 taps of the 4x decimator (the Math economy group with the 4x warp: rounding differs from the sequential sum of the
        medium / high tiers by about 1e-7 relative, as at 2x). */
    static float dot128 (const float* x, const float* taps) noexcept { return dotLanes (x, taps, kTaps); }
    /** sum of taps[i] * x[i] over n taps (a multiple of 4) as four interleaved partial sums added as (s0 + s1) + (s2 + s3). */
    static float dotLanes (const float* x, const float* taps, int n) noexcept
    {
#if SB_NEON
        float32x4_t acc = vmulq_f32 (vld1q_f32 (x), vld1q_f32 (taps));
        for (int k = 4; k < n; k += 4)
            acc = vaddq_f32 (acc, vmulq_f32 (vld1q_f32 (x + k), vld1q_f32 (taps + k)));
        return (vgetq_lane_f32 (acc, 0) + vgetq_lane_f32 (acc, 1)) + (vgetq_lane_f32 (acc, 2) + vgetq_lane_f32 (acc, 3));
#else
        float s0 = taps[0] * x[0], s1 = taps[1] * x[1], s2 = taps[2] * x[2], s3 = taps[3] * x[3];
        for (int k = 4; k < n; k += 4)
        {
            s0 += taps[k] * x[k];
            s1 += taps[k + 1] * x[k + 1];
            s2 += taps[k + 2] * x[k + 2];
            s3 += taps[k + 3] * x[k + 3];
        }
        return (s0 + s1) + (s2 + s3);
#endif
    }

    /** The exact 4x decimator of the tiers medium / high, in two stages: a half band low pass of kPreTaps taps brings the 4x signal to 2x (every second tap but the
        centre is zero: kPreNonZero products), then the low pass of kPostTaps taps at the 2x rate brings it to the output rate: 2 * 11 + 64 = 86 products per output where the
        one stage filter of 128 taps (kDecimator4, still the filter of the Math economy group at 4x) has 128. The second stage is that filter's design at half the rate and half
        the length (the same cutoff and transition in Hz), the first one only has to remove what would fold below the second one's stopband edge, so the response is the one
        stage filter's within its own stopband level (numbers: docs/dsp-knowledge/antialiasing.md, core/tests/test_alias_decimator.cpp). The centre of the two stages lies
        9 samples at 4x plus 31.5 at 2x = 72 samples of the 4x signal behind the newest sample an output reads (the fourth of its four): 17.25 output samples behind the
        oscillator's phase, where the one stage filter (centre 63.5 behind the second of the four) has 15.625. */
    static constexpr int kPreTaps = 19, kPreNonZero = 11, kPostTaps = 64;
    static_assert (kPreTaps - 1 + kPostTaps - 1 <= kTaps - 1, "the histories of the two stages share the per voice block of kTaps - 1 samples");
    /** The delay of the exact 4x form in output samples, to the nearest one: the centre of the two stages lies (kPreTaps - 1) / 2 + kPostTaps - 1 = 72 samples of the 4x
        signal behind the newest sample an output reads, and that one is the fourth of the output's four (three after the output's own phase): (72 - 3) / 4 = 17.25. */
    static constexpr int kExactDelay = ((kPreTaps - 1) / 2 + kPostTaps - 1 - (kOversample - 1) + kOversample / 2) / kOversample;
    static_assert (kExactDelay == 17, "17.25 output samples");
    /** The offsets (0 = the oldest sample of the 19) of the non zero taps of the half band, newest first: the order of the sum. */
    static constexpr int kPreOffset[kPreNonZero] = { 18, 16, 14, 12, 10, 9, 8, 6, 4, 2, 0 };
    struct PreTaps
    {
        float c[kPreNonZero]; // c[e] multiplies the sample at kPreOffset[e]
        PreTaps()
        {
            const DecimatorTaps<kPreTaps> raw { 0.25, 7.5 }; // cutoff a quarter of the 4x rate: the taps at an even distance from the centre are zero (but for rounding) and left out
            for (int e = 0; e < kPreNonZero; ++e)
                c[e] = raw.c[kPreOffset[e]];
        }
    };
    static inline const PreTaps kPre {};
    static inline const DecimatorTaps<kPostTaps> kPost { 0.21, 7.5 }; // cycles per sample of the 2x signal: kDecimator4's 0.105 of the 4x rate
    struct PostTapsRev
    {
        float c[kPostTaps]; // c[o] multiplies the sample at offset o of the window (0 = the oldest)
        PostTapsRev()
        {
            for (int i = 0; i < kPostTaps; ++i)
                c[i] = kPost.c[kPostTaps - 1 - i];
        }
    };
    static inline const PostTapsRev kPostRev {};
    /** One sample of the 2x signal: the half band over x[0 .. 18] (x[18] the newest 4x sample), one sequential sum, newest sample first. */
    static float pre19 (const float* x) noexcept
    {
        float acc = 0.0f;
        for (int e = 0; e < kPreNonZero; ++e)
            acc += kPre.c[e] * x[kPreOffset[e]];
        return acc;
    }
    /** One output sample: the second stage over w[0 .. 63] of the 2x signal (w[63] the newest), one sequential sum, newest sample first. */
    static float post64 (const float* w) noexcept
    {
        float acc = 0.0f;
        for (int o = kPostTaps - 1; o >= 0; --o)
            acc += kPostRev.c[o] * w[o];
        return acc;
    }
    /** True where pre19Run () and post64Run () have their transposed forms (AArch64: the XL; 32 registers hold the four chains). */
#if SB_NEON && defined (__aarch64__)
    static constexpr bool kDecimatorLanes = true;
#else
    static constexpr bool kDecimatorLanes = false;
#endif
    /** out[j] = pre19 (x + 2 j), j = 0 .. n2 - 1, and out[k] = post64 (w + 2 k), k = 0 .. n - 1. The sum of one output is a chain of dependent additions and cannot be split
        inside an output without changing its rounding; the AArch64 forms are transposed instead: a vector lane is one OUTPUT and a step one TAP (the windows of neighbouring
        outputs are 2 samples apart, so vld2q of 8 samples gives the samples that four outputs multiply by a tap, and by the next one). Every lane does the additions of the
        scalar sum in its order, so the bits are the same. Four groups of four outputs run side by side (four independent chains). `lanes` false (or another processor): the
        scalar sum per output. */
    static void pre19Run (const float* x, int n2, float* out, bool lanes = true) noexcept
    {
        int j = 0;
#if SB_NEON && defined (__aarch64__)
        if (lanes)
        {
            // the sample at offset o of four windows in a row: one of the two vectors of a load of eight (the loads stay inside the windows: offset 18 is the second vector
            // of the load at 17, offset 0 the first of the load at 0)
            auto at = [] (const float* b, int o) noexcept { return (o == 0 || (o & 1) != 0) ? vld2q_f32 (b + o).val[0] : vld2q_f32 (b + o - 1).val[1]; };
            for (; j + 16 <= n2; j += 16)
            {
                const float* const b = x + 2 * j;
                float32x4_t a0 = vdupq_n_f32 (0.0f), a1 = a0, a2 = a0, a3 = a0;
                for (int e = 0; e < kPreNonZero; ++e)
                {
                    const float32x4_t t = vdupq_n_f32 (kPre.c[e]);
                    a0 = vaddq_f32 (a0, vmulq_f32 (t, at (b, kPreOffset[e])));
                    a1 = vaddq_f32 (a1, vmulq_f32 (t, at (b + 8, kPreOffset[e])));
                    a2 = vaddq_f32 (a2, vmulq_f32 (t, at (b + 16, kPreOffset[e])));
                    a3 = vaddq_f32 (a3, vmulq_f32 (t, at (b + 24, kPreOffset[e])));
                }
                vst1q_f32 (out + j, a0);
                vst1q_f32 (out + j + 4, a1);
                vst1q_f32 (out + j + 8, a2);
                vst1q_f32 (out + j + 12, a3);
            }
            for (; j + 4 <= n2; j += 4)
            {
                const float* const b = x + 2 * j;
                float32x4_t a0 = vdupq_n_f32 (0.0f);
                for (int e = 0; e < kPreNonZero; ++e)
                    a0 = vaddq_f32 (a0, vmulq_f32 (vdupq_n_f32 (kPre.c[e]), at (b, kPreOffset[e])));
                vst1q_f32 (out + j, a0);
            }
        }
#else
        (void) lanes;
#endif
        for (; j < n2; ++j)
            out[j] = pre19 (x + 2 * j);
    }
    static void post64Run (const float* w, int n, float* out, bool lanes = true) noexcept
    {
        int k = 0;
#if SB_NEON && defined (__aarch64__)
        if (lanes)
        {
            const float* const rev = kPostRev.c;
            for (; k + 16 <= n; k += 16)
            {
                const float* const b = w + 2 * k;
                float32x4_t a0 = vdupq_n_f32 (0.0f), a1 = a0, a2 = a0, a3 = a0;
                for (int o = kPostTaps - 2; o >= 0; o -= 2)
                {
                    const float32x4x2_t v0 = vld2q_f32 (b + o), v1 = vld2q_f32 (b + o + 8), v2 = vld2q_f32 (b + o + 16), v3 = vld2q_f32 (b + o + 24);
                    for (int c = 1; c >= 0; --c)
                    {
                        const float32x4_t t = vdupq_n_f32 (rev[o + c]);
                        a0 = vaddq_f32 (a0, vmulq_f32 (t, v0.val[c]));
                        a1 = vaddq_f32 (a1, vmulq_f32 (t, v1.val[c]));
                        a2 = vaddq_f32 (a2, vmulq_f32 (t, v2.val[c]));
                        a3 = vaddq_f32 (a3, vmulq_f32 (t, v3.val[c]));
                    }
                }
                vst1q_f32 (out + k, a0);
                vst1q_f32 (out + k + 4, a1);
                vst1q_f32 (out + k + 8, a2);
                vst1q_f32 (out + k + 12, a3);
            }
            for (; k + 4 <= n; k += 4)
            {
                const float* const b = w + 2 * k;
                float32x4_t a0 = vdupq_n_f32 (0.0f);
                for (int o = kPostTaps - 2; o >= 0; o -= 2)
                {
                    const float32x4x2_t v0 = vld2q_f32 (b + o);
                    a0 = vaddq_f32 (a0, vmulq_f32 (vdupq_n_f32 (rev[o + 1]), v0.val[1]));
                    a0 = vaddq_f32 (a0, vmulq_f32 (vdupq_n_f32 (rev[o]), v0.val[0]));
                }
                vst1q_f32 (out + k, a0);
            }
        }
#else
        (void) lanes;
#endif
        for (; k < n; ++k)
            out[k] = post64 (w + 2 * k);
    }

    /** Linear phase low pass of the 4x decimator (Kaiser window), and the 32 tap one of the low cost mode (2x): built once at program start (namespace scope tables,
        so the render path has no initialisation guard). */
    static const float* decimatorTaps() noexcept { return kDecimator4.c; }
    static const float* decimatorTaps2() noexcept { return kDecimator2.c; }

    void startClassicPhase (float startPhase, float randomPhase, Rng& voiceRng, uint32_t noteSerial,
                            int oscillator, int unison, classicwt::Opening openingSequence = classicwt::Opening::unknown,
                            classicwt::PrngProfile prngProfile = classicwt::PrngProfile::standard, uint32_t history = 0,
                            int forcedDraw = -1, int drawLanes = -1, int drawLfos = -1, int heldKeys = -1) noexcept
    {
        const int count = std::clamp (unison, 1, kMaxVoices);
        const int odd = count & 1;
        const int pairs = count / 2;
        float randomOfLane[kMaxVoices] = {};
        // The cold-start offsets were measured from isolated oscillator renders, by oscillator and detune rank.
        // Later notes in the measured detached opening use the capture below.
        static constexpr float opening[3][kMaxVoices] = {
            { .114007f, .878026f, .581417f, .249428f, .078160f, .102792f, .359707f, .401211f,
              .871444f, .596840f, .740897f, .050421f, .428215f, .424491f, .297377f, .924355f },
            { .114007f, .118459f, .458980f, .656536f, .640822f, .589706f, .637532f, .226871f,
              .993692f, .060018f, .004302f, .496760f, .180083f, .200236f, .329570f, .618049f },
            { .114007f, .929710f, .005231f, .292292f, .721632f, .011520f, .922738f, .614546f,
              .495562f, .849084f, .426120f, .753470f, .725418f, .807114f, .482054f, .818771f },
        };
        Rng common, lanes;
        const uint32_t profileShift = static_cast<uint32_t> (prngProfile) * 0x9E3779B9u;
        common.seed (noteSerial ^ profileShift);
        lanes.seed ((noteSerial * 31u + static_cast<uint32_t> (oscillator + 1)) ^ profileShift);
        const bool hasOpening = oscillator >= 0 && oscillator < 3;
        uint16_t standardRow[2] = {};
        const bool standardTable = classicwt::monoDraws (prngProfile, oscillator, count, standardRow)
                                   || classicwt::standardDraws (prngProfile, oscillator, noteSerial, count, standardRow);
        uint32_t singlePhase = 0;
        const bool measuredSingle = prngProfile == classicwt::PrngProfile::standard && oscillator == 0 && count == 1
            && drawLanes == 0 && drawLfos == 0 && classicwt::singleStandardPhase (heldKeys, noteSerial, singlePhase);
        const auto* historyRow = classicwt::historyDraws (prngProfile, drawLanes, drawLfos, oscillator, count, noteSerial, history);
        const int voiceRow = classicwt::voiceDraw (prngProfile, drawLanes, drawLfos, noteSerial, history);
        const auto* hyperCaptured = classicwt::hyperOpeningDraws (prngProfile, oscillator, noteSerial, count);
        const bool stdFamily = classicwt::isStandardFamily (prngProfile);
        const bool cold = stdFamily && noteSerial == 0 && hasOpening;
        const auto* captured = (stdFamily && hasOpening) ? classicwt::openingDraws (openingSequence, oscillator, noteSerial) : nullptr;
        for (int rank = 0; rank < count; ++rank)
        {
            const float draw = (rank == 0 && forcedDraw >= 0) ? static_cast<float> (forcedDraw) * (1.0f / 65536.0f)
                : measuredSingle ? static_cast<float> (singlePhase * (1.0 / 4294967296.0))
                : (rank == 0 && voiceRow >= 0) ? static_cast<float> (voiceRow) * (1.0f / 65536.0f)
                : historyRow != nullptr ? historyRow[rank] * (1.0f / 65536.0f)
                : standardTable && rank == 0 && noteSerial == 0 && prngProfile == classicwt::PrngProfile::standard
                    ? static_cast<float> (classicwt::kColdStandardPhase * (1.0 / 4294967296.0))
                : standardTable ? static_cast<float> (standardRow[rank]) * (1.0f / 65536.0f)
                : hyperCaptured != nullptr ? hyperCaptured[rank] * (1.0f / 65536.0f)
                : cold ? opening[oscillator][rank]
                : captured != nullptr ? captured[rank] * (1.0f / 65536.0f)
                : (rank == 0 ? common.uni() : lanes.uni());
            // Rendering stores the centre pairs first.
            if (odd && rank == pairs)
            {
                randomOfLane[0] = draw;
                continue;
            }
            const bool flat = rank < pairs;
            const int pair = flat ? pairs - rank - 1 : rank - pairs - odd;
            const bool leftFlat = ((pair + odd) % 2 == 0) && count != 2;
            randomOfLane[2 * pair + odd + (flat != leftFlat ? 1 : 0)] = draw;
        }
        start (startPhase, randomPhase * randomPhase, voiceRng, randomOfLane);
    }

    void start (float startPhase, float randomPhase, Rng& rng, const float* phaseDraws = nullptr) noexcept
    {
        flushPending(); // the updates of the silent periods before the note come first, as they did
        for (int i = 0; i < kMaxVoices; ++i)
        {
            const float voiceDraw = rng.uni(); // keep the draw order of unrelated voice sources
            const double p = phaseDraws != nullptr ? startPhase + static_cast<double> (randomPhase) * phaseDraws[i]
                                                   : startPhase + randomPhase * voiceDraw;
            phase[i] = static_cast<uint32_t> ((p - std::floor (p)) * 4294967296.0);
        }
        havePrev = false;
        haveLast = false;
        phaseModAppliedInc = 0.0f;
        wtFadeOld = nullptr;
        for (auto& m : mipLevel)
            m = -1;
        morphAge = kMorphRebuild;
        for (auto& k : morphKeyOk)
            k = false;
        for (auto& k : morphLastKeyOk)
            k = false;
        for (auto& f : frameIdx)
            f = -1;
        for (auto& fs : filterState)
            for (auto& x : fs)
                x = 0.0f;
        for (auto& wa : warpAa)
            wa[0] = wa[1] = warpadaa::State{};
        for (auto& bp : blepPend)
            bp = BlepPending{};
        resetClassicOutput();
        clearDecimatorHistory();
    }

    /** The phase increment of voice n in cycles per sample. Cache the reference pitch with the sample rate. */
    float voiceInc (int n, float semis, double nyq, double sampleRate, bool classicTuning) noexcept
    {
        const bool keep = n < kMaxVoices;
        const double a4 = classicTuning ? classicwt::kReferenceA4 : 440.0;
        const double rateKey = sampleRate / a4;
        if (!reference_ && keep && haveFreq[n] && freqSemis[n] == semis && incRate[n] == rateKey)
            return freqInc[n];
        const double f = a4 * std::exp2 ((static_cast<double> (semis) - 69.0) / 12.0);
        const float inc = static_cast<float> (classicTuning ? classicwt::cyclesPerSample (std::min (f, nyq), sampleRate) : std::min (f, nyq) / sampleRate);
        if (keep)
        {
            freqSemis[n] = semis;
            freqInc[n] = inc;
            incRate[n] = rateKey;
            haveFreq[n] = true;
        }
        return inc;
    }

    /** Computes the per voice frequencies, levels and pans of the period that ends now (call once per control period). The layout follows
        voices come in left / right pairs (an odd count has a single centre voice), the pair i is detuned by
        P (t, curve) of the outermost range, sharp and flat alternate, amplitudes by the blend law with power normalisation, then the stereo spread. */
    void update (const OscTick& t, double sampleRate, Rng& rng) noexcept
    {
        flushPending();
        // a running table crossfade goes on by one control period, also when the tick is the one of the period before
        if (wtFadeOld != nullptr && (wtFadePos += kControlPeriod) >= tableFadeSamples_)
            wtFadeOld = nullptr;
        const Wavetable* const prevWt = tick.wt;
        const int prevLaw = tick.law;
        if (!havePrev || t.jump || !bandOnly (tick))
            bandLevel = t.level;
        prevBandPanL = bandPanL;
        prevBandPanR = bandPanR;
        const bool prevAudible = havePrev && lastT.active && lastT.level > 0.0f;
        prevCount = curCount;
        for (int i = 0; i < kMaxVoices; ++i)
        {
            prevInc[i] = curInc[i] - phaseModAppliedInc;
            prevGainL[i] = curGainL[i];
            prevGainR[i] = curGainR[i];
            prevFrameOf[i] = curFrameOf[i];
        }
        prevFrame = curFrame;
        // the same inputs as the previous period (the usual case of a held note): the voices below would be computed again to the same values
        // (equal bytes are the common case and cost one compare; ticks that differ in bytes only by the sign of a zero still take the field by field compare, as before)
        if (phaseModAppliedInc == 0.0f
            && haveLast && lastRate == sampleRate && ((!reference_ && std::memcmp (&t, &lastT, sizeof (OscTick)) == 0) || sameOscTick (t, lastT)))
        {
            silentPitchValid = true;
            return;
        }
        float pmInc = 0.0f;
        double pmDeltaTurns = 0.0;
        if (t.law == 1 && haveLast && !sameBits (t.startPhase, lastT.startPhase))
        {
            pmDeltaTurns = static_cast<double> (t.startPhase) - static_cast<double> (lastT.startPhase);
            pmInc = static_cast<float> (pmDeltaTurns * (1.0 / static_cast<double> (kControlPeriod)));
        }
        lastT = t;
        lastRate = sampleRate;
        haveLast = true;
        silentPitchValid = true;
        tick = t;
        if (t.jump || !t.active || !(t.level > 0.0f) || t.wt == nullptr)
            wtFadeOld = nullptr;
        else if (tableFadeSamples_ > 0 && prevAudible && prevWt != nullptr && prevWt != t.wt)
        {
            // A table switch: the old table stays where each lane read it (prevFrameOf is the position at the end of the period before; a stepped table: the frame it was on) and is
            // crossfaded into the new one over tableFadeSamples_. (A switch that comes while a crossfade runs starts a new one from the table that was coming in: SynthEngine hands the
            // voices no second switch before the first one is over, see tableSwitchHold.)
            wtFadeOld = prevWt;
            wtFadePos = 0;
            const int oldFrames = prevWt->numFrames();
            for (int i = 0; i < kMaxVoices; ++i)
            {
                float pos = 0.0f;
                if (oldFrames >= 2)
                {
                    if (t.smooth)
                        pos = smoothFrame (prevFrameOf[i], oldFrames, prevLaw);
                    else
                    {
                        const int fallbackOld = steppedFrame (prevFrameOf[i], oldFrames, prevLaw);
                        pos = static_cast<float> (std::clamp (frameIdx[i] < 0 ? fallbackOld : frameIdx[i], 0, oldFrames - 1));
                    }
                }
                wtFadeOldPos[i] = pos;
            }
        }
        for (int s = 0; s < 2; ++s)
        {
            tick.warpSrc[s] = warpCrossSource (t.warp[s]);
            tick.warp[s] = warpFamily (t.warp[s]);
        }
        const int U = std::clamp (t.voices, 1, kMaxVoices);
        const bool odd = (U & 1) != 0;
        const int pairs = (U + 1) / 2;
        const double nyq = 0.5 * sampleRate;
        // blend law (modern wavetable synth): amplitudes of the centre pair and of the others, normalised to unit power
        float ac = 1.0f, ad = 0.0f;
        if (U >= 3)
        {
            const float b = clamp01 (t.blend), s = std::clamp (t.blendShape, -1.0f, 1.0f);
            const float c0 = 1.0f - 0.6f * b, d0 = 0.6f * (1.0f - (1.0f - b) * (1.0f - b));
            const float c1 = c0 * (1.0f - 0.5f * s), d1 = d0 * (1.0f + 0.5f * s);
            const float norm = 1.0f / std::sqrt (std::max (c1 * c1 + static_cast<float> (pairs - 1) * d1 * d1, 1.0e-12f));
            ac = c1 * norm;
            ad = d1 * norm;
        }
        // stereo spread: own channel a, other channel b (equal power)
        const float w = clamp01 (t.spread);
        // the two sines depend on the spread only, and the classic wavetable synth law below overwrites them: they are computed (and kept for the next full update) only when they are used
        float sa = 0.0f, sb = 0.0f;
        if (reference_)
        {
            sa = std::sin (kPif * 0.5f * (0.5f + 0.5f * w));
            sb = std::sin (kPif * 0.5f * (1.5f + 0.5f * w));
        }
        else if (t.law != 1)
        {
            if (!(spreadOk && sameBits (spreadW, w)))
            {
                spreadSa = std::sin (kPif * 0.5f * (0.5f + 0.5f * w));
                spreadSb = std::sin (kPif * 0.5f * (1.5f + 0.5f * w));
                spreadW = w;
                spreadOk = true;
            }
            sa = spreadSa;
            sb = spreadSb;
        }
        if (t.law == 1)
        {
            // the classic wavetable synth law: a measured gain per voice count, centre and outer gains on the blend axis, the own / other channel gains of the spread
            using namespace classicunison;
            const float b = clamp01 (t.blend), w = clamp01 (t.spread);
            const float own = interp (kOwn, kSpreadAt, 7, w), other = interp (kOther, kSpreadAt, 7, w), total = own + other;
            const float g = kG[U];
            sa = own / total;
            sb = other / total;
            if (U == 1)
            {
                ac = 1.0f;
                ad = 0.0f;
            }
            else
            {
                ac = g * (U == 2 ? 1.0f : interp (kCentre, kBlendAt, 11, b)) * (odd ? 1.0f : total);
                ad = g * interp (kOuter, kBlendAt, 11, b) * total;
            }
        }
        // oscillator pan, constant power with 0 dB at the centre
        const float pan = std::clamp (t.pan, -1.0f, 1.0f);
        const float panRt = std::clamp (t.panRight, -1.0f, 1.0f);
        float panL, panR;
        if (t.law == 1)
        {
            panL = classicunison::panLeft (pan);
            panR = classicunison::panRight (panRt);
        }
        else if (reference_)
        {
            panL = 1.41421356f * std::sin (kPif * 0.25f * (1.0f - pan));
            panR = 1.41421356f * std::sin (kPif * 0.25f * (1.0f + panRt));
        }
        else
        {
            if (!(panLOk && sameBits (panKeyL, pan)))
            {
                panLValue = 1.41421356f * std::sin (kPif * 0.25f * (1.0f - pan));
                panKeyL = pan;
                panLOk = true;
            }
            if (!(panROk && sameBits (panKeyR, panRt)))
            {
                panRValue = 1.41421356f * std::sin (kPif * 0.25f * (1.0f + panRt));
                panKeyR = panRt;
                panROk = true;
            }
            panL = panLValue;
            panR = panRValue;
        }
        const int bump = odd ? 0 : 1;
        const float divisor = static_cast<float> (std::max (1, U - 1));
        // the detune offset of each pair depends on the voice count, the mode, the curve and the range only (not on pitch, frame, level or pan)
        const bool offHit = !reference_ && offOk && offU == U && offMode == t.mode && offLaw == t.law && sameBits (offCurve, t.curve) && sameBits (offRange, t.detuneSemis);
        if (!offHit)
        {
            offU = static_cast<uint8_t> (U);
            offMode = static_cast<uint8_t> (t.mode);
            offLaw = static_cast<uint8_t> (t.law);
            offCurve = t.curve;
            offRange = t.detuneSemis;
            offOk = !reference_;
        }
        int n = 0;
        auto addVoice = [&] (float semisOffTotal, float amp, float gainL, float gainR, float framePos, float w0, float w1) noexcept
        {
            curInc[n] = voiceInc (n, t.semis + semisOffTotal, nyq, sampleRate, t.law == 1);
            if (U == 1 && bandOnly (t))
            {
                bandPanL = amp * gainL * panL;
                bandPanR = amp * gainR * panR;
                if (!havePrev || t.jump)
                {
                    prevBandPanL = bandPanL;
                    prevBandPanR = bandPanR;
                }
            }
            curGainL[n] = amp * gainL * panL * t.level;
            curGainR[n] = amp * gainR * panR * t.level;
            curFrameOf[n] = std::clamp (t.frame + t.frameSpread * framePos, 0.0f, 1.0f);
            curWarpA[0][n] = w0;
            curWarpA[1][n] = w1;
            ++n;
        };
        for (int i = 0; i < pairs; ++i)
        {
            const float amp = i == 0 ? ac : ad;
            const float stack = stackRatioSemis (t.stack, i, t.stackRepeat);
            const float pairFrac = (pairs > 1) ? static_cast<float> (i) / static_cast<float> (pairs - 1) : 0.0f;
            const float w0 = std::clamp (t.warpAmount[0] + t.warpSpread[0] * pairFrac, 0.0f, 1.0f);
            const float w1 = std::clamp (t.warpAmount[1] + t.warpSpread[1] * pairFrac, 0.0f, 1.0f);
            if (odd && i == 0)
            {
                addVoice (stack, amp, sa + sb, sa + sb, 0.0f, w0, w1);
                continue;
            }
            float tt = (static_cast<float> (2 * i + bump)) / divisor;
            tt = std::clamp (tt, 0.0f, 1.0f);
            switch (t.mode)
            {
                case 1: tt = t.law == 1 ? (0.65f * tt + 0.35f * (tt * tt * tt * tt)) : (tt * tt * tt); break;
                case 2: { static constexpr float kInvExp2m1 = 1.0f / (7.38905609893065f - 1.0f); tt = (std::exp (2.0f * tt) - 1.0f) * kInvExp2m1; break; }
                case 3: tt = 1.0f - (1.0f - tt) * (1.0f - tt) * (1.0f - tt); break;
                case 4:
                {
                    Rng r;
                    r.seed (static_cast<uint32_t> (i) * 7919u + 13u);
                    tt = r.uni();
                    break;
                }
                default: break;
            }
            float semisOff;
            if (offHit)
                semisOff = offValue[i];
            else
            {
                semisOff = powerShape (tt, t.curve) * t.detuneSemis;
                offValue[i] = semisOff;
            }
            const bool leftFlat = ((i % 2) == 0) && !(t.law == 1 && U == 2);
            const float leftSemis = leftFlat ? -semisOff : semisOff;
            const float pos = divisor > 0.0f ? (static_cast<float> (2 * i + bump)) / divisor : 0.0f;
            addVoice (stack + leftSemis, amp, sa, sb, -pos, w0, w1);   // the left channel voice
            addVoice (stack - leftSemis, amp, sb, sa, pos, w0, w1);    // the right channel voice
        }
        curCount = n;
        for (int i = n; i < kMaxVoices; ++i)
        {
            curGainL[i] = curGainR[i] = 0.0f;
            curInc[i] = curInc[0];
            curFrameOf[i] = curFrameOf[0];
            curWarpA[0][i] = curWarpA[0][0];
            curWarpA[1][i] = curWarpA[1][0];
        }
        phaseModAppliedInc = 0.0f;
        if (pmInc != 0.0f)
        {
            bool incSafe = true;
            for (int i = 0; i < curCount && incSafe; ++i)
                if (curInc[i] + pmInc < 0.0f)
                    incSafe = false;
            if (incSafe && havePrev && !t.jump)
                for (int i = 0; i < prevCount && incSafe; ++i)
                    if (prevInc[i] + pmInc < 0.0f)
                        incSafe = false;
            if (incSafe)
            {
                for (int i = 0; i < kMaxVoices; ++i)
                    curInc[i] += pmInc;
                if (havePrev && !t.jump)
                    for (int i = 0; i < prevCount; ++i)
                        prevInc[i] += pmInc;
                phaseModAppliedInc = pmInc;
            }
            else
            {
                const double w = pmDeltaTurns - std::floor (pmDeltaTurns);
                const uint32_t shift = static_cast<uint32_t> (w * 4294967296.0);
                for (int i = 0; i < curCount; ++i)
                    phase[i] += shift;
            }
        }
        curFrame = t.frame;
        if (t.jump)
            prevFrame = curFrame;
        if (!havePrev || t.jump)
        {
            for (int i = 0; i < kMaxVoices; ++i)
            {
                prevInc[i] = curInc[i];
                prevGainL[i] = curGainL[i];
                prevGainR[i] = curGainR[i];
                prevFrameOf[i] = curFrameOf[i];
            }
            prevCount = curCount;
            havePrev = true;
        }
        (void) rng;
    }

    /** The update of a silent period, put off. The caller (Voice::tick) calls this before update () / updateMorph () for an oscillator whose level of the period is 0 (or that is
        off); true = it was put off and the caller must not call them, false = the caller does as before.
        What a silent period does in the old code: render () returns at once for a level <= 0 (zeros, no phase, no morph age, no cross memory), so the output is exactly zero; the
        only things that change are what update () and updateMorph () compute from the tick, and there the last tick wins: the prev arrays of the next period are the cur arrays of
        the last silent tick, and cur is a function of the tick alone (the caches are keyed on their inputs), so replaying the LAST silent tick (update () and, for the oscillators
        that call it, updateMorph ()) before the next live update gives the very state the whole run of silent periods would have. The one side effect that a silent period has
        and that a later one does not overwrite is morphAge = 0 of an inactive morph, which is done here at once. A period that would build a morph cycle (a new note, or an age that
        reached the rebuild period) is not put off, so every build happens when it did and with its own tick. `withMorph`: the caller calls updateMorph () after update (). */
    bool deferSilent (const OscTick& t, double sampleRate, bool withMorph, bool firstOfNote) noexcept
    {
        if (reference_ || !(t.level <= 0.0f))
            return false;
        if (t.law == 1 && t.active && t.wt != nullptr)
            return false; // The classic oscillator needs the current increments to track phase through zero level.
        if (withMorph)
        {
            if (firstOfNote)
                return false;
            if (t.wt != nullptr && !morphBuf.empty() && ((t.morphType != kMorphNone && t.wt->spectrumReady()) || bandOnly (t)))
            {
                if (!morphActive || morphAge >= (t.lowMorph ? 2 * kMorphRebuild : kMorphRebuild))
                    return false;
            }
            else
            {
                morphActive = false; // updateMorph () of an inactive morph
                morphAge = 0;
            }
        }
        pendingTick = t;
        pendingRate = sampleRate;
        pendingMorph = withMorph;
        pending = true;
        silentPitchValid = false;
        wtFadeOld = nullptr;
        return true;
    }

    /** Keeps unison count and frequency increments current when an active oscillator's voice output is muted. */
    bool deferSilentVoice (const OscTick& t, double sampleRate, bool withMorph) noexcept
    {
        if (reference_ || !t.active || t.wt == nullptr || t.level <= 0.0f)
            return false;
        if (t.law == 1 && (phaseModAppliedInc != 0.0f || (haveLast && !sameBits (t.startPhase, lastT.startPhase))))
            return false;
        const bool refOk = pending || haveLast;
        const OscTick& refT = pending ? pendingTick : lastT;
        const double refR = pending ? pendingRate : lastRate;
        const bool pitchHit = silentPitchValid && refOk && refR == sampleRate
            && refT.voices == t.voices && sameBits (refT.semis, t.semis)
            && refT.stack == t.stack && refT.stackRepeat == t.stackRepeat
            && refT.mode == t.mode && sameBits (refT.curve, t.curve)
            && sameBits (refT.detuneSemis, t.detuneSemis);
        if (pitchHit)
        {
            prevCount = curCount;
            for (int i = 0; i < curCount; ++i)
                prevInc[i] = curInc[i];
        }
        else
        {
            const int oldCount = curCount;
            float oldInc[kMaxVoices];
            for (int i = 0; i < oldCount; ++i)
                oldInc[i] = curInc[i];
            const int U = std::clamp (t.voices, 1, kMaxVoices);
            const double nyq = 0.5 * sampleRate;
            const int firstPair = U & 1;
            const int pairs = (U + 1) / 2;
            const int bump = 1 - firstPair;
            const float divisor = static_cast<float> (std::max (1, U - 1));
            const bool offHit = offOk && offU == U && offMode == t.mode && offLaw == t.law && sameBits (offCurve, t.curve) && sameBits (offRange, t.detuneSemis);
            if (!offHit)
            {
                offU = static_cast<uint8_t> (U);
                offMode = static_cast<uint8_t> (t.mode);
                offLaw = static_cast<uint8_t> (t.law);
                offCurve = t.curve;
                offRange = t.detuneSemis;
                offOk = true;
            }
            auto writeInc = [&] (int lane, float semisOffTotal) noexcept
            {
                curInc[lane] = voiceInc (lane, t.semis + semisOffTotal, nyq, sampleRate, t.law == 1);
            };
            if (firstPair != 0)
                writeInc (0, stackRatioSemis (t.stack, 0, t.stackRepeat));
            for (int i = firstPair; i < pairs; ++i)
            {
                const float stack = stackRatioSemis (t.stack, i, t.stackRepeat);
                float tt = (static_cast<float> (2 * i + bump)) / divisor;
                tt = std::clamp (tt, 0.0f, 1.0f);
                switch (t.mode)
                {
                    case 1: tt = t.law == 1 ? (0.65f * tt + 0.35f * (tt * tt * tt * tt)) : (tt * tt * tt); break;
                    case 2: { static constexpr float kInvExp2m1 = 1.0f / (7.38905609893065f - 1.0f); tt = (std::exp (2.0f * tt) - 1.0f) * kInvExp2m1; break; }
                    case 3: tt = 1.0f - (1.0f - tt) * (1.0f - tt) * (1.0f - tt); break;
                    case 4:
                    {
                        Rng r;
                        r.seed (static_cast<uint32_t> (i) * 7919u + 13u);
                        tt = r.uni();
                        break;
                    }
                    default: break;
                }
                float semisOff;
                if (offHit)
                    semisOff = offValue[i];
                else
                {
                    semisOff = powerShape (tt, t.curve) * t.detuneSemis;
                    offValue[i] = semisOff;
                }
                const bool leftFlat = ((i % 2) == 0) && !(t.law == 1 && U == 2);
                const float leftSemis = leftFlat ? -semisOff : semisOff;
                // Pair indices end at (U - 1) / 2, so the last right lane is U - 1.
                const int leftLane = 2 * i - firstPair;
                writeInc (leftLane, stack + leftSemis);
                writeInc (leftLane + 1, stack - leftSemis);
            }
            curCount = U;
            for (int i = U; i < kMaxVoices; ++i)
                curInc[i] = curInc[0];
            if (!havePrev || t.jump)
            {
                prevCount = curCount;
                for (int i = 0; i < kMaxVoices; ++i)
                    prevInc[i] = curInc[i];
            }
            else
            {
                prevCount = oldCount;
                for (int i = 0; i < oldCount; ++i)
                    prevInc[i] = oldInc[i];
            }
            silentPitchValid = true;
        }
        pendingTick = t;
        pendingRate = sampleRate;
        pendingMorph = withMorph;
        pending = true;
        wtFadeOld = nullptr;
        return true;
    }

    /** Advances oscillator phases across `[t0, t0 + n)` when the voice output is muted without computing waveshapes/morph/filters. */
    void advanceSilentPhases (int t0, int n, int framesInTick = kControlPeriod) noexcept
    {
        if (n <= 0)
            return;
        const OscTick& eff = pending ? pendingTick : tick;
        if (!eff.active || eff.wt == nullptr || (eff.level <= 0.0f && eff.law != 1))
            return;
        if (morphActive && t0 + n >= framesInTick)
            morphAge += framesInTick;
        const int count = std::max (curCount, prevCount);
        const float invP = framesInTick == kControlPeriod ? 1.0f / kControlPeriod : 1.0f / static_cast<float> (framesInTick);
        for (int v = 0; v < count; ++v)
        {
            if (prevInc[v] == curInc[v])
            {
                const double adv = static_cast<double> (curInc[v]) * 4294967296.0 * n;
                const uint32_t wraps = static_cast<uint32_t> (adv * (1.0 / 4294967296.0));
                phase[v] += static_cast<uint32_t> (adv - static_cast<double> (wraps) * 4294967296.0);
            }
            else
            {
                uint32_t ph = phase[v];
                for (int k = 0; k < n; ++k)
                    ph += static_cast<uint32_t> (lerp (prevInc[v], curInc[v], static_cast<float> (t0 + k + 1) * invP) * 4294967296.0f);
                phase[v] = ph;
            }
        }
    }

    /** Clears filter/ADAA/BLEP/decimator history so waking from a skipped silent voice cannot emit stale state. */
    void resetDspState() noexcept
    {
        for (auto& fs : filterState)
            for (auto& x : fs)
                x = 0.0f;
        for (auto& wa : warpAa)
            wa[0] = wa[1] = warpadaa::State{};
        for (auto& bp : blepPend)
            bp = BlepPending{};
        resetClassicOutput();
        clearDecimatorHistory();
    }

    /** Semitone offset of the stack style. */
    static float stackRatioSemis (int style, int pair, int repeat) noexcept
    {
        static constexpr float kPower[8] = { 0.0f, 7.0f, 12.0f, 19.0f, 24.0f, 0.0f, 7.0f, 12.0f };
        static constexpr float kHarm3[3] = { 0.0f, 12.0f, 19.019550008653876f };
        static constexpr float kHarm8[8] = { 0.0f, 12.0f, 19.019550008653876f, 24.0f, 27.863137138648348f, 31.019550008653876f, 33.68825906469125f, 36.0f };
        static constexpr float kOdd8[8] = { 0.0f, 19.019550008653876f, 27.863137138648348f, 33.68825906469125f, 38.03910001730775f, 41.51317942364757f, 44.405276617693105f, 46.88268714730222f };
        const int i = pair;
        switch (style)
        {
            case 1: return i == 0 ? -12.0f : 0.0f;                     // Center Drop 12
            case 2: return i == 0 ? -24.0f : 0.0f;                     // Center Drop 24
            case 3: return 12.0f * static_cast<float> ((repeat >= 0 ? (i % (repeat + 2)) : (i % 2)));   // Octaves (n = repeat + 1 octaves)
            case 4: return kHarm3[i % 3];                                                               // 2 Octaves: 1x, 2x, 3x
            case 5: { const int sstep = i % (2 * (repeat + 1) + 1); return 12.0f * static_cast<float> (sstep / 2) + ((sstep & 1) ? 7.0f : 0.0f); } // Power Chord
            case 6: return kPower[i % 8];                              // Power Chord x2: 1 1.4983 2 2.9966 4
            case 7: { static const float m[4] = { 0.0f, 4.0f, 7.0f, 12.0f }; return m[i % 4]; }      // Major
            case 8: { static const float m[4] = { 0.0f, 3.0f, 7.0f, 12.0f }; return m[i % 4]; }      // Minor
            case 9: return kHarm8[i % 8];                                                            // Harmonic series
            case 10: return kOdd8[i % 8];                                                            // Odd harmonics
            default: return 0.0f;
        }
    }

    /** Back to the state of a new oscillator (the morph buffers stay allocated). */
    void clearState() noexcept
    {
        // A held morph (updateMorph ()) leaves the old buffer stale: make it the new cycle again, the buffers are kept and the reset state reads both.
        if (!morphBuf.empty())
            for (int g = 0; g < kMorphGroups; ++g)
                if (morphHeld[g])
                    std::copy (morphNew (g) - 1, morphNew (g) - 1 + kMorphStride, morphOld (g) - 1);
        // In place: the same state as `*this = WtOsc()`, without building a 9 KB temporary and copying it over the object.
        auto mb = std::move (morphBuf);
        auto* const msPtr = morphScratchPtr;
        auto ms = std::move (ownedMorphScratch);
        auto hist = std::move (history);
        const int hv = historyVoices;
        const bool dirty = historyDirty || classicPlainDirty;
        this->~WtOsc();
        ::new (static_cast<void*> (this)) WtOsc();
        morphBuf = std::move (mb);
        morphScratchPtr = msPtr;
        ownedMorphScratch = std::move (ms);
        history = std::move (hist);
        historyVoices = hv;
        historyDirty = dirty;
        clearDecimatorHistory();
    }

    /** Prepares the buffers of the spectral morph (allocates; call from prepare ()). */
    void prepareMorph (MorphScratch* sharedScratch = nullptr, int maxUnison = kMaxVoices, bool allocMorphBuf = true)
    {
        if (allocMorphBuf && morphBuf.empty())
            morphBuf.assign (static_cast<size_t> (kMorphGroups) * 2 * kMorphStride, 0.0f);

        if (sharedScratch != nullptr)
        {
            morphScratchPtr = sharedScratch;
            ownedMorphScratch.reset();
        }
        else if (morphScratchPtr == nullptr)
        {
            ownedMorphScratch = std::make_unique<MorphScratch>();
            morphScratchPtr = ownedMorphScratch.get();
        }

        historyVoices = std::clamp (maxUnison, 1, kMaxVoices);
        const size_t targetHistorySize = static_cast<size_t> (historyVoices) * (kTaps - 1);
        if (history.size() != targetHistorySize)
        {
            history.assign (targetHistorySize, 0.0f);
            historyDirty = false;
            classicPlainDirty = false;
        }
    }

    static std::vector<float> makeMorphBuf()
    {
        return std::vector<float> (static_cast<size_t> (kMorphGroups) * 2 * kMorphStride, 0.0f);
    }

    void ensureMorphBuf()
    {
        if (morphBuf.empty())
            morphBuf = makeMorphBuf();
    }

    void adoptMorphBuf (std::vector<float>&& buf) noexcept
    {
        if (morphBuf.empty() && !buf.empty())
            morphBuf = std::move (buf);
    }

    bool hasMorphBuf() const noexcept { return !morphBuf.empty(); }

    /** The heap memory owned by this oscillator for morphing and oversampling. */
    size_t morphOwnedBytes() const noexcept
    {
        return (morphBuf.size() + history.size()) * sizeof (float) + (ownedMorphScratch ? sizeof (MorphScratch) : 0);
    }

    /** The stagger of the morph rebuilds: `n` = morphStaggerSeed (note serial, oscillator index) (Voice::tick, at the note start). The voices of a
        chord start in the same control period; without a stagger all of them rebuild their morph cycle in the same period (one block in four at tier low carried every build). The build of
        the first period of a note is unchanged; after it the morph age starts at `morphStaggerSlot (n, P) * kControlPeriod` instead of 0 (P = the rebuild period in control periods: 16 at
        tier low, 8 otherwise), so the voice's next build comes that many periods earlier and from then on every P periods as before. 0 (the default) is the old schedule. */
    void setMorphStagger (uint32_t n) noexcept { morphStagger = n; }
    /** The stagger seed of oscillator `osc` (0 .. 2) of the note with serial `serial` (the engine's note counter: the notes of a chord have consecutive serials): serial + 4 osc. The notes of a
        chord give consecutive seeds on each oscillator; a chord of 8 notes with one morph oscillator, or of 4 notes with two (oscillators 1 and 2: seeds s .. s + 7), gives 8 consecutive seeds. */
    static uint32_t morphStaggerSeed (uint32_t serial, int osc) noexcept { return serial + 4u * static_cast<uint32_t> (osc); }
    /** The slot (0 .. P - 1, P = 8 or 16) of seed `n`: one of the 8 evenly spaced periods k P / 8, in the order k = 0, 2, 4, 6, 1, 3, 5, 7 of n mod 8 (n mod 4 picks the quarter of the
        rebuild period, n / 4 mod 2 half a quarter later). Any 8 consecutive seeds take all 8 slots, so the 8 voices of a chord rebuild in every second period at tier low (every period
        otherwise): the same number of builds in every block of 2, 4 or 8 periods (64, 128, 256 samples), wherever the chord starts inside a block. 4 consecutive seeds that begin at a
        multiple of 4 take the four quarters; other runs are spread less evenly (4 notes from another seed: at most 2 builds in a block of 4 periods against 4 without the stagger). No
        mapping can be flat for every run length and every start (a block of 4 periods holds the same count at every alignment only if the slots are whole residue classes mod 4), so it
        is made exact for the chord of 8. */
    static int morphStaggerSlot (uint32_t n, int P) noexcept
    {
        static constexpr int kOrder[8] = { 0, 2, 4, 6, 1, 3, 5, 7 };
        return kOrder[n & 7u] * (P / 8);
    }

    /** The tick reads its table as exact band limited cycles (OscTick::exactBand) through the morph machinery, with no spectral morph. */
    static bool bandOnly (const OscTick& t) noexcept { return t.exactBand && t.morphType == kMorphNone; }

    /** Called once per control period (after update ()): rebuilds the morphed cycles every kMorphRebuild samples (2 kMorphRebuild at tier low), staggered per voice (setMorphStagger ()).
        When `tick.wt->spectrumReady ()` is false (spectrum still building on the background thread), morphActive stays false and render () plays the plain wavetable until ready. */
    void updateMorph (double sampleRate, bool firstOfNote, MorphCache* cache = nullptr) noexcept
    {
        const bool wasMorphActive = morphActive;
        morphActive = tick.wt != nullptr && !morphBuf.empty() && ((tick.morphType != kMorphNone && tick.wt->spectrumReady()) || bandOnly (tick));
        if (!morphActive)
        {
            morphAge = 0;
            return;
        }
        const bool resetMorph = firstOfNote || !wasMorphActive;
        const int rebuildEvery = tick.lowMorph ? 2 * kMorphRebuild : kMorphRebuild;
        if (resetMorph)
            morphAge = rebuildEvery; // build now, no cross-fade from stale data
        if (morphAge >= rebuildEvery)
        {
            const Wavetable& wt = *tick.wt;
            const int pairs = (curCount + 1) / 2;
            const int groups = tick.lowMorph && tick.shareMorph ? 1 : std::min (kMorphGroups, std::max (1, pairs));
            morphGroups = groups;
            const bool warped = usesWarpDecimator();
            // Build to the carrier's sample rate. The output decimator also receives
            // the partials in its transition band just above host Nyquist.
            const float nyq = static_cast<float> (warped ? warpBandLimit() * sampleRate
                                                          : (singleBandCarrier() ? sampleRate : 0.5 * sampleRate));
            float fmax = 1.0f, incMax = 0.0f;
            for (int v = 0; v < curCount; ++v)
            {
                fmax = std::max (fmax, curInc[v] * static_cast<float> (sampleRate));
                incMax = std::max (incMax, curInc[v]);
            }
            const int bandLimit = static_cast<int> (nyq / fmax);
            int K = std::min (Wavetable::kHarmonics - 1, bandLimit);
            const bool octaveTable = singleBandCarrier();
            if (octaveTable)
            {
                K = 1;
                while (K < Wavetable::kHarmonics && 2 * K <= bandLimit)
                    K *= 2;
            }
            for (int g = 0; g < groups; ++g)
            {
                const float spreadShift = groups > 1 && !bandOnly (tick) ? tick.morphSpread * 2.0f * static_cast<float> (g) / static_cast<float> (groups - 1) : 0.0f;
                const float framePos = tick.smooth && wt.numFrames() > 0
                    ? smoothFrame (tick.frame, wt.numFrames(), tick.law)
                    : (bandOnly (tick) && wt.numFrames() > 0 ? static_cast<float> (steppedFrame (tick.frame, wt.numFrames(), tick.law))
                                                              : tick.frame * static_cast<float> (std::max (wt.numFrames() - 1, 0)));
                MorphCache::Key key;
                key.wt = &wt;
                key.framePos = framePos;
                key.m = clamp01 (tick.morphAmount + spreadShift);
                key.phaseInc = tick.morphType == kMorphVocode ? incMax : 0.0f; // only Vocode reads the phase increment (buildMorphCycle): the other types share their cycles across pitches of the same band limit
                key.type = octaveTable ? kClassicOctaveCycleType : (bandOnly (tick) ? kBandCycleType : tick.morphType);
                key.maxHarmonic = K;
                key.hostRate = sampleRate;
                key.fast = tick.lowMorph;
                // A held morph (this group's last cycle was built from the very same arguments, and nothing has written its buffer since): buildMorphCycle () is a function of its arguments
                // alone, so the rebuild would give the cycle that is already in the new buffer, and the old buffer (the previous new one) would hold the same samples. Then the cross-fade
                // is lerp (y, y, w) = y + (y - y) * w = y exactly, so nothing is rebuilt and render () reads the one cycle (morphHeld).
                if (!reference_ && !resetMorph && morphLastKeyOk[g] && sameMorphKey (morphLastKey[g], key))
                {
                    morphHeld[g] = true;
                    continue;
                }
                if (g == 0)
                {
                    const uint16_t top = octaveTable ? static_cast<uint16_t> (K) : 0;
                    previousOctaveTop = resetMorph ? top : currentOctaveTop;
                    currentOctaveTop = top;
                }
                if (!resetMorph)
                {
                    if (reference_)
                        std::copy (morphNew (g) - 1, morphNew (g) - 1 + kMorphStride, morphOld (g) - 1); // the previous "new" buffer becomes the old one
                    else
                        morphNewSlot[g] ^= 1; // the same without the copy: the two buffers swap roles, and the new one is written in full below
                }
                float* a = morphOld (g);
                float* b = morphNew (g);
                if (g > 0 && spreadShift == 0.0f)
                {
                    // no morph spread: every group asks for the same cycle, so the first one is copied (the same samples, built once)
                    const float* first = morphNew (0);
                    std::copy (first - 1, first - 1 + kMorphStride, b - 1);
                }
                else
                {
                    // a morph that moves (this build asks for another frame or amount than the last one of this oscillator) never asks for the same cycle again: only a cycle of a
                    // held morph is stored for the other voices of a chord (the cache only saves time: a hit has the samples of a build)
                    const bool moving = morphKeyOk[g] && (!sameBits (morphKeyFrame[g], framePos) || !sameBits (morphKeyM[g], key.m));
                    morphKeyOk[g] = true;
                    morphKeyFrame[g] = framePos;
                    morphKeyM[g] = key.m;
                    if (cache == nullptr || !cache->fetch (key, b - 1))
                    {
                        SB_SECTION (sections::oscMorphBuild);
                        if (morphScratchPtr != nullptr)
                        {
                            if (bandOnly (tick))
                                buildBandCycle (wt, framePos, K, b, *morphScratchPtr, octaveTable);
                            else
                                buildMorphCycle (wt, framePos, true, tick.morphType, key.m, K, incMax, sampleRate, b, *morphScratchPtr, tick.lowMorph, tick.scalarWarp, reference_);
                        }
                        if (cache != nullptr && (reference_ || !moving))
                            cache->store (key, b - 1);
                    }
                }
                if (reference_)
                {
                    if (resetMorph)
                        std::copy (b - 1, b - 1 + kMorphStride, a - 1);
                }
                else
                {
                    morphLastKey[g] = key;
                    morphLastKeyOk[g] = true;
                    morphHeld[g] = resetMorph; // a new note: after the first build the old and the new cycle are the same, so the old one is not written and the new one is read alone
                }
            }
            // after the build of the first period the old and the new cycle are the same (the weight of the cross-fade does not matter): the age starts at the voice's slot, so its next build
            // comes that many periods earlier, and the builds of a chord's voices fall in different periods
            morphAge = resetMorph ? morphStaggerSlot (morphStagger, rebuildEvery / kControlPeriod) * kControlPeriod : 0;
        }
    }

    /** Returns true when the supplied amplitude was applied inside the two-phase output stage.
        In that case optional rawL/rawR carry the ungated host-frame carrier for source meters. */
    bool render (int t0, int n, float* L, float* R, const float* const* cross, double sampleRate,
                 const float* classicAmp = nullptr, float* rawL = nullptr, float* rawR = nullptr, int framesInTick = kControlPeriod, const float* levels = nullptr) noexcept
    {
        const bool fadingLevel = tick.level == 0.0f && tick.active && morphActive && singleBandCarrier()
            && (levels != nullptr || bandLevel > 0.0f || hasClassicAmpTail());
        const bool classic = !pending && tick.law == 1 && tick.wt != nullptr && (tick.level > 0.0f || fadingLevel);
        const uint8_t classicRate = classic && usesWarpDecimator() ? (tick.lowWarp ? kOversampleLow : kOversample) : 0;
        const bool plainClassic = classic && classicRate == 0 && !history.empty();
        const bool halfband = plainClassic && morphActive && singleBandCarrier();
        const uint8_t outputRate = halfband ? 1 : classicRate;
        if (!plainClassic || outputRate != classicHistoryRate)
            resetClassicOutput();
        if (outputRate != classicHistoryRate || (plainClassic && !classicPlainDirty))
        {
            // Different decimators keep different input windows in the same storage.
            clearDecimatorHistory();
            classicHistoryRate = outputRate;
        }
        if (halfband)
        {
            float midL[kControlPeriod] = {}, midR[kControlPeriod] = {};
            renderSignal (t0, n, L, R, cross, sampleRate, midL, midR, framesInTick, levels);
            if (rawL != nullptr && rawR != nullptr)
            {
                std::copy_n (L, n, rawL);
                std::copy_n (R, n, rawR);
            }
            static_assert (classicwt::kHalfbandState <= classicwt::kPlainHistory, "plain output stages share history");
            for (int k = 0; k < n; ++k)
            {
                const float amplitude = classicAmp != nullptr ? classicAmp[k] : 1.0f;
                L[k] = classicwt::halfbandSample (L[k] * amplitude, midL[k] * amplitude, history.data());
                R[k] = classicwt::halfbandSample (R[k] * amplitude, midR[k] * amplitude, history.data() + classicwt::kPlainHistory);
            }
            classicPlainDirty = true;
            return classicAmp != nullptr;
        }
        bandLevel = tick.level;
        renderSignal (t0, n, L, R, cross, sampleRate, nullptr, nullptr, framesInTick);
        if (plainClassic)
        {
            // The unwarped oscillator uses the first lane's idle warp history.
            static_assert (2 * classicwt::kPlainHistory <= kTaps - 1, "plain output fits one warp history");
            const auto& plainTaps = bandOnly (tick) && morphActive ? classicwt::kWavetableTapsBand : classicwt::kWavetableTaps1;
            classicwt::filterPlain (L, n, history.data(), plainTaps);
            classicwt::filterPlain (R, n, history.data() + classicwt::kPlainHistory, plainTaps);
            classicPlainDirty = true;
        }
        return false;
    }

    bool hasClassicAmpTail() const noexcept
    {
        if (classicHistoryRate != 1 || !classicPlainDirty)
            return false;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < classicwt::kHalfbandState; ++i)
                if (std::fabs (history[ch * classicwt::kPlainHistory + i]) > 1.0e-8f)
                    return true;
        return false;
    }

private:
    // The measured oscillator level closes 5% of the remaining gap on each
    // of the two carrier reads, before the polyphase output filter.
    float nextBandLevel (float target) noexcept
    {
        const float next = bandLevel + 0.05f * (target - bandLevel);
        bandLevel = next == bandLevel || (target == 0.0f && next < 1e-20f) ? target : next;
        return bandLevel;
    }

    bool singleBandCarrier() const noexcept
    {
        return bandOnly (tick) && curCount == 1 && prevCount == 1 && !history.empty();
    }

    bool usesWarpDecimator() const noexcept
    {
        return tick.oversample || warpNeedsOversampling (tick.warp[0]) || warpNeedsOversampling (tick.warp[1]);
    }

    void clearDecimatorHistory() noexcept
    {
        if (historyDirty)
        {
            std::fill (history.begin(), history.end(), 0.0f);
            historyDirty = false;
        }
    }

    void resetClassicOutput() noexcept
    {
        if (classicPlainDirty)
        {
            std::fill_n (history.data(), 2 * classicwt::kPlainHistory, 0.0f);
            classicPlainDirty = false;
        }
    }

    void renderSignal (int t0, int n, float* L, float* R, const float* const* cross, double sampleRate, float* midL, float* midR, int framesInTick, const float* levels = nullptr) noexcept
    {
        if (pending || tick.wt == nullptr || (tick.level <= 0.0f && midL == nullptr)) // pending: the last tick (not yet applied) is silent
        {
            const OscTick& eff = pending ? pendingTick : tick;
            if (eff.law == 1 && eff.level <= 0.0f)
                advanceSilentPhases (t0, n, framesInTick);
            std::fill (L, L + n, 0.0f);
            std::fill (R, R + n, 0.0f);
            return;
        }
        const Wavetable& wt = *tick.wt;
        const int frames = wt.numFrames();
        if (frames <= 0 || wt.numKeys() <= 0)
        {
            std::fill (L, L + n, 0.0f);
            std::fill (R, R + n, 0.0f);
            return;
        }
        const bool morphing = morphActive;
        // A table-switch crossfade uses a common mip for both tables.
        const bool plainTable = !tick.oversample && tick.warp[0] == 0 && tick.warp[1] == 0 && !morphing && wtFadeOld == nullptr;
        const bool classicPlain = tick.law == 1 && plainTable;
        const float invP = framesInTick == kControlPeriod ? 1.0f / kControlPeriod : 1.0f / static_cast<float> (framesInTick);
        if (!reference_ && simpleFast_ && curCount == 1 && prevCount == 1 && plainTable)
        {
            if (curGainL[0] == 0.0f && curGainR[0] == 0.0f && prevGainL[0] == 0.0f && prevGainR[0] == 0.0f)
            {
                std::fill (L, L + n, 0.0f);
                std::fill (R, R + n, 0.0f);
                warpAa[0][0] = warpAa[0][1] = warpadaa::State{};
                blepPend[0] = BlepPending{};
                const double adv = static_cast<double> (curInc[0]) * 4294967296.0 * n;
                const uint32_t wraps = static_cast<uint32_t> (adv * (1.0 / 4294967296.0));
                phase[0] += static_cast<uint32_t> (adv - static_cast<double> (wraps) * 4294967296.0);
                saveLastCross (cross, n);
                SB_SECTION (sections::oscTable);
                ++simpleCalls_;
                return;
            }
            const float nyq = static_cast<float> (0.5 * sampleRate);
            const float fmax = std::max (curInc[0], prevInc[0]) * static_cast<float> (sampleRate);
            const float ratio = nyq / std::max (fmax, 1.0f);
            int N;
            const int level = playbackLevel (0, ratio, classicPlain, N);
            const int16_t* simpleCycle = nullptr;
            if (frames < 2)
            {
                simpleCycle = wt.cycle (0, level);
            }
            else if (!tick.smooth)
            {
                const int fnew = steppedFrame (curFrameOf[0], frames, tick.law);
                const int fold = std::clamp (frameIdx[0] < 0 ? fnew : frameIdx[0], 0, frames - 1);
                const StepPlan plan = planStepCrossfade (wt, fold, fnew, static_cast<float> (t0) * invP, static_cast<float> (t0 + n) * invP);
                if (plan.numReads == 1)
                {
                    simpleCycle = wt.cycle (plan.key[0], level);
                    if (t0 + n >= framesInTick)
                        frameIdx[0] = fnew;
                }
            }
            else
            {
                const float fpos = smoothFrame (curFrameOf[0], frames, tick.law);
                const float pfpos = smoothFrame (prevFrameOf[0], frames, tick.law);
                if (std::fabs (fpos - pfpos) < 1.0f)
                {
                    const Wavetable::KeyPair curK = wt.locate (fpos);
                    const Wavetable::KeyPair prevK = wt.locate (pfpos);
                    if (wt.numKeys() <= 1 || (curK.w == 0.0f && prevK.a == curK.a && prevK.w == 0.0f))
                        simpleCycle = wt.cycle (curK.a, level);
                }
            }
            if (simpleCycle != nullptr)
            {
                SB_SECTION (sections::oscTable);
                float mw0 = 1.0f, mw1 = 1.0f;
                if (tick.blendLevels && mipBlend (0, level, ratio, classicPlain, t0 + n >= framesInTick, mw0, mw1))
                {
                    // the two levels of the blend: this one written, the coarser one added (the sums of the general path: 0 + fine + coarse)
                    const int Nc = Wavetable::size (level + 1);
                    uint32_t phc = phase[0];
                    renderSimple (L, R, t0, n, phase[0], simpleCycle, static_cast<float> (N), N, prevGainL[0] * mw0, curGainL[0] * mw1, prevGainR[0] * mw0, curGainR[0] * mw1,
                                  prevInc[0], curInc[0], invP, wt.scale());
                    renderPlain (L, R, t0, n, phc, simpleCycle + Wavetable::levelStep (level), static_cast<const int16_t*> (nullptr), 0.0f, 0.0f, static_cast<float> (Nc), Nc,
                                 prevGainL[0] * (1.0f - mw0), curGainL[0] * (1.0f - mw1), prevGainR[0] * (1.0f - mw0), curGainR[0] * (1.0f - mw1), prevInc[0], curInc[0], invP,
                                 0.0f, true, wt.scale());
                }
                else
                renderSimple (L, R, t0, n, phase[0], simpleCycle, static_cast<float> (N), N, prevGainL[0], curGainL[0], prevGainR[0], curGainR[0],
                              prevInc[0], curInc[0], invP, wt.scale());
                saveLastCross (cross, n);
                ++simpleCalls_;
                return;
            }
        }
        ++nonSimpleCalls_;
        std::fill (L, L + n, 0.0f);
        std::fill (R, R + n, 0.0f);
        const bool aaOn = (synthyboy::aa::off() & synthyboy::aa::kWarpAdaa) == 0;
        const bool classicWarpPair = aaOn && warpadaa::isClassicTransfer (tick.warp[0]) && warpadaa::isClassicTransfer (tick.warp[1]);
        const bool blepOn = (synthyboy::aa::off() & synthyboy::aa::kBlep) == 0;
        const bool blampOn = (synthyboy::aa::off() & synthyboy::aa::kBlamp) == 0;
        const double nyq = 0.5 * sampleRate;
        // a warp can create content far above the pitch: the oscillator then runs at four times the rate, with a band limited decimation
        const bool warped = usesWarpDecimator();
        // the decimator history is sized for the tier's unison count: the oversampled path never goes past it
        const int count = warped ? std::min (std::max (curCount, prevCount), historyVoices) : std::max (curCount, prevCount);
        const int cs0 = tick.warpSrc[0], cs1 = tick.warpSrc[1];
        SB_SECTION (warped ? sections::oscWarp : (morphing ? sections::oscMorph : sections::oscTable));
        const int morphPairs = std::max (1, (curCount + 1) / 2);
        // (k + 1) / n of the weight of the second cycle: for a power of two n (the 32 sample chunks) the quotient is exactly (k + 1) * (1 / n) (both are exact scalings by 2^-m of an
        // integer below 2^24), so the divide is made once; for any other n the division stays
        const bool nPow2 = !reference_ && n > 0 && (n & (n - 1)) == 0;
        const float invN = 1.0f / static_cast<float> (n);
        auto stepFrac = [&] (int i) noexcept { return nPow2 ? static_cast<float> (i) * invN : static_cast<float> (i) / static_cast<float> (n); };
        // the same for every lane of this call
        float bw = 1.0f;
        for (int w = 0; w < 2; ++w)
            bw = std::max (bw, warpBandwidthFactor (tick.warp[w], std::clamp (tick.warpAmount[w] + std::max (0.0f, tick.warpSpread[w]), 0.0f, 1.0f)));
        // the exact 4x form decimates in two stages (pre19, post64); the 2x form and the 4x form of the Math economy group in one (32 and 128 taps)
        const bool classicDecimator = classicHistoryRate >= 2;
        const bool cascade = !classicDecimator && !tick.lowWarp && !tick.fastMath;
        // os: the rate of the generated signal; nt: the taps of the filter that reads it (its window has nt - 1 samples of history in front of this call's)
        const int os = tick.lowWarp ? kOversampleLow : kOversample;
        constexpr int classicTaps2 = sizeof (classicwt::kTaps2) / sizeof (float);
        constexpr int classicTaps4 = sizeof (classicwt::kTaps4) / sizeof (float);
        static_assert (classicTaps2 <= kTaps && classicTaps4 <= kTaps, "classic decimators fit the warp history");
        const int nt = classicDecimator ? (tick.lowWarp ? classicTaps2 : classicTaps4)
                                        : (tick.lowWarp ? kTapsLow : (cascade ? kPreTaps : kTaps));
        const int windowOffset = classicDecimator ? os - 1 : 1;
        // wos: the samples per output of the signal the last filter reads (the 2x signal of the first stage, or the generated signal)
        const int wos = cascade ? 2 : os;
        const double rateI = sampleRate * (warped ? os : 1);
        // the last filter of the oversampled path: the window x (x[0] the oldest sample the output reads) -> one sample at the output rate
        auto decimate = [&] (const float* x) noexcept
        {
            if (classicDecimator)
                return tick.lowWarp ? classicwt::filter (x, classicwt::kTaps2) : classicwt::filter (x, classicwt::kTaps4);
            float acc = 0.0f;
            if (tick.lowWarp)
                acc = dot32 (x, kDecimator2Rev.c); // tier low: the same taps, four partial sums (rounding differs from the sequential sum by about 1e-7 relative)
            else if (tick.fastMath)
                acc = dot128 (x, kDecimator4Rev.c); // the 4x warp of a profile that keeps the Math economy group: the 128 taps in four partial sums, the same bound
            else
                acc = post64 (x);
            return acc;
        };
        // every output of a window (win[0] = the oldest sample the first output reads): the 2x decimator in runs of four outputs (dot32Run), the two stages of the exact 4x
        // one transposed on AArch64 (pre19Run, post64Run); the same bits as the sum per output. Not in the reference mode and not with tick.scalarWarp (the forms before,
        // kept for the comparison).
        const bool dec2Run = !classicDecimator && tick.lowWarp && !reference_;
        const bool dec4Run = kDecimatorLanes && decimatorRuns_ && cascade && !reference_ && !tick.scalarWarp;
        auto decimateAll = [&] (const float* win, float* accs) noexcept
        {
            if (dec2Run)
                dot32Run (win, os, n, kDecimator2Rev.c, accs);
            else if (dec4Run)
                post64Run (win, n, accs);
            else
                for (int k = 0; k < n; ++k)
                    accs[k] = decimate (win + k * wos);
        };
        // Shared decimation: the decimator is linear and the same for every voice, so the voices whose gain does not change inside this call (previous gain == current gain in both
        // channels: out = g * dec (x)) are summed at the oversampled rate, weighted by their gains, and decimated once per channel instead of once per voice. The sum is formed over
        // the whole window (the per voice history and this period), so the per voice history stays as it was. Not bit identical to the per voice form: the float sums are in
        // another order (about 1e-7 relative).
        // A voice whose gain ramps: its gain is applied after the decimation, and a ramp does not commute with the filter, so the ramped gain is never applied to the
        // oversampled signal. But the ramp is linear in the time t of the output sample, g (t) = g0 + (g1 - g0) t, so dec (x) g (t) = dec (g0 x) + t dec ((g1 - g0) x):
        // the voices are summed twice, weighted by their previous gains (into the sums of the steady voices) and by their gain differences (the ramp sums), and the output is
        // dec (sum) + t dec (ramp sum). The same maths per voice; four decimations for any number of voices (two when no voice of the call ramps, or when all start from 0).
        auto steadyGain = [&] (int v) noexcept { return curGainL[v] == prevGainL[v] && curGainR[v] == prevGainR[v]; };
        bool shareDec = false, shareRamps = false;
        // every form of the decimator shares: the exact 4x one (the sums are formed at the 2x rate, on the output of each voice's first stage, and the second stage runs on them),
        // and at tier low the 2x one with 32 taps and the Math economy 4x one with its four partial sums (their output differs from the per voice form by rounding, m-109)
        if (warped && sharedDecimator_ && !history.empty())
        {
            // the voices that are rendered: steady ones, ramping ones, and of those the ones that start from silence (they add nothing to the sums of the previous gains)
            int steady = 0, ramping = 0, rampingFromZero = 0;
            for (int v = 0; v < count; ++v)
            {
                const bool prevZero = prevGainL[v] == 0.0f && prevGainR[v] == 0.0f;
                if (steadyGain (v))
                    steady += prevZero ? 0 : 1;
                else
                {
                    ++ramping;
                    rampingFromZero += prevZero ? 1 : 0;
                }
            }
            // the work in eighths of one decimation (32 outputs x the 64 taps of the second stage): a decimation 8, a voice's weighted sum over the window (127 samples of
            // the 2x signal, two channels) 1; the same ratio as the one stage filter had (128 taps, 255 samples). The plan
            // with the least work is taken, on a tie the one that shares less; the counts where the plans cross are measured (docs/measurements).
            const int none = 8 * (steady + ramping);
            const int steadyOnly = 16 + steady + 8 * ramping;
            const int all = ((steady > 0 || ramping > rampingFromZero) ? 16 : 0) + (ramping > 0 ? 16 : 0) + steady + 2 * (ramping - rampingFromZero) + rampingFromZero;
            if (ramping > 0 && (sharedDecimatorRamps_ == 2 || (sharedDecimatorRamps_ == 1 && all < none && all < steadyOnly)))
                shareDec = shareRamps = true;
            else
                shareDec = steady >= kSharedDecimatorMin; // (steadyOnly < none)
        }
        constexpr int kWindowMax = kTaps - 1 + kOversample * kControlPeriod;
        float sumL[kWindowMax], sumR[kWindowMax]; // written by the first shared voice, read only after it
        float rampL[kWindowMax], rampR[kWindowMax]; // the same for the gain differences of the ramping voices
        bool sumInit = false, rampInit = false;
        for (int v = 0; v < count; ++v)
        {
            const float a0 = curWarpA[0][v], a1 = curWarpA[1][v];
            if (midL == nullptr && curGainL[v] == 0.0f && curGainR[v] == 0.0f && prevGainL[v] == 0.0f && prevGainR[v] == 0.0f)
            {
                warpAa[v][0] = warpAa[v][1] = warpadaa::State{};
                blepPend[v] = BlepPending{};
                // silent voice: advance the phase only
                {
                    // the phase advance of n samples at the final increment, modulo 2^32, without a 64 bit conversion (a library call on ARM): the double product is exact
                    const double adv = static_cast<double> (curInc[v]) * 4294967296.0 * n;
                    const uint32_t wraps = static_cast<uint32_t> (adv * (1.0 / 4294967296.0));
                    phase[v] += static_cast<uint32_t> (adv - static_cast<double> (wraps) * 4294967296.0);
                }
                continue;
            }
            const float fmax = std::max (curInc[v], prevInc[v]) * static_cast<float> (sampleRate) * bw;
            // band limit: the coarsest level that keeps the highest harmonic below Nyquist (of the rate the oscillator runs at); levelFor () and size () are functions of this one
            // number, so the lane keeps the last answer for it
            const float ratio = static_cast<float> (warped ? warpBandLimit() * sampleRate : nyq) / std::max (fmax, 1.0f);
            int N;
            const int level = playbackLevel (v, ratio, classicPlain, N);
            // two cycles (float* for morphing, int16_t* for plain wavetable) or 3/4 cycles for cross-segment step/jump crossfades
            const float* cA = nullptr;
            const float* cB = nullptr;
            const int16_t* cA16 = nullptr;
            const int16_t* cB16 = nullptr;
            MultiCycles multi;
            const float wtScale = wt.scale();
            float wB0 = 0.0f, wB1 = 0.0f;
            const float tEnd = static_cast<float> (t0 + n) * invP, tStart = static_cast<float> (t0) * invP;
            if (morphing)
            {
                const int g = std::min (morphGroups - 1, (v / 2) * morphGroups / morphPairs);
                if (!reference_ && morphHeld[g])
                {
                    cA = morphNew (g); // held: the old cycle is the new one, the cross-fade of two equal cycles is that cycle (see updateMorph ())
                    cB = nullptr;
                }
                else
                {
                    cA = morphOld (g);
                    cB = morphNew (g);
                    const float len = static_cast<float> (kMorphRebuild);
                    wB0 = std::min (1.0f, (static_cast<float> (morphAge) + tStart * kControlPeriod) / len);
                    wB1 = std::min (1.0f, (static_cast<float> (morphAge) + tEnd * kControlPeriod) / len);
                    // Tier low, second half of the 512 sample rebuild period: the weight of the new cycle is exactly 1 for the whole chunk, so only that cycle is read. NOT bit identical:
                    // yA + (yB - yA) * 1 differs from yB by the rounding of the sum, at most 3 * 2^-24 of the larger sample (about 1.8e-7 relative; docs/MPC.md "Sound differences at tier low").
                    if (lowMorphSingle_ && !reference_ && tick.lowMorph && wB0 == 1.0f && wB1 == 1.0f)
                    {
                        cA = cB;
                        cB = nullptr;
                    }
                }
                N = Wavetable::kCycle;
            }
            else
            {
                auto applyStepPlan = [&] (int fold, int fnew) noexcept
                {
                    const StepPlan plan = planStepCrossfade (wt, fold, fnew, tStart, tEnd);
                    if (plan.numReads == 1)
                    {
                        cA16 = wt.cycle (plan.key[0], level);
                        cB16 = nullptr;
                        wB0 = wB1 = 0.0f;
                    }
                    else if (plan.numReads == 2)
                    {
                        cA16 = wt.cycle (plan.key[0], level);
                        cB16 = wt.cycle (plan.key[1], level);
                        wB0 = plan.wOld;
                        wB1 = plan.wNew;
                    }
                    else
                    {
                        if (plan.numReads == 3) ++step3Reads_;
                        else if (plan.numReads == 4) ++step4Reads_;
                        multi.mode = plan.mode;
                        for (int idxK = 0; idxK < plan.numReads; ++idxK)
                            multi.c[idxK] = wt.cycle (plan.key[idxK], level);
                        multi.wOld = plan.wOld;
                        multi.wNew = plan.wNew;
                        multi.scale = wtScale;
                        multi.scaleOld = wtScale;
                        multi.scaleNew = wtScale;
                        wB0 = tStart;
                        wB1 = tEnd;
                    }
                };
                if (wtFadeOld != nullptr && wtFadeOld->numFrames() > 0 && wtFadeOld->numKeys() > 0)
                {
                    // Table switch crossfade over tableFadeSamples_ (this period is the part wtFadePos .. wtFadePos + kControlPeriod of it): the old table's cycle(s), at the frame the lane
                    // had at the switch, into the new table's cycle(s) at the same phase. The new table is read at the frame of this period's end.
                    const Wavetable& wtOld = *wtFadeOld;
                    const int oldFrames = wtOld.numFrames();
                    const float oldPos = oldFrames >= 2 ? std::clamp (wtFadeOldPos[v], 0.0f, static_cast<float> (oldFrames - 1)) : 0.0f;
                    const float fadeScale = 1.0f / static_cast<float> (tableFadeSamples_);
                    const float fadeW0 = static_cast<float> (wtFadePos + t0) * fadeScale, fadeW1 = static_cast<float> (wtFadePos + t0 + n) * fadeScale;
                    float newPos = 0.0f;
                    int fnewStep = 0;
                    if (frames >= 2)
                    {
                        if (tick.smooth)
                            newPos = smoothFrame (curFrameOf[v], frames, tick.law);
                        else
                        {
                            fnewStep = steppedFrame (curFrameOf[v], frames, tick.law);
                            newPos = static_cast<float> (fnewStep);
                        }
                    }
                    const Wavetable::KeyPair kOld = wtOld.locate (oldPos);
                    const Wavetable::KeyPair kNew = wt.locate (newPos);
                    const float w0 = wtOld.numKeys() > 1 ? kOld.w : 0.0f;
                    const float w1 = wt.numKeys() > 1 ? kNew.w : 0.0f;
                    const bool oldExact = (w0 == 0.0f || w0 == 1.0f);
                    const bool newExact = (w1 == 0.0f || w1 == 1.0f);
                    const float scaleOld = wtOld.scale();
                    const float scaleNew = wtScale;
                    if (oldExact && newExact)
                    {
                        const int k0 = w0 == 1.0f ? kOld.a + 1 : kOld.a;
                        const int k1 = w1 == 1.0f ? kNew.a + 1 : kNew.a;
                        if (scaleOld == scaleNew)
                        {
                            cA16 = wtOld.cycle (k0, level);
                            cB16 = wt.cycle (k1, level);
                        }
                        else
                        {
                            multi.mode = StepPlan::kPairScale;
                            multi.c[0] = wtOld.cycle (k0, level);
                            multi.c[1] = wt.cycle (k1, level);
                            multi.scaleOld = scaleOld;
                            multi.scaleNew = scaleNew;
                            multi.scale = scaleNew;
                        }
                    }
                    else if (oldExact)
                    {
                        const int k0 = w0 == 1.0f ? kOld.a + 1 : kOld.a;
                        multi.mode = StepPlan::kTriSingleOld;
                        multi.c[0] = wtOld.cycle (k0, level);
                        multi.c[1] = wt.cycle (kNew.a, level);
                        multi.c[2] = wt.cycle (kNew.a + 1, level);
                        multi.wNew = w1;
                        multi.scaleOld = scaleOld;
                        multi.scaleNew = scaleNew;
                        multi.scale = scaleNew;
                    }
                    else if (newExact)
                    {
                        const int k1 = w1 == 1.0f ? kNew.a + 1 : kNew.a;
                        multi.mode = StepPlan::kTriSingleNew;
                        multi.c[0] = wtOld.cycle (kOld.a, level);
                        multi.c[1] = wtOld.cycle (kOld.a + 1, level);
                        multi.c[2] = wt.cycle (k1, level);
                        multi.wOld = w0;
                        multi.scaleOld = scaleOld;
                        multi.scaleNew = scaleNew;
                        multi.scale = scaleNew;
                    }
                    else
                    {
                        multi.mode = StepPlan::kQuad;
                        multi.c[0] = wtOld.cycle (kOld.a, level);
                        multi.c[1] = wtOld.cycle (kOld.a + 1, level);
                        multi.c[2] = wt.cycle (kNew.a, level);
                        multi.c[3] = wt.cycle (kNew.a + 1, level);
                        multi.wOld = w0;
                        multi.wNew = w1;
                        multi.scaleOld = scaleOld;
                        multi.scaleNew = scaleNew;
                        multi.scale = scaleNew;
                    }
                    wB0 = fadeW0;   // every form above: the weight of the new table over this chunk
                    wB1 = fadeW1;
                    if (!tick.smooth && frames >= 2 && t0 + n >= framesInTick)
                        frameIdx[v] = fnewStep;
                }
                else if (frames < 2)
                {
                    cA16 = wt.cycle (0, level);
                    cB16 = nullptr;
                    wB0 = wB1 = 0.0f;
                }
                else if (tick.smooth)
                {
                    const float fpos = smoothFrame (curFrameOf[v], frames, tick.law);
                    const float pfpos = smoothFrame (prevFrameOf[v], frames, tick.law);
                    if (std::fabs (fpos - pfpos) >= 1.0f)
                    {
                        const int fold = std::clamp (static_cast<int> (std::round (pfpos)), 0, frames - 1);
                        const int fnew = std::clamp (static_cast<int> (std::round (fpos)), 0, frames - 1);
                        applyStepPlan (fold, fnew);
                    }
                    else
                    {
                        const Wavetable::KeyPair curK = wt.locate (fpos);
                        const Wavetable::KeyPair prevK = wt.locate (pfpos);
                        const float ff1 = curK.w;
                        const float ff0 = prevK.a == curK.a ? prevK.w : (prevK.a < curK.a ? 0.0f : 1.0f);
                        wB0 = lerp (ff0, ff1, tStart);
                        wB1 = lerp (ff0, ff1, tEnd);
                        cA16 = wt.cycle (curK.a, level);
                        cB16 = (wt.numKeys() > 1 && (wB0 > 1.0e-4f || wB1 > 1.0e-4f)) ? wt.cycle (curK.a + 1, level) : nullptr;
                    }
                }
                else
                {
                    // Cross-fade frame changes over the control period.
                    const int fnew = steppedFrame (curFrameOf[v], frames, tick.law);
                    const int fold = std::clamp (frameIdx[v] < 0 ? fnew : frameIdx[v], 0, frames - 1);
                    applyStepPlan (fold, fnew);
                    if (t0 + n >= framesInTick)
                        frameIdx[v] = fnew;
                }
            }
            const bool hasBlend = morphing ? (cB != nullptr) : (cB16 != nullptr || multi.c[0] != nullptr);
            const float fscale = static_cast<float> (N);
            // Tier high, the plain table read (not oversampled, no spectral morph): the level and the next coarser one are cross-faded (mipBlend ()). The coarser cycles are the
            // same keys one level on (Wavetable::levelStep), read at their own size. The oversampled path needs none of it: its level changes happen above the output band
            // (band limit 3.2, 2.0 or 1.0 times the host rate, warpBandLimitFactor ()) and the decimator removes them; a morph cycle is built to the harmonic count of the pitch, not from the levels.
            float mw0 = 1.0f, mw1 = 1.0f;
            const bool mip = tick.blendLevels && !warped && !morphing && mipBlend (v, level, ratio, classicPlain, t0 + n >= framesInTick, mw0, mw1);
            const int Nc = mip ? Wavetable::size (level + 1) : N;
            const float fscaleC = static_cast<float> (Nc);
            const int16_t* cA16c = nullptr;
            const int16_t* cB16c = nullptr;
            MultiCycles multiC;
            std::ptrdiff_t levelRewind = 0; // cycle (key, level) - cycle (key, 0)
            for (int l = 0; l < level; ++l)
                levelRewind += Wavetable::levelStep (l);
            float mipWk = 1.0f; // the weight of the finer level at the sample being made (the sampleAt () loop sets it)
            if (mip)
            {
                const std::ptrdiff_t step = Wavetable::levelStep (level);
                cA16c = cA16 != nullptr ? cA16 + step : nullptr;
                cB16c = cB16 != nullptr ? cB16 + step : nullptr;
                multiC = multi;
                for (auto& c : multiC.c)
                    if (c != nullptr)
                        c += step;
            }
            const float pgL = prevGainL[v] * mw0, cgL = curGainL[v] * mw1, pgR = prevGainR[v] * mw0, cgR = curGainR[v] * mw1; // the gains of the finer level (mip only)
            const float pgLc = prevGainL[v] * (1.0f - mw0), cgLc = curGainL[v] * (1.0f - mw1), pgRc = prevGainR[v] * (1.0f - mw0), cgRc = curGainR[v] * (1.0f - mw1);
            const float f0Hz = std::max (curInc[v], prevInc[v]) * static_cast<float> (sampleRate);
            const bool filt0 = tick.warp[0] == kWarpFilterLpf || tick.warp[0] == kWarpFilterHpf;
            const bool filt1 = tick.warp[1] == kWarpFilterLpf || tick.warp[1] == kWarpFilterHpf;
            float* fz = filterState[v];
            // the one pole filters of the Filter LPF / HPF warps: two cascaded poles at ratio * f0
            // the pole gain of a filter slot: constant during this call (type, amount, f0Hz and the rate do not change inside it), so it is computed once per lane (the reference
            // path computes it per sample as before)
            auto filterGain = [&] (int type, float amount) noexcept
            {
                const float ratio = (type == kWarpFilterLpf ? 1.0f : 0.5f) * std::exp2 (7.0f * amount);
                const float x = std::min (kTwoPif * ratio * f0Hz / static_cast<float> (rateI), 8.0f);
                return x / (1.0f + x);
            };
            const float gain0 = filt0 && !reference_ ? filterGain (tick.warp[0], a0) : 0.0f, gain1 = filt1 && !reference_ ? filterGain (tick.warp[1], a1) : 0.0f;
            auto filterStage = [&] (int slot, int type, float amount, float y) noexcept
            {
                const float g = reference_ ? filterGain (type, amount) : (slot == 0 ? gain0 : gain1);
                float* z = fz + slot * 2;
                if (type == kWarpFilterLpf)
                {
                    z[0] += g * (y - z[0]);
                    z[1] += g * (z[0] - z[1]);
                    return z[1];
                }
                const float h1 = y - (z[0] += g * (y - z[0]));
                return h1 - (z[1] += g * (h1 - z[1]));
            };
            // one sample of the oscillator at the (32 bit) phase `ph`; k selects the sample of the cross signals, wB is the weight of the second cycle
            auto sampleAt = [&] (uint32_t ph, int k, float fk, float wB, bool probe = false) noexcept
            {
                const float p = static_cast<float> (ph >> 8) * (1.0f / 16777216.0f);
                float window = 1.0f, w2 = 1.0f, pp = p;
                // the other oscillator is interpolated between its samples (fk = position inside the sample k, 1 = at k)
                const float m0 = cs0 >= 0 && cross != nullptr && cross[cs0] ? lerp (k > 0 ? cross[cs0][k - 1] : lastCross[cs0], cross[cs0][k], fk) : 0.0f;
                const float m1 = cs1 >= 0 && cross != nullptr && cross[cs1] ? lerp (k > 0 ? cross[cs1][k - 1] : lastCross[cs1], cross[cs1][k], fk) : 0.0f;
                if (tick.warp[0] == kWarpPdSelfClassic)
                    pp = frac (pp + 0.60f * a0 * a0 * (probe ? 0.0f : fz[0]));
                else if (tick.warp[0] != 0)
                    pp = warpPhase (tick.warp[0], pp, a0, tick.warpPhase[0], m0, window, tick.remap, tick.fastMath, tick.law == 1);
                // classic Pulse (PWM): the part of the cycle after the step holds the first sample of the table frame at full bandwidth (level 0), whatever the band limit of the pitch
                bool holdRaw = tick.law == 1 && tick.warp[0] == kWarpPulse && pp >= 1.0f && !morphing;
                if (tick.warp[1] == kWarpPdSelfClassic)
                    pp = frac (pp + 0.60f * a1 * a1 * (probe ? 0.0f : fz[2]));
                else if (tick.warp[1] != 0)
                {
                    pp = warpPhase (tick.warp[1], pp, a1, tick.warpPhase[1], m1, w2, tick.remap, tick.fastMath, tick.law == 1);
                    window *= w2;
                    holdRaw = tick.law == 1 && tick.warp[1] == kWarpPulse && tick.warp[0] == kWarpNone && pp >= 1.0f && !morphing;
                }
                auto readTable = [&] (int idx, float fr, float wB) noexcept -> float
                {
                    if (multi.c[0] != nullptr)
                        return evalMulti (multi, idx, fr, wB);
                    if (morphing)
                    {
                        float r = hermite (cA + idx, fr);
                        if (cB != nullptr)
                            r = lerp (r, hermite (cB + idx, fr), wB);
                        return r;
                    }
                    float r = hermite (cA16 + idx, fr, wtScale);
                    if (cB16 != nullptr)
                        r = lerp (r, hermite (cB16 + idx, fr, wtScale), wB);
                    return r;
                };
                // sample 0 of the unfiltered (level 0) cycle: the cycles of the chosen level less the offset of the levels before it
                auto readHeld = [&] (float wB) noexcept -> float
                {
                    if (multi.c[0] != nullptr)
                    {
                        MultiCycles m0 = multi;
                        for (auto& c : m0.c)
                            if (c != nullptr)
                                c -= levelRewind;
                        return evalMulti (m0, 0, 0.0f, wB);
                    }
                    float r = static_cast<float> ((cA16 - levelRewind)[0]) * wtScale;
                    if (cB16 != nullptr)
                        r = lerp (r, static_cast<float> ((cB16 - levelRewind)[0]) * wtScale, wB);
                    return r;
                };
                auto read = [&] (float q) noexcept
                {
                    q -= ffloor (q);
                    const float pos = q * fscale;
                    const int idx = std::clamp (static_cast<int> (pos), 0, N);
                    const float fr = pos - static_cast<float> (idx);
                    if (mip)
                    {
                        // the same phase in the coarser level's cycle(s), then the cross-fade of the two levels
                        const float posC = q * fscaleC;
                        const int idxC = std::clamp (static_cast<int> (posC), 0, Nc);
                        const float frC = posC - static_cast<float> (idxC);
                        float rc;
                        if (multiC.c[0] != nullptr)
                            rc = evalMulti (multiC, idxC, frC, wB);
                        else
                        {
                            rc = hermite (cA16c + idxC, frC, wtScale);
                            if (cB16c != nullptr)
                                rc = lerp (rc, hermite (cB16c + idxC, frC, wtScale), wB);
                        }
                        return lerp (rc, readTable (idx, fr, wB), mipWk);
                    }
                    return readTable (idx, fr, wB);
                };
                float y = holdRaw ? readHeld (wB) : read (pp);
                if (!probe)
                {
                    if (tick.warp[0] == kWarpPdSelfClassic)
                        fz[0] = y;
                    if (tick.warp[1] == kWarpPdSelfClassic)
                        fz[2] = y;
                }
                // Odd/Even: the table read at the phase and half a cycle later, mixed as even / odd harmonics
                for (int sl = 0; sl < 2; ++sl)
                    if (tick.warp[sl] == kWarpOddEven)
                    {
                        const float am = sl == 0 ? a0 : a1;
                        const float y2 = read (pp + 0.5f);
                        const float ev = 0.5f * (y + y2), od = 0.5f * (y - y2);
                        y = std::min (1.0f, 2.0f * am) * ev + std::min (1.0f, 2.0f * (1.0f - am)) * od;
                        break;
                    }
                y *= window;
                if (classicWarpPair && !probe)
                    return warpadaa::stepClassicPair (tick.warp[0], tick.warp[1], warpAa[v][0], y, a0, a1, tick.fastMath);
                if (tick.warp[0] != 0)
                    y = (!probe && tick.law == 1 && (tick.warp[0] == kWarpAmA || tick.warp[0] == kWarpAmB || tick.warp[0] == kWarpRmA || tick.warp[0] == kWarpRmB))
                            ? classicAmRmSample (tick.warp[0], 0, tick.warpSrc[0], y, a0, m0)
                            : ((!probe && aaOn && warpIsSampleDomain (tick.warp[0]))
                                   ? warpadaa::step (tick.warp[0], warpAa[v][0], y, a0, tick.fastMath)
                                   : warpSample (tick.warp[0], y, a0, m0, tick.fastMath));
                if (tick.warp[1] != 0)
                    y = (!probe && tick.law == 1 && (tick.warp[1] == kWarpAmA || tick.warp[1] == kWarpAmB || tick.warp[1] == kWarpRmA || tick.warp[1] == kWarpRmB))
                            ? classicAmRmSample (tick.warp[1], 1, tick.warpSrc[1], y, a1, m1)
                            : ((!probe && aaOn && warpIsSampleDomain (tick.warp[1]))
                                   ? warpadaa::step (tick.warp[1], warpAa[v][1], y, a1, tick.fastMath)
                                   : warpSample (tick.warp[1], y, a1, m1, tick.fastMath));
                if (!probe && filt0)
                    y = filterStage (0, tick.warp[0], a0, y);
                if (!probe && filt1)
                    y = filterStage (1, tick.warp[1], a1, y);
                return y;
            };
            uint32_t ph = phase[v];
            if (midL != nullptr)
            {
                // Extend the Q32 phase with 24 fractional bits in otherwise idle filter-history slots.
                // Keep both carrier reads on one clock, including across splits at a MIDI event.
                float* clock = history.data() + classicwt::kHalfbandState;
                static_assert (classicwt::kHalfbandState + 4 <= classicwt::kPlainHistory, "clock fits the plain history");
                uint64_t pos = (static_cast<uint64_t> (ph) << 24) | static_cast<uint32_t> (clock[0]);
                const bool steady = curInc[v] == prevInc[v] && curInc[v] == freqInc[v];
                if (steady && (clock[1] != freqSemis[v] || clock[2] != static_cast<float> (sampleRate)))
                {
                    const double f = classicwt::kReferenceA4 * std::exp2 ((static_cast<double> (freqSemis[v]) - 69.0) / 12.0);
                    const double exact = classicwt::cyclesPerSample (std::min (sampleRate * 0.5, f), sampleRate);
                    clock[1] = freqSemis[v];
                    clock[2] = static_cast<float> (sampleRate);
                    clock[3] = static_cast<float> ((exact - curInc[v]) * 4294967296.0);
                }
                constexpr double q56 = 72057594037927936.0;
                const uint64_t steadyStep = steady ? static_cast<uint64_t> (static_cast<double> (curInc[v]) * q56 + static_cast<double> (clock[3]) * 16777216.0) : 0;
                for (int k = 0; k < n; ++k)
                {
                    const float t = static_cast<float> (t0 + k + 1) * invP;
                    const uint64_t step = steady ? steadyStep : static_cast<uint64_t> (lerp (prevInc[v], curInc[v], t) * q56);
                    const float blend = lerp (wB0, wB1, stepFrac (k + 1));
                    auto readPhase = [&] (uint64_t at) noexcept
                    {
                        const uint32_t turn = static_cast<uint32_t> (at >> 24);
                        auto read = [&] (const float* cycle, unsigned top)
                        {
                            if (top != 0)
                                return classicwt::readOctaveTable (cycle, Wavetable::kCycle, 2 * top, turn);
                            // The old side of a transition can still hold a full-size spectral morph.
                            const float tablePos = static_cast<float> (static_cast<double> (turn) * (fscale / 4294967296.0));
                            const int idx = static_cast<int> (tablePos);
                            return hermite (cycle + idx, tablePos - static_cast<float> (idx));
                        };
                        if (cB == nullptr)
                            return read (cA, currentOctaveTop);
                        return lerp (read (cA, previousOctaveTop), read (cB, currentOctaveTop), blend);
                    };
                    const float first = readPhase (pos);
                    const float mid = readPhase (pos + (step >> 1));
                    const float panL = lerp (prevBandPanL, bandPanL, t);
                    const float panR = lerp (prevBandPanR, bandPanR, t);
                    const float target = levels ? levels[k] : tick.level;
                    const float firstLevel = nextBandLevel (target);
                    const float midLevel = nextBandLevel (target);
                    L[k] = first * (panL * firstLevel);
                    R[k] = first * (panR * firstLevel);
                    midL[k] = mid * (panL * midLevel);
                    midR[k] = mid * (panR * midLevel);
                    pos += step;
                }
                ph = static_cast<uint32_t> (pos >> 24);
                clock[0] = static_cast<float> (pos & 0xffffffu);
            }
            else if (!warped && tick.warp[0] == 0 && tick.warp[1] == 0)
            {
                // the plain table read (no warp, no cross signal, no filter stage): the general sampleAt () below with its branches removed. p < 1, so the wrap of the
                // phase (q -= floor (q)) and the window factor 1 change nothing; the weight of the second cycle is only needed where there is one.
                if (morphing)
                {
                    if (reference_)
                        renderPlainReference (L, R, t0, n, ph, cA, cB, wB0, wB1, fscale, N, prevGainL[v], curGainL[v], prevGainR[v], curGainR[v], prevInc[v], curInc[v], invP, 1.0f);
                    else
                        renderPlain (L, R, t0, n, ph, cA, cB, wB0, wB1, fscale, N, prevGainL[v], curGainL[v], prevGainR[v], curGainR[v], prevInc[v], curInc[v], invP, nPow2 ? invN : 0.0f, true, 1.0f);
                }
                else if (mip)
                {
                    // the two levels one after the other, each with its share of the gain ramp (the shares add up to the gain): first the finer one, then the coarser one from
                    // the same phase
                    uint32_t phc = ph;
                    if (multi.c[0] != nullptr)
                    {
                        renderPlainMulti (L, R, t0, n, ph, multi, wB0, wB1, fscale, N, pgL, cgL, pgR, cgR, prevInc[v], curInc[v], invP, reference_ ? 0.0f : (nPow2 ? invN : 0.0f));
                        renderPlainMulti (L, R, t0, n, phc, multiC, wB0, wB1, fscaleC, Nc, pgLc, cgLc, pgRc, cgRc, prevInc[v], curInc[v], invP, reference_ ? 0.0f : (nPow2 ? invN : 0.0f));
                    }
                    else if (reference_)
                    {
                        renderPlainReference (L, R, t0, n, ph, cA16, cB16, wB0, wB1, fscale, N, pgL, cgL, pgR, cgR, prevInc[v], curInc[v], invP, wtScale);
                        renderPlainReference (L, R, t0, n, phc, cA16c, cB16c, wB0, wB1, fscaleC, Nc, pgLc, cgLc, pgRc, cgRc, prevInc[v], curInc[v], invP, wtScale);
                    }
                    else
                    {
                        renderPlain (L, R, t0, n, ph, cA16, cB16, wB0, wB1, fscale, N, pgL, cgL, pgR, cgR, prevInc[v], curInc[v], invP, nPow2 ? invN : 0.0f, true, wtScale);
                        renderPlain (L, R, t0, n, phc, cA16c, cB16c, wB0, wB1, fscaleC, Nc, pgLc, cgLc, pgRc, cgRc, prevInc[v], curInc[v], invP, nPow2 ? invN : 0.0f, true, wtScale);
                    }
                }
                else if (multi.c[0] != nullptr)
                {
                    renderPlainMulti (L, R, t0, n, ph, multi, wB0, wB1, fscale, N, prevGainL[v], curGainL[v], prevGainR[v], curGainR[v], prevInc[v], curInc[v], invP, reference_ ? 0.0f : (nPow2 ? invN : 0.0f));
                }
                else if (reference_)
                {
                    renderPlainReference (L, R, t0, n, ph, cA16, cB16, wB0, wB1, fscale, N, prevGainL[v], curGainL[v], prevGainR[v], curGainR[v], prevInc[v], curInc[v], invP, wtScale);
                }
                else
                {
                    renderPlain (L, R, t0, n, ph, cA16, cB16, wB0, wB1, fscale, N, prevGainL[v], curGainL[v], prevGainR[v], curGainR[v], prevInc[v], curInc[v], invP, nPow2 ? invN : 0.0f, true, wtScale);
                }
            }
            else if (!warped)
            {
                for (int k = 0; k < n; ++k)
                {
                    const float t = static_cast<float> (t0 + k + 1) * invP;
                    if (mip)
                        mipWk = lerp (mw0, mw1, t);
                    const float y = sampleAt (ph, k, 1.0f, lerp (wB0, wB1, stepFrac (k + 1)));
                    L[k] += y * lerp (prevGainL[v], curGainL[v], t);
                    R[k] += y * lerp (prevGainR[v], curGainR[v], t);
                    ph += static_cast<uint32_t> (lerp (prevInc[v], curInc[v], t) * 4294967296.0f);
                }
            }
            else
            {
                if (history.empty() || v >= historyVoices)
                    continue;
                float* hist = history.data() + static_cast<size_t> (v) * (kTaps - 1); // the last nt - 1 samples of the os x signal (buf: then this period's)
                float buf[kTaps - 1 + kOversample * kControlPeriod];
                std::copy (hist, hist + nt - 1, buf);
                // Sync and Sync Var alone (no second warp, no filter stage, no cross signal): the phase map is two operations, so the sample is read in place instead of through
                // the general sampleAt () (which calls warpPhase (), the table read and warpSample () as functions, each with a switch); the same arithmetic as that path
                const bool syncOnly = (tick.warp[0] == kWarpSync || tick.warp[0] == kWarpSyncVar || tick.warp[0] == kWarpSyncClassic) && tick.warp[1] == 0;
                const float syncMul = tick.warp[0] == kWarpSyncClassic ? 1.0f + importedSyncRatioMinus1 (a0) : 1.0f + a0 * 11.0f, syncAdd = tick.warp[0] == kWarpSyncVar ? tick.warpPhase[0] : 0.0f;
                const bool syncVar = tick.warp[0] == kWarpSyncVar;
                auto readWarpSample = [&] (int idx, float fr, float wBk) noexcept -> float
                {
                    if (multi.c[0] != nullptr)
                        return evalMulti (multi, idx, fr, wBk);
                    if (morphing)
                    {
                        float r = hermite (cA + idx, fr);
                        if (cB != nullptr)
                            r = lerp (r, hermite (cB + idx, fr), wBk);
                        return r;
                    }
                    float r = hermite (cA16 + idx, fr, wtScale);
                    if (cB16 != nullptr)
                        r = lerp (r, hermite (cB16 + idx, fr, wtScale), wBk);
                    return r;
                };
                auto syncSample = [&] (uint32_t phx, float wBk) noexcept
                {
                    const float p = static_cast<float> (phx >> 8) * (1.0f / 16777216.0f);
                    const float x = syncVar ? p * syncMul + syncAdd : p * syncMul;
                    float q = x - ffloor (x); // warpPhase (): frac
                    q -= ffloor (q);          // the read of the table wraps once more
                    const float pos = q * fscale;
                    const int idx = std::clamp (static_cast<int> (pos), 0, N);
                    const float fr = pos - static_cast<float> (idx);
                    return readWarpSample (idx, fr, wBk);
                };
                // FM A / B, Thru-Zero and Linear alone (no second warp, no filter stage): the phase is p + m * a * 0.3, wrapped; no window, and the sample stage of these warps does
                // nothing. Classic thru-zero FM accumulates frequency deviation directly on `ph` in the scalar oversampled loop.
                const bool classicTz0 = tick.law == 1 && (tick.warp[0] == kWarpFmTzA || tick.warp[0] == kWarpFmTzB);
                const bool classicTz1 = tick.law == 1 && (tick.warp[1] == kWarpFmTzA || tick.warp[1] == kWarpFmTzB);
                const bool fmOnly = !reference_ && !classicTz0 && !classicTz1 && tick.warp[1] == 0
                                    && (tick.warp[0] == kWarpFmA || tick.warp[0] == kWarpFmB || tick.warp[0] == kWarpFmTzA || tick.warp[0] == kWarpFmTzB || tick.warp[0] == kWarpFmLinA
                                        || tick.warp[0] == kWarpFmLinB);
                const float* fmCross = cs0 >= 0 && cross != nullptr ? cross[cs0] : nullptr;
                const float fmPrev = cs0 >= 0 ? lastCross[cs0] : 0.0f;
                auto fmSample = [&] (uint32_t phx, int k, float fk, float wBk) noexcept
                {
                    const float p = static_cast<float> (phx >> 8) * (1.0f / 16777216.0f);
                    const float m = fmCross != nullptr ? lerp (k > 0 ? fmCross[k - 1] : fmPrev, fmCross[k], fk) : 0.0f;
                    const float x = p + m * a0 * 0.3f;
                    float q = x - ffloor (x); // warpPhase (): frac
                    q -= ffloor (q);          // the read of the table wraps once more
                    const float pos = q * fscale;
                    const int idx = std::clamp (static_cast<int> (pos), 0, N);
                    const float fr = pos - static_cast<float> (idx);
                    return readWarpSample (idx, fr, wBk);
                };
#if SB_NEON
                // Two warps that only move the phase (Sync, Formant, Bend: the warp presets), or that are sample domain warps (Quantize, the Dist family: their phase map is the identity and
                // the sample stage follows the table read), no filter stage: the oversampled samples are made four at a time (warpedGroup4: the operations of sampleAt () lane by
                // lane, the same values; a sample domain warp then runs over the four samples one by one, in order, as sampleAt () does: its ADAA state is a recurrence). The phases and
                // the weights of the second cycle are laid out first, by the integer steps of the scalar loop. FM alone has its own lane form (fmGroup4) with the modulator terms
                // t = (m * a0) * 0.3 made one by one first. Not in the reference mode (the code before these forms).
                const bool sd0 = !reference_ && warpIsSampleDomain (tick.warp[0]), sd1 = !reference_ && warpIsSampleDomain (tick.warp[1]);
                const bool lanes = !tick.scalarWarp && !classicTz0 && !classicTz1 && !filt0 && !filt1 && (lanePhaseWarp (tick.warp[0]) || sd0) && (lanePhaseWarp (tick.warp[1]) || sd1)
                                   && std::fabs (tick.warpPhase[0]) < 1000.0f && std::fabs (tick.warpPhase[1]) < 1000.0f;
                const bool fmLanes = fmOnly && !tick.scalarWarp;
#else
                const bool lanes = false, fmLanes = false;
#endif
                const uint32_t ph0 = ph;
                if (lanes || fmLanes)
                {
#if SB_NEON
                    uint32_t phs[kOversample * kControlPeriod + 4];
                    float wbs[kOversample * kControlPeriod + 4];
                    float tfm[kOversample * kControlPeriod + 4];
                    int total = 0;
                    for (int k = 0; k < n; ++k)
                    {
                        const float t = static_cast<float> (t0 + k + 1) * invP;
                        const uint32_t incO = static_cast<uint32_t> (lerp (prevInc[v], curInc[v], t) * (4294967296.0f / static_cast<float> (os)));
                        const float wBk = hasBlend ? lerp (wB0, wB1, stepFrac (k + 1)) : 0.0f;
                        for (int j = 0; j < os; ++j)
                        {
                            phs[total] = ph;
                            wbs[total] = wBk;
                            if (fmLanes)
                            {
                                const float fk = static_cast<float> (j + 1) * (1.0f / static_cast<float> (os));
                                const float m = fmCross != nullptr ? lerp (k > 0 ? fmCross[k - 1] : fmPrev, fmCross[k], fk) : 0.0f;
                                tfm[total] = m * a0 * 0.3f;
                            }
                            ++total;
                            ph += incO;
                        }
                    }
                    // the sample stage of the sample domain slots (the same calls as the end of sampleAt (), in the slot order)
                    auto sampleStage = [&] (float y) noexcept
                    {
                        if (classicWarpPair)
                            return warpadaa::stepClassicPair (tick.warp[0], tick.warp[1], warpAa[v][0], y, a0, a1, tick.fastMath);
                        if (sd0)
                            y = aaOn ? warpadaa::step (tick.warp[0], warpAa[v][0], y, a0, tick.fastMath) : warpSample (tick.warp[0], y, a0, 0.0f, tick.fastMath);
                        if (sd1)
                            y = aaOn ? warpadaa::step (tick.warp[1], warpAa[v][1], y, a1, tick.fastMath) : warpSample (tick.warp[1], y, a1, 0.0f, tick.fastMath);
                        return y;
                    };
                    int s4 = 0;
                    for (; s4 + 4 <= total; s4 += 4)
                    {
                        float* const dst = buf + nt - 1 + s4;
                        if (fmLanes)
                        {
                            if (multi.c[0] != nullptr)
                                fmGroup4Multi (dst, phs + s4, tfm + s4, wbs + s4, multi, fscale, N);
                            else if (morphing)
                                fmGroup4 (dst, phs + s4, tfm + s4, wbs + s4, cA, cB, fscale, N, 1.0f);
                            else
                                fmGroup4 (dst, phs + s4, tfm + s4, wbs + s4, cA16, cB16, fscale, N, wtScale);
                        }
                        else
                        {
                            if (multi.c[0] != nullptr)
                                warpedGroup4Multi (dst, phs + s4, wbs + s4, multi, fscale, N, a0, a1);
                            else if (morphing)
                                warpedGroup4 (dst, phs + s4, wbs + s4, cA, cB, fscale, N, a0, a1, 1.0f);
                            else
                                warpedGroup4 (dst, phs + s4, wbs + s4, cA16, cB16, fscale, N, a0, a1, wtScale);
                            if (sd0 || sd1)
                                for (int i = 0; i < 4; ++i)
                                    dst[i] = sampleStage (dst[i]);
                        }
                    }
                    for (; s4 < total; ++s4) // an odd count at 2x: the last two samples one by one
                        buf[nt - 1 + s4] = fmLanes ? fmSample (phs[s4], s4 / os, static_cast<float> (s4 % os + 1) * (1.0f / static_cast<float> (os)), wbs[s4])
                                                   : sampleAt (phs[s4], s4 / os, static_cast<float> (s4 % os + 1) * (1.0f / static_cast<float> (os)), wbs[s4]);
#endif
                }
                else
                {
                    const double tzScale0 = (classicTz0 && cs0 >= 0 && cross != nullptr && cross[cs0] != nullptr)
                        ? 115000.0 * std::pow (static_cast<double> (std::max (0.0f, a0)), 4.18) * (4294967296.0 / rateI) : 0.0;
                    const double tzScale1 = (classicTz1 && cs1 >= 0 && cross != nullptr && cross[cs1] != nullptr)
                        ? 115000.0 * std::pow (static_cast<double> (std::max (0.0f, a1)), 4.18) * (4294967296.0 / rateI) : 0.0;
                    for (int k = 0; k < n; ++k)
                    {
                        const float t = static_cast<float> (t0 + k + 1) * invP;
                        const uint32_t incO = static_cast<uint32_t> (lerp (prevInc[v], curInc[v], t) * (4294967296.0f / static_cast<float> (os)));
                        const float wBk = hasBlend ? lerp (wB0, wB1, stepFrac (k + 1)) : 0.0f; // only a second cycle has a weight
                        for (int j = 0; j < os; ++j)
                        {
                            const float fk = static_cast<float> (j + 1) * (1.0f / static_cast<float> (os));
                            buf[nt - 1 + k * os + j] = syncOnly ? syncSample (ph, wBk)
                                                                : (fmOnly ? fmSample (ph, k, fk, wBk)
                                                                          : sampleAt (ph, k, fk, wBk));
                            if (classicTz0 || classicTz1)
                            {
                                double dph = static_cast<double> (incO);
                                if (tzScale0 != 0.0)
                                    dph += tzScale0 * static_cast<double> (lerp (k > 0 ? cross[cs0][k - 1] : lastCross[cs0], cross[cs0][k], fk));
                                if (tzScale1 != 0.0)
                                    dph += tzScale1 * static_cast<double> (lerp (k > 0 ? cross[cs1][k - 1] : lastCross[cs1], cross[cs1][k], fk));
                                ph += static_cast<uint32_t> (static_cast<int32_t> (std::llround (dph)));
                            }
                            else
                            {
                                ph += incO;
                            }
                        }
                    }
                }
                if (blepOn || blampOn)
                {
                    if (blepPend[v].J != 0.0f || blepPend[v].dS != 0.0f)
                    {
                        const float omD = 1.0f - blepPend[v].d;
                        if (blepPend[v].J != 0.0f)
                            buf[nt - 1] -= 0.5f * blepPend[v].J * omD * omD;
                        if (blepPend[v].dS != 0.0f)
                            buf[nt - 1] += blepPend[v].dS * omD * omD * omD * (1.0f / 6.0f);
                        blepPend[v] = BlepPending{};
                    }
                    WarpEvent events[2];
                    int numEvents = 0;
                    if (cs0 < 0 && cs1 < 0 && !filt0 && !filt1)
                    {
                        const bool classicWarp = tick.law == 1;
                        auto slotEvents = [classicWarp] (int type, float amount, WarpEvent* out) noexcept -> int
                        {
                            if (amount == 0.0f && type != kWarpMirror)
                                return 0;
                            return warpEvents (type, amount, out, classicWarp);
                        };
                        if (tick.warp[0] != kWarpNone)
                        {
                            WarpEvent tmp[2];
                            if (slotEvents (tick.warp[1], a1, tmp) == 0)
                                numEvents = slotEvents (tick.warp[0], a0, events);
                        }
                        else
                        {
                            numEvents = slotEvents (tick.warp[1], a1, events);
                        }
                    }
                    bool anyActiveEvent = false;
                    for (int e = 0; e < numEvents; ++e)
                        if (blampOn || events[e].kind == 1)
                            anyActiveEvent = true;
                    if (anyActiveEvent)
                    {
                        constexpr uint32_t kDelta = 1u << 22; // 1/1024 cycle
                        const int totalOs = n * os;
                        {
                            uint32_t pCur = ph0;
                            for (int k = 0; k < n; ++k)
                        {
                            const float t = static_cast<float> (t0 + k + 1) * invP;
                            const uint32_t incO = static_cast<uint32_t> (lerp (prevInc[v], curInc[v], t) * (4294967296.0f / static_cast<float> (os)));
                            const float incCycles = static_cast<float> (incO) * (1.0f / 4294967296.0f);
                            const float wBk = hasBlend ? lerp (wB0, wB1, stepFrac (k + 1)) : 0.0f;
                            for (int j = 0; j < os; ++j)
                            {
                                const int s = k * os + j;
                                const uint32_t pNext = pCur + incO;
                                for (int e = 0; e < numEvents; ++e)
                                {
                                    const WarpEvent& ev = events[e];
                                    if (!blampOn && ev.kind != 1)
                                        continue;
                                    if (ev.phase != pCur && static_cast<uint32_t> (ev.phase - pCur) <= incO)
                                    {
                                        const float d = static_cast<float> (static_cast<uint32_t> (pNext - ev.phase)) / static_cast<float> (incO);
                                        const float fRight = sampleAt (ev.phase, 0, 1.0f, wBk, true);
                                        const float fLeft = (ev.kind == 1) ? sampleAt (ev.phase - 1u, 0, 1.0f, wBk, true) : fRight;
                                        float J = 0.0f;
                                        if (blepOn && ev.kind == 1)
                                        {
                                            J = fRight - fLeft;
                                            if (std::fabs (J) < 1.0e-6f)
                                                J = 0.0f;
                                        }
                                        float dS = 0.0f;
                                        if (blampOn)
                                        {
                                            const float fPlus = sampleAt (ev.phase + kDelta, 0, 1.0f, wBk, true);
                                            const float fMinus = sampleAt (ev.phase - kDelta, 0, 1.0f, wBk, true);
                                            const float dPlus = (fPlus - fRight) * 1024.0f;
                                            const float dMinus = (fLeft - fMinus) * 1024.0f;
                                            dS = incCycles * (dPlus - dMinus);
                                        }
                                        if (J != 0.0f)
                                            buf[nt - 1 + s] += 0.5f * J * d * d;
                                        if (dS != 0.0f)
                                            buf[nt - 1 + s] += dS * d * d * d * (1.0f / 6.0f);
                                        if (s + 1 < totalOs)
                                        {
                                            const float omD = 1.0f - d;
                                            if (J != 0.0f)
                                                buf[nt - 1 + s + 1] -= 0.5f * J * omD * omD;
                                            if (dS != 0.0f)
                                                buf[nt - 1 + s + 1] += dS * omD * omD * omD * (1.0f / 6.0f);
                                        }
                                        else if (J != 0.0f || dS != 0.0f)
                                        {
                                            blepPend[v].d = d;
                                            blepPend[v].J = J;
                                            blepPend[v].dS = dS;
                                        }
                                    }
                                }
                                pCur = pNext;
                            }
                        }
                        }
                    }
                }
                // the exact 4x form: the first stage, per voice (its history is the 4x signal's, then the 2x signal's); the last filter and the shared sums read its output
                float half[kPostTaps - 1 + 2 * kControlPeriod];
                const float* win = buf;
                int wlen = nt - 1 + n * os;
                if (cascade)
                {
                    std::copy (hist + kPreTaps - 1, hist + kPreTaps - 1 + kPostTaps - 1, half);
                    pre19Run (buf + 1, 2 * n, half + kPostTaps - 1, dec4Run); // the newest sample of the 2x sample j is buf[kPreTaps + 2 j] (window buf + 2 j + 1)
                    win = half;
                    wlen = kPostTaps - 1 + 2 * n;
                }
                const bool steadyV = steadyGain (v);
                if (shareRamps && !steadyV)
                {
                    const int len = wlen;
                    const float gL = prevGainL[v], gR = prevGainR[v], dL = curGainL[v] - prevGainL[v], dR = curGainR[v] - prevGainR[v];
                    if (gL != 0.0f || gR != 0.0f)
                    {
                        if (!sumInit)
                        {
                            for (int i = 0; i < len; ++i)
                            {
                                sumL[i] = win[i] * gL;
                                sumR[i] = win[i] * gR;
                            }
                            sumInit = true;
                        }
                        else
                            for (int i = 0; i < len; ++i)
                            {
                                sumL[i] += win[i] * gL;
                                sumR[i] += win[i] * gR;
                            }
                    }
                    if (!rampInit)
                    {
                        for (int i = 0; i < len; ++i)
                        {
                            rampL[i] = win[i] * dL;
                            rampR[i] = win[i] * dR;
                        }
                        rampInit = true;
                    }
                    else
                        for (int i = 0; i < len; ++i)
                        {
                            rampL[i] += win[i] * dL;
                            rampR[i] += win[i] * dR;
                        }
                }
                else if (shareDec && steadyV)
                {
                    const int len = wlen;
                    const float gL = curGainL[v], gR = curGainR[v];
                    if (!sumInit)
                    {
                        for (int i = 0; i < len; ++i)
                        {
                            sumL[i] = win[i] * gL;
                            sumR[i] = win[i] * gR;
                        }
                        sumInit = true;
                    }
                    else
                        for (int i = 0; i < len; ++i)
                        {
                            sumL[i] += win[i] * gL;
                            sumR[i] += win[i] * gR;
                        }
                }
                else if (dec2Run || dec4Run)
                {
                    float accs[kControlPeriod];
                    decimateAll (win + 1, accs); // the newest sample of the output k is the last one of the window win + k * wos + 1: several outputs at a time, the same bits
                    for (int k = 0; k < n; ++k)
                    {
                        const float t = static_cast<float> (t0 + k + 1) * invP;
                        L[k] += accs[k] * lerp (prevGainL[v], curGainL[v], t);
                        R[k] += accs[k] * lerp (prevGainR[v], curGainR[v], t);
                    }
                }
                else
                    for (int k = 0; k < n; ++k)
                    {
                        const float t = static_cast<float> (t0 + k + 1) * invP;
                        const float acc = decimate (win + k * wos + windowOffset);
                        L[k] += acc * lerp (prevGainL[v], curGainL[v], t);
                        R[k] += acc * lerp (prevGainR[v], curGainR[v], t);
                    }
                std::copy (buf + n * os, buf + n * os + nt - 1, hist);
                if (cascade)
                    std::copy (half + 2 * n, half + 2 * n + kPostTaps - 1, hist + kPreTaps - 1);
                historyDirty = true;
            }
            phase[v] = ph;
        }
        if (sumInit)
        {
            if (dec2Run || dec4Run)
            {
                float accL[kControlPeriod], accR[kControlPeriod];
                decimateAll (sumL + 1, accL);
                decimateAll (sumR + 1, accR);
                for (int k = 0; k < n; ++k)
                {
                    L[k] += accL[k];
                    R[k] += accR[k];
                }
            }
            else
                for (int k = 0; k < n; ++k)
                {
                    L[k] += decimate (sumL + k * wos + windowOffset);
                    R[k] += decimate (sumR + k * wos + windowOffset);
                }
        }
        if (rampInit)
        {
            if (dec2Run || dec4Run)
            {
                float accL[kControlPeriod], accR[kControlPeriod];
                decimateAll (rampL + 1, accL);
                decimateAll (rampR + 1, accR);
                for (int k = 0; k < n; ++k)
                {
                    const float t = static_cast<float> (t0 + k + 1) * invP;
                    L[k] += accL[k] * t;
                    R[k] += accR[k] * t;
                }
            }
            else
                for (int k = 0; k < n; ++k)
                {
                    const float t = static_cast<float> (t0 + k + 1) * invP;
                    L[k] += decimate (rampL + k * wos + windowOffset) * t;
                    R[k] += decimate (rampR + k * wos + windowOffset) * t;
                }
        }
        saveLastCross (cross, n);
        // the morph age advances at the end of the period
        if (morphActive && t0 + n >= framesInTick)
            morphAge += framesInTick;
    }

public:
    static float smoothFrame (float position, int frames, int law) noexcept
    {
        // The imported knob stores the source position divided by 256. Its frame law
        // maps the one-based 1..256 range to 0..frames (clamped to 0..frames-1),
        // whereas the native law maps 0..1 to 0..frames-1.
        const float index = law == 1
            ? (position * 256.0f - 1.0f) * (static_cast<float> (frames) / 255.0f)
            : position * static_cast<float> (frames - 1);
        return std::clamp (index, 0.0f, static_cast<float> (frames - 1));
    }

    static int steppedFrame (float position, int frames, int law) noexcept
    {
        // The stepped table divides the same continuous index into one equal interval
        // per available frame, with a small epsilon in the native law to avoid boundary truncation.
        const float index = law == 1
            ? smoothFrame (position, frames, law)
            : smoothFrame (position, frames, law) + 1.0e-3f;
        return std::clamp (static_cast<int> (index), 0, frames - 1);
    }

    struct StepPlan
    {
        enum Mode : int { kSingle = 0, kPair, kPairScale, kTriSharedMid, kTriSingleOld, kTriSingleNew, kQuad };
        Mode mode = kSingle;
        int key[4] = {};
        float wOld = 0.0f, wNew = 0.0f;
        int numReads = 1;
    };
    struct MultiCycles
    {
        StepPlan::Mode mode = StepPlan::kSingle;
        const int16_t* c[4] = {};
        float wOld = 0.0f, wNew = 0.0f, scale = 0.0f, scaleOld = 0.0f, scaleNew = 0.0f;
    };
    /** Exact key-space crossfade plan between two virtual integer frames `fold` and `fnew` over [tStart, tEnd]. */
    static StepPlan planStepCrossfade (const Wavetable& wt, int fold, int fnew, float tStart, float tEnd) noexcept
    {
        StepPlan p;
        const Wavetable::KeyPair kOld = wt.locate (static_cast<float> (fold));
        const Wavetable::KeyPair kNew = wt.locate (static_cast<float> (fnew));
        const int a0 = kOld.a, a1 = kNew.a;
        const float w0 = wt.numKeys() > 1 ? kOld.w : 0.0f;
        const float w1 = wt.numKeys() > 1 ? kNew.w : 0.0f;
        if (fold == fnew || wt.numKeys() < 2)
        {
            if (w0 == 0.0f)      { p.mode = StepPlan::kSingle; p.key[0] = a0;     p.numReads = 1; }
            else if (w0 == 1.0f) { p.mode = StepPlan::kSingle; p.key[0] = a0 + 1; p.numReads = 1; }
            else                 { p.mode = StepPlan::kPair;   p.key[0] = a0; p.key[1] = a0 + 1; p.wOld = w0; p.wNew = w0; p.numReads = 2; }
            return p;
        }
        if (a0 == a1)
        {
            p.mode = StepPlan::kPair;
            p.key[0] = a0; p.key[1] = a0 + 1;
            p.wOld = lerp (w0, w1, tStart);
            p.wNew = lerp (w0, w1, tEnd);
            p.numReads = 2;
            return p;
        }
        const bool oldExact = (w0 == 0.0f || w0 == 1.0f);
        const bool newExact = (w1 == 0.0f || w1 == 1.0f);
        if (oldExact && newExact)
        {
            const int k0 = w0 == 1.0f ? a0 + 1 : a0;
            const int k1 = w1 == 1.0f ? a1 + 1 : a1;
            if (k0 == k1) { p.mode = StepPlan::kSingle; p.key[0] = k0; p.numReads = 1; }
            else          { p.mode = StepPlan::kPair;   p.key[0] = k0; p.key[1] = k1; p.wOld = tStart; p.wNew = tEnd; p.numReads = 2; }
            return p;
        }
        if (oldExact)
        {
            const int k0 = w0 == 1.0f ? a0 + 1 : a0;
            if (k0 == a1)
            {
                p.mode = StepPlan::kPair; p.key[0] = a1; p.key[1] = a1 + 1;
                p.wOld = tStart * w1; p.wNew = tEnd * w1; p.numReads = 2;
            }
            else if (k0 == a1 + 1)
            {
                p.mode = StepPlan::kPair; p.key[0] = a1; p.key[1] = a1 + 1;
                p.wOld = lerp (1.0f, w1, tStart); p.wNew = lerp (1.0f, w1, tEnd); p.numReads = 2;
            }
            else
            {
                p.mode = StepPlan::kTriSingleOld; p.key[0] = k0; p.key[1] = a1; p.key[2] = a1 + 1;
                p.wNew = w1; p.numReads = 3;
            }
            return p;
        }
        if (newExact)
        {
            const int k1 = w1 == 1.0f ? a1 + 1 : a1;
            if (k1 == a0)
            {
                p.mode = StepPlan::kPair; p.key[0] = a0; p.key[1] = a0 + 1;
                p.wOld = lerp (w0, 0.0f, tStart); p.wNew = lerp (w0, 0.0f, tEnd); p.numReads = 2;
            }
            else if (k1 == a0 + 1)
            {
                p.mode = StepPlan::kPair; p.key[0] = a0; p.key[1] = a0 + 1;
                p.wOld = lerp (w0, 1.0f, tStart); p.wNew = lerp (w0, 1.0f, tEnd); p.numReads = 2;
            }
            else
            {
                p.mode = StepPlan::kTriSingleNew; p.key[0] = a0; p.key[1] = a0 + 1; p.key[2] = k1;
                p.wOld = w0; p.numReads = 3;
            }
            return p;
        }
        if (a1 == a0 + 1)
        {
            p.mode = StepPlan::kTriSharedMid;
            p.key[0] = a0; p.key[1] = a0 + 1; p.key[2] = a1 + 1;
            p.wOld = w0; p.wNew = w1; p.numReads = 3;
            return p;
        }
        if (a0 == a1 + 1)
        {
            p.mode = StepPlan::kTriSharedMid;
            p.key[0] = a0 + 1; p.key[1] = a0; p.key[2] = a1;
            p.wOld = 1.0f - w0; p.wNew = 1.0f - w1; p.numReads = 3;
            return p;
        }
        p.mode = StepPlan::kQuad;
        p.key[0] = a0; p.key[1] = a0 + 1; p.key[2] = a1; p.key[3] = a1 + 1;
        p.wOld = w0; p.wNew = w1; p.numReads = 4;
        return p;
    }

    static float evalMulti (const MultiCycles& mc, int idx, float fr, float wTk) noexcept
    {
        const float h0 = hermite (mc.c[0] + idx, fr, mc.scaleOld);
        if (mc.mode == StepPlan::kPairScale)
        {
            const float h1 = hermite (mc.c[1] + idx, fr, mc.scaleNew);
            return lerp (h0, h1, wTk);
        }
        const float h1 = hermite (mc.c[1] + idx, fr, mc.mode == StepPlan::kTriSingleOld ? mc.scaleNew : mc.scaleOld);
        const float h2 = hermite (mc.c[2] + idx, fr, mc.scaleNew);
        float oldVal, newVal;
        if (mc.mode == StepPlan::kTriSharedMid)
        {
            oldVal = lerp (h0, h1, mc.wOld);
            newVal = lerp (h1, h2, mc.wNew);
        }
        else if (mc.mode == StepPlan::kTriSingleOld)
        {
            oldVal = h0;
            newVal = lerp (h1, h2, mc.wNew);
        }
        else if (mc.mode == StepPlan::kTriSingleNew)
        {
            oldVal = lerp (h0, h1, mc.wOld);
            newVal = h2;
        }
        else
        {
            const float h3 = hermite (mc.c[3] + idx, fr, mc.scaleNew);
            oldVal = lerp (h0, h1, mc.wOld);
            newVal = lerp (h2, h3, mc.wNew);
        }
        return lerp (oldVal, newVal, wTk);
    }

#if SB_NEON
    /** hermite () of four positions at once: base[lane] + idx[lane] is x[0] of the lane. The operations of the scalar function, lane by lane. */
    static float32x4_t hermite4 (const float* const base[4], int32x4_t idx, float32x4_t fr) noexcept
    {
        // rows: [x[-1], x[0], x[1], x[2]] of each lane's position, transposed into x[-1], x[0], x[1], x[2] vectors
        int32_t ii[4];
        vst1q_s32 (ii, idx);
        const float32x4_t r0 = vld1q_f32 (base[0] + ii[0] - 1), r1 = vld1q_f32 (base[1] + ii[1] - 1), r2 = vld1q_f32 (base[2] + ii[2] - 1), r3 = vld1q_f32 (base[3] + ii[3] - 1);
        const float32x4x2_t t01 = vtrnq_f32 (r0, r1), t23 = vtrnq_f32 (r2, r3);
        const float32x4_t xm1 = vcombine_f32 (vget_low_f32 (t01.val[0]), vget_low_f32 (t23.val[0]));
        const float32x4_t x0 = vcombine_f32 (vget_low_f32 (t01.val[1]), vget_low_f32 (t23.val[1]));
        const float32x4_t x1 = vcombine_f32 (vget_high_f32 (t01.val[0]), vget_high_f32 (t23.val[0]));
        const float32x4_t x2 = vcombine_f32 (vget_high_f32 (t01.val[1]), vget_high_f32 (t23.val[1]));
        const float32x4_t half = vdupq_n_f32 (0.5f);
        const float32x4_t c1 = vmulq_f32 (half, vsubq_f32 (x1, xm1));
        float32x4_t c2 = vsubq_f32 (xm1, vmulq_f32 (vdupq_n_f32 (2.5f), x0));
        c2 = vaddq_f32 (c2, vaddq_f32 (x1, x1)); // 2 x1: the sum is exactly the product
        c2 = vsubq_f32 (c2, vmulq_f32 (half, x2));
        const float32x4_t c3 = vaddq_f32 (vmulq_f32 (half, vsubq_f32 (x2, xm1)), vmulq_f32 (vdupq_n_f32 (1.5f), vsubq_f32 (x0, x1)));
        return vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (c3, fr), c2), fr), c1), fr), x0);
    }
    static float32x4_t hermite4 (const float* const base[4], int32x4_t idx, float32x4_t fr, float32x4_t /*vscale*/) noexcept
    {
        return hermite4 (base, idx, fr);
    }
    /** hermite () of four int16 positions at once, converting to float and multiplying by vscale once at the end (matches scalar hermite (int16_t*, ...)). */
    static float32x4_t hermite4 (const int16_t* const base[4], int32x4_t idx, float32x4_t fr, float32x4_t vscale) noexcept
    {
        int32_t ii[4];
        vst1q_s32 (ii, idx);
        const float32x4_t r0 = vcvtq_f32_s32 (vmovl_s16 (vld1_s16 (base[0] + ii[0] - 1)));
        const float32x4_t r1 = vcvtq_f32_s32 (vmovl_s16 (vld1_s16 (base[1] + ii[1] - 1)));
        const float32x4_t r2 = vcvtq_f32_s32 (vmovl_s16 (vld1_s16 (base[2] + ii[2] - 1)));
        const float32x4_t r3 = vcvtq_f32_s32 (vmovl_s16 (vld1_s16 (base[3] + ii[3] - 1)));
        const float32x4x2_t t01 = vtrnq_f32 (r0, r1), t23 = vtrnq_f32 (r2, r3);
        const float32x4_t xm1 = vcombine_f32 (vget_low_f32 (t01.val[0]), vget_low_f32 (t23.val[0]));
        const float32x4_t x0 = vcombine_f32 (vget_low_f32 (t01.val[1]), vget_low_f32 (t23.val[1]));
        const float32x4_t x1 = vcombine_f32 (vget_high_f32 (t01.val[0]), vget_high_f32 (t23.val[0]));
        const float32x4_t x2 = vcombine_f32 (vget_high_f32 (t01.val[1]), vget_high_f32 (t23.val[1]));
        const float32x4_t half = vdupq_n_f32 (0.5f);
        const float32x4_t c1 = vmulq_f32 (half, vsubq_f32 (x1, xm1));
        float32x4_t c2 = vsubq_f32 (xm1, vmulq_f32 (vdupq_n_f32 (2.5f), x0));
        c2 = vaddq_f32 (c2, vaddq_f32 (x1, x1));
        c2 = vsubq_f32 (c2, vmulq_f32 (half, x2));
        const float32x4_t c3 = vaddq_f32 (vmulq_f32 (half, vsubq_f32 (x2, xm1)), vmulq_f32 (vdupq_n_f32 (1.5f), vsubq_f32 (x0, x1)));
        const float32x4_t res = vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (c3, fr), c2), fr), c1), fr), x0);
        return vmulq_f32 (res, vscale);
    }
    static float32x4_t evalMulti4 (const MultiCycles& mc, int32x4_t idx, float32x4_t fr, float32x4_t wTk, float32x4_t vscaleOld, float32x4_t vscaleNew) noexcept
    {
        const int16_t* const b0[4] = { mc.c[0], mc.c[0], mc.c[0], mc.c[0] };
        const int16_t* const b1[4] = { mc.c[1], mc.c[1], mc.c[1], mc.c[1] };
        const float32x4_t h0 = hermite4 (b0, idx, fr, vscaleOld);
        if (mc.mode == StepPlan::kPairScale)
        {
            const float32x4_t h1 = hermite4 (b1, idx, fr, vscaleNew);
            return simd::lerp4 (h0, h1, wTk);
        }
        const int16_t* const b2[4] = { mc.c[2], mc.c[2], mc.c[2], mc.c[2] };
        const float32x4_t h1 = hermite4 (b1, idx, fr, mc.mode == StepPlan::kTriSingleOld ? vscaleNew : vscaleOld);
        const float32x4_t h2 = hermite4 (b2, idx, fr, vscaleNew);
        float32x4_t oldVal, newVal;
        if (mc.mode == StepPlan::kTriSharedMid)
        {
            oldVal = simd::lerp4 (h0, h1, vdupq_n_f32 (mc.wOld));
            newVal = simd::lerp4 (h1, h2, vdupq_n_f32 (mc.wNew));
        }
        else if (mc.mode == StepPlan::kTriSingleOld)
        {
            oldVal = h0;
            newVal = simd::lerp4 (h1, h2, vdupq_n_f32 (mc.wNew));
        }
        else if (mc.mode == StepPlan::kTriSingleNew)
        {
            oldVal = simd::lerp4 (h0, h1, vdupq_n_f32 (mc.wOld));
            newVal = h2;
        }
        else
        {
            const int16_t* const b3[4] = { mc.c[3], mc.c[3], mc.c[3], mc.c[3] };
            const float32x4_t h3 = hermite4 (b3, idx, fr, vscaleNew);
            oldVal = simd::lerp4 (h0, h1, vdupq_n_f32 (mc.wOld));
            newVal = simd::lerp4 (h2, h3, vdupq_n_f32 (mc.wNew));
        }
        return simd::lerp4 (oldVal, newVal, wTk);
    }

    /** ffloor () of dsp/util.h for |x| < 4194304 (the caller sees to that, it is the domain of this function): the truncation, minus one where it went up. The test "went up" is the
        integer form of x < float (truncation) (neoncmp::belowTruncation: the IEEE compare for all 2^32 bit patterns, one NEON sequence on both architectures; a float compare
        is scalar code per lane on 32 bit ARM). Domain, besides |x| < 2^22: x is not -0 (ffloor (-0) is -0, this gives +0: a phase is never -0, it is a multiple of 2^-24 or a sum / product with one) and not subnormal: for a negative subnormal x the integer form is true (IEEE), the flush-to-zero float compare was false. */
    static float32x4_t ffloor4 (float32x4_t x) noexcept
    {
        const int32x4_t i = vcvtq_s32_f32 (x);
        const uint32x4_t less = neoncmp::belowTruncation (x, i);
        return vcvtq_f32_s32 (vaddq_s32 (i, vreinterpretq_s32_u32 (less))); // a true lane is all ones: -1
    }
    /** fastmath::sinCycles () of four phases: the same truncation, wrap, table position and interpolation. Domain (kept by the callers, which pass phases of the oscillator in cycles):
        |c| < 2^23 (sinCycles () returns 0 or the NaN beyond) and c not subnormal (see the wrap compare below). */
    static float32x4_t sinCycles4 (float32x4_t c) noexcept
    {
        float32x4_t w = vsubq_f32 (c, vcvtq_f32_s32 (vcvtq_s32_f32 (c)));
        // w < 0 as the integer compare (neoncmp::ltZero: the IEEE compare for all 2^32 bit patterns). w is the phase itself or a multiple of its ulp, so it is subnormal only for a
        // subnormal phase c, which the callers never pass (their phases are multiples of 2^-24 or results of arithmetic on them): the IEEE and the flush-to-zero compare agree then.
        w = vbslq_f32 (neoncmp::ltZero (w), vaddq_f32 (w, vdupq_n_f32 (1.0f)), w);
        const float32x4_t pos = vmulq_f32 (w, vdupq_n_f32 (1024.0f));
        const int32x4_t i = vminq_s32 (vcvtq_s32_f32 (pos), vdupq_n_s32 (1023));
        const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (i));
        int32_t ii[4];
        vst1q_s32 (ii, i);
        const float lo[4] = { fastmath::kSine.v[ii[0]], fastmath::kSine.v[ii[1]], fastmath::kSine.v[ii[2]], fastmath::kSine.v[ii[3]] };
        const float hi[4] = { fastmath::kSine.v[ii[0] + 1], fastmath::kSine.v[ii[1] + 1], fastmath::kSine.v[ii[2] + 1], fastmath::kSine.v[ii[3] + 1] };
        const float32x4_t a = vld1q_f32 (lo);
        return vaddq_f32 (a, vmulq_f32 (vsubq_f32 (vld1q_f32 (hi), a), fr));
    }
    /** The warps that only move the phase (and, Formant, set a window), for which warpPhase4 () has the four lane form. */
    static bool lanePhaseWarp (int type) noexcept
    {
        return type == kWarpNone || type == kWarpSync || type == kWarpSyncVar || type == kWarpFormant || type == kWarpBend || type == kWarpBendBoth || type == kWarpBendPlus
            || type == kWarpBendMinus;
    }
    /** warpPhase () of warp.h, four phases at once, for the types of lanePhaseWarp (): the same expressions in the same order. `fast`: the table sine of the Math
        economy group (sinCycles4); otherwise the library sine and cosine, called for each lane as the scalar function calls them. */
    static float32x4_t warpPhase4 (int type, float32x4_t p, float a, float ph, float32x4_t& window, bool fast) noexcept
    {
        const float32x4_t half = vdupq_n_f32 (0.5f), inv2pi = vdupq_n_f32 (1.0f / kTwoPif);
        window = vdupq_n_f32 (1.0f);
        auto frac4 = [] (float32x4_t x) noexcept { return vsubq_f32 (x, ffloor4 (x)); };
        auto sn4 = [fast] (float32x4_t c) noexcept
        {
            if (fast)
                return sinCycles4 (c);
            float t[4];
            vst1q_f32 (t, c);
            for (float& v : t)
                v = std::sin (kTwoPif * v);
            return vld1q_f32 (t);
        };
        auto cs4 = [fast] (float32x4_t c) noexcept
        {
            if (fast)
                return sinCycles4 (vaddq_f32 (c, vdupq_n_f32 (0.25f)));
            float t[4];
            vst1q_f32 (t, c);
            for (float& v : t)
                v = std::cos (kTwoPif * v);
            return vld1q_f32 (t);
        };
        switch (type)
        {
            case kWarpSync:    return frac4 (vmulq_f32 (p, vdupq_n_f32 (1.0f + a * 11.0f)));
            case kWarpSyncVar: return frac4 (vaddq_f32 (vmulq_f32 (p, vdupq_n_f32 (1.0f + a * 11.0f)), vdupq_n_f32 (ph)));
            case kWarpFormant:
                window = vsubq_f32 (half, vmulq_f32 (half, cs4 (p)));
                return frac4 (vsubq_f32 (vaddq_f32 (vmulq_f32 (p, vdupq_n_f32 (1.0f + a * 7.0f)), vdupq_n_f32 (ph)), half));
            case kWarpBend: case kWarpBendBoth:
                return vsubq_f32 (p, vmulq_f32 (vmulq_f32 (vdupq_n_f32 ((a - 0.5f) * 1.9f), sn4 (p)), inv2pi));
            case kWarpBendPlus:
                return vaddq_f32 (p, vmulq_f32 (vmulq_f32 (vdupq_n_f32 (a * 0.95f), sn4 (p)), inv2pi));
            case kWarpBendMinus:
                return vsubq_f32 (p, vmulq_f32 (vmulq_f32 (vdupq_n_f32 (a * 0.95f), sn4 (p)), inv2pi));
            default: return p;
        }
    }
    /** The phase of four 32 bit phases, 0 .. 1 (the first operations of sampleAt ()). */
    static float32x4_t phaseOf4 (const uint32_t* phs) noexcept
    {
        return vmulq_f32 (vcvtq_f32_u32 (vshrq_n_u32 (vld1q_u32 (phs), 8)), vdupq_n_f32 (1.0f / 16777216.0f));
    }
    /** The phase stage of warpedGroup4 (): the phases p through the two warps (a slot that is not a phase warp of lanePhaseWarp () leaves them as warpPhase () does: the sample domain
        warps and the modulation ones return p), and the window. */
    void phaseStage4 (float32x4_t p, float a0, float a1, float32x4_t& pp, float32x4_t& window) const noexcept
    {
        window = vdupq_n_f32 (1.0f);
        float32x4_t w2 = window;
        pp = p;
        if (tick.warp[0] != 0)
            pp = warpPhase4 (tick.warp[0], pp, a0, tick.warpPhase[0], window, tick.fastMath);
        if (tick.warp[1] != 0)
        {
            pp = warpPhase4 (tick.warp[1], pp, a1, tick.warpPhase[1], w2, tick.fastMath);
            window = vmulq_f32 (window, w2);
        }
    }
    /** The table read of four samples at the warped phases pp (the wrap, the Hermite read of the first cycle and the second one with the weights wbs, the window): the rest of
        sampleAt () for no cross signal and no filter stage. */
    template <typename SampleT>
    static void readGroup4 (float* dst, float32x4_t pp, float32x4_t window, const float* wbs, const SampleT* cA, const SampleT* cB, float fscale, int N, float scale = 1.0f) noexcept
    {
        const float32x4_t q = vsubq_f32 (pp, ffloor4 (pp));
        const float32x4_t pos = vmulq_f32 (q, vdupq_n_f32 (fscale));
        const int32x4_t idx = vminq_s32 (vmaxq_s32 (vcvtq_s32_f32 (pos), vdupq_n_s32 (0)), vdupq_n_s32 (N));
        const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (idx));
        const float32x4_t vsc = vdupq_n_f32 (scale);
        const SampleT* const baseA[4] = { cA, cA, cA, cA };
        float32x4_t r = hermite4 (baseA, idx, fr, vsc);
        if (cB != nullptr)
        {
            const SampleT* const baseB[4] = { cB, cB, cB, cB };
            r = vaddq_f32 (r, vmulq_f32 (vsubq_f32 (hermite4 (baseB, idx, fr, vsc), r), vld1q_f32 (wbs)));
        }
        vst1q_f32 (dst, vmulq_f32 (r, window));
    }
    static void readGroup4Multi (float* dst, float32x4_t pp, float32x4_t window, const float* wbs, const MultiCycles& mc, float fscale, int N) noexcept
    {
        const float32x4_t q = vsubq_f32 (pp, ffloor4 (pp));
        const float32x4_t pos = vmulq_f32 (q, vdupq_n_f32 (fscale));
        const int32x4_t idx = vminq_s32 (vmaxq_s32 (vcvtq_s32_f32 (pos), vdupq_n_s32 (0)), vdupq_n_s32 (N));
        const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (idx));
        const float32x4_t r = evalMulti4 (mc, idx, fr, vld1q_f32 (wbs), vdupq_n_f32 (mc.scaleOld), vdupq_n_f32 (mc.scaleNew));
        vst1q_f32 (dst, vmulq_f32 (r, window));
    }
    /** Four samples of the oversampled path at the phases phs[0 .. 3] (sampleAt () of render () for two phase warps, no cross signal, no filter stage): the phase
        through the two warps, the wrap, the table read (and the second cycle with the weights wbs), the window. */
    template <typename SampleT>
    void warpedGroup4 (float* dst, const uint32_t* phs, const float* wbs, const SampleT* cA, const SampleT* cB, float fscale, int N, float a0, float a1, float scale = 1.0f) const noexcept
    {
        float32x4_t pp, window;
        phaseStage4 (phaseOf4 (phs), a0, a1, pp, window);
        readGroup4 (dst, pp, window, wbs, cA, cB, fscale, N, scale);
    }
    void warpedGroup4Multi (float* dst, const uint32_t* phs, const float* wbs, const MultiCycles& mc, float fscale, int N, float a0, float a1) const noexcept
    {
        float32x4_t pp, window;
        phaseStage4 (phaseOf4 (phs), a0, a1, pp, window);
        readGroup4Multi (dst, pp, window, wbs, mc, fscale, N);
    }
    /** Four samples of FM A / B, Thru-Zero and Linear alone (fmSample () of render ()): the phase p + t with t = (m * a0) * 0.3 made by the caller for each sample (it holds the
        interpolated modulator), wrapped (warpPhase ()), then the table read; no window, and the sample stage of these warps does nothing. */
    template <typename SampleT>
    static void fmGroup4 (float* dst, const uint32_t* phs, const float* tfm, const float* wbs, const SampleT* cA, const SampleT* cB, float fscale, int N, float scale = 1.0f) noexcept
    {
        const float32x4_t x = vaddq_f32 (phaseOf4 (phs), vld1q_f32 (tfm));
        readGroup4 (dst, vsubq_f32 (x, ffloor4 (x)), vdupq_n_f32 (1.0f), wbs, cA, cB, fscale, N, scale);
    }
    static void fmGroup4Multi (float* dst, const uint32_t* phs, const float* tfm, const float* wbs, const MultiCycles& mc, float fscale, int N) noexcept
    {
        const float32x4_t x = vaddq_f32 (phaseOf4 (phs), vld1q_f32 (tfm));
        readGroup4Multi (dst, vsubq_f32 (x, ffloor4 (x)), vdupq_n_f32 (1.0f), wbs, mc, fscale, N);
    }
#endif

    /** The plain table read of one voice over a chunk (no warp): `n` samples from `ph`, added to L / R. The NEON version does four samples at a time with the operations
        of the scalar loop (the phases come from an integer prefix sum of the increments, kept in registers, the four table reads are four loads transposed into lanes).
        A steady voice (the increment and both gains of the previous and the current period are bit equal and finite: lerp (a, a, t) = a + 0 * t = a + 0) takes the steady
        form: the four phases are vph + {0, inc, 2 inc, 3 inc}, the gains are constants, and the ramp t and the increment ramp are not computed (bit identical: the same
        integer phase progression modulo 2^32 and the same gains). `allowSteady` false: the general form always (tests). */
    template <typename SampleT>
    static void renderPlain (float* L, float* R, int t0, int n, uint32_t& ph, const SampleT* cA, const SampleT* cB, float wB0, float wB1, float fscale, int N, float pg, float cgl,
                             float pgr, float cgr, float pinc, float cinc, float invP, float invN, bool allowSteady = true, float scale = 1.0f) noexcept
    {
        // invN: 1 / n when n is a power of two (then (k + 1) / n = (k + 1) * invN exactly), else 0 and the weights are divided
        int k = 0;
#if SB_NEON
        const bool steady = allowSteady && sameBits (pinc, cinc) && sameBits (pg, cgl) && sameBits (pgr, cgr) && std::isfinite (pinc) && std::isfinite (pg) && std::isfinite (pgr);
        if (steady)
            k = renderPlainLanes<true> (L, R, t0, n, ph, cA, cB, wB0, wB1, fscale, N, pg, cgl, pgr, cgr, pinc, cinc, invP, invN, scale);
        else
            k = renderPlainLanes<false> (L, R, t0, n, ph, cA, cB, wB0, wB1, fscale, N, pg, cgl, pgr, cgr, pinc, cinc, invP, invN, scale);
#else
        (void) allowSteady;
#endif
        for (; k < n; ++k)
        {
            const float t = static_cast<float> (t0 + k + 1) * invP;
            const float p = static_cast<float> (ph >> 8) * (1.0f / 16777216.0f);
            const float pos = p * fscale;
            const int idx = std::clamp (static_cast<int> (pos), 0, N);
            const float fr = pos - static_cast<float> (idx);
            float y = hermite (cA + idx, fr, scale);
            if (cB != nullptr)
                y = lerp (y, hermite (cB + idx, fr, scale), lerp (wB0, wB1, invN > 0.0f ? static_cast<float> (k + 1) * invN : static_cast<float> (k + 1) / static_cast<float> (n)));
            L[k] += y * lerp (pg, cgl, t);
            R[k] += y * lerp (pgr, cgr, t);
            ph += static_cast<uint32_t> (lerp (pinc, cinc, t) * 4294967296.0f); // x * 2^32 is exact in float: the same integer as the double product
        }
    }
    static void renderPlainMulti (float* L, float* R, int t0, int n, uint32_t& ph, const MultiCycles& mc, float wB0, float wB1, float fscale, int N, float pg, float cgl,
                                  float pgr, float cgr, float pinc, float cinc, float invP, float invN) noexcept
    {
        int k = 0;
#if SB_NEON
        const float32x4_t vwb0 = vdupq_n_f32 (wB0), vdwb = vdupq_n_f32 (wB1 - wB0), vinvN = vdupq_n_f32 (invN);
        const int32_t kfirst[4] = { 1, 2, 3, 4 };
        int32x4_t vk = vld1q_s32 (kfirst);
        const float32x4_t vinv = vdupq_n_f32 (1.0f / 16777216.0f), vscale = vdupq_n_f32 (fscale), vtwo32 = vdupq_n_f32 (4294967296.0f), vinvP = vdupq_n_f32 (invP);
        const float32x4_t vmcScaleOld = vdupq_n_f32 (mc.scaleOld), vmcScaleNew = vdupq_n_f32 (mc.scaleNew);
        const float32x4_t vpinc = vdupq_n_f32 (pinc), vdinc = vsubq_f32 (vdupq_n_f32 (cinc), vpinc);
        const float32x4_t vpg = vdupq_n_f32 (pg), vdgl = vsubq_f32 (vdupq_n_f32 (cgl), vpg), vpgr = vdupq_n_f32 (pgr), vdgr = vsubq_f32 (vdupq_n_f32 (cgr), vpgr);
        const int32x4_t vzero = vdupq_n_s32 (0), vN = vdupq_n_s32 (N), vfour = vdupq_n_s32 (4);
        const uint32x4_t uzero = vdupq_n_u32 (0);
        const int32_t first[4] = { t0 + 1, t0 + 2, t0 + 3, t0 + 4 };
        int32x4_t vidx = vld1q_s32 (first);
        uint32x4_t vph = vdupq_n_u32 (ph);
        const bool powerOfTwoN = invN > 0.0f;
        for (; k + 4 <= n; k += 4)
        {
            const float32x4_t t = vmulq_f32 (vcvtq_f32_s32 (vidx), vinvP);
            vidx = vaddq_s32 (vidx, vfour);
            const uint32x4_t inc = vcvtq_u32_f32 (vmulq_f32 (vaddq_f32 (vpinc, vmulq_f32 (vdinc, t)), vtwo32));
            const uint32x4_t s1 = vaddq_u32 (inc, vextq_u32 (uzero, inc, 3));
            const uint32x4_t s2 = vaddq_u32 (s1, vextq_u32 (uzero, s1, 2));
            const uint32x4_t phs = vaddq_u32 (vph, vextq_u32 (uzero, s2, 3));
            vph = vaddq_u32 (vph, vdupq_lane_u32 (vget_high_u32 (s2), 1));
            const float32x4_t p = vmulq_f32 (vcvtq_f32_u32 (vshrq_n_u32 (phs, 8)), vinv);
            const float32x4_t pos = vmulq_f32 (p, vscale);
            const int32x4_t idx = vminq_s32 (vmaxq_s32 (vcvtq_s32_f32 (pos), vzero), vN);
            const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (idx));
            float32x4_t wkv;
            if (powerOfTwoN)
                wkv = vaddq_f32 (vwb0, vmulq_f32 (vdwb, vmulq_f32 (vcvtq_f32_s32 (vk), vinvN)));
            else
            {
                float wk[4];
                for (int j = 0; j < 4; ++j)
                    wk[j] = lerp (wB0, wB1, static_cast<float> (k + j + 1) / static_cast<float> (n));
                wkv = vld1q_f32 (wk);
            }
            vk = vaddq_s32 (vk, vfour);
            const float32x4_t y = evalMulti4 (mc, idx, fr, wkv, vmcScaleOld, vmcScaleNew);
            const float32x4_t gl = vaddq_f32 (vpg, vmulq_f32 (vdgl, t));
            const float32x4_t gr = vaddq_f32 (vpgr, vmulq_f32 (vdgr, t));
            vst1q_f32 (L + k, vaddq_f32 (vld1q_f32 (L + k), vmulq_f32 (y, gl)));
            vst1q_f32 (R + k, vaddq_f32 (vld1q_f32 (R + k), vmulq_f32 (y, gr)));
        }
        ph = vgetq_lane_u32 (vph, 0);
#endif
        for (; k < n; ++k)
        {
            const float t = static_cast<float> (t0 + k + 1) * invP;
            const float p = static_cast<float> (ph >> 8) * (1.0f / 16777216.0f);
            const float pos = p * fscale;
            const int idx = std::clamp (static_cast<int> (pos), 0, N);
            const float fr = pos - static_cast<float> (idx);
            const float wk = lerp (wB0, wB1, invN > 0.0f ? static_cast<float> (k + 1) * invN : static_cast<float> (k + 1) / static_cast<float> (n));
            const float y = evalMulti (mc, idx, fr, wk);
            L[k] += y * lerp (pg, cgl, t);
            R[k] += y * lerp (pgr, cgr, t);
            ph += static_cast<uint32_t> (lerp (pinc, cinc, t) * 4294967296.0f);
        }
    }
#if SB_NEON
    /** The four sample groups of renderPlain (): returns the number of samples done (a multiple of 4), `ph` is advanced past them. Steady: see renderPlain (). */
    template <bool Steady, typename SampleT>
    static int renderPlainLanes (float* L, float* R, int t0, int n, uint32_t& ph, const SampleT* cA, const SampleT* cB, float wB0, float wB1, float fscale, int N, float pg, float cgl,
                                 float pgr, float cgr, float pinc, float cinc, float invP, float invN, float scale = 1.0f) noexcept
    {
        int k = 0;
        const float32x4_t vwb0 = vdupq_n_f32 (wB0), vdwb = vdupq_n_f32 (wB1 - wB0), vinvN = vdupq_n_f32 (invN);
        const int32_t kfirst[4] = { 1, 2, 3, 4 };
        int32x4_t vk = vld1q_s32 (kfirst); // k + j + 1
        const float32x4_t vinv = vdupq_n_f32 (1.0f / 16777216.0f), vscale = vdupq_n_f32 (fscale), vtwo32 = vdupq_n_f32 (4294967296.0f), vinvP = vdupq_n_f32 (invP);
        const float32x4_t vsc = vdupq_n_f32 (scale);
        // lerp4 (a, b, t) = a + (b - a) * t with the difference formed once
        const float32x4_t vpinc = vdupq_n_f32 (pinc), vdinc = vsubq_f32 (vdupq_n_f32 (cinc), vpinc);
        const float32x4_t vpg = vdupq_n_f32 (pg), vdgl = vsubq_f32 (vdupq_n_f32 (cgl), vpg), vpgr = vdupq_n_f32 (pgr), vdgr = vsubq_f32 (vdupq_n_f32 (cgr), vpgr);
        const int32x4_t vzero = vdupq_n_s32 (0), vN = vdupq_n_s32 (N), vfour = vdupq_n_s32 (4);
        const uint32x4_t uzero = vdupq_n_u32 (0);
        const int32_t first[4] = { t0 + 1, t0 + 2, t0 + 3, t0 + 4 };
        int32x4_t vidx = vld1q_s32 (first); // t0 + k + 1 + lane (simd::ramp4 (t0, k, invP) = this times invP)
        uint32x4_t vph = vdupq_n_u32 (ph);
        // steady: the increment (vinc + vdinc * t with vdinc = 0 and t >= 0 is vinc + 0, the same vector operations here), its multiples for the four lanes and the gains
        const float32x4_t vzf = vdupq_n_f32 (0.0f);
        const uint32x4_t incS = vcvtq_u32_f32 (vmulq_f32 (vaddq_f32 (vpinc, vzf), vtwo32));
        const uint32_t incScalar = vgetq_lane_u32 (incS, 0);
        const uint32_t stepArr[4] = { 0u, incScalar, 2u * incScalar, 3u * incScalar };
        const uint32x4_t step4 = vld1q_u32 (stepArr);
        const uint32x4_t adv4 = vshlq_n_u32 (incS, 2);
        const float32x4_t gSl = vaddq_f32 (vpg, vzf), gSr = vaddq_f32 (vpgr, vzf);
        const bool powerOfTwoN = invN > 0.0f; // the scalar compare once, not in the lane loop
        for (; k + 4 <= n; k += 4)
        {
            uint32x4_t phs;
            float32x4_t t = vzf;
            if (Steady)
            {
                phs = vaddq_u32 (vph, step4);
                vph = vaddq_u32 (vph, adv4);
            }
            else
            {
                t = vmulq_f32 (vcvtq_f32_s32 (vidx), vinvP);
                vidx = vaddq_s32 (vidx, vfour);
                // the increments of the four samples, the phase before each of them (an exclusive prefix sum modulo 2^32) and the phase after the last
                const uint32x4_t inc = vcvtq_u32_f32 (vmulq_f32 (vaddq_f32 (vpinc, vmulq_f32 (vdinc, t)), vtwo32));
                const uint32x4_t s1 = vaddq_u32 (inc, vextq_u32 (uzero, inc, 3));
                const uint32x4_t s2 = vaddq_u32 (s1, vextq_u32 (uzero, s1, 2));
                phs = vaddq_u32 (vph, vextq_u32 (uzero, s2, 3));
                vph = vaddq_u32 (vph, vdupq_lane_u32 (vget_high_u32 (s2), 1));
            }
            const float32x4_t p = vmulq_f32 (vcvtq_f32_u32 (vshrq_n_u32 (phs, 8)), vinv);
            const float32x4_t pos = vmulq_f32 (p, vscale);
            const int32x4_t idx = vminq_s32 (vmaxq_s32 (vcvtq_s32_f32 (pos), vzero), vN);
            const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (idx));
            const SampleT* const bA[4] = { cA, cA, cA, cA };
            float32x4_t y = hermite4 (bA, idx, fr, vsc);
            if (cB != nullptr)
            {
                const SampleT* const bB[4] = { cB, cB, cB, cB };
                const float32x4_t yB = hermite4 (bB, idx, fr, vsc);
                float32x4_t wkv;
                if (powerOfTwoN)
                    wkv = vaddq_f32 (vwb0, vmulq_f32 (vdwb, vmulq_f32 (vcvtq_f32_s32 (vk), vinvN))); // lerp (wB0, wB1, (k + j + 1) / n)
                else
                {
                    float wk[4];
                    for (int j = 0; j < 4; ++j)
                        wk[j] = lerp (wB0, wB1, static_cast<float> (k + j + 1) / static_cast<float> (n));
                    wkv = vld1q_f32 (wk);
                }
                y = simd::lerp4 (y, yB, wkv);
            }
            vk = vaddq_s32 (vk, vfour);
            const float32x4_t gl = Steady ? gSl : vaddq_f32 (vpg, vmulq_f32 (vdgl, t));
            const float32x4_t gr = Steady ? gSr : vaddq_f32 (vpgr, vmulq_f32 (vdgr, t));
            vst1q_f32 (L + k, vaddq_f32 (vld1q_f32 (L + k), vmulq_f32 (y, gl)));
            vst1q_f32 (R + k, vaddq_f32 (vld1q_f32 (R + k), vmulq_f32 (y, gr)));
        }
        ph = vgetq_lane_u32 (vph, 0);
        return k;
    }
    /** Fast path (single-voice, unwarped, unmorphed, static-frame): overwrites L and R directly, skips second cycle blend, and when MonoGain computes L=R once. */
    template <bool Steady, bool MonoGain, typename SampleT>
    static int renderSimpleLanes (float* L, float* R, int t0, int n, uint32_t& ph, const SampleT* cA, float fscale, int N, float pg, float cgl,
                                  float pgr, float cgr, float pinc, float cinc, float invP, float scale = 1.0f) noexcept
    {
        int k = 0;
        const float32x4_t vinv = vdupq_n_f32 (1.0f / 16777216.0f), vscale = vdupq_n_f32 (fscale), vtwo32 = vdupq_n_f32 (4294967296.0f), vinvP = vdupq_n_f32 (invP);
        const float32x4_t vsc = vdupq_n_f32 (scale);
        const float32x4_t vpinc = vdupq_n_f32 (pinc), vdinc = vsubq_f32 (vdupq_n_f32 (cinc), vpinc);
        const float32x4_t vpg = vdupq_n_f32 (pg), vdgl = vsubq_f32 (vdupq_n_f32 (cgl), vpg);
        const float32x4_t vpgr = vdupq_n_f32 (pgr), vdgr = vsubq_f32 (vdupq_n_f32 (cgr), vpgr);
        const int32x4_t vzero = vdupq_n_s32 (0), vN = vdupq_n_s32 (N), vfour = vdupq_n_s32 (4);
        const uint32x4_t uzero = vdupq_n_u32 (0);
        const int32_t first[4] = { t0 + 1, t0 + 2, t0 + 3, t0 + 4 };
        int32x4_t vidx = vld1q_s32 (first);
        uint32x4_t vph = vdupq_n_u32 (ph);
        const float32x4_t vzf = vdupq_n_f32 (0.0f);
        const uint32x4_t incS = vcvtq_u32_f32 (vmulq_f32 (vaddq_f32 (vpinc, vzf), vtwo32));
        const uint32_t incScalar = vgetq_lane_u32 (incS, 0);
        const uint32_t stepArr[4] = { 0u, incScalar, 2u * incScalar, 3u * incScalar };
        const uint32x4_t step4 = vld1q_u32 (stepArr);
        const uint32x4_t adv4 = vshlq_n_u32 (incS, 2);
        const float32x4_t gSl = vaddq_f32 (vpg, vzf), gSr = vaddq_f32 (vpgr, vzf);
        const SampleT* const bA[4] = { cA, cA, cA, cA };
        for (; k + 4 <= n; k += 4)
        {
            uint32x4_t phs;
            float32x4_t t = vzf;
            if (Steady)
            {
                phs = vaddq_u32 (vph, step4);
                vph = vaddq_u32 (vph, adv4);
            }
            else
            {
                t = vmulq_f32 (vcvtq_f32_s32 (vidx), vinvP);
                vidx = vaddq_s32 (vidx, vfour);
                const uint32x4_t inc = vcvtq_u32_f32 (vmulq_f32 (vaddq_f32 (vpinc, vmulq_f32 (vdinc, t)), vtwo32));
                const uint32x4_t s1 = vaddq_u32 (inc, vextq_u32 (uzero, inc, 3));
                const uint32x4_t s2 = vaddq_u32 (s1, vextq_u32 (uzero, s1, 2));
                phs = vaddq_u32 (vph, vextq_u32 (uzero, s2, 3));
                vph = vaddq_u32 (vph, vdupq_lane_u32 (vget_high_u32 (s2), 1));
            }
            const float32x4_t p = vmulq_f32 (vcvtq_f32_u32 (vshrq_n_u32 (phs, 8)), vinv);
            const float32x4_t pos = vmulq_f32 (p, vscale);
            const int32x4_t idx = vminq_s32 (vmaxq_s32 (vcvtq_s32_f32 (pos), vzero), vN);
            const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (idx));
            const float32x4_t y = hermite4 (bA, idx, fr, vsc);
            const float32x4_t gl = Steady ? gSl : vaddq_f32 (vpg, vmulq_f32 (vdgl, t));
            if (MonoGain)
            {
                const float32x4_t s = vmulq_f32 (y, gl);
                vst1q_f32 (L + k, s);
                vst1q_f32 (R + k, s);
            }
            else
            {
                const float32x4_t gr = Steady ? gSr : vaddq_f32 (vpgr, vmulq_f32 (vdgr, t));
                vst1q_f32 (L + k, vmulq_f32 (y, gl));
                vst1q_f32 (R + k, vmulq_f32 (y, gr));
            }
        }
        ph = vgetq_lane_u32 (vph, 0);
        return k;
    }
#endif
    template <typename SampleT>
    static void renderSimple (float* L, float* R, int t0, int n, uint32_t& ph, const SampleT* cA, float fscale, int N, float pg, float cgl,
                              float pgr, float cgr, float pinc, float cinc, float invP, float scale = 1.0f) noexcept
    {
        const bool monoGain = sameBits (pg, pgr) && sameBits (cgl, cgr);
        int k = 0;
#if SB_NEON
        const bool steady = sameBits (pinc, cinc) && sameBits (pg, cgl) && sameBits (pgr, cgr) && std::isfinite (pinc) && std::isfinite (pg) && std::isfinite (pgr);
        if (steady && monoGain)
            k = renderSimpleLanes<true, true> (L, R, t0, n, ph, cA, fscale, N, pg, cgl, pgr, cgr, pinc, cinc, invP, scale);
        else if (steady)
            k = renderSimpleLanes<true, false> (L, R, t0, n, ph, cA, fscale, N, pg, cgl, pgr, cgr, pinc, cinc, invP, scale);
        else if (monoGain)
            k = renderSimpleLanes<false, true> (L, R, t0, n, ph, cA, fscale, N, pg, cgl, pgr, cgr, pinc, cinc, invP, scale);
        else
            k = renderSimpleLanes<false, false> (L, R, t0, n, ph, cA, fscale, N, pg, cgl, pgr, cgr, pinc, cinc, invP, scale);
#endif
        for (; k < n; ++k)
        {
            const float t = static_cast<float> (t0 + k + 1) * invP;
            const float p = static_cast<float> (ph >> 8) * (1.0f / 16777216.0f);
            const float pos = p * fscale;
            const int idx = std::clamp (static_cast<int> (pos), 0, N);
            const float fr = pos - static_cast<float> (idx);
            const float y = hermite (cA + idx, fr, scale);
            const float l = y * lerp (pg, cgl, t);
            L[k] = l;
            R[k] = monoGain ? l : y * lerp (pgr, cgr, t);
            ph += static_cast<uint32_t> (lerp (pinc, cinc, t) * 4294967296.0f);
        }
    }

    /** The plain table read as it was before the optimisations (kept for the tests): one voice over a chunk (no warp): `n` samples from `ph`, added to L / R. The NEON version does four samples at a time with the operations
        of the scalar loop (the phases come from an integer prefix sum of the increments, the four table reads are four loads transposed into lanes). */
    template <typename SampleT>
    static void renderPlainReference (float* L, float* R, int t0, int n, uint32_t& ph, const SampleT* cA, const SampleT* cB, float wB0, float wB1, float fscale, int N, float pg, float cgl,
                             float pgr, float cgr, float pinc, float cinc, float invP, float scale = 1.0f) noexcept
    {
        int k = 0;
#if SB_NEON
        const float32x4_t vinv = vdupq_n_f32 (1.0f / 16777216.0f), vscale = vdupq_n_f32 (fscale), vtwo32 = vdupq_n_f32 (4294967296.0f);
        const float32x4_t vsc = vdupq_n_f32 (scale);
        const float32x4_t vpinc = vdupq_n_f32 (pinc), vcinc = vdupq_n_f32 (cinc);
        const float32x4_t vpg = vdupq_n_f32 (pg), vcgl = vdupq_n_f32 (cgl), vpgr = vdupq_n_f32 (pgr), vcgr = vdupq_n_f32 (cgr);
        const int32x4_t vzero = vdupq_n_s32 (0), vN = vdupq_n_s32 (N);
        for (; k + 4 <= n; k += 4)
        {
            const float32x4_t t = simd::ramp4 (t0, k, invP);
            // the increments of the four samples and the phase before each of them
            uint32_t inc[4], phs[4];
            vst1q_u32 (inc, vcvtq_u32_f32 (vmulq_f32 (simd::lerp4 (vpinc, vcinc, t), vtwo32)));
            uint32_t acc = ph;
            for (int j = 0; j < 4; ++j)
            {
                phs[j] = acc;
                acc += inc[j];
            }
            ph = acc;
            const float32x4_t p = vmulq_f32 (vcvtq_f32_u32 (vshrq_n_u32 (vld1q_u32 (phs), 8)), vinv);
            const float32x4_t pos = vmulq_f32 (p, vscale);
            const int32x4_t idx = vminq_s32 (vmaxq_s32 (vcvtq_s32_f32 (pos), vzero), vN);
            const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (idx));
            const SampleT* const bA[4] = { cA, cA, cA, cA };
            float32x4_t y = hermite4 (bA, idx, fr, vsc);
            if (cB != nullptr)
            {
                const SampleT* const bB[4] = { cB, cB, cB, cB };
                const float32x4_t yB = hermite4 (bB, idx, fr, vsc);
                float wk[4];
                for (int j = 0; j < 4; ++j)
                    wk[j] = lerp (wB0, wB1, static_cast<float> (k + j + 1) / static_cast<float> (n));
                y = simd::lerp4 (y, yB, vld1q_f32 (wk));
            }
            vst1q_f32 (L + k, vaddq_f32 (vld1q_f32 (L + k), vmulq_f32 (y, simd::lerp4 (vpg, vcgl, t))));
            vst1q_f32 (R + k, vaddq_f32 (vld1q_f32 (R + k), vmulq_f32 (y, simd::lerp4 (vpgr, vcgr, t))));
        }
#endif
        for (; k < n; ++k)
        {
            const float t = static_cast<float> (t0 + k + 1) * invP;
            const float p = static_cast<float> (ph >> 8) * (1.0f / 16777216.0f);
            const float pos = p * fscale;
            const int idx = std::clamp (static_cast<int> (pos), 0, N);
            const float fr = pos - static_cast<float> (idx);
            float y = hermite (cA + idx, fr, scale);
            if (cB != nullptr)
                y = lerp (y, hermite (cB + idx, fr, scale), lerp (wB0, wB1, static_cast<float> (k + 1) / static_cast<float> (n)));
            L[k] += y * lerp (pg, cgl, t);
            R[k] += y * lerp (pgr, cgr, t);
            ph += static_cast<uint32_t> (lerp (pinc, cinc, t) * 4294967296.0f); // x * 2^32 is exact in float: the same integer as the double product
        }
    }

    /** The 32 bit phases of all the voices (the phase memory and the phase legato carry them from one note to the next). */
    void getPhases (uint32_t* out) const noexcept { for (int i = 0; i < kMaxVoices; ++i) out[i] = phase[i]; }
    void setPhases (const uint32_t* in) noexcept { for (int i = 0; i < kMaxVoices; ++i) phase[i] = in[i]; }
    float laneInc (int lane) const noexcept { return lane >= 0 && lane < kMaxVoices ? curInc[lane] : 0.0f; }

private:
    static constexpr int kMorphGroups = 2, kMorphStride = Wavetable::kCycle + 4, kMorphRebuild = 256;
    OscTick tick;
    std::vector<float> morphBuf;                 // [group][two buffers][kMorphStride]: the old and the new cycle of a group, by morphNewSlot (the roles swap at a rebuild)
    int morphNewSlot[kMorphGroups] = { 1, 1 };
    bool morphKeyOk[kMorphGroups] = { false, false };
    uint16_t previousOctaveTop = 0, currentOctaveTop = 0;
    MorphCache::Key morphLastKey[kMorphGroups] = {};  // the arguments the new cycle of each group was built from (valid: morphLastKeyOk), for the held morph skip of updateMorph ()
    bool morphLastKeyOk[kMorphGroups] = { false, false };
    bool morphHeld[kMorphGroups] = { false, false };  // the old and the new cycle of the group are the same samples: the old buffer is stale and render () reads the new one alone
    static bool sameMorphKey (const MorphCache::Key& a, const MorphCache::Key& b) noexcept
    {
        return a.wt == b.wt && sameBits (a.framePos, b.framePos) && sameBits (a.m, b.m) && sameBits (a.phaseInc, b.phaseInc) && a.type == b.type && a.maxHarmonic == b.maxHarmonic && a.hostRate == b.hostRate && a.fast == b.fast;
    }
    float morphKeyFrame[kMorphGroups] = {}, morphKeyM[kMorphGroups] = {};
    float* morphOld (int g) noexcept { return morphBuf.data() + (static_cast<size_t> (g) * 2 + static_cast<size_t> (morphNewSlot[g] ^ 1)) * kMorphStride + 1; }
    float* morphNew (int g) noexcept { return morphBuf.data() + (static_cast<size_t> (g) * 2 + static_cast<size_t> (morphNewSlot[g])) * kMorphStride + 1; }
    MorphScratch* morphScratchPtr = nullptr;
    std::unique_ptr<MorphScratch> ownedMorphScratch;
    int historyVoices = 0;
    bool sharedDecimator_ = (synthyboy::measure::off() & synthyboy::measure::kSharedDecimator) == 0;                // setSharedDecimator (): tests only
    uint8_t sharedDecimatorRamps_ = 1;           // setSharedDecimatorRamps (): tests only
    bool decimatorRuns_ = (synthyboy::measure::off() & synthyboy::measure::kDecimatorRuns) == 0;                  // setDecimatorRuns (): tests and measurements only
    bool lowMorphSingle_ = true;                 // setLowMorphSingleCycle (): tier low reads one cycle where the weight of the new one is 1
    int tableFadeSamples_ = kTableSwitchFadeSamples; // setTableFadeSamples (): the length of the crossfade old -> new table of a table switch
    float bandLevel = 0.0f; // persistent level of the two-phase imported carrier
    const Wavetable* wtFadeOld = nullptr;        // the previous table while the crossfade of a table switch runs
    int wtFadePos = 0;                           // samples of that crossfade done at the start of the current control period
    float wtFadeOldPos[kMaxVoices] = {};         // the frame position each lane had on wtFadeOld at the switch (it stays there for the crossfade)
    int morphAge = 0, morphGroups = 1;
    uint64_t step3Reads_ = 0, step4Reads_ = 0, simpleCalls_ = 0, nonSimpleCalls_ = 0;
    uint32_t morphStagger = 0;                   // setMorphStagger ()
    bool morphActive = false;
    int frameIdx[kMaxVoices] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
    float filterState[kMaxVoices][4] = {};
    warpadaa::State warpAa[kMaxVoices][2] = {};
    struct BlepPending { float d = 0.0f, J = 0.0f, dS = 0.0f; };
    BlepPending blepPend[kMaxVoices] = {};
    uint32_t phase[kMaxVoices] = {};
    std::vector<float> history;                  // [voice][kTaps - 1]: the oversampled path's last samples (allocated in prepareMorph ()); the exact 4x form keeps kPreTaps - 1 samples of the 4x signal and then kPostTaps - 1 of the 2x signal there
    float prevBandPanL = 1.0f, prevBandPanR = 1.0f, bandPanL = 1.0f, bandPanR = 1.0f;
    bool historyDirty = false, classicPlainDirty = false;
    uint8_t classicHistoryRate = 0;
    bool simpleFast_ = true;                     // Fast path (setSimpleFast)
    float prevInc[kMaxVoices] = {}, curInc[kMaxVoices] = {}, prevGainL[kMaxVoices] = {}, curGainL[kMaxVoices] = {}, prevGainR[kMaxVoices] = {},
          curGainR[kMaxVoices] = {}, prevFrameOf[kMaxVoices] = {}, curFrameOf[kMaxVoices] = {};
    float curWarpA[2][kMaxVoices] = {};
    float prevFrame = 0.0f, curFrame = 0.0f;
    float lastCross[6] = {};
    void saveLastCross (const float* const* cross, int n) noexcept
    {
        if (cross != nullptr && n > 0)
            for (int c = 0; c < 6; ++c)
                if (cross[c] != nullptr)
                    lastCross[c] = cross[c][n - 1];
    }
    int curCount = 1, prevCount = 1;
    bool havePrev = false;
    // a silent tick that update () has not yet applied (see deferSilent ())
    bool pending = false, pendingMorph = false, silentPitchValid = false;
    double pendingRate = 0.0;
    OscTick pendingTick;
    void flushPending() noexcept
    {
        if (!pending)
            return;
        pending = false;
        const OscTick t = pendingTick;
        Rng unused;
        update (t, pendingRate, unused);
        if (pendingMorph)
            updateMorph (pendingRate, false, nullptr);
    }
    // the results of the sines and of the detune curve of the last full update (keyed on their inputs: the same values as computing them again); see update ()
    bool reference_ = false;
    static bool sameBits (float a, float b) noexcept { uint32_t x, y; std::memcpy (&x, &a, 4); std::memcpy (&y, &b, 4); return x == y; }
    bool spreadOk = false, panLOk = false, panROk = false, offOk = false;
    float spreadW = 0.0f, spreadSa = 0.0f, spreadSb = 0.0f, panKeyL = 0.0f, panLValue = 0.0f, panKeyR = 0.0f, panRValue = 0.0f;
    uint8_t offU = 0, offMode = 0, offLaw = 0;
    float offCurve = 0.0f, offRange = 0.0f, offValue[kMaxVoices] = {};
    float freqInc[kMaxVoices] = {};
    // The mip level blend of tier high (OscTick::blendLevels): the level each lane read at the end of its last period (-1: none yet) and the weight of that level there.
    int mipLevel[kMaxVoices] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
    float mipW[kMaxVoices] = {};
    /** The weights of `level` (the rest is level + 1) at the start (w0) and at the end (w1) of the period of lane v; true when the coarser level is read at all. The end weight
        is Wavetable::levelBlend () of the period's ratio; the start weight is where the last period ended: its end weight in the same level, 0 when it read a coarser level
        (that one is this period's level + 1) and 1 when it read a finer one (its level + 1 is this period's level), so the weights are continuous across a level change up to
        what the last period still held of its second level (bounded by the change of the ratio in one period). `lastChunk`: the call ends the period, the state moves on. */
    bool mipBlend (int v, int level, float ratio, bool classicPlain, bool lastChunk, float& w0, float& w1) noexcept
    {
        w1 = classicPlain ? tick.wt->classicLevelBlend (level, ratio) : Wavetable::levelBlend (level, ratio);
        w0 = mipLevel[v] < 0 ? w1 : (mipLevel[v] == level ? mipW[v] : (mipLevel[v] > level ? 0.0f : 1.0f));
        if (lastChunk)
        {
            mipLevel[v] = level;
            mipW[v] = w1;
        }
        return (w0 < 1.0f || w1 < 1.0f) && level + 1 < Wavetable::kNumLevels;
    }
    int playbackLevel (int lane, float ratio, bool classicPlain, int& size) noexcept
    {
        if (reference_ || !laneRatioOk[lane] || !sameBits (laneRatio[lane], ratio))
        {
            laneRatio[lane] = ratio;
            laneLevel[lane] = Wavetable::levelFor (ratio);
            laneSize[lane] = Wavetable::size (laneLevel[lane]);
            laneRatioOk[lane] = true;
        }
        // Only the nominal level depends on pitch alone. Two tables at the same pitch can need different levels.
        const int nominal = laneLevel[lane];
        const int level = classicPlain ? tick.wt->classicLevel (nominal, ratio) : nominal;
        size = level == nominal ? laneSize[lane] : Wavetable::size (level);
        return level;
    }
    float laneRatio[kMaxVoices] = {};      // the argument of Wavetable::levelFor () of each lane at its last render and the answers
    int laneLevel[kMaxVoices] = {}, laneSize[kMaxVoices] = {};
    bool laneRatioOk[kMaxVoices] = {};
    double incRate[kMaxVoices] = {};
    float freqSemis[kMaxVoices] = {};   // the pitch of every voice at its last full update (): with incRate and freqInc the increment of a held pitch (voiceInc ())
    double bandLimitTest_ = 0.0;        // setBandLimitFactorForTest ()
    /** The band limit of the table read of the oversampled path as a factor of the host rate (warpBandLimitFactor (): 1.0 at 2x, 3.2 at 4x, 2.0 under a sample-domain warp). */
    double warpBandLimit() const noexcept
    {
        return !tick.lowWarp && bandLimitTest_ > 0.0 ? bandLimitTest_ : warpBandLimitFactor (tick.warp[0], tick.warp[1], tick.lowWarp);
    }
    bool haveFreq[kMaxVoices] = {};
    bool haveLast = false;      // lastT / lastRate describe the inputs of the last full update ()
    float phaseModAppliedInc = 0.0f;
    OscTick lastT;
    double lastRate = 0.0;
};
} // namespace synth
} // namespace synthyboy

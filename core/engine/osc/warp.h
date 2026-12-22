// SynthyBoy - engine: oscillator warp modes (phase and sample domain; original definitions).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "../dsp/fastmath.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "../dsp/util.h"
#include "synthyboy/aa_switch.h"
#include "warp_transfer.h"

namespace synthyboy
{
namespace synth
{
/** The warp entries (oscN.warp.type / warp2.type) the engine implements. Entries not listed here leave the oscillator unwarped. */
enum WarpType : int
{
    kWarpNone = 0, kWarpSync, kWarpFormant, kWarpQuantize, kWarpBend, kWarpSqueeze, kWarpPulse,
    kWarpFmA, kWarpFmB, kWarpRmA, kWarpRmB,
    kWarpSyncVar = 11, kWarpBendPlus, kWarpBendMinus, kWarpBendBoth, kWarpAsymPlus, kWarpAsymMinus, kWarpAsymBoth, kWarpFlip, kWarpMirror,
    kWarpRemap1 = 20, kWarpRemap2, kWarpRemap3, kWarpRemap4, kWarpOddEven = 24, kWarpFilterLpf = 25, kWarpFilterHpf = 26,
    kWarpDistTube = 27, kWarpDistSoftClip, kWarpDistHardClip, kWarpDistDiode1, kWarpDistDiode2, kWarpDistLinearFold, kWarpDistSineFold,
    kWarpDistZeroSquare, kWarpDistAsym, kWarpDistRectify, kWarpDistSineShaper, kWarpDistStomp, kWarpDistTape, kWarpDistSoftSat,
    kWarpFmTzA = 41, kWarpFmTzB, kWarpFmExpA, kWarpFmExpB, kWarpFmLinA, kWarpFmLinB, kWarpPdA, kWarpPdB, kWarpPdSelf, kWarpAmA, kWarpAmB,
    // Internal variants selected by the wavetable transfer setting.
    kWarpDistTubeClassic = 100, kWarpDistSineShaperClassic, kWarpDistSoftSatClassic,
    kWarpPdAClassic, kWarpPdBClassic, kWarpPdSelfClassic, kWarpPdNoiseClassic, kWarpPdZClassic, kWarpPdF1Classic, kWarpPdF2Classic,
    kWarpDistSoftClipClassic, kWarpDistDiode2Classic, kWarpDistDiode1Classic,
    kWarpBendPlusClassic, kWarpBendMinusClassic, kWarpBendBothClassic, kWarpSyncClassic
};

/** The imported Sync ratio minus one: the source reads the amount a (0 .. 1) as a ratio of 1 + 15 a^3 (hard sync of the carrier, measured on a sine table at amounts 0.14 .. 0.85: 1.04 / 1.11 / 1.40 / 2.83 / 4.24 / 6.13 / 10.2). */
inline float importedSyncRatioMinus1 (float a) noexcept
{
    return 15.0f * a * a * a;
}

inline int classicWavetableWarp (int type) noexcept
{
    switch (type)
    {
        case kWarpDistTube: return kWarpDistTubeClassic;
        case kWarpDistSineShaper: return kWarpDistSineShaperClassic;
        case kWarpDistSoftSat: return kWarpDistSoftSatClassic;
        case kWarpDistSoftClip: return kWarpDistSoftClipClassic;
        case kWarpDistDiode2: return kWarpDistDiode2Classic;
        case kWarpDistDiode1: return kWarpDistDiode1Classic;
        case kWarpSync: return kWarpSyncClassic;
        case kWarpBendPlus: return kWarpBendPlusClassic;
        case kWarpBendMinus: return kWarpBendMinusClassic;
        case kWarpBendBoth: return kWarpBendBothClassic;
        case kWarpPdA: return kWarpPdAClassic;
        case kWarpPdB: return kWarpPdBClassic;
        case kWarpPdSelf: return kWarpPdSelfClassic;
        case 64: return kWarpPdNoiseClassic;
        case 65: return kWarpPdZClassic;
        case 66: return kWarpPdF1Classic;
        case 67: return kWarpPdF2Classic;
        default: return type;
    }
}

/** The warp list entries 52 .. 75 (FM Thru-Zero / Exp / Linear, PD, AM, RM from the Noise, the third other oscillator Z, Filter 1 and Filter 2) behave as the entries of the same family
    with another modulator: group = (type - 52) / 4, source = (type - 52) % 4. */
inline int warpFamily (int type) noexcept
{
    if (type >= kWarpPdNoiseClassic && type <= kWarpPdF2Classic)
        return kWarpPdAClassic;
    if (type >= 52 && type <= 75)
    {
        static const int kFamily[6] = { kWarpFmTzA, kWarpFmExpA, kWarpFmLinA, kWarpPdA, kWarpAmA, kWarpRmA };
        return kFamily[(type - 52) / 4];
    }
    return type;
}

/** The modulator of a warp in the cross list: 0 = first other oscillator, 1 = second, 2 = Noise, 3 = third other oscillator Z, 4 = Filter 1, 5 = Filter 2; -1 = none. */
inline int warpCrossSource (int type) noexcept
{
    if (type >= kWarpPdNoiseClassic && type <= kWarpPdF2Classic)
        return 2 + (type - kWarpPdNoiseClassic);
    if (type >= 52 && type <= 75)
        return 2 + (type - 52) % 4;
    switch (type)
    {
        case kWarpFmA: case kWarpRmA: case kWarpFmTzA: case kWarpFmExpA: case kWarpFmLinA: case kWarpPdA: case kWarpAmA:
        case kWarpPdAClassic: return 0;
        case kWarpFmB: case kWarpRmB: case kWarpFmTzB: case kWarpFmExpB: case kWarpFmLinB: case kWarpPdB: case kWarpAmB:
        case kWarpPdBClassic: return 1;
        default: return -1;
    }
}

/** How many times the base frequency the warp can create (it lowers the wavetable level so the result does not alias). */
inline float warpBandwidthFactor (int type, float a) noexcept
{
    switch (type)
    {
        case kWarpSync: case kWarpSyncVar: return 1.0f + a * 11.0f;
        case kWarpFormant: return 1.0f + a * 7.0f;
        case kWarpPulse: return 1.0f / (1.0f - 0.9f * a);
        case kWarpSqueeze: return 1.0f / (1.0f - 0.7f * a);
        case kWarpBend: case kWarpBendBoth: case kWarpAsymBoth: return 1.0f + 1.5f * std::fabs (a - 0.5f);
        case kWarpBendPlus: case kWarpBendMinus: case kWarpAsymPlus: case kWarpAsymMinus: return 1.0f + 0.95f * a;
        case kWarpSyncClassic: return 1.0f + importedSyncRatioMinus1 (a);
        case kWarpBendPlusClassic: return 1.0f / (1.0f - 0.8f * a);
        case kWarpBendMinusClassic: return 1.0f / (1.0f - 0.8f * a);
        case kWarpBendBothClassic: return 1.0f / (1.0f - 0.8f * std::fabs (2.0f * a - 1.0f));
        case kWarpMirror: return 2.0f - a;
        case kWarpFmA: case kWarpFmB: case kWarpFmTzA: case kWarpFmTzB: case kWarpFmExpA: case kWarpFmExpB: case kWarpFmLinA: case kWarpFmLinB:
            return 1.0f + 7.0f * a;
        case kWarpPdA: case kWarpPdB: case kWarpPdSelf: case kWarpPdSelfClassic: return 1.0f + 3.0f * a;
        case kWarpPdAClassic: case kWarpPdBClassic: return 1.0f + 7.0f * a;
        case kWarpRemap1: case kWarpRemap2: case kWarpRemap4: return 1.0f + 3.0f * a;
        case kWarpRemap3: return 1.0f + 0.5f * a;
        default: return 1.0f;
    }
}

inline float frac (float x) noexcept
{
    return x - ffloor (x);
}

/** True for the warps that can create content far above the pitch (they make the oscillator run oversampled). Odd/Even and the two filters are
    linear in the table and do not. */
inline bool warpNeedsOversampling (int type) noexcept
{
    return type != kWarpNone && type != kWarpOddEven && type != kWarpFilterLpf && type != kWarpFilterHpf;
}

/** The drawn remap curve (257 points, 0 .. 1 to 0 .. 1) at u; null = the identity. */
inline float remapCurveAt (const float* curve, float u) noexcept
{
    if (curve == nullptr)
        return u;
    const float x = std::clamp (u, 0.0f, 1.0f) * 256.0f;
    const int i = std::min (static_cast<int> (x), 255);
    return lerp (curve[i], curve[i + 1], x - static_cast<float> (i));
}

/** The remap applied on each of `parts` equal parts of the cycle (1 = whole cycle). */
inline float remapParts (const float* curve, float p, float a, int parts) noexcept
{
    const float h = p * static_cast<float> (parts);
    const float whole = ffloor (h);
    const float u = h - whole;
    return (whole + u + a * (remapCurveAt (curve, u) - u)) / static_cast<float> (parts);
}

/** The imported Bend phase map: the circle map theta = 1/2 + atan (P tan (pi (p - 1/2))) / pi (fixed points 0 and 1/2; P above 1 is slow at the ends and fast in the middle: Bend +, P
    below 1 the reverse: Bend -). Measured on a sine table, P = 1 / (1 - 0.8 a) for Bend +, 1 - 0.8 a for Bend -, Bend +/- is Bend + for a < 1/2 and Bend - above with the amount 1 - 2 a / 2 a - 1. */
inline float importedBendPhase (float p, float P, bool fast) noexcept
{
    const float s = fast ? fastmath::sinCycles (0.5f * p) : std::sin (0.5f * kTwoPif * p);
    const float c = fast ? fastmath::sinCycles (0.5f * p + 0.25f) : std::cos (0.5f * kTwoPif * p);
    return 0.5f + std::atan2 (-P * c, s) * (2.0f / kTwoPif);
}

/** Phase domain stage. p = cycle phase 0 .. 1, a = amount 0 .. 1, ph = the phase knob 0 .. 1, m = signal of the other oscillator (-1 .. 1).
    Returns the phase to read the table at (0 .. 1) and sets `window` to a factor applied to the sample. */
inline float warpPhase (int type, float p, float a, float ph, float m, float& window, const float* remap = nullptr, bool fast = false, bool classic = false) noexcept
{
    // sine, cosine of a phase in cycles and tanh: the library functions, or at tier low (fast) the cheaper forms of dsp/fastmath.h
    auto sn = [fast] (float cycles) noexcept { return fast ? fastmath::sinCycles (cycles) : std::sin (kTwoPif * cycles); };
    auto cs = [fast] (float cycles) noexcept { return fast ? fastmath::sinCycles (cycles + 0.25f) : std::cos (kTwoPif * cycles); };
    window = 1.0f;
    switch (type)
    {
        case kWarpRemap1: return remapParts (remap, p, a, 1);
        case kWarpRemap2: return remapParts (remap, p, a, 2);
        case kWarpRemap3: return p - a * sn (p) * (1.0f / kTwoPif);
        case kWarpRemap4: return remapParts (remap, p, a, 4);
        case kWarpSync:
            return frac (p * (1.0f + a * 11.0f));
        case kWarpSyncClassic:
            return frac (p * (1.0f + importedSyncRatioMinus1 (a)));
        case kWarpSyncVar:
            return frac (p * (1.0f + a * 11.0f) + ph);
        case kWarpFormant:
        {
            window = 0.5f - 0.5f * cs (p); // raised cosine over the cycle keeps the seam closed
            return frac (p * (1.0f + a * 7.0f) + ph - 0.5f);
        }
        case kWarpBend: case kWarpBendBoth: // smooth, periodic phase maps: the slope never jumps, so they create little high frequency content
            return p - (a - 0.5f) * 1.9f * sn (p) * (1.0f / kTwoPif);
        case kWarpBendPlusClassic: return importedBendPhase (p, 1.0f / (1.0f - 0.8f * a), fast);
        case kWarpBendMinusClassic: return importedBendPhase (p, 1.0f - 0.8f * a, fast);
        case kWarpBendBothClassic: return importedBendPhase (p, a < 0.5f ? 1.0f / (1.0f - 0.8f * (1.0f - 2.0f * a)) : 1.0f - 0.8f * (2.0f * a - 1.0f), fast);
        case kWarpBendPlus:
            return p + a * 0.95f * sn (p) * (1.0f / kTwoPif);
        case kWarpBendMinus:
            return p - a * 0.95f * sn (p) * (1.0f / kTwoPif);
        case kWarpAsymPlus:
            return p - a * 0.95f * (cs (p) - 1.0f) * (1.0f / kTwoPif);
        case kWarpAsymMinus:
            return p + a * 0.95f * (cs (p) - 1.0f) * (1.0f / kTwoPif);
        case kWarpAsymBoth:
            return p - (a - 0.5f) * 1.9f * (cs (p) - 1.0f) * (1.0f / kTwoPif);
        case kWarpFlip:
            return p < 0.5f ? p : lerp (p, 1.0f - p, a);
        case kWarpMirror:
            return (p < 0.5f ? p : 1.0f - p) * (2.0f - a);
        case kWarpSqueeze:
        {
            const float u = std::clamp ((p - 0.5f) * 2.0f / (1.0f - 0.7f * a), -1.0f, 1.0f); // the ends are flat, with a smooth (zero slope) arrival
            const float u2 = u * u;
            return 0.5f + 0.5f * u * (35.0f - u2 * (35.0f - u2 * (21.0f - 5.0f * u2))) * (1.0f / 16.0f); // three derivatives are zero at the ends
        }
        case kWarpPulse:
            return std::min (p / (classic ? std::max (1.0f - a, 1.0e-3f) : (1.0f - 0.7f * a)), 1.0f);
        case kWarpFmA: case kWarpFmB:
            return frac (p + m * a * 0.3f);
        case kWarpFmTzA: case kWarpFmTzB:
            return classic ? p : frac (p + m * a * 0.3f);
        case kWarpFmExpA: case kWarpFmExpB:
            return frac (p + std::copysign (std::expm1 (std::fabs (m) * 2.0f) * (1.0f / 6.389f), m) * a * 0.3f);
        case kWarpFmLinA: case kWarpFmLinB:
            return frac (p + m * a * 0.3f);
        case kWarpPdA: case kWarpPdB:
            return frac (p + m * a * 0.25f * (1.0f - p));
        case kWarpPdAClassic: case kWarpPdBClassic:
        {
            const float a2 = a * a;
            return frac (p + m * (5.275f * a2 * a2));
        }
        case kWarpPdSelf:
            return frac (p + a * 0.25f * sn (p));
        default:
            return p;
    }
}

/** Gain of an oscillator signal read as a warp modulator (the _OSC and _OSC2 entries) of the imported mode, relative to the unit oscMono the Sub gives: measured on a sine
    modulator of table amplitude 1, kAM_OSC reads 1 + 2.009 a m and kRM_OSC (1 - a) + 2.009 a m against 1.371 a m before the gain. */
inline constexpr float classicOscCrossGain = 1.465f;

/** Imported classic AM / RM cross-modulation depth and formula: slot 1 (s == 0) scales modulator by 2 * 0.989 and slot 2 (s == 1) by 3 * 0.989 (1.5x);
    Sub (crossSrc == 3) has unit oscMono vs sqrt(2) on WT oscillators and carries a measured source factor of 0.7267 (2/3 x 1.09: the level of kAM_SUB at amounts 50 and 100 on Sample and MultiSample within 0.1 dB). */
inline float classicAmRmSample (int warp, int slot, int crossSrc, float y, float a, float m) noexcept
{
    const float kSrc = crossSrc == 3 ? 0.7267f : 0.70710678f;
    const float kSlot = (slot == 0) ? 2.0f : 3.0f;
    const float mod = kSlot * 0.989f * kSrc * a * m;
    if (warp == kWarpAmA || warp == kWarpAmB)
        return y * (1.0f + mod);
    if (warp == kWarpRmA || warp == kWarpRmB)
        return y * ((1.0f - a) + mod);
    return y;
}

/** Sample domain stage (after the table read). `m` is the other oscillator for the ring / amplitude modulation entries. */
inline float warpSample (int type, float y, float a, float m, bool fast = false) noexcept
{
    auto th = [fast] (float v) noexcept { return fast ? fastmath::tanh (v) : std::tanh (v); };
    auto sn = [fast] (float cycles) noexcept { return fast ? fastmath::sinCycles (cycles) : std::sin (kTwoPif * cycles); };
    switch (type)
    {
        case kWarpQuantize:
        {
            const float levels = 2.0f + (1.0f - a) * (1.0f - a) * 62.0f;
            return std::round (y * levels) / levels;
        }
        case kWarpRmA: case kWarpRmB:
            return y * lerp (1.0f, m, a);
        case kWarpAmA: case kWarpAmB:
            return y * lerp (1.0f, 0.5f + 0.5f * m, a);
        case kWarpOddEven:
            return y;
        case kWarpDistTube:
        {
            const float g = 1.0f + 6.0f * a;
            return th (g * y + 0.2f * a) - th (0.2f * a);
        }
        case kWarpDistSoftClip:
            return th (y * (1.0f + 8.0f * a));
        case kWarpDistHardClip:
            return std::clamp (y * (1.0f + 8.0f * a), -1.0f, 1.0f);
        case kWarpDistDiode1:
        {
            const float v = y * (1.0f + 6.0f * a);
            return v > 0.0f ? th (v) : 0.4f * th (v);
        }
        case kWarpDistDiode2:
        {
            const float v = y * (1.0f + 6.0f * a);
            return v / (1.0f + std::fabs (v));
        }
        case kWarpDistLinearFold:
        {
            const float u = y * (1.0f + 6.0f * a) + 1.0f;
            const float v = u - 4.0f * ffloor (u * 0.25f);
            return v < 2.0f ? v - 1.0f : 3.0f - v;
        }
        case kWarpDistSineFold:
            { const float rad = y * (1.0f + 5.0f * a) * kPif * 0.5f; return fast ? fastmath::sinCycles (rad * (1.0f / kTwoPif)) : std::sin (rad); }
        case kWarpDistZeroSquare:
            return lerp (y, y >= 0.0f ? 1.0f : -1.0f, a);
        case kWarpDistAsym:
            return th ((y + 0.5f * a) * (1.0f + 3.0f * a)) - th (0.5f * a * (1.0f + 3.0f * a));
        case kWarpDistRectify:
            return lerp (y, std::fabs (y) * 2.0f - 0.6366f, a);
        case kWarpDistSineShaper:
            return lerp (y, sn (y), a);
        case kWarpDistTubeClassic:
            return classicTubeTransfer (y, a);
        case kWarpDistSineShaperClassic:
            return classicSineTransfer (y, a);
        case kWarpDistStomp:
        {
            const float v = y * (1.0f + 10.0f * a);
            return v / std::sqrt (1.0f + v * v);
        }
        case kWarpDistTape:
        {
            const float v = std::clamp (y * (1.0f + 3.0f * a), -1.5f, 1.5f);
            return v - v * v * v * (4.0f / 27.0f); // cubic soft clip, peak 1 at +-1.5
        }
        case kWarpDistSoftSat:
            return std::atan (y * (1.0f + 6.0f * a)) * (2.0f / kPif);
        case kWarpDistSoftSatClassic:
            return classicSoftSatTransfer (y, a);
        case kWarpDistSoftClipClassic:
            return classicSoftClipTransfer (y, a); // the source Soft Clip: one curve of the input scaled by 1 + 3 a^3
        case kWarpDistDiode2Classic:
            return classicDiode2Transfer (y, a);
        case kWarpDistDiode1Classic:
            return classicDiode1Transfer (y, a);
        default:
            return y;
    }
}

/** True for the warps that are memoryless functions of the table sample (Quantize and the Dist warps): they create content above the band of the table read, so they are the ones
    the sample-domain anti-aliasing (ADAA) and the band limit factor of warpBandLimitFactor () concern. Ring and amplitude modulation are not (they multiply by another oscillator). */
inline bool warpIsSampleDomain (int type) noexcept
{
    return type == kWarpQuantize || (type >= kWarpDistTube && type <= kWarpDistSoftSat)
        || type == kWarpDistTubeClassic || type == kWarpDistSineShaperClassic || type == kWarpDistSoftSatClassic || type == kWarpDistSoftClipClassic || type == kWarpDistDiode2Classic || type == kWarpDistDiode1Classic;
}

/** A point of the phase map where the warped phase (and so the output) has a jump (kind 1: a step and a slope jump) or only a slope jump (kind 2), at the master phase `phase`
    (0 .. 2^32 = one cycle). */
struct WarpEvent
{
    uint32_t phase;
    int kind;
};

/** The events of the phase map of slot 1 for the amount a (at most 2 into out; Pulse has both its slope jumps). Smooth maps (Formant, Bend family, Squeeze, Asym family, PD) and the modulation warps have none. */
inline int warpEvents (int type, float a, WarpEvent* out, bool classic = false) noexcept
{
    switch (type)
    {
        case kWarpSync: case kWarpSyncVar: case kWarpSyncClassic:
            out[0] = { 0u, 1 };
            return 1;
        case kWarpFlip:
            if (a <= 0.0f)
                return 0;
            out[0] = { 0u, 1 };
            out[1] = { 2147483648u, 2 };
            return 2;
        case kWarpMirror:
            out[0] = { 0u, 2 };
            out[1] = { 2147483648u, 2 };
            return 2;
        case kWarpPulse:
        {
            const double ca = std::clamp (static_cast<double> (a), 0.0, 1.0);
            if (ca <= 0.0)
                return 0;
            // Guard against a == 0 overflowing uint32_t (4294967296.0 is UB).
            const double w = classic ? std::max (1.0 - ca, 1.0e-3) : (1.0 - 0.7 * ca);
            const int kind = classic ? 1 : 2; // classic: the held value (the first sample of the unfiltered frame) is not the end of the band limited cycle, so the steps are real
            out[0] = { static_cast<uint32_t> (w * 4294967296.0), kind }; // the slope drops from 1 / w to 0 where the map clamps
            out[1] = { 0u, kind }; // and at the wrap it rises from 0 back to that slope; the plain pulse is continuous there (the table is periodic), so a slope jump only
            return 2;
        }
        default:
            return 0;
    }
}

/** The warps whose table read is band-limited to 2.0 at 4x: the sample-domain warps and the phase warps Flip, Mirror and Pulse (their mean alias level falls by 7.5 .. 11.8 dB, m-117;
    the two Sync warps keep 3.2: a high Sync loses up to 10.7 dB of harmonic level at the top notes). */
inline bool warpReadsAt2 (int type) noexcept
{
    return warpIsSampleDomain (type) || type == kWarpFlip || type == kWarpMirror || type == kWarpPulse;
}

/** The factor of the host rate that the wavetable is band-limited to before the warps of the oversampled path: 1.0 at 2x (the Nyquist of the 2x stream), at 4x 3.2
    (what lies between 2.0 and 3.2 folds inside the 4x stream to 0.8 .. 2.0, which the decimator removes) and 2.0 when a
    sample-domain warp follows the table read or one of the phase warps Flip, Mirror, Pulse is on (warpReadsAt2 ()): it would mix the folded harmonics into the audible band (measured: docs/dsp-knowledge/antialiasing.md, m-117, m-118;
    core/tests/test_alias_warp_band.cpp). aa::kBandLimit switched off gives 3.2 for those too (tests and measurements). */
inline double warpBandLimitFactor (int w0, int w1, bool lowWarp) noexcept
{
    if (lowWarp)
        return 1.0;
    if ((warpReadsAt2 (w0) || warpReadsAt2 (w1)) && (synthyboy::aa::off() & synthyboy::aa::kBandLimit) == 0)
        return 2.0;
    return 3.2;
}
} // namespace synth
} // namespace synthyboy

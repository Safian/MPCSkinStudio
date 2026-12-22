// SynthyBoy - engine: the dispatcher of the ADAA kernels of the sample-domain oscillator warps.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "warp.h"
#include "warp_adaa_clip.h"
#include "warp_adaa_misc.h"
#include "warp_adaa_tanh.h"

namespace synthyboy
{
namespace synth
{
namespace warpadaa
{
inline bool isClassicTransfer (int type) noexcept
{
    return type == kWarpDistTubeClassic || type == kWarpDistSineShaperClassic || type == kWarpDistSoftSatClassic || type == kWarpDistSoftClipClassic || type == kWarpDistDiode2Classic || type == kWarpDistDiode1Classic;
}

template <typename Transfer>
inline float stepClassic (State& input, float y, Transfer transfer) noexcept
{
    // Two-point Gauss-Legendre approximation of the average over the input segment.
    const float midpoint = 0.5f * (y + input.y);
    const float offset = (y - input.y) * 0.2886751346f;
    input.y = y;
    return 0.5f * (transfer (midpoint - offset) + transfer (midpoint + offset));
}

inline float stepClassicPair (int first, int second, State& input, float y, float a, float b, bool fast) noexcept
{
    // Apply the cascade at each quadrature point so it has one averaging delay.
    return stepClassic (input, y, [=] (float x)
    {
        return warpSample (second, warpSample (first, x, a, 0.0f, fast), b, 0.0f, fast);
    });
}

/** One sample of a sample-domain warp (warpIsSampleDomain) with the first-order ADAA of its kernel; a type that no kernel handles gets the plain law of warpSample (the modulation
    warps need the other oscillator and never come here). The state `s` belongs to one oscillator lane and one warp slot and is zeroed when the lane starts. */
inline float step (int type, State& s, float y, float a, bool fast) noexcept
{
    float out = y;
    switch (type)
    {
        case kWarpDistTubeClassic: case kWarpDistSineShaperClassic: case kWarpDistSoftSatClassic: case kWarpDistSoftClipClassic: case kWarpDistDiode2Classic: case kWarpDistDiode1Classic:
            return stepClassic (s, y, [=] (float x) { return warpSample (type, x, a, 0.0f, fast); });
        case kWarpQuantize:
            return stepQuantize (s, y, 2.0f + (1.0f - a) * (1.0f - a) * 62.0f);
        case kWarpDistHardClip: case kWarpDistRectify: case kWarpDistZeroSquare: case kWarpDistLinearFold: case kWarpDistTape:
            stepClip (type, s, y, a, fast, out);
            return out;
        case kWarpDistTube: case kWarpDistSoftClip: case kWarpDistDiode1: case kWarpDistAsym:
            stepTanh (type, s, y, a, fast, out);
            return out;
        case kWarpDistDiode2: case kWarpDistStomp: case kWarpDistSoftSat: case kWarpDistSineFold: case kWarpDistSineShaper:
            stepMisc (type, s, y, a, fast, out);
            return out;
        default:
            return warpSample (type, y, a, 0.0f, fast);
    }
}
} // namespace warpadaa
} // namespace synth
} // namespace synthyboy

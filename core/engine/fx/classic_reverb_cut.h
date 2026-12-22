// SynthyBoy - engine: the position law of the Low Cut of an imported reverb (normalized knob position to corner frequency in Hz).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace synthyboy
{
namespace synth
{

/** The Plate Low Cut: the parameter value (Hz of the pre low cut of ours) at the knob positions 0, 0.1 .. 1. The source corners measured on noise through the isolated Plate (one pole fit of the
    ratio against position 0) are 258 / 741 / 1532 / 2782 / 4668 / 7754 / 13009 / 23168 / 47427 / 141700 Hz at 0.1 .. 1.0; the values here are the ones at which ours measures the same corner
    with the same fit. Interpolate between those points in the log domain and clamp the corner at 12 kHz. */
inline float classicPlateLowCutHz (float x) noexcept
{
    static constexpr float kPlateCut[11] = { 20.0f, 247.0f, 697.0f, 1373.0f, 2309.0f, 3566.0f, 5273.0f, 7357.0f, 10367.0f, 12000.0f, 12000.0f };
    x = std::clamp (x, 0.0f, 1.0f) * 10.0f;
    const int i = std::min (static_cast<int> (x), 9);
    const float f = x - static_cast<float> (i);
    return kPlateCut[i] * std::pow (kPlateCut[i + 1] / kPlateCut[i], f);
}

/** The corner of the Low Cut (the pre low cut of ours) at the knob position x of an imported reverb. `reverbType` is the value of reverb.type (1 Plate, 3 Vintage, 4 Space, the others Hall):
    Plate: classicPlateLowCutHz; Hall 20 x 600^(x^2) is fitted on the source (round 21); Vintage and Space are the one pole corners measured on noise through the source at positions 0.05 .. 1
    (Vintage 80 Hz at 0.5, 763 Hz at 1; Space 82 Hz and 1019 Hz): 20 + B (exp (b x) - 1) with B = 5.76 and b = 4.87 (Vintage), B = 4.40 and b = 5.43 (Space), within 6 percent of the
    measured corners from 0.35 up. Capped at the 12 kHz of the parameter. */
inline float classicReverbLowCutHz (float reverbType, float x) noexcept
{
    x = std::clamp (x, 0.0f, 1.0f);
    float hz;
    if (reverbType > 0.5f && reverbType < 1.5f) hz = classicPlateLowCutHz (x);
    else if (reverbType > 2.5f && reverbType < 3.5f) hz = 20.0f + 5.76f * (std::exp (4.87f * x) - 1.0f);
    else if (reverbType > 3.5f && reverbType < 4.5f) hz = 20.0f + 4.40f * (std::exp (5.43f * x) - 1.0f);
    else hz = 20.0f * std::pow (600.0f, x * x);
    return std::min (12000.0f, hz);
}

/** The knob position x of a stored corner (the inverse of classicReverbLowCutHz). */
inline float classicReverbLowCutPosition (float reverbType, float hz) noexcept
{
    hz = std::max (hz, 20.0f);
    if (reverbType > 0.5f && reverbType < 1.5f)
    {
        float lo = 0.0f, hi = 1.0f;   // classicPlateLowCutHz rises with x up to 0.9 and is flat above: bisection on the rising part
        if (hz >= classicPlateLowCutHz (0.9f)) return 0.9f;
        for (int k = 0; k < 24; ++k)
        {
            const float mid = 0.5f * (lo + hi);
            if (classicPlateLowCutHz (mid) < hz) lo = mid; else hi = mid;
        }
        return 0.5f * (lo + hi);
    }
    if (reverbType > 2.5f && reverbType < 3.5f) return std::clamp (std::log (1.0f + (hz - 20.0f) / 5.76f) / 4.87f, 0.0f, 1.0f);
    if (reverbType > 3.5f && reverbType < 4.5f) return std::clamp (std::log (1.0f + (hz - 20.0f) / 4.40f) / 5.43f, 0.0f, 1.0f);
    return std::sqrt (std::clamp (std::log (hz / 20.0f) / std::log (600.0f), 0.0f, 1.0f));
}

} // namespace synth
} // namespace synthyboy

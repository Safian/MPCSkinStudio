// SynthyBoy - the measured classic unison law: gain per voice count, centre and outer gains on the blend axis, own and other channel gains of the spread.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>

namespace synthyboy::synth::classicunison
{
inline constexpr float kG[17] = { 1.0f, 1.0f, 0.3200f, 0.4384f, 0.4260f, 0.4139f, 0.4021f, 0.3907f, 0.3796f, 0.3689f, 0.3584f, 0.3482f, 0.3384f, 0.3288f, 0.3194f, 0.3104f, 0.3016f };
inline constexpr float kCentre[11] = { 1.0000f, 0.9945f, 0.9778f, 0.9501f, 0.9112f, 0.8613f, 0.8003f, 0.7281f, 0.6449f, 0.5506f, 0.4451f };
inline constexpr float kOuter[11] = { 0.0445f, 0.0573f, 0.0948f, 0.1543f, 0.2314f, 0.3200f, 0.4119f, 0.4975f, 0.5653f, 0.6018f, 0.5921f };
inline constexpr float kSpreadAt[7] = { 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f };
inline constexpr float kOwn[7] = { 1.0000f, 1.1286f, 1.3315f, 1.6955f, 2.0925f, 2.3461f, 2.5217f };
inline constexpr float kOther[7] = { 1.0000f, 0.8766f, 0.7010f, 0.4346f, 0.2011f, 0.0764f, 0.0000f };
inline constexpr float kBlendAt[11] = { 0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f };

inline float interp (const float* tab, const float* xs, int n, float x) noexcept
{
    int i = 0;
    while (i + 2 < n && x > xs[i + 1])
        ++i;
    const float f = std::clamp ((x - xs[i]) / (xs[i + 1] - xs[i]), 0.0f, 1.0f);
    return tab[i] + (tab[i + 1] - tab[i]) * f;
}

/** The sum of the squared channel gains of all voices of the law at U voices (the power of independent voices): the centre voice (odd U) or the inner pair, then the outer pairs. */
/** The oscillator pan of the imported mode: the gain of the channel the pan moves toward and of the one it moves away from, at the pan magnitudes 0, 0.1 .. 1 (centre 1 / 1; the
    channel it moves toward reaches 1.6557 at the end, the other falls to 0 near the sine of the constant power law). */
inline constexpr float kPanAway[11] = { 1.0000f, 0.9155f, 0.8275f, 0.7362f, 0.6413f, 0.5430f, 0.4413f, 0.3362f, 0.2275f, 0.1155f, 0.0000f };
inline constexpr float kPanToward[11] = { 1.0000f, 1.0811f, 1.1587f, 1.2329f, 1.3036f, 1.3709f, 1.4347f, 1.4951f, 1.5521f, 1.6056f, 1.6557f };

/** Gain of the left channel for a pan of -1 (left) .. 1 (right); the right channel takes panRight (-pan). */
inline float panLeft (float pan) noexcept
{
    const float p = std::clamp (pan, -1.0f, 1.0f);
    const float x = std::fabs (p) * 10.0f;
    const float* tab = p >= 0.0f ? kPanAway : kPanToward;
    const int i = std::min (static_cast<int> (x), 9);
    return tab[i] + (tab[i + 1] - tab[i]) * (x - static_cast<float> (i));
}
inline float panRight (float pan) noexcept { return panLeft (-pan); }

inline float voicePower (int U, float blend, float spread) noexcept
{
    if (U <= 1)
        return 1.0f;
    U = std::min (U, 16);
    const float own = interp (kOwn, kSpreadAt, 7, std::clamp (spread, 0.0f, 1.0f)), other = interp (kOther, kSpreadAt, 7, std::clamp (spread, 0.0f, 1.0f));
    const float total = own + other, sa = own / total, sb = other / total;
    const bool odd = (U & 1) != 0;
    const float g = kG[U];
    const float ac = g * (U == 2 ? 1.0f : interp (kCentre, kBlendAt, 11, std::clamp (blend, 0.0f, 1.0f))) * (odd ? 1.0f : total);
    const float ad = g * interp (kOuter, kBlendAt, 11, std::clamp (blend, 0.0f, 1.0f)) * total;
    const int pairs = (U + 1) / 2;
    float p = 0.0f;
    for (int i = 0; i < pairs; ++i)
    {
        const float amp = i == 0 ? ac : ad;
        p += (odd && i == 0) ? amp * amp * 2.0f * (sa + sb) * (sa + sb) : 2.0f * amp * amp * (sa * sa + sb * sb);
    }
    return p;
}

/** The gain that makes an oscillator that plays `capped` voices as loud as one with `wanted` voices (the tier cap): the square root of the power ratio of the law. */
inline float capGain (int wanted, int capped, float blend, float spread) noexcept
{
    if (wanted <= capped || capped < 1)
        return 1.0f;
    return std::sqrt (voicePower (wanted, blend, spread) / std::max (voicePower (capped, blend, spread), 1.0e-12f));
}
} // namespace synthyboy::synth::classicunison

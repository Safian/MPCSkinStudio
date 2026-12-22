// SynthyBoy - oscillator transfer curves used for imported wavetable patches.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace synthyboy::synth
{
inline float classicTubeTransfer (float x, float amount) noexcept
{
    const float drive = 0.989f * amount;
    return x / (1.0f - drive * (1.0f - std::fabs (x)));
}

inline float classicSoftSatTransfer (float x, float amount) noexcept
{
    if (!std::isfinite (x) || !std::isfinite (amount))
        return 0.0f;

    const float gain = 1.0f + 16.0f * amount * amount;
    const float v = std::fabs (x) * gain;
    float out = v;
    if (v >= 1.5f)
        out = 1.0f;
    else if (v > 0.5f)
    {
        const float u = v - 0.5f;
        out = 0.5f + u - 0.5f * u * u;
    }
    return x < 0.0f ? -out : out;
}

/** The Soft Clip warp of the source: one static curve F of the scaled input u = x (1 + 3 amount^3) (measured at nine amounts, the curves agree within 0.008), odd, tabulated at steps of 0.02
    up to u = 3.82 and flat beyond; it passes 0.834 at u = 1 and keeps rising slowly (1.003 at 1.5, 1.22 at 3), so it exceeds 1. */
inline float classicSoftClipTransfer (float x, float amount) noexcept
{
    if (!std::isfinite (x) || !std::isfinite (amount))
        return 0.0f;

    static constexpr int kCount = 192;
    static constexpr float kStep = 0.02f;
    static constexpr uint16_t table[kCount] = {
#include "warp_softclip_transfer.inc"
    };
    const float u = std::min (std::fabs (x) * (1.0f + 3.0f * amount * amount * amount), (kCount - 1) * kStep);
    const float pos = u * (1.0f / kStep);
    const int i = std::min (static_cast<int> (pos), kCount - 2);
    const float lo = static_cast<float> (table[i]), hi = static_cast<float> (table[i + 1]);
    const float out = (lo + (hi - lo) * (pos - static_cast<float> (i))) * (1.0f / 32767.0f);
    return x < 0.0f ? -out : out;
}

/** The Diode 2 warp of the source: one static curve F of the scaled input u = x (1 + 19 amount) (the input gain is linear in the amount, measured at six amounts), tabulated at
    steps of 0.02 over +-2.6 and flat beyond (the output is the constant 0.5700 above and -0.6760 below; between 1.4 and 2.3 the curve falls from its peak 0.916 and jumps to the plateau). */
inline float classicDiode2Transfer (float x, float amount) noexcept
{
    if (!std::isfinite (x) || !std::isfinite (amount))
        return 0.0f;

    static constexpr int kCount = 261;
    static constexpr float kStep = 0.02f, kLimit = 2.6f;
    static constexpr float table[kCount] = {
#include "warp_diode2_transfer.inc"
    };
    const float u = std::clamp (x * (1.0f + 19.0f * std::clamp (amount, 0.0f, 1.0f)), -kLimit, kLimit);
    const float pos = (u + kLimit) * (1.0f / kStep);
    const int i = std::min (static_cast<int> (pos), kCount - 2);
    return table[i] + (table[i + 1] - table[i]) * (pos - static_cast<float> (i));
}

/** The Diode 1 warp of the source: an odd curve of the input magnitude and the amount, measured on 33 amounts (steps of 1/32) at input magnitudes (j / 128)^2, interpolated bilinearly
    (the small-signal gain is 1 + 152 amount up to the amount 0.125, 20 .. 97 above it; the output saturates near 0.90 .. 0.98 of full scale). */
inline float classicDiode1Transfer (float x, float amount) noexcept
{
    if (!std::isfinite (x) || !std::isfinite (amount))
        return 0.0f;

    static constexpr int kRows = 33, kCols = 129;
    static constexpr int16_t table[kRows][kCols] = {
#include "warp_diode1_transfer.inc"
    };
    const float input = std::sqrt (std::min (std::fabs (x), 1.0f)) * (kCols - 1);
    const float setting = std::clamp (amount, 0.0f, 1.0f) * (kRows - 1);
    const int col = std::min (static_cast<int> (input), kCols - 2);
    const int row = std::min (static_cast<int> (setting), kRows - 2);
    const float partial = input - static_cast<float> (col);
    const auto at = [col, partial] (int r) noexcept
    {
        return table[r][col] + (table[r][col + 1] - table[r][col]) * partial;
    };
    const float low = at (row), high = at (row + 1);
    return (x < 0.0f ? -1.0f : 1.0f) * (low + (high - low) * (setting - static_cast<float> (row))) * (1.0f / 16384.0f);
}

inline float classicSineTransfer (float x, float amount) noexcept
{
    if (!std::isfinite (x) || !std::isfinite (amount))
        return 0.0f;

    // The transfer is odd. Bilinear interpolation covers the full input and amount ranges.
    static constexpr int kInputSteps = 256, kAmountSteps = 256;
    static constexpr int16_t table[kAmountSteps + 1][kInputSteps + 1] = {
#include "warp_sine_transfer.inc"
    };
    const float input = std::min (std::fabs (x), 1.0f) * kInputSteps;
    const float setting = std::clamp (amount, 0.0f, 1.0f) * kAmountSteps;
    const int col = std::min (static_cast<int> (input), kInputSteps - 1);
    const int row = std::min (static_cast<int> (setting), kAmountSteps - 1);
    const float partial = input - col;
    const auto at = [col, partial] (int r) noexcept
    {
        return table[r][col] + (table[r][col + 1] - table[r][col]) * partial;
    };
    const float low = at (row), high = at (row + 1);
    return (x < 0.0f ? -1.0f : 1.0f) * (low + (high - low) * (setting - row)) * (1.0f / 32767.0f);
}
} // namespace synthyboy::synth

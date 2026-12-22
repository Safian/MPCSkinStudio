// SynthyBoy - engine: measured transfer laws of the imported distortion modes Overdrive, Soft Saturation and Stomp Box.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Overdrive and Stomp Box, fitted to the harmonics of a clean sine at 17 constant levels: a peak limiter followed by a soft saturator,
//   e = peak follower of |x| (instant attack, release kClassicLimiterReleaseDb dB per second), g = min (1, T / e), z = S g x, y = z / (1 + (|z| / L)^N)^(1 / N).
// One row per source Drive node (0, 25, 50, 75, 100 percent); between nodes interpolate S and T in dB, L and N linearly. Soft Saturation uses its measured quadratic knee.
#pragma once

#include "dsp/util.h"

#include <algorithm>
#include <cmath>

namespace synthyboy
{
namespace synth
{
inline constexpr int kClassicCurveCount = 5;           // curve 0 is "none"; 1 Overdrive, 2 Soft Saturation, 3 Stomp Box, 4 Hard Clip
inline constexpr int kClassicCurveNodes = 5;
inline constexpr float kClassicLimiterReleaseDb = 26.0f;
inline constexpr int kClassicSoftSaturation = 2;
inline constexpr int kDownsampleType = 5;
// Table curves adjust drive and wet gain without replacing the underlying type.
inline constexpr bool classicDistortionHasTransport (int type, int curve) noexcept
{
    return curve == kClassicSoftSaturation || (type == kDownsampleType && (curve == 0 || curve >= kClassicCurveCount));
}
// The curves were measured at the rack input. Compensate for the 2.98 dB pre-rack trim before applying a curve,
// then undo that gain at the module output.
inline constexpr float kClassicCurveRackDb = 2.98f;
inline const float kClassicCurveRackGain = std::pow (10.0f, kClassicCurveRackDb / 20.0f);

struct ClassicCurveNode { float S, L, N, T; };
struct ClassicCurveLaw { float S = 1.0f, L = 1.0f, N = 2.0f, invN = 0.5f, T = 1.0e6f; };

// the unlimited end of a row: T beyond any level the rack carries
inline constexpr ClassicCurveNode kClassicCurves[kClassicCurveCount][kClassicCurveNodes] = {
    { { 1.0f, 1.0f, 2.0f, 1.0e6f }, { 1.0f, 1.0f, 2.0f, 1.0e6f }, { 1.0f, 1.0f, 2.0f, 1.0e6f }, { 1.0f, 1.0f, 2.0f, 1.0e6f }, { 1.0f, 1.0f, 2.0f, 1.0e6f } },
    // Overdrive
    { { 0.3686f, 100.0f, 2.0f, 1.0e6f }, { 1.1324f, 1.5302f, 36.98f, 8.0f }, { 3.4804f, 1.5407f, 26.43f, 0.6548f }, { 10.7098f, 1.5450f, 24.66f, 0.2597f }, { 31.7946f, 1.5456f, 17.75f, 0.1097f } },
    {}, // Soft Saturation uses the closed-form law below.
    // Stomp Box (a hard clipper at 0.96, no limiter)
    { { 0.5001f, 0.96f, 25.0f, 1.0e6f }, { 1.3789f, 0.96f, 25.0f, 1.0e6f }, { 2.2707f, 0.96f, 25.0f, 1.0e6f }, { 2.9775f, 0.96f, 25.0f, 1.0e6f }, { 4.0390f, 0.96f, 25.0f, 1.0e6f } },
    // Hard Clip (clamp (S x, -L, L), L 1.1815, no limiter; N >= kClassicHardN marks the exact clamp; S is linear below the ceiling at Drive 0 to 50: the clipper only acts from about 60 percent)
    { { 0.5048f, 1.1815f, 1000.0f, 1.0e6f }, { 0.5363f, 1.1815f, 1000.0f, 1.0e6f }, { 0.7572f, 1.1815f, 1000.0f, 1.0e6f }, { 1.3564f, 1.1815f, 1000.0f, 1.0e6f }, { 2.5237f, 1.1815f, 1000.0f, 1.0e6f } },
};
inline constexpr float kClassicHardN = 100.0f;

inline float classicSoftGain (float drive) noexcept { return 0.5f + 8.0f * drive * drive; }

inline float classicSoftSaturate (float z) noexcept
{
    // Unity slope up to half the plateau, quadratic knee to zero slope at 1.5 times the plateau.
    constexpr float plateau = 1.1705611f;
    const float a = std::fabs (z);
    if (a <= 0.5f * plateau) return z;
    const float gap = std::max (0.0f, 1.5f * plateau - a);
    return std::copysign (plateau - gap * gap / (2.0f * plateau), z);
}

/** The imported Soft Saturation interpolator and decimator share a four-phase impulse.
    Identified from small and clipped broadband captures; each phase has eight explicit
    taps and a tail realised by three stable poles. The decimator uses the transposed
    filter, sampled at the second oversampled point of each host frame. */
class ClassicSoftSaturation4x
{
public:
    static constexpr int kLatency = 7;

    float process (float x, float gain) noexcept
    {
        float up[4] {};
        // history[pos] still holds x[n-8], the input to the common tails.
        for (int j = 0; j < 3; ++j)
        {
            upPole[j] = flushDenormal (history[pos] + pole[j] * upPole[j]);
            for (int c = 0; c < 4; ++c) up[c] += tail[j][c] * upPole[j];
        }
        history[pos] = x;
        for (int j = 1; j < 8; ++j)
        {
            const float delayed = history[(pos - j + 8) & 7];
            for (int c = 0; c < 4; ++c) up[c] += tap[j][c] * delayed;
        }
        pos = (pos + 1) & 7;
        for (float& sample : up) sample = classicSoftSaturate (gain * sample);

        // At decimation phase 1 the last two phases come from the preceding host frame.
        const float input[4] = { up[1], up[0], previous[1], previous[0] };
        previous[0] = up[2];
        previous[1] = up[3];
        const float out = down[0];
        for (int j = 1; j < 8; ++j)
            down[j - 1] = down[j] + dot (tap[j], input);
        float sum = 0.0f;
        for (int j = 0; j < 3; ++j)
        {
            downPole[j] = flushDenormal (dot (tail[j], input) + pole[j] * downPole[j]);
            sum += downPole[j];
        }
        down[7] = sum;
        return out * 0.2500421641f;
    }

private:
    static float dot (const float* a, const float* b) noexcept
    {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    }
    static constexpr float tap[8][4] = {
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 0.000210783182f, 0.00168766585f, 0.00760365724f },
        { 0.0249519357f, 0.065342315f, 0.143071903f, 0.268992179f },
        { 0.440658134f, 0.63314336f, 0.797174368f, 0.870105231f },
        { 0.800065096f, 0.574360243f, 0.237235235f, -0.116119476f },
        { -0.372818871f, -0.450429384f, -0.336491324f, -0.0977840733f },
        { 0.148971311f, 0.292131236f, 0.277541848f, 0.131355952f },
        { -0.0586822078f, -0.192561974f, -0.20987454f, -0.116935584f },
    };
    static constexpr float pole[3] = { -0.733299431f, -0.374759804f, -0.158944553f };
    static constexpr float tail[3][4] = {
        { 0.00293081811f, 0.121555803f, 0.156586415f, 0.100811245f },
        { 0.0207260542f, 0.0105967756f, -0.000969293186f, -0.00755972022f },
        { -9.53417622e-05f, -0.00023604281f, -0.000172196059f, -5.82600706e-05f },
    };
    float history[8] {}, upPole[3] {}, down[8] {}, downPole[3] {}, previous[2] {};
    int pos = 0;
};

/** The law of the curve (1 .. kClassicCurveCount - 1) at the drive fraction u (0 .. 1). */
inline ClassicCurveLaw classicCurveLaw (int curve, float u) noexcept
{
    u = std::clamp (u, 0.0f, 1.0f);
    if (curve == kClassicSoftSaturation)
        return { classicSoftGain (u) };
    const ClassicCurveNode* row = kClassicCurves[std::clamp (curve, 0, kClassicCurveCount - 1)];
    const float pos = u * static_cast<float> (kClassicCurveNodes - 1);
    const int i = std::min (static_cast<int> (pos), kClassicCurveNodes - 2);
    const float t = pos - static_cast<float> (i);
    const ClassicCurveNode& a = row[i];
    const ClassicCurveNode& b = row[i + 1];
    ClassicCurveLaw w;
    w.S = a.S * std::pow (b.S / a.S, t);
    w.T = a.T * std::pow (b.T / a.T, t);
    w.L = a.L + (b.L - a.L) * t;
    w.N = a.N + (b.N - a.N) * t;
    w.invN = 1.0f / w.N;
    return w;
}
} // namespace synth
} // namespace synthyboy

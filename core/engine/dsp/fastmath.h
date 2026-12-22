// SynthyBoy - engine: cheaper forms of the library functions that run per sample, used only at tier low (the MPC's Cortex-A17 has no fast libm). Each states its error.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace synthyboy
{
namespace synth
{
namespace fastmath
{
/** tanh: [7/6] Pade approximant, absolute error below 1e-4 on the whole line (it is clamped to +-1 beyond |x| = 4.972, where it reaches 1). The clamp is one integer compare on the
    magnitude bits (0x409f1aa0 is 4.972f, 0x7f800000 infinity: |x| from 4.972 up to and including infinity, a NaN is above and falls through), the same result as the two float
    compares `x >= 4.972f` / `x <= -4.972f` for all 2^32 bit patterns (test_filter_savings.cpp, exhaustive). */
inline float tanh (float x) noexcept
{
    uint32_t bits;
    std::memcpy (&bits, &x, sizeof bits);
    if ((bits & 0x7fffffffu) - 0x409f1aa0u <= 0x7f800000u - 0x409f1aa0u)
        return (bits >> 31) != 0u ? -1.0f : 1.0f;
    const float x2 = x * x;
    return x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2))) / (135135.0f + x2 * (62370.0f + x2 * (3150.0f + 28.0f * x2)));
}

/** 2^x: the integer part by the exponent bits, 2^f on [-0.5, 0.5] by a degree 6 polynomial; relative error below 3e-9 (under the float rounding) for |x| < 120, 0 / huge outside. */
inline float exp2 (float x) noexcept
{
    if (x < -120.0f)
        return 0.0f;
    if (! (x <= 120.0f))
    {
        if (std::isnan (x))
            return x;
        x = 120.0f;
    }
    const float r = x + std::copysign (0.5f, x);
    const int n = static_cast<int> (r); // round to nearest (ties away from zero)
    const float f = x - static_cast<float> (n);
    const float p = 1.0f + f * (0.693147207f + f * (0.240226512f + f * (0.0555032721f + f * (0.0096180256f + f * (0.00134004322f + f * 0.00015469732f)))));
    uint32_t u = static_cast<uint32_t> (n + 127) << 23;
    float v;
    std::memcpy (&v, &u, sizeof v);
    return p * v;
}
/** log2 (x) for x > 0 (normal numbers): the exponent from the bits, log2 of the mantissa in [1, 2) by a degree 8 polynomial; absolute error below 6e-8. */
inline float log2 (float x) noexcept
{
    uint32_t u;
    std::memcpy (&u, &x, sizeof u);
    // Single unsigned range check: non-positive, subnormal, Inf and NaN fall back to std::log2 instead of returning garbage.
    if ((u - 0x00800000u) >= 0x7f000000u)
        return std::log2 (x);
    const int e = static_cast<int> (u >> 23) - 127;
    u = (u & 0x007fffffu) | 0x3f800000u;
    float m;
    std::memcpy (&m, &u, sizeof m);
    const float t = m - 1.0f;
    const float p = 4.8863582e-08f + t * (1.44268678f + t * (-0.721114614f + t * (0.478323545f + t * (-0.345996012f + t * (0.239231663f + t * (-0.134534254f + t * (0.0502775074f + t * -0.00887469665f)))))));
    return static_cast<float> (e) + p;
}
/** x^y for x > 0: exp2 (y log2 x); relative error about 1e-6 for moderate exponents. */
inline float pow (float x, float y) noexcept { return exp2 (y * log2 (x)); }
/** e^x, relative error below 1e-6. */
inline float exp (float x) noexcept { return exp2 (x * 1.44269504f); }
/** 10^x, relative error below 1e-6. */
inline float pow10 (float x) noexcept { return exp2 (x * 3.32192809f); }

/** The sine table of one cycle, 1024 steps (+1 to close it). */
struct SineTable
{
    float v[1025];
    SineTable()
    {
        for (int i = 0; i <= 1024; ++i)
            v[i] = static_cast<float> (std::sin (6.283185307179586 * i / 1024.0));
    }
};
inline const SineTable kSine;
/** sin (2 pi c) for a phase c in cycles (any value): table with linear interpolation, absolute error below 5e-6. */
inline float sinCycles (float c) noexcept
{
    // At |c| >= 2^23, IEEE binary32 has no fractional bits left (all 24
    // significand bits are consumed by the integer part), so c is an
    // exact integer number of cycles and sin(2 pi * int) == 0.
    // Single integer magnitude compare avoids VFP flag stalls on ARMv7 (0x4b000000 == 8388608.0f).
    uint32_t bits;
    std::memcpy (&bits, &c, sizeof bits);
    const uint32_t mag = bits & 0x7fffffffu;
    if (mag >= 0x4b000000u)
        return mag > 0x7f800000u ? c : 0.0f;
    float w = c - static_cast<float> (static_cast<int> (c)); // (-1, 1)
    if (w < 0.0f)
        w += 1.0f;
    const float pos = w * 1024.0f;
    int i = static_cast<int> (pos);
    if (i > 1023)
        i = 1023;
    const float fr = pos - static_cast<float> (i);
    return kSine.v[i] + (kSine.v[i + 1] - kSine.v[i]) * fr;
}
} // namespace fastmath
} // namespace synth
} // namespace synthyboy

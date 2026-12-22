// SynthyBoy - engine: first-order ADAA kernels of the sample-domain oscillator warps, the clip family and Quantize.
// The kernel returns the average of the warp law over the straight line between the previous and the current input sample, (F (b) - F (a)) / (b - a), with F the antiderivative
// of the law in closed form, so the stair steps and the corners of the law do not alias. Pure functions of (state, input, amount): no allocation, no libm beyond floor and fabs, one divide.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

#include "../dsp/util.h"
#include "warp.h"

namespace synthyboy
{
namespace synth
{
namespace warpadaa
{
/** Below this distance of two arguments of the closed form the output is the law at their midpoint. */
constexpr float kEps = 1.0f / 1024.0f;

/** y = the last input of the warp, a = the amount (or the Quantize levels) that b and c were computed for, b = F (or its bounded part) at the last input, c = the constant a tanh law
    subtracts (warp_adaa_tanh.h; unused by the others). */
struct State
{
    float y = 0.0f, a = -1.0f, b = 0.0f, c = 0.0f;
};

namespace detail
{
/** The gain applied to the input before the law (1 for the laws that work in y itself). */
inline float clipGain (int type, float a) noexcept
{
    switch (type)
    {
        case kWarpDistHardClip: return 1.0f + 8.0f * a;
        case kWarpDistLinearFold: return 1.0f + 6.0f * a;
        case kWarpDistTape: return 1.0f + 3.0f * a;
        default: return 1.0f;
    }
}

/** The piecewise linear part of F at t (the argument of the closed form): only Hard Clip splits. */
inline float clipLin (int type, float t) noexcept
{
    return type == kWarpDistHardClip ? std::fabs (t) : 0.0f;
}

/** The bounded part of F at t: for Hard Clip F - |t|, otherwise the whole antiderivative. */
inline float clipBnd (int type, float t, float a) noexcept
{
    const float s = std::fabs (t);
    switch (type)
    {
        case kWarpDistHardClip: return s < 1.0f ? -0.5f + 0.5f * (1.0f - s) * (1.0f - s) : -0.5f;
        case kWarpDistRectify: return (1.0f - a) * 0.5f * t * t + a * (t * s - 0.6366f * t);
        case kWarpDistZeroSquare: return (1.0f - a) * 0.5f * t * t + a * s;
        case kWarpDistLinearFold:
        {
            const float u = (t + 1.0f) * 0.25f;
            const float w = u - ffloor (u);
            return w < 0.5f ? 4.0f * w * (2.0f * w - 1.0f) : -4.0f * (2.0f * w - 1.0f) * (w - 1.0f);
        }
        case kWarpDistTape: return s <= 1.5f ? t * t * (0.5f - t * t * (1.0f / 27.0f)) : 0.9375f + (s - 1.5f);
        default: return 0.0f;
    }
}

/** The warp law at t (the midpoint branch): the same functions as warpSample. */
inline float clipLaw (int type, float t, float a) noexcept
{
    switch (type)
    {
        case kWarpDistHardClip: return std::clamp (t, -1.0f, 1.0f);
        case kWarpDistRectify: return lerp (t, std::fabs (t) * 2.0f - 0.6366f, a);
        case kWarpDistZeroSquare: return lerp (t, t >= 0.0f ? 1.0f : -1.0f, a);
        case kWarpDistLinearFold:
        {
            const float u = t + 1.0f;
            const float v = u - 4.0f * ffloor (u * 0.25f);
            return v < 2.0f ? v - 1.0f : 3.0f - v;
        }
        case kWarpDistTape:
        {
            const float c = std::clamp (t, -1.5f, 1.5f);
            return c - c * c * c * (4.0f / 27.0f);
        }
        default: return t;
    }
}
} // namespace detail

/** One sample of Hard Clip, Rectify, Zero-Square, Linear Fold and Tape. Returns false (and leaves everything alone) for any other type. */
inline bool stepClip (int type, State& s, float y, float a, bool fast, float& out) noexcept
{
    (void) fast;
    switch (type)
    {
        case kWarpDistHardClip: case kWarpDistRectify: case kWarpDistZeroSquare: case kWarpDistLinearFold: case kWarpDistTape: break;
        default: return false;
    }
    const float gain = detail::clipGain (type, a);
    const float t = y * gain;
    if (!(std::fabs (t) < 1.0e6f)) // not finite or enormous: reset the pair and give the law of the clamped value
    {
        s.y = 0.0f;
        s.a = a;
        s.b = detail::clipBnd (type, 0.0f, a);
        out = detail::clipLaw (type, t != t ? 0.0f : (t > 0.0f ? 1.0e6f : -1.0e6f), a);
        return true;
    }
    const float tp = s.y * gain;
    if (a != s.a) // the amount changed: the stored value belongs to the old amount
    {
        s.b = detail::clipBnd (type, tp, a);
        s.a = a;
    }
    const float bt = detail::clipBnd (type, t, a);
    const float dt = t - tp;
    if (std::fabs (dt) < kEps)
        out = detail::clipLaw (type, 0.5f * (t + tp), a);
    else
        out = ((detail::clipLin (type, t) - detail::clipLin (type, tp)) + (bt - s.b)) / dt;
    s.y = y;
    s.b = bt;
    return true;
}

/** One sample of Quantize: levels = 2 + (1 - a)^2 * 62 (warp.h). */
inline float stepQuantize (State& s, float y, float levels) noexcept
{
    if (!(std::fabs (y) < 1.0e6f) || !(levels > 0.0f))
    {
        s.y = 0.0f;
        s.a = levels;
        s.b = 0.0f;
        return 0.0f;
    }
    const float u0 = levels * s.y;
    const float u1 = levels * y;
    // Exact shifted staircase average: shifting by k0 eliminates catastrophic cancellation for all |dy| and
    // handles any number of crossed steps |k1 - k0| >= 1 (fixes multi-step error at high levels e.g. 32768).
    float out;
    if (std::fabs (u0) >= 8388608.0f || std::fabs (u1) >= 8388608.0f)
    {
        out = 0.5f * (s.y + y);
    }
    else
    {
        const float k0 = ffloor (u0 + 0.5f);
        const float k1 = ffloor (u1 + 0.5f);
        const float invL = 1.0f / levels;
        if (k0 == k1)
        {
            out = k0 * invL;
        }
        else
        {
            const float du = u1 - u0;
            const float dk = k1 - k0;
            out = (du != 0.0f) ? (k0 + (dk * (u1 - k0) - 0.5f * dk * dk) / du) * invL : (k0 * invL);
        }
    }
    s.y = y;
    s.a = levels;
    return out;
}
} // namespace warpadaa
} // namespace synth
} // namespace synthyboy

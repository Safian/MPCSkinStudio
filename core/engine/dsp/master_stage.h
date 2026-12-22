// SynthyBoy - engine: the last stage of the engine's block, per sample: master volume (smoothed), the stereo routing, the Direct sum and the safety limit (CPU review PROFILE H1, VOICE-MOD V6 remnants).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// stageReference is the loop as it was in SynthEngine::process (kept as the reference of core/tests/test_master_stage.cpp). stage gives the same samples to the last bit:
//  - the volume smoother runs sample by sample only while it ramps (20 ms after a change); once it has settled, next () returns the target and changes nothing, so the target is used as it is;
//  - the stereo routing, a test of a value that does not change inside the block, is decided once and not per sample (the same arithmetic where it is on, none where it is off);
//  - on NEON, four samples at a time: the Direct gain lerp (simd::lerp4 of the same ramp), the routing, the sum and the gain as separate multiplies and adds, and the safety limit as an integer test: the
//    group is only taken by the vector form when no lane is above 1.8 in magnitude (the identity there, a NaN lane becoming +0); any other group runs through the scalar limit.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include "simd.h"
#include "util.h"

namespace synthyboy
{
namespace synth
{
namespace master
{
/** The output safety stage: the identity up to +-1.8 (a loud patch with a boosting warp or filter passes unchanged, like the headroom of the former modern wavetable synth engine), above it a smooth knee that
    approaches +-2 (any patch stays bounded). A knee that starts at 1 distorts a signal with peaks of 1.5 and aliases the distortion (a high-pass warp measured -58 dB). */
inline float outputLimit (float y) noexcept
{
    // Bit-pattern fast path (0x3fe66666 == 1.8f): avoids two VFP flag transfers per sample on ARMv7, bit-identical for all 2^32 floats.
    uint32_t u;
    std::memcpy (&u, &y, sizeof u);
    const uint32_t mag = u & 0x7fffffffu;
    if (mag <= 0x3fe66666u)
        return y;
    if (mag > 0x7f800000u)
        return 0.0f;
    const float a = std::fabs (y);
    return std::copysign (1.8f + 0.2f * std::tanh ((a - 1.8f) * 5.0f), y);
}

struct Params
{
    float routeCos = 1.0f, routeSin = 0.0f;   // the stereo routing (master.stereo_routing)
    float directPrev = 1.0f, directNow = 1.0f; // the Direct gain at the start and the end of the control period
    int controlPos = 0;                        // the position of the first sample in the control period
    bool* clipped = nullptr;                   // set to true if any sample exceeds +-1.8 magnitude
};

/** The loop of SynthEngine::process before this file existed: n samples of left / right (the main sum), directL / directR (the Direct sum). */
inline void stageReference (float* left, float* right, const float* directL, const float* directR, int n, const Params& p, LinearSmoother& gain, bool* clipped = nullptr) noexcept
{
    bool* const clip = clipped != nullptr ? clipped : p.clipped;
    for (int i = 0; i < n; ++i)
    {
        const float g = gain.next();
        if (p.routeSin != 0.0f)
        {
            const float l0 = left[i], r0 = right[i];
            left[i] = l0 * p.routeCos + r0 * p.routeSin;
            right[i] = r0 * p.routeCos + l0 * p.routeSin;
        }
        const float dg = lerp (p.directPrev, p.directNow, static_cast<float> (p.controlPos + i + 1) * (1.0f / static_cast<float> (kControlPeriod)));
        const float yl = (left[i] + directL[i] * dg) * g;
        const float yr = (right[i] + directR[i] * dg) * g;
        if (clip != nullptr && (std::fabs (yl) > 1.8f || std::fabs (yr) > 1.8f))
            *clip = true;
        left[i] = outputLimit (yl);
        right[i] = outputLimit (yr);
    }
}

namespace detail
{
template <bool Route>
inline void sampleOne (float* left, float* right, const float* directL, const float* directR, int i, float g, const Params& p, bool* clip) noexcept
{
    if (Route)
    {
        const float l0 = left[i], r0 = right[i];
        left[i] = l0 * p.routeCos + r0 * p.routeSin;
        right[i] = r0 * p.routeCos + l0 * p.routeSin;
    }
    const float dg = lerp (p.directPrev, p.directNow, static_cast<float> (p.controlPos + i + 1) * (1.0f / static_cast<float> (kControlPeriod)));
    const float yl = (left[i] + directL[i] * dg) * g;
    const float yr = (right[i] + directR[i] * dg) * g;
    if (clip != nullptr && (std::fabs (yl) > 1.8f || std::fabs (yr) > 1.8f))
        *clip = true;
    left[i] = outputLimit (yl);
    right[i] = outputLimit (yr);
}

#if SB_NEON
/** The safety limit of four samples: y itself where no lane is above 1.8 in magnitude (a NaN lane gives +0), else the scalar limit of each lane. */
inline float32x4_t limit4 (float32x4_t y, bool* clip = nullptr) noexcept
{
    const uint32x4_t u = vandq_u32 (vreinterpretq_u32_f32 (y), vdupq_n_u32 (0x7fffffffu));
    const uint32x4_t nan = vcgtq_u32 (u, vdupq_n_u32 (0x7f800000u));
    const uint32x4_t big = vandq_u32 (vcgtq_u32 (u, vdupq_n_u32 (neoncmp::bitsOf (1.8f))), vmvnq_u32 (nan));   // a > 1.8f, a NaN is not
    const uint32x2_t any = vorr_u32 (vget_low_u32 (big), vget_high_u32 (big));
    if ((vget_lane_u32 (any, 0) | vget_lane_u32 (any, 1)) != 0u)
    {
        float t[4];
        vst1q_f32 (t, y);
        for (float& v : t)
        {
            if (clip != nullptr && std::fabs (v) > 1.8f)
                *clip = true;
            v = outputLimit (v);
        }
        return vld1q_f32 (t);
    }
    return vreinterpretq_f32_u32 (vbicq_u32 (vreinterpretq_u32_f32 (y), nan));
}

template <bool Route>
inline int lanes (float* left, float* right, const float* directL, const float* directR, int i, int n, float g, const Params& p, bool* clip) noexcept
{
    const float32x4_t vg = vdupq_n_f32 (g), vc = vdupq_n_f32 (p.routeCos), vs = vdupq_n_f32 (p.routeSin);
    const float32x4_t vp = vdupq_n_f32 (p.directPrev), vdiff = vsubq_f32 (vdupq_n_f32 (p.directNow), vp);
    const bool steadyDirect = (p.directPrev == p.directNow) && std::isfinite (p.directPrev);
    const float32x4_t dgConst = vaddq_f32 (vp, vdupq_n_f32 (0.0f)); // bit-identical to vp + (vp - vp) * t even for -0.0f
    const float32x4_t vInvP = vdupq_n_f32 (1.0f / static_cast<float> (kControlPeriod));
    static constexpr int32_t kIota[4] = { 0, 1, 2, 3 };
    int32x4_t vidx = vaddq_s32 (vdupq_n_s32 (p.controlPos + i + 1), vld1q_s32 (kIota));
    const int32x4_t vfour = vdupq_n_s32 (4);
    const uint32x4_t absMask = vdupq_n_u32 (0x7fffffffu), infBits = vdupq_n_u32 (0x7f800000u), limBits = vdupq_n_u32 (0x3fe66666u);
    for (; i + 4 <= n; i += 4)
    {
        float32x4_t l = vld1q_f32 (left + i), r = vld1q_f32 (right + i);
        if (Route)
        {
            const float32x4_t l1 = vaddq_f32 (vmulq_f32 (l, vc), vmulq_f32 (r, vs));
            const float32x4_t r1 = vaddq_f32 (vmulq_f32 (r, vc), vmulq_f32 (l, vs));
            l = l1;
            r = r1;
        }
        float32x4_t dg;
        if (steadyDirect)
            dg = dgConst;
        else
        {
            const float32x4_t t = vmulq_f32 (vcvtq_f32_s32 (vidx), vInvP);
            vidx = vaddq_s32 (vidx, vfour);
            dg = vaddq_f32 (vp, vmulq_f32 (vdiff, t));
        }
        const float32x4_t yl = vmulq_f32 (vaddq_f32 (l, vmulq_f32 (vld1q_f32 (directL + i), dg)), vg);
        const float32x4_t yr = vmulq_f32 (vaddq_f32 (r, vmulq_f32 (vld1q_f32 (directR + i), dg)), vg);
        // Combined L+R safety check: one horizontal test & branch per 4 stereo samples in the common unclipped case.
        const uint32x4_t ul = vandq_u32 (vreinterpretq_u32_f32 (yl), absMask);
        const uint32x4_t ur = vandq_u32 (vreinterpretq_u32_f32 (yr), absMask);
        const uint32x4_t nanL = vcgtq_u32 (ul, infBits), nanR = vcgtq_u32 (ur, infBits);
        const uint32x4_t bigAny = vorrq_u32 (vbicq_u32 (vcgtq_u32 (ul, limBits), nanL), vbicq_u32 (vcgtq_u32 (ur, limBits), nanR));
        const uint32x2_t any = vorr_u32 (vget_low_u32 (bigAny), vget_high_u32 (bigAny));
        if ((vget_lane_u32 (any, 0) | vget_lane_u32 (any, 1)) != 0u)
        {
            vst1q_f32 (left + i, limit4 (yl, clip));
            vst1q_f32 (right + i, limit4 (yr, clip));
        }
        else
        {
            vst1q_f32 (left + i, vreinterpretq_f32_u32 (vbicq_u32 (vreinterpretq_u32_f32 (yl), nanL)));
            vst1q_f32 (right + i, vreinterpretq_f32_u32 (vbicq_u32 (vreinterpretq_u32_f32 (yr), nanR)));
        }
    }
    return i;
}
#endif

template <bool Route, typename Smoother>
inline void run (float* left, float* right, const float* directL, const float* directR, int n, const Params& p, Smoother& gain, bool useLanes, bool* clip) noexcept
{
    int i = 0;
    for (; i < n && ! gain.settled(); ++i)   // the ramp: one smoother step per sample, as before
        sampleOne<Route> (left, right, directL, directR, i, gain.next(), p, clip);
    const float g = gain.targetValue();       // settled: next () would return this and change nothing
#if SB_NEON
    if (useLanes)
        i = lanes<Route> (left, right, directL, directR, i, n, g, p, clip);
#else
    (void) useLanes;
#endif
    for (; i < n; ++i)
        sampleOne<Route> (left, right, directL, directR, i, g, p, clip);
}
} // namespace detail

/** The same samples as stageReference. useLanes false: the scalar form with the hoists only (the NEON form is a build setting; the flag is for the tests). */
template <typename Smoother>
inline void stage (float* left, float* right, const float* directL, const float* directR, int n, const Params& p, Smoother& gain, bool useLanes = true, bool* clipped = nullptr) noexcept
{
    bool* const clip = clipped != nullptr ? clipped : p.clipped;
    if (p.routeSin != 0.0f)
        detail::run<true> (left, right, directL, directR, n, p, gain, useLanes, clip);
    else
        detail::run<false> (left, right, directL, directR, n, p, gain, useLanes, clip);
}
} // namespace master
} // namespace synth
} // namespace synthyboy

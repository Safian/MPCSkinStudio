// SynthyBoy - MPC plugin-drawn layer: modular FX Flanger comb-response display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct FlangerState { float centerHz = 330.0f, depth = 0.5f, feedback = 0.5f, phaseDeg = 120.0f, mix = 0.5f, sampleRate = 48000.0f; };

/** Frozen-phase native flanger response before level/makeup. The feedback loop reads the fractional
    delay before writing the current input; include that extra sample and the Catmull-Rom interpolation. */
struct FlangerResponse
{
    using C = std::complex<double>;
    double sr, w[4], feedback, wet, dry;
    int whole;

    explicit FlangerResponse (const FlangerState& s, int channel, float cycle = 0.125f) noexcept
    {
        sr = std::max (s.sampleRate, 8000.0f);
        const float ph = cycle + (channel == 0 ? -0.5f : 0.5f) * s.phaseDeg / 360.0f;
        const float x = ph + 0.75f;
        const float tri = std::fabs (2.0f * (x - std::floor (x)) - 1.0f);
        const float dc = 1.0f / std::clamp (s.centerHz, 20.0f, 16000.0f);
        const float delay = std::max ((dc - 0.0005f) * (1.0f + std::clamp (s.depth, 0.0f, 1.0f) * (2.0f * tri - 1.0f)) + 0.0005f, 1.0f / 20000.0f);
        const double samples = std::clamp (static_cast<double> (delay) * sr, 2.0, 0.1 * sr);
        whole = static_cast<int> (samples);
        const double t = samples - whole, t2 = t * t, t3 = t2 * t;
        w[0] = -0.5 * t + t2 - 0.5 * t3;
        w[1] = 1.0 - 2.5 * t2 + 1.5 * t3;
        w[2] = 0.5 * t + 2.0 * t2 - 1.5 * t3;
        w[3] = -0.5 * t2 + 0.5 * t3;
        // At +/-100% feedback the unbounded linear loop can have a pole on the unit circle.
        // The display shows the bounded small-signal approximation, not the nonlinear clipped loop.
        feedback = std::clamp (static_cast<double> (s.feedback), -0.999, 0.999);
        const double mixAngle = 0.25 * kPi * std::clamp (s.mix, 0.0f, 1.0f);
        dry = std::cos (mixAngle);
        wet = std::sin (mixAngle);
    }

    double magnitude (float hz) const noexcept
    {
        if (wet == 0.0)
            return 1.0;
        const double omega = 2.0 * kPi * std::clamp (static_cast<double> (hz), 0.0, 0.5 * sr) / sr;
        const C z = std::polar (1.0, -omega);
        const C d = std::polar (1.0, -omega * whole) * (w[0] + z * (w[1] + z * (w[2] + z * w[3])));
        return std::abs (dry + wet * d / (1.0 - feedback * d));
    }
};

inline double flangerMagnitude (const FlangerState& s, float hz, int channel, float cycle = 0.125f) noexcept
{
    return FlangerResponse (s, channel, cycle).magnitude (hz);
}

inline void drawFlanger (Pen& p, gpu::SceneBuilder& sb, const Rect& frame, const Rect& plot, const FlangerState& s, int points)
{
    const theme::Look& T = theme::L();
    drawSubtleGrid (p, plot, 6, 4);
    const float baseY = static_cast<float> (plot.bottom());
    float rowsL[gpu::kMaxCurve], rowsR[gpu::kMaxCurve];
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));
    const FlangerResponse responses[2] { FlangerResponse (s, 0), FlangerResponse (s, 1) };
    for (int i = 0; i < n; ++i)
    {
        const float f = 20.0f * std::pow (1000.0f, static_cast<float> (i) / static_cast<float> (n - 1));
        const auto row = [&] (int channel)
        {
            const double db = 20.0 * std::log10 (std::max (responses[channel].magnitude (f), 0.001));
            return baseY - static_cast<float> (std::clamp ((db + 36.0) / 48.0, 0.0, 1.0)) * (plot.h - 6);
        };
        rowsL[i] = row (0);
        rowsR[i] = row (1);
    }
    sb.curve (rowsR, n, plot.x, plot.w);
    sb.stroke (1.0f, p.c (T.flow[2], 170));
    drawGlowCurve (p, sb, frame, plot, rowsL, n, T.flow[0], 1.6f, baseY, 72, 8);
}

}}} // namespace synthyboy_mpc::ui::fxdisp

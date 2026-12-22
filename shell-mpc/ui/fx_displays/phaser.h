// SynthyBoy - MPC plugin-drawn layer: modular FX Phaser allpass-notch display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct PhaserState { float centerHz = 2000.0f, depthSt = 24.0f, depth2St = 0.0f, blend = 0.5f, feedback = 0.5f, phaseDeg = 120.0f, mix = 0.5f, sampleRate = 48000.0f; };

/** Frozen-phase native phaser small-signal magnitude before level. The all-pass taps after 4,
    8 and 12 stages are crossfaded by Blend; the feedback is band-passed and delayed by one sample.
    This linearises tanh around zero, and does not model a moving LFO or the classic imported response. */
struct PhaserResponse
{
    using C = std::complex<double>;
    double sr, g[12], weights[3], high, low, fb, mix;

    explicit PhaserResponse (const PhaserState& s, int channel, float cycle = 0.125f) noexcept
    {
        sr = std::max (s.sampleRate, 8000.0f);
        const float phase = cycle + (channel == 0 ? -0.5f : 0.5f) * s.phaseDeg / 360.0f;
        const float frac = phase - std::floor (phase);
        const float triangle = 2.0f * std::fabs (2.0f * frac - 1.0f) - 1.0f;
        const double centre = std::clamp (s.centerHz * std::exp2 (s.depthSt * triangle / 12.0), 20.0, 0.45 * sr);
        const float blend = 2.0f * std::clamp (s.blend, 0.0f, 1.0f);
        weights[0] = std::max (0.0f, 1.0f - blend);
        weights[1] = 1.0f - std::fabs (1.0f - blend);
        weights[2] = std::max (0.0f, blend - 1.0f);
        for (int stage = 0; stage < 12; ++stage)
        {
            const double f = std::clamp (centre * std::exp2 (s.depth2St * (static_cast<double> (stage) / 11.0 - 0.5) / 12.0), 5.0, 0.45 * sr);
            g[stage] = std::tan (kPi * f / sr);
        }
        high = 1.0 - std::exp (-2.0 * kPi * std::min (centre * 20.0, 0.45 * sr) / sr);
        low = 1.0 - std::exp (-2.0 * kPi * centre / (20.0 * sr));
        fb = std::clamp (static_cast<double> (s.feedback), 0.0, 0.999);
        mix = std::clamp (static_cast<double> (s.mix), 0.0, 1.0);
    }

    double magnitude (float hz) const noexcept
    {
        if (mix == 0.0)
            return 1.0;
        const C z = std::polar (1.0, -2.0 * kPi * std::clamp (static_cast<double> (hz), 0.0, 0.5 * sr) / sr);
        const C mz = 1.0 - z, pz = 1.0 + z;
        C cascade (1.0), ap {};
        for (int stage = 0; stage < 12; ++stage)
        {
            cascade *= (mz - g[stage] * pz) / (mz + g[stage] * pz);
            if ((stage + 1) % 4 == 0)
                ap += weights[stage / 4] * cascade;
        }
        const auto onePole = [&] (double a) -> C { return a / (1.0 - (1.0 - a) * z); };
        const C band = onePole (high) * (1.0 - onePole (low));
        const C transfer = (1.0 + 0.5 * fb) * ap / (1.0 - fb * z * band * ap);
        return std::abs (1.0 - mix + mix * 0.5 * (1.0 + transfer));
    }
};

inline double phaserMagnitude (const PhaserState& s, float hz, int channel, float cycle = 0.125f) noexcept
{
    return PhaserResponse (s, channel, cycle).magnitude (hz);
}

inline void drawPhaser (Pen& p, gpu::SceneBuilder& sb, const Rect& frame, const Rect& plot, const PhaserState& s, int points)
{
    const theme::Look& T = theme::L();
    drawSubtleGrid (p, plot, 6, 4);
    const float baseY = static_cast<float> (plot.bottom());
    float rowsL[gpu::kMaxCurve], rowsR[gpu::kMaxCurve];
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));
    const PhaserResponse responses[2] { PhaserResponse (s, 0), PhaserResponse (s, 1) };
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

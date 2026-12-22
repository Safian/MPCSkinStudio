// SynthyBoy - MPC plugin-drawn layer: modular FX Utility display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct UtilityState { float width = 1.0f, pan = 0.0f, hpfHz = 20.0f, lpfHz = 20000.0f, monoFreqHz = 120.0f, mix = 1.0f, sampleRate = 48000.0f; bool monoBass = false, polL = false, polR = false; };

/** Native settled HP/LP response before stereo operations and output level. Coefficients match
    the engine Butterworth biquads and bypass thresholds; crossfade the complex response, not its magnitude. */
struct UtilityFilterResponse
{
    using C = std::complex<double>;
    struct Biquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        void design (float cutoffHz, double sr, bool hp) noexcept
        {
            const float fc = std::clamp (cutoffHz, 10.0f, static_cast<float> (sr * 0.499));
            const float omega = std::tan (kPi * fc / static_cast<float> (sr));
            const float omegaSq = omega * omega;
            const float sqrt2Omega = 1.41421356237f * omega;
            const float norm = 1.0f / (1.0f + sqrt2Omega + omegaSq);
            b0 = hp ? norm : omegaSq * norm;
            b1 = (hp ? -2.0f : 2.0f) * b0;
            b2 = b0;
            a1 = 2.0f * (omegaSq - 1.0f) * norm;
            a2 = (1.0f - sqrt2Omega + omegaSq) * norm;
        }

        C transfer (C z) const noexcept
        {
            return (static_cast<double> (b0) + z * (static_cast<double> (b1) + z * static_cast<double> (b2)))
                   / (1.0 + z * (static_cast<double> (a1) + z * static_cast<double> (a2)));
        }
    };
    Biquad hp, lp;
    double sr, mix;

    explicit UtilityFilterResponse (const UtilityState& s) noexcept
        : sr (s.sampleRate > 8000.0f ? s.sampleRate : 44100.0), mix (std::clamp (s.mix, 0.0f, 1.0f))
    {
        if (s.hpfHz > 20.5f)
            hp.design (s.hpfHz, sr, true);
        if (s.lpfHz < 19990.0f)
            lp.design (s.lpfHz, sr, false);
    }

    double magnitude (float hz) const noexcept
    {
        if (mix == 0.0)
            return 1.0;
        const C z = std::polar (1.0, -2.0 * kPi * std::clamp (static_cast<double> (hz), 0.0, 0.5 * sr) / sr);
        return std::abs (1.0 - mix + mix * hp.transfer (z) * lp.transfer (z));
    }
};

inline void drawUtility (Pen& p, gpu::SceneBuilder& sb, const Rect& frame, const Rect& plot, const UtilityState& s, int points)
{
    const theme::Look& T = theme::L();
    const int splitY = plot.y + static_cast<int> (static_cast<float> (plot.h) * 0.70f);
    const int titleH = 16;
    p.textLeft ({ plot.x, plot.y, plot.w, titleH }, "HP / LP ONLY", T.fSmall, p.c (T.textDim, 255), T.fMin, T.faceSmall);
    const Rect eqR { plot.x, plot.y + titleH, plot.w, std::max (1, splitY - plot.y - titleH - 6) };
    drawSubtleGrid (p, eqR, 6, 3);
    const float baseY = static_cast<float> (eqR.bottom());

    if (s.monoBass)
    {
        const float mx = xOfHz (std::clamp (s.monoFreqHz, 20.0f, 500.0f), eqR);
        sb.gradientRect (static_cast<float> (eqR.x), static_cast<float> (eqR.y), mx, baseY, p.c (T.flow[1], 52), p.c (T.flow[1], 14));
        p.line (mx, static_cast<float> (eqR.y), mx, baseY, 1.5f, p.c (T.flow[1], 210));
    }
    float rows[gpu::kMaxCurve];
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));
    const UtilityFilterResponse response (s);
    for (int i = 0; i < n; ++i)
    {
        const float f = 20.0f * std::pow (1000.0f, static_cast<float> (i) / static_cast<float> (n - 1));
        const double db = 20.0 * std::log10 (std::max (response.magnitude (f), 0.001));
        rows[i] = baseY - static_cast<float> (std::clamp ((db + 36.0) / 42.0, 0.0, 1.0)) * eqR.h;
    }
    drawGlowCurve (p, sb, frame, eqR, rows, n, T.flow[0], 1.6f, baseY, 68, 8);

    const int barY = splitY + std::max (8, (plot.bottom() - splitY) / 2);
    const float panX = static_cast<float> (plot.x) + (0.5f + 0.35f * std::clamp (s.pan, -1.0f, 1.0f)) * static_cast<float> (plot.w);
    const float halfSpan = static_cast<float> (plot.w) * 0.24f * std::clamp (s.width, 0.0f, 2.0f);
    p.line (static_cast<float> (plot.x), static_cast<float> (barY), static_cast<float> (plot.right()), static_cast<float> (barY), 1.5f, p.c (T.grid, 190));
    p.line (std::max (static_cast<float> (plot.x), panX - halfSpan), static_cast<float> (barY),
            std::min (static_cast<float> (plot.right()), panX + halfSpan), static_cast<float> (barY), 3.5f, p.c (T.flow[0], 235));
    drawGlowNode (p, panX, static_cast<float> (barY), 4.0f, s.polL || s.polR ? T.negative : T.flow[0], 255);
}

}}} // namespace synthyboy_mpc::ui::fxdisp

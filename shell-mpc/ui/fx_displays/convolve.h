// SynthyBoy - MPC plugin-drawn layer: Convolve attack/decay wet-gain display.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "common.h"
#include "synthyboy/convolve_shape.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct ConvolveState
{
    float predelayMs = 0.0f, attackMs = 0.0f, decay = 1.0f, size = 0.5f, irGainDb = 0.0f, mix = 0.3f;
    int sourceFrames = 0;
    double sourceRate = 0.0, sampleRate = 48000.0;
    bool irSelected = false, classicLaw = false, classicMix = false;
};

/** The actual loaded IR length sets the time axis. The curve shows only the scalar gain shaping,
    not the raw IR samples and not a prediction of the damp/tone/minimum-phase filters. */
inline void drawConvolve (Pen& p, gpu::SceneBuilder& sb, const Rect&, const Rect& plot, const ConvolveState& s, int points)
{
    const theme::Look& T = theme::L();
    if (! s.irSelected || s.sourceFrames <= 0 || s.sourceRate <= 0.0)
    {
        p.textCentered (plot, s.irSelected ? "IR UNAVAILABLE" : "NO IR SELECTED", T.fLabel, p.c (T.textDim, 255), T.fMin, T.faceLabel);
        return;
    }
    const auto shape = synthyboy::fx::convolveShape (s.size, s.attackMs, s.decay,
                                                   static_cast<float> (s.sourceFrames / s.sourceRate), s.classicLaw);
    const synthyboy::fx::ConvolveGainEnvelope envelope (s.sourceFrames, s.sourceRate, s.sampleRate, shape,
                                                         s.predelayMs, s.irGainDb, s.mix, s.classicLaw, s.classicMix);
    const int labelH = std::max (1, static_cast<int> (std::ceil (T.fSmall)) + T.gap);
    if (plot.h <= 2 * labelH + 10)
        return;
    p.textLeft ({ plot.x, plot.y, plot.w, labelH }, "WET GAIN: ATTACK / DECAY", T.fSmall, p.c (T.textDim, 255), T.fMin, T.faceSmall);
    const Rect curve { plot.x, plot.y + labelH, plot.w, plot.h - 2 * labelH };
    const float baseY = static_cast<float> (curve.bottom());
    drawSubtleGrid (p, curve, 4, 4);

    // Time zoom uses bounded, rounded spans so the size and pre-delay remain comparable between edits.
    double span = 0.05;
    while (span < envelope.lengthSeconds())
        span *= 2.0;
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));
    float rows[gpu::kMaxCurve];
    for (int i = 0; i < n; ++i)
    {
        const double step = span * envelope.sampleRate / (n - 1);
        const int first = std::max (0, static_cast<int> (std::ceil ((i - 0.5) * step)));
        const int last = static_cast<int> (std::ceil ((i + 0.5) * step)) - 1;
        const double amp = envelope.maxInFrames (first, last);
        const double db = 20.0 * std::log10 (std::max (amp, 0.001));
        rows[i] = baseY - static_cast<float> (std::clamp ((db + 60.0) / 84.0, 0.0, 1.0) * curve.h);
    }
    sb.curve (rows, n, curve.x, curve.w);
    sb.stroke (T.curve, p.c (T.flow[0], 255));

    // The dry impulse is intentionally excluded. Label the gain and actual horizontal time scale.
    char time[40];
    std::snprintf (time, sizeof time, "0 - %.2f s  |  -60 to +24 dB", span);
    p.textRight ({ plot.x, curve.bottom(), plot.w, labelH }, time, T.fSmall, p.c (T.textDim, 255), T.fMin, T.faceSmall);
}

}}} // namespace synthyboy_mpc::ui::fxdisp

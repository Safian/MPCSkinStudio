// SynthyBoy - MPC plugin-drawn layer: modular FX Equalizer display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct EqBand { bool used = true; int mode = 0; float freq = 1000.0f, gainDb = 0.0f, resonance = 30.0f; };
struct EqState { EqBand low, mid, mid2, high; int law = 0; float sampleRate = 48000.0f; };

inline float eqBandDb (int bandIndex, const EqBand& b, float f, int law = 0, float fs = 48000.0f) noexcept
{
    if (! b.used)
        return 0.0f;
    const bool low = bandIndex == 0, high = bandIndex == 3;
    const float r = std::clamp (b.resonance * 0.01f, 0.0f, 1.0f), gainDb = std::clamp (b.gainDb, -24.0f, 24.0f);
    if (law == 0)
    {
        const float q = 0.5f + 15.5f * r * r * r, R = 1.0f / q, A = std::pow (10.0f, gainDb * 0.05f);
        float wl = 1.0f, wb = 0.0f, wh = 0.0f;
        if ((low || high) && b.mode == 1)
        {
            wl = high ? 1.0f : 0.0f;
            wh = high ? 0.0f : 1.0f;
        }
        else if (! low && ! high && b.mode == 1)
            wh = 1.0f;
        else
        {
            const float blend = low ? -1.0f : (high ? 1.0f : 0.0f);
            wl = A + (1.0f - A) * std::clamp (blend + 1.0f, 0.0f, 1.0f);
            wh = 1.0f + (A - 1.0f) * std::clamp (blend, 0.0f, 1.0f);
            wb = R * std::sqrt (A) * (1.0f + (std::sqrt (A) - 1.0f) * (1.0f - blend * blend));
        }
        const float g = std::tan (kPi * std::min (std::max (b.freq, 1.0f) / fs, 0.499f));
        const float w = std::tan (kPi * std::min (f / fs, 0.4999f)) / g;
        const float nr = wl - wh * w * w, ni = wb * w, dr = 1.0f - w * w, di = R * w;
        return 10.0f * std::log10 (std::max (1.0e-12f, (nr * nr + ni * ni) / std::max (1.0e-12f, dr * dr + di * di)));
    }
    const bool shelf = (low || high) && b.mode == 0;
    const float w0 = 2.0f * kPi * std::clamp (b.freq, 10.0f, fs * 0.499f) / fs, cw = std::cos (w0), sw = std::sin (w0);
    const float q = shelf ? 0.4f + 1.7417f * r * r * r : 0.1f + 18.9053f * r * r * r * r;
    const float a = std::pow (10.0f, gainDb / 40.0f), alpha = sw / (2.0f * std::max (q, 0.05f));
    float b0, b1, b2, a0, a1, a2;
    if (low && b.mode == 0)
    {
        const float s = 2.0f * std::sqrt (a) * alpha;
        b0 = a * ((a + 1.0f) - (a - 1.0f) * cw + s); b1 = 2.0f * a * ((a - 1.0f) - (a + 1.0f) * cw); b2 = a * ((a + 1.0f) - (a - 1.0f) * cw - s);
        a0 = (a + 1.0f) + (a - 1.0f) * cw + s; a1 = -2.0f * ((a - 1.0f) + (a + 1.0f) * cw); a2 = (a + 1.0f) + (a - 1.0f) * cw - s;
    }
    else if (high && b.mode == 0)
    {
        const float s = 2.0f * std::sqrt (a) * alpha;
        b0 = a * ((a + 1.0f) + (a - 1.0f) * cw + s); b1 = -2.0f * a * ((a - 1.0f) + (a + 1.0f) * cw); b2 = a * ((a + 1.0f) + (a - 1.0f) * cw - s);
        a0 = (a + 1.0f) - (a - 1.0f) * cw + s; a1 = 2.0f * ((a - 1.0f) - (a + 1.0f) * cw); a2 = (a + 1.0f) - (a - 1.0f) * cw - s;
    }
    else if (low)
    {
        b0 = (1.0f + cw) * 0.5f; b1 = -(1.0f + cw); b2 = b0; a0 = 1.0f + alpha; a1 = -2.0f * cw; a2 = 1.0f - alpha;
    }
    else if (high)
    {
        b0 = (1.0f - cw) * 0.5f; b1 = 1.0f - cw; b2 = b0; a0 = 1.0f + alpha; a1 = -2.0f * cw; a2 = 1.0f - alpha;
    }
    else if (b.mode == 0)
    {
        b0 = 1.0f + alpha * a; b1 = -2.0f * cw; b2 = 1.0f - alpha * a; a0 = 1.0f + alpha / a; a1 = -2.0f * cw; a2 = 1.0f - alpha / a;
    }
    else
    {
        b0 = 1.0f; b1 = -2.0f * cw; b2 = 1.0f; a0 = 1.0f + alpha; a1 = -2.0f * cw; a2 = 1.0f - alpha;
    }
    const float w = 2.0f * kPi * f / fs, c1 = std::cos (w), s1 = std::sin (w), c2 = std::cos (2.0f * w), s2 = std::sin (2.0f * w);
    const float nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2), dr = a0 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
    return 10.0f * std::log10 (std::max (1.0e-12f, (nr * nr + ni * ni) / std::max (1.0e-12f, dr * dr + di * di)));
}

inline void drawEq (Pen& p, gpu::SceneBuilder& sb, const Rect& frame, const Rect& plot, const EqState& eq, int points)
{
    const theme::Look& T = theme::L();
    drawSubtleGrid (p, plot, 6, 4);
    const float range = 24.0f;
    auto yOf = [&] (float db) { return static_cast<float> (plot.y) + (0.5f - std::clamp (db, -range, range) / (2.0f * range)) * static_cast<float> (plot.h); };
    const float zeroY = yOf (0.0f);
    p.line (static_cast<float> (plot.x), zeroY, static_cast<float> (plot.right()), zeroY, 1.0f, p.c (T.grid, 175));

    const EqBand* bands[4] = { &eq.low, &eq.mid, &eq.mid2, &eq.high };
    float rows[gpu::kMaxCurve];
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));
    for (int i = 0; i < n; ++i)
    {
        const float f = 20.0f * std::pow (1000.0f, static_cast<float> (i) / static_cast<float> (n - 1));
        float db = 0.0f;
        for (int b = 0; b < 4; ++b)
            db += eqBandDb (b, *bands[b], f, eq.law, eq.sampleRate);
        rows[i] = yOf (db);
    }
    drawGlowCurve (p, sb, frame, plot, rows, n, T.flow[0], 1.7f, zeroY, 76, 8);
    for (int b = 0; b < 4; ++b)
    {
        if (! bands[b]->used)
            continue;
        const float hz = std::clamp (bands[b]->freq, 20.0f, 20000.0f), x = xOfHz (hz, plot);
        float db = bands[b]->gainDb;
        if (bands[b]->mode != 0)
        {
            db = 0.0f;
            for (int o = 0; o < 4; ++o)
                db += eqBandDb (o, *bands[o], hz, eq.law, eq.sampleRate);
        }
        drawGlowNode (p, x, yOf (db), 3.2f, T.flow[b == 3 ? 3 : (b == 0 ? 1 : 2)], 250);
    }
}

}}} // namespace synthyboy_mpc::ui::fxdisp

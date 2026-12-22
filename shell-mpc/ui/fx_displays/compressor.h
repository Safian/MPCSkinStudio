// SynthyBoy - MPC plugin-drawn layer: modular FX Compressor transfer-curve display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct CompBand { float lowerThr = -40.0f, upperThr = -20.0f, lowerRatio = 0.0f, upperRatio = 0.5f, gainDb = 0.0f; };
struct CompState { CompBand band[3]; int bands = 0; int activeBand = 1; int mode = 0; float mix = 1.0f; };

inline float compOut (const CompBand& b, float x, int mode = 0, float mix = 1.0f) noexcept
{
    const float lowerThr = std::clamp (b.lowerThr, -120.0f, 12.0f), upperThr = std::clamp (b.upperThr, -120.0f, 12.0f);
    float y = x + std::clamp (b.lowerRatio, -1.0f, 1.0f) * std::max (lowerThr - x, 0.0f);
    if (mode == 1)
        y = std::min (y, upperThr);
    else
        y -= std::clamp (b.upperRatio, 0.0f, 1.0f) * std::max (x - upperThr, 0.0f);
    y += b.gainDb;
    mix = std::clamp (mix, 0.0f, 1.0f);
    if (mix >= 1.0f)
        return y;
    const float amp = std::pow (10.0f, x / 20.0f) * (1.0f - mix) + std::pow (10.0f, y / 20.0f) * mix;
    return 20.0f * std::log10 (std::max (amp, 1.0e-9f));
}

inline void drawCompressor (Pen& p, gpu::SceneBuilder& sb, const Rect& frame, const Rect& plot, const CompState& comp, int points)
{
    const theme::Look& T = theme::L();
    const float lo = -72.0f, hi = 0.0f;
    static const char* const kName[3] = { "LOW", "MID", "HIGH" };
    const uint32_t kCol[3] = { T.flow[0], T.flow[1], T.flow[3] };
    const bool shown[3] = { comp.bands == 0 || comp.bands == 1, true, comp.bands == 0 || comp.bands == 2 };
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));

    const Rect sq { plot.x, plot.y + 18, plot.w, std::max (30, plot.h - 18) };
    drawSubtleGrid (p, sq, 4, 4);
    auto xOf = [&] (float db) { return static_cast<float> (sq.x) + std::clamp ((db - lo) / (hi - lo), 0.0f, 1.0f) * static_cast<float> (sq.w); };
    auto yOf = [&] (float db) { return static_cast<float> (sq.bottom()) - std::clamp ((db - lo) / (hi - lo), 0.0f, 1.0f) * static_cast<float> (sq.h); };
    p.line (static_cast<float> (sq.x), static_cast<float> (sq.bottom()), static_cast<float> (sq.right()), static_cast<float> (sq.y), 1.0f, p.c (T.textFaint, 100));

    int lx = plot.x + 2;
    for (int b = 0; b < 3; ++b)
    {
        if (! shown[b])
            continue;
        float rows[gpu::kMaxCurve];
        for (int i = 0; i < n; ++i)
            rows[i] = yOf (compOut (comp.band[b], lo + (hi - lo) * static_cast<float> (i) / static_cast<float> (n - 1), comp.mode, comp.mix));
        const bool active = b == comp.activeBand;
        if (active)
            drawGlowCurve (p, sb, frame, sq, rows, n, kCol[b], 1.7f, static_cast<float> (sq.bottom()), 62, 6);
        else
        {
            sb.curve (rows, n, sq.x, sq.w);
            sb.stroke (1.0f, p.c (kCol[b], 180));
        }
        drawGlowNode (p, xOf (comp.band[b].upperThr), yOf (compOut (comp.band[b], comp.band[b].upperThr, comp.mode, comp.mix)), active ? 3.2f : 2.4f, kCol[b], active ? 255 : 190);
        drawGlowNode (p, xOf (comp.band[b].lowerThr), yOf (compOut (comp.band[b], comp.band[b].lowerThr, comp.mode, comp.mix)), active ? 3.2f : 2.4f, kCol[b], active ? 255 : 190);
        if (comp.bands == 0)
        {
            p.line (static_cast<float> (lx), static_cast<float> (plot.y + 8), static_cast<float> (lx + 14), static_cast<float> (plot.y + 8), 2.0f, p.c (kCol[b], active ? 255 : 170));
            p.textLeft ({ lx + 18, plot.y, 46, 16 }, kName[b], T.fSmall, p.c (active ? T.text : T.textDim, 255), T.fMin, T.faceSmall);
            lx += 68;
        }
    }
}

}}} // namespace synthyboy_mpc::ui::fxdisp

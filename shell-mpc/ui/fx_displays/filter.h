// SynthyBoy - MPC plugin-drawn layer: modular FX Filter display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct FilterState
{
    const float* db = nullptr;
    int n = 0;
    float cutoffHz = 1000.0f;
};

/** Filter response curve in dark-glass inset frame with subtle grid, glowing cyan trace, and vertical gradient fill. */
inline void drawFilter (Pen& p, gpu::SceneBuilder& sb, const Rect& frame, const Rect& plot, const FilterState& s)
{
    const theme::Look& T = theme::L();
    drawSubtleGrid (p, plot, 6, 4);
    const float top = 24.0f, bottom = -36.0f;
    auto yOf = [&] (float db) { return static_cast<float> (plot.y) + (top - std::clamp (db, bottom, top)) / (top - bottom) * static_cast<float> (plot.h); };
    const float zeroY = yOf (0.0f);
    p.line (static_cast<float> (plot.x), zeroY, static_cast<float> (plot.right()), zeroY, 1.0f, p.c (T.grid, 170));

    float cutoffY = zeroY;
    if (s.db != nullptr && s.n >= 2)
    {
        float rows[gpu::kMaxCurve];
        const int n = std::min (s.n, static_cast<int> (gpu::kMaxCurve));
        for (int i = 0; i < n; ++i)
            rows[i] = yOf (s.db[i]);
        drawGlowCurve (p, sb, frame, plot, rows, n, T.flow[0], 1.8f, static_cast<float> (plot.bottom()), 96, 8);
        const float u = std::clamp (std::log10 (std::max (s.cutoffHz, 20.0f) / 20.0f) / 3.0f, 0.0f, 1.0f);
        const int idx = std::clamp (static_cast<int> (std::lround (u * static_cast<float> (n - 1))), 0, n - 1);
        cutoffY = rows[idx];
    }
    const float cx = xOfHz (s.cutoffHz, plot);
    p.line (cx, static_cast<float> (plot.y), cx, static_cast<float> (plot.bottom()), 1.0f, p.c (T.flow[0], 115));
    drawGlowNode (p, cx, cutoffY, 3.0f, T.flow[0], 240);
}

}}} // namespace synthyboy_mpc::ui::fxdisp

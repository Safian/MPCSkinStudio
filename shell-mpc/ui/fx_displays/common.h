// SynthyBoy - MPC plugin-drawn layer: shared dark-glass & glowing-cyan primitives for modular FX displays.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../core.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

/** Dark rounded inset frame matching the FX concept screens (title lives in the panel header above). */
inline void drawInsetFrame (Pen& p, const Rect& r)
{
    const theme::Look& T = theme::L();
    p.paintY2 (static_cast<float> (r.y), static_cast<float> (r.bottom()), T.bg0, T.bg1, 255);
    p.rrect (r, T.rControl, p.c (T.bg1, 255));
    p.paintOff();
    p.rrect (r, T.rControl, p.c (T.keyline, 255), T.frame);
}

inline Rect innerRect (const Rect& r, int padX = 12, int padY = 12) noexcept
{
    return { r.x + padX, r.y + padY, std::max (0, r.w - 2 * padX), std::max (0, r.h - 2 * padY) };
}

/** Subtle dark-glass background grid (matching Filter / Distortion concept grids). */
inline void drawSubtleGrid (Pen& p, const Rect& r, int cols = 6, int rows = 4)
{
    const theme::Look& T = theme::L();
    const uint32_t gc = p.c (T.grid, 90);
    for (int c = 1; c < cols; ++c)
    {
        const float x = static_cast<float> (r.x) + static_cast<float> (r.w * c) / static_cast<float> (cols);
        p.line (x, static_cast<float> (r.y), x, static_cast<float> (r.bottom()), 1.0f, gc);
    }
    for (int row = 1; row < rows; ++row)
    {
        const float y = static_cast<float> (r.y) + static_cast<float> (r.h * row) / static_cast<float> (rows);
        p.line (static_cast<float> (r.x), y, static_cast<float> (r.right()), y, 1.0f, gc);
    }
}

inline float xOfHz (float hz, const Rect& r) noexcept
{
    return static_cast<float> (r.x) + std::clamp (std::log10 (std::max (hz, 1.0f) / 20.0f) / 3.0f, 0.0f, 1.0f) * static_cast<float> (r.w);
}

/** Glowing cyan response curve with translucent vertical gradient fill and optional backGlow pass. */
inline void drawGlowCurve (Pen& p, gpu::SceneBuilder& sb, const Rect& frameBounds, const Rect& plot,
                           const float* rows, int n, uint32_t col, float strokeWidth,
                           float fillBaseY, int topAlpha, int botAlpha)
{
    const theme::Look& T = theme::L();
    sb.curve (rows, n, plot.x, plot.w);
    if (topAlpha > 0)
        sb.fillGradient (fillBaseY, static_cast<float> (plot.y), static_cast<float> (plot.bottom()),
                         p.c (col, topAlpha), p.c (col, botAlpha));
    if (theme::D().glow && T.backGlow > 0.0f)
    {
        sb.glowBegin (2);
        sb.curve (rows, n, plot.x, plot.w);
        sb.stroke (strokeWidth * 1.45f, p.c (col, 235));
        sb.glowEnd (std::clamp (T.backGlow, 0.2f, 0.75f), 1.3f, p.c (col, 255),
                    frameBounds.x, frameBounds.y, frameBounds.right(), frameBounds.bottom());
    }
    sb.curve (rows, n, plot.x, plot.w);
    sb.stroke (strokeWidth, p.c (col, 255));
}

/** Luminous concentric node (outer halo + mid bloom + bright core) for Delay taps and curve markers. */
inline void drawGlowNode (Pen& p, float x, float y, float coreRadius, uint32_t col, int alpha = 255)
{
    const float r = std::max (1.5f, coreRadius);
    const int a = std::clamp (alpha, 0, 255);
    if (r >= 2.2f)
        p.disc (x, y, r * 2.4f, p.c (col, a / 6));
    p.disc (x, y, r * 1.45f, p.c (col, (a * 2) / 5));
    p.disc (x, y, r, p.c (col, a));
}

}}} // namespace synthyboy_mpc::ui::fxdisp

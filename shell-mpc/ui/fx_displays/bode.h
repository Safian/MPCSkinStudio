// SynthyBoy - MPC plugin-drawn layer: modular FX Bode frequency-shifter display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct BodeState { float shift = 0.0f, rangeHz = 100.0f, dir = 1.0f, balance = 0.0f, feedback = 0.0f, mix = 0.5f, width = 1.0f; };

struct BodeSidebands { float hz, upper[2], lower[2]; };

/** Native direct sideband frequencies and channel weights before makeup. Direction and stereo
    width crossfade the two sidebands; Balance is only the feedback delay's input mix. */
inline BodeSidebands bodeSidebands (const BodeState& s) noexcept
{
    const float dir = std::clamp (s.dir, -1.0f, 1.0f);
    const float u = 0.5f * (dir + 1.0f);
    const float w = 0.5f * std::clamp (s.width, 0.0f, 1.0f) * (1.0f - std::fabs (dir));
    const float m = std::clamp (s.mix, 0.0f, 1.0f);
    const float l = std::clamp (u + w, 0.0f, 1.0f), r = std::clamp (u - w, 0.0f, 1.0f);
    return { std::clamp (s.shift, 0.0f, 1.0f) * std::clamp (s.rangeHz, 0.0f, 5000.0f),
             { m * l, m * r }, { m * (1.0f - l), m * (1.0f - r) } };
}

inline void drawBode (Pen& p, gpu::SceneBuilder&, const Rect& plot, const BodeState& s)
{
    const theme::Look& T = theme::L();
    drawSubtleGrid (p, plot, 6, 4);
    const float baseY = static_cast<float> (plot.bottom() - 4);
    const float maxH = static_cast<float> (plot.h - 14);
    p.line (static_cast<float> (plot.x), baseY, static_cast<float> (plot.right()), baseY, 1.0f, p.c (T.grid, 185));

    // A linear-Hz illustration of a fixed harmonic input, not a spectrum readout.
    constexpr float maxHz = 10000.0f;
    const auto xOf = [&] (float hz) { return static_cast<float> (plot.x + 4) + hz / maxHz * static_cast<float> (plot.w - 8); };
    const BodeSidebands bands = bodeSidebands (s);
    const float mix = std::clamp (s.mix, 0.0f, 1.0f);
    const auto lineAt = [&] (float hz, float amp, uint32_t col, float offset) {
        if (hz >= 0.0f && hz <= maxHz && amp > 0.0f)
        {
            const float x = xOf (hz) + offset;
            p.line (x, baseY, x, baseY - maxH * amp, 1.5f, p.c (col, 230));
        }
    };
    for (int h = 1; h <= 9; ++h)
    {
        const float input = 550.0f * static_cast<float> (h);
        const float amp = 1.0f / std::pow (static_cast<float> (h), 0.55f);
        lineAt (input, amp * (1.0f - mix), T.textFaint, 0.0f);
        // Plot two near-adjacent bars per shifted frequency so width and channel direction
        // remain visible even when their summed output weight is unchanged.
        for (int c = 0; c < 2; ++c)
        {
            const float offset = c == 0 ? -1.0f : 1.0f;
            lineAt (input + bands.hz, amp * bands.upper[c], T.flow[0], offset);
            lineAt (input - bands.hz, amp * bands.lower[c], T.flow[2], offset);
        }
    }
}

}}} // namespace synthyboy_mpc::ui::fxdisp

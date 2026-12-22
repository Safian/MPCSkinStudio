// SynthyBoy - MPC plugin-drawn layer: modular FX Delay L/R echo-rail display component.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

/** style: 0 mono, 1 stereo, 2 ping pong, 3 mid ping pong, 4 tap -> delay; offsetL / offsetR scale the two times. */
struct DelayState
{
    float timeMs1 = 300.0f, timeMs2 = 300.0f, feedback = 0.4f;
    int style = 1;
    float offsetL = 1.0f, offsetR = 1.0f;
};

struct DelayEcho
{
    float ms = 0.0f;
    int side = 0;
    float amp = 0.0f;
};

static constexpr int kMaxDelayEchoes = 48;

inline void delayLines (const DelayState& d, float& left, float& right) noexcept
{
    left = d.timeMs1 * d.offsetL;
    right = (d.style == 0 ? d.timeMs1 : d.timeMs2) * d.offsetR;
    if (d.style == 3)
        left += right;
    left = std::clamp (left, 0.0625f, 4000.0f);
    right = std::clamp (right, 0.0625f, 4000.0f);
}

inline int delayEchoes (const DelayState& d, float spanMs, DelayEcho* out) noexcept
{
    float tl = 0.0f, tr = 0.0f;
    delayLines (d, tl, tr);
    const float fb = std::clamp (d.feedback, -1.0f, 1.0f), len[2] = { tl, tr };
    struct Ev { float t; int line; float a; };
    Ev q[kMaxDelayEchoes * 2];
    int nq = 0, n = 0;
    auto push = [&] (float t, int line, float a)
    {
        if (std::fabs (a) < 0.02f || t > spanMs || nq >= kMaxDelayEchoes * 2)
            return;
        q[nq++] = { t, line, a };
    };
    auto emit = [&] (float t, int side, float a)
    {
        for (int i = 0; i < n; ++i)
            if (out[i].side == side && std::fabs (out[i].ms - t) < 0.01f)
            {
                out[i].amp += a;
                return;
            }
        if (n < kMaxDelayEchoes)
            out[n++] = { t, side, a };
    };
    const float mono = 1.41421356f;
    switch (d.style)
    {
        case 2: push (len[0], 0, 1.0f); push (len[1], 1, 1.0f); break;
        case 3: push (len[1], 1, mono); break;
        case 4: push (len[0], 0, mono); break;
        default: push (len[0], 0, 1.0f); push (len[1], 1, 1.0f); break;
    }
    for (int guard = 0; nq > 0 && guard < 4 * kMaxDelayEchoes; ++guard)
    {
        int k = 0;
        for (int i = 1; i < nq; ++i)
            if (q[i].t < q[k].t)
                k = i;
        const Ev e = q[k];
        q[k] = q[--nq];
        if (d.style == 4)
        {
            emit (e.t, 0, e.a);
            emit (e.t, 1, e.a);
            push (e.t + len[1], 1, e.line == 0 ? e.a : fb * e.a);
            continue;
        }
        emit (e.t, e.line, e.a);
        if (d.style == 2 || d.style == 3)
            push (e.t + len[1 - e.line], 1 - e.line, e.line == 0 ? fb * e.a : e.a);
        else
            push (e.t + len[e.line], e.line, fb * e.a);
    }
    return n;
}

/** Dual L / R horizontal rails with decaying luminous cyan echo nodes matching the Delay concept screen. */
inline void drawDelay (Pen& p, gpu::SceneBuilder&, const Rect& plot, const DelayState& d)
{
    const theme::Look& T = theme::L();
    float t1 = 0.0f, t2 = 0.0f;
    delayLines (d, t1, t2);
    const float span = std::clamp (std::max (t1, t2) * 5.2f, 500.0f, 8000.0f);

    const int labelW = 24;
    const float railX0 = static_cast<float> (plot.x + labelW);
    const float railX1 = static_cast<float> (plot.right() - 6);
    const float railW = std::max (20.0f, railX1 - railX0);
    const float yL = static_cast<float> (plot.y) + static_cast<float> (plot.h) * 0.34f;
    const float yR = static_cast<float> (plot.y) + static_cast<float> (plot.h) * 0.68f;

    p.textCentered ({ plot.x, static_cast<int> (yL) - 10, labelW - 2, 20 }, "L", T.fLabel, p.c (T.textDim, 235), T.fMin, T.faceLabel);
    p.textCentered ({ plot.x, static_cast<int> (yR) - 10, labelW - 2, 20 }, "R", T.fLabel, p.c (T.textDim, 235), T.fMin, T.faceLabel);

    p.line (railX0, yL, railX1, yL, 1.3f, p.c (T.flow[0], 105));
    p.line (railX0, yR, railX1, yR, 1.3f, p.c (T.flow[0], 105));

    DelayEcho echoes[kMaxDelayEchoes];
    const int n = delayEchoes (d, span, echoes);
    float scale = 1.0f;
    for (int i = 0; i < n; ++i)
        scale = std::max (scale, std::fabs (echoes[i].amp));

    for (int i = 0; i < n; ++i)
    {
        const DelayEcho& e = echoes[i];
        if (e.ms >= span || std::fabs (e.amp) < 0.02f)
            continue;
        const float norm = std::clamp (std::fabs (e.amp) / scale, 0.08f, 1.0f);
        const float x = railX0 + (e.ms / span) * railW;
        const float y = e.side == 0 ? yL : yR;
        const uint32_t col = e.amp < 0.0f ? T.flow[2] : T.flow[0];
        const float coreR = 1.8f + 3.6f * std::sqrt (norm);
        const int alpha = std::clamp (static_cast<int> (95.0f + 160.0f * norm), 80, 255);
        drawGlowNode (p, x, y, coreR, col, alpha);
    }
}

}}} // namespace synthyboy_mpc::ui::fxdisp

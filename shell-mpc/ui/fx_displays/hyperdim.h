// SynthyBoy - MPC plugin-drawn layer: native Hyper/Dimension delay taps and modulation ranges.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "synthyboy/fx/hyper_dimension.h"
#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct HyperDimState { int unison = 4; float detune = 0.5f, hyperMix = 0.5f, dimSize = 0.5f, dimMix = 0.0f; bool classic = false; };

struct HyperDimTap
{
    float centerMs = 0.0f, excursionMs = 0.0f;
    float gain[2] = {};
};

struct HyperDimTaps
{
    using DSP = synthyboy::fx::HyperDimension;
    float dry = 1.0f;
    int voices = 0;
    std::array<HyperDimTap, DSP::kMaxUnison> hyper;
    std::array<HyperDimTap, DSP::kDimensionTaps> dimension;
};

/** Nominal tap times, signed channel gains and Hyper's delay excursion on a common time axis.
    This is the native mono-input tap layout, not a live waveform or the classic imported variant.
    Gains are relative to a unit mono input and precede level and rack gain compensation.
    Dimension's slow amplitude modulation is omitted: nominal gains are its centre values. */
inline HyperDimTaps hyperDimTaps (const HyperDimState& s) noexcept
{
    using DSP = HyperDimTaps::DSP;
    HyperDimTaps taps {};
    const float hm = std::clamp (s.hyperMix, 0.0f, 1.0f);
    const float dm = std::clamp (s.dimMix, 0.0f, 1.0f);
    const float size = std::clamp (s.dimSize, 0.0f, 1.0f);
    const float excursionMs = DSP::voiceExcursionSeconds (std::clamp (s.detune, 0.0f, 1.0f)) * 1000.0f;
    taps.dry = 1.0f - hm; // Dimension adds to, rather than crossfades, the Hyper output.
    taps.voices = std::clamp (s.unison, 0, DSP::kMaxUnison);
    const float norm = DSP::voiceNorm (taps.voices);
    for (int v = 0; v < taps.voices; ++v)
    {
        const auto pan = DSP::voicePanGains (v, taps.voices);
        auto& tap = taps.hyper[v];
        tap.centerMs = DSP::voiceCenterSeconds (v, taps.voices) * 1000.0f;
        tap.excursionMs = excursionMs;
        tap.gain[0] = pan[0] * norm * hm;
        tap.gain[1] = pan[1] * norm * hm;
    }
    for (int k = 0; k < DSP::kDimensionTaps; ++k)
    {
        auto& tap = taps.dimension[k];
        tap.centerMs = DSP::dimensionDelaySeconds (k, size) * 1000.0f;
        const int channel = k / 2;
        const float sign = (k == 0 || k == 3) ? 1.0f : -1.0f;
        tap.gain[channel] = sign * DSP::kDimensionTapGain * dm;
    }
    return taps;
}

inline void drawHyperDim (Pen& p, gpu::SceneBuilder&, const Rect& plot, const HyperDimState& s)
{
    const theme::Look& T = theme::L();
    if (s.classic)
    {
        p.textCentered (plot, "IMPORTED HYPER/DIMENSION: MODEL UNAVAILABLE", T.fLabel, p.c (T.textDim, 255), T.fMin, T.faceLabel);
        return;
    }
    const bool captions = plot.w >= 200 && plot.h >= 80 && T.fSmall > 0.0f;
    const int labelW = captions ? std::min (plot.w / 6, 2 * static_cast<int> (T.fSmall)) : 0;
    const int labelH = captions ? std::min (plot.h / 4, static_cast<int> (T.fSmall * 1.4f)) : 0;
    const float pad = std::max (T.curve, T.hair);
    const float left = static_cast<float> (plot.x + labelW) + pad;
    const float right = static_cast<float> (plot.right()) - pad;
    const float top = static_cast<float> (plot.y + labelH) + pad;
    const float bottom = static_cast<float> (plot.bottom() - labelH) - pad;
    if (right <= left || bottom <= top)
        return;

    constexpr float spanMs = 40.0f;
    const auto xOf = [&] (float ms) { return left + std::clamp (ms / spanMs, 0.0f, 1.0f) * (right - left); };
    const float laneH = (bottom - top) * 0.5f;
    const float amplitudeH = laneH * 0.43f;
    const auto yOf = [&] (int c) { return top + (static_cast<float> (c) + 0.5f) * laneH; };
    for (int c = 0; c < 2; ++c)
    {
        const float y = yOf (c);
        p.line (left, y, right, y, T.hair, p.c (T.grid, 160));
        if (captions)
            p.textCentered ({ plot.x, static_cast<int> (y - labelH * 0.5f), labelW, labelH },
                            c == 0 ? "L" : "R", T.fSmall, p.c (T.textDim, 255), T.fMin, T.faceSmall);
    }
    for (int k = 0; k <= 4; ++k)
    {
        const float x = xOf (10.0f * static_cast<float> (k));
        p.line (x, top, x, bottom, T.hair, p.c (T.grid, 80));
        if (captions)
        {
            constexpr const char* labels[] = { "0", "10", "20", "30", "40 ms" };
            const int w = std::max (1, std::min (labelW * 2, static_cast<int> ((right - left) / 4.0f)));
            const int labelX = std::clamp (static_cast<int> (x) - w / 2, plot.x, plot.right() - w);
            p.textCentered ({ labelX, plot.bottom() - labelH, w, labelH }, labels[k],
                            T.fSmall, p.c (T.textDim, 255), T.fMin, T.faceSmall);
        }
    }
    if (captions)
    {
        const int mid = plot.x + plot.w / 2;
        p.textLeft ({ plot.x, plot.y, mid - plot.x, labelH }, "HYPER", T.fSmall, p.c (T.flow[0], 255), T.fMin, T.faceSmall);
        p.textRight ({ mid, plot.y, plot.right() - mid, labelH }, "DIMENSION", T.fSmall, p.c (T.flow[2], 255), T.fMin, T.faceSmall);
    }

    const auto drawTap = [&] (const HyperDimTap& tap, int c, uint32_t col) {
        const float gain = tap.gain[c];
        if (std::fabs (gain) < 1.0e-6f)
            return; // A zero mix or a hard-panned opposite channel has no tap.
        const float x = xOf (tap.centerMs);
        const float base = yOf (c);
        const float tip = base - gain * amplitudeH;
        p.line (x, base, x, tip, T.curve, p.c (col, 255));
        if (tap.excursionMs > 0.0f)
            p.line (xOf (tap.centerMs - tap.excursionMs), tip,
                    xOf (tap.centerMs + tap.excursionMs), tip, T.hair, p.c (col, 205));
    };
    const HyperDimTaps taps = hyperDimTaps (s);
    const HyperDimTap dry { 0.0f, 0.0f, { taps.dry, taps.dry } };
    for (int c = 0; c < 2; ++c)
    {
        drawTap (dry, c, T.textFaint);
        for (int v = 0; v < taps.voices; ++v)
            drawTap (taps.hyper[v], c, T.flow[0]);
        for (const auto& tap : taps.dimension)
            drawTap (tap, c, T.flow[2]);
    }
}

}}} // namespace synthyboy_mpc::ui::fxdisp

// SynthyBoy - MPC plugin-drawn layer: native Chorus delay motion and frozen response.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>

#include "common.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct ChorusState
{
    int voices = 4;
    float rateHz = 0.4f, depth = 0.5f, feedback = 0.4f, delay1Ms = 2.0f, delay2Ms = 8.0f, cutoffHz = 260.0f, spread = 1.0f, mix = 0.5f;
    float sampleRate = 48000.0f; bool classic = false;
};

/** Native FX sync divisions: 0 freezes, 8 is a quarter note. */
inline float chorusRateHz (float freeHz, int sync, int division, double bpm) noexcept
{
    if (sync == 0)
        return freeHz;
    const float r = division == 0 ? 0.0f : static_cast<float> (bpm / 60.0) * std::ldexp (1.0f, std::clamp (division, 0, 12) - 8);
    return sync == 2 ? r * (1.0f / 1.5f) : (sync == 3 ? r * 1.5f : r);
}

/** The native Chorus::process delay parameter, before its extra read-before-write sample.
    A voice is a pair of A/B delay taps in each channel. Outer pairs move their
    base times towards the mean; each has its own LFO offset. */
inline float chorusDelaySamples (const ChorusState& s, int voice, int tap, int channel, float cycle) noexcept
{
    const int v = std::clamp (s.voices, 1, 4);
    const float sr = std::max (s.sampleRate, 8000.0f);
    const float t = v > 1 ? static_cast<float> (voice) / static_cast<float> (v - 1) : 0.0f;
    const float base = (tap == 0 ? s.delay1Ms : s.delay2Ms) * 0.001f;
    const float avg = 0.5f * (s.delay1Ms * 0.001f + s.delay2Ms * 0.001f);
    float phase = cycle + (channel == 1 ? 0.25f : 0.0f) + (tap == 1 ? 0.5f : 0.0f) + 0.25f * static_cast<float> (voice) / static_cast<float> (v);
    phase -= std::floor (phase);
    const float mod = 1.0f + 0.5f * std::sin (2.0f * kPi * phase);
    const float baseDelay = base + (avg - base) * t;
    const float d = mod * 0.03f * std::clamp (s.depth, 0.0f, 1.0f) + baseDelay;
    return std::clamp (d * sr, 3.0f, 0.08f * sr);
}

/** Frozen native small-signal response with each cubic delay in its own band-filtered feedback loop.
    No imported variant, level/makeup, moving LFO, or nonlinear feedback limiter. */
struct ChorusResponse
{
    using C = std::complex<double>;
    struct Tap
    {
        int whole = 0;
        double w[4] = {};
    };

    double sr, aHi, aLo, gain, feedback, wet, dry;
    Tap taps[8];
    int count = 0;

    explicit ChorusResponse (const ChorusState& s, int channel, float cycle = 0.125f) noexcept
    {
        sr = std::max (s.sampleRate, 8000.0f);
        const int voices = std::clamp (s.voices, 1, 4);
        const float spread = std::clamp (s.spread, 0.0f, 1.0f) * 96.0f;
        const float nyq = static_cast<float> (sr) * 0.4535f;
        const float hi = std::clamp (s.cutoffHz * std::exp2 (spread / 12.0f), 1.0f, nyq);
        const float lo = std::clamp (s.cutoffHz * std::exp2 (-spread / 12.0f), 1.0f, nyq);
        const auto coefficient = [this] (float hz)
        {
            const float fs = static_cast<float> (sr);
            return 1.0f - std::exp (-2.0f * kPi * std::min (hz, fs * 0.45f) / fs);
        };
        aHi = coefficient (hi);
        aLo = coefficient (lo);
        gain = lo / hi + 1.0f;
        feedback = std::clamp (s.feedback, -0.95f, 0.95f);
        const float angle = 0.5f * kPi * std::clamp (s.mix, 0.0f, 1.0f);
        dry = std::cos (angle);
        wet = std::sin (angle) * 0.53f / std::sqrt (static_cast<float> (voices));
        for (int voice = 0; voice < voices; ++voice)
            for (int tap = 0; tap < 2; ++tap)
            {
                const double samples = chorusDelaySamples (s, voice, tap, channel, cycle);
                Tap& d = taps[count++];
                d.whole = static_cast<int> (samples);
                const double t = samples - d.whole, t2 = t * t, t3 = t2 * t;
                d.w[0] = -0.5 * t + t2 - 0.5 * t3;
                d.w[1] = 1.0 - 2.5 * t2 + 1.5 * t3;
                d.w[2] = 0.5 * t + 2.0 * t2 - 1.5 * t3;
                d.w[3] = -0.5 * t2 + 0.5 * t3;
            }
    }

    C response (float hz) const noexcept
    {
        if (wet == 0.0)
            return C (1.0);
        const double omega = 2.0 * 3.14159265358979323846 * std::clamp (static_cast<double> (hz), 0.0, 0.5 * sr) / sr;
        const C z = std::polar (1.0, -omega);
        const C high = aHi / (1.0 - (1.0 - aHi) * z);
        const C low = aLo / (1.0 - (1.0 - aLo) * z);
        const C band = gain * high * (1.0 - low);
        C sum (0.0);
        for (int i = 0; i < count; ++i)
        {
            const Tap& d = taps[i];
            const C delayed = std::polar (1.0, -omega * d.whole) * (d.w[0] + z * (d.w[1] + z * (d.w[2] + z * d.w[3])));
            const C loop = delayed * band;
            sum += loop / (1.0 - feedback * loop);
        }
        // Equal corner frequencies (zero spread) still produce a bandpass:
        // the low-pass cascade is followed by subtraction, not a brickwall.
        return dry + wet * sum;
    }
};

/** Top: actual delay trajectories, separated by channel. Bottom: log-frequency
    response at a fixed representative sweep phase, not a live spectrum. */
inline void drawChorus (Pen& p, gpu::SceneBuilder& sb, const Rect&, const Rect& plot, const ChorusState& s, int points)
{
    const theme::Look& T = theme::L();
    if (s.classic)
    {
        p.textCentered (plot, "IMPORTED CHORUS: MODEL UNAVAILABLE", T.fLabel, p.c (T.textDim, 255), T.fMin, T.faceLabel);
        return;
    }
    const int n = std::clamp (points, 32, static_cast<int> (gpu::kMaxCurve));
    const int voices = std::clamp (s.voices, 1, 4);
    const float rate = std::max (s.rateHz, 0.0f);
    // Keep at most four cycles visible at fast synced rates, with the time
    // span identified in seconds. A slow sweep moves only a little in one second.
    const float span = rate > 4.0f ? 4.0f / rate : 1.0f;
    const int labelH = std::max (1, static_cast<int> (std::ceil (T.fSmall)) + T.gap / 2);
    const int gutter = std::max (T.pad, static_cast<int> (T.fSmall * 4.0f));
    const int half = (plot.h - T.gap) / 2;
    const int chartW = plot.w - gutter;
    const Rect motion { plot.x + gutter, plot.y + labelH, chartW, half - 2 * labelH };
    const Rect spectrum { motion.x, plot.y + half + T.gap + labelH, chartW, plot.h - half - T.gap - 2 * labelH };
    if (motion.w < 1 || motion.h < 1 || spectrum.h < 1)
        return;

    char label[48];
    std::snprintf (label, sizeof label, "DELAY  |  %.2f Hz  |  %d PAIRS", static_cast<double> (rate), voices);
    const int legendW = std::max (1, static_cast<int> (T.fSmall * 2.0f));
    p.textLeft ({ plot.x, plot.y, std::max (1, plot.w - 2 * legendW), labelH }, label, T.fSmall, p.c (T.textDim, 255), 8.0f, T.faceSmall);
    p.textRight ({ plot.right() - 2 * legendW, plot.y, legendW, labelH }, "L", T.fSmall, p.c (T.flow[0], 255), 8.0f, T.faceSmall);
    p.textRight ({ plot.right() - legendW, plot.y, legendW, labelH }, "R", T.fSmall, p.c (T.flow[2], 255), 8.0f, T.faceSmall);

    // The highest possible tap at the displayed settings fixes a meaningful
    // 20/40/80 ms scale rather than normalizing each individual ribbon.
    const float limit = std::max (s.delay1Ms, s.delay2Ms) + 45.0f * std::clamp (s.depth, 0.0f, 1.0f) + 1000.0f / std::max (s.sampleRate, 8000.0f);
    const float rangeMs = limit <= 20.0f ? 20.0f : (limit <= 40.0f ? 40.0f : 80.0f);
    std::snprintf (label, sizeof label, "%.0f ms", static_cast<double> (rangeMs));
    p.textRight ({ plot.x, motion.y, gutter, labelH }, label, T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    p.textRight ({ plot.x, motion.bottom() - labelH, gutter, labelH }, "0", T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    p.textLeft ({ motion.x, motion.bottom(), motion.w / 2, labelH }, "0 s", T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    std::snprintf (label, sizeof label, "%.2f s", static_cast<double> (span));
    p.textRight ({ motion.x + motion.w / 2, motion.bottom(), motion.w / 2, labelH }, label, T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    drawSubtleGrid (p, motion, 4, 4);

    float rows[gpu::kMaxCurve];
    const float sr = std::max (s.sampleRate, 8000.0f);
    for (int channel = 1; channel >= 0; --channel)
        for (int voice = voices - 1; voice >= 0; --voice)
            for (int tap = 0; tap < 2; ++tap)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float t = span * static_cast<float> (i) / static_cast<float> (n - 1);
                    const float delayMs = 1000.0f * (1.0f + chorusDelaySamples (s, voice, tap, channel, 0.125f + t * rate)) / sr;
                    rows[i] = motion.bottom() - std::clamp (delayMs / rangeMs, 0.0f, 1.0f) * motion.h;
                }
                sb.curve (rows, n, motion.x, motion.w);
                sb.stroke (T.curveBack, p.c (T.flow[channel == 0 ? 0 : 2], voice == 0 ? 235 : 145));
            }

    p.textLeft ({ plot.x, spectrum.y - labelH, plot.w, labelH }, "NATIVE RESPONSE  |  FIXED PHASE", T.fSmall, p.c (T.textDim, 255), 8.0f, T.faceSmall);
    p.textRight ({ plot.x, spectrum.y, gutter, labelH }, "+12 dB", T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    p.textRight ({ plot.x, spectrum.bottom() - labelH, gutter, labelH }, "-36 dB", T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    p.textLeft ({ spectrum.x, spectrum.bottom(), spectrum.w / 2, labelH }, "20 Hz", T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    const float maxHz = std::min (20000.0f, sr * 0.5f);
    std::snprintf (label, sizeof label, "%.0f kHz", static_cast<double> (maxHz * 0.001f));
    p.textRight ({ spectrum.x + spectrum.w / 2, spectrum.bottom(), spectrum.w / 2, labelH }, label, T.fSmall, p.c (T.textFaint, 255), 8.0f, T.faceSmall);
    drawSubtleGrid (p, spectrum, 6, 4);
    for (int channel = 1; channel >= 0; --channel)
    {
        const ChorusResponse response (s, channel);
        for (int i = 0; i < n; ++i)
        {
            const float f = 20.0f * std::pow (maxHz / 20.0f, static_cast<float> (i) / static_cast<float> (n - 1));
            const double db = 20.0 * std::log10 (std::max (std::abs (response.response (f)), 1.0e-6));
            rows[i] = spectrum.bottom() - static_cast<float> (std::clamp ((db + 36.0) / 48.0, 0.0, 1.0)) * spectrum.h;
        }
        sb.curve (rows, n, spectrum.x, spectrum.w);
        sb.stroke (T.curve, p.c (T.flow[channel == 0 ? 0 : 2], channel == 0 ? 255 : 190));
    }
}

}}} // namespace synthyboy_mpc::ui::fxdisp

// SynthyBoy - MPC plugin-drawn layer: nominal reverb decay targets and native early-reflection timing.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

#include "common.h"
#include "synthyboy/reverb_model.h"

namespace synthyboy_mpc { namespace ui { namespace fxdisp {

struct ReverbState
{
    float predelayMs = 0.0f, decayMs = 1500.0f, dampDb = -1.0f, size = 0.5f, mix = 0.25f;
    float erSize = 0.5f, feedback = 0.5f, lowDampDb = 0.0f, lowCutHz = 20.0f, sampleRate = 48000.0f;
    int type = 0, room = 2;
    bool classic = false;
};

/** Nominal, relative wet decay target, not a sampled impulse response. The high/low shelf
    asymptotes are estimated from damping per average circulation through the native tank;
    diffusion, interpolation and moving taps change the actual spectrum and waveform. */
struct ReverbTailTarget
{
    float predelayMs = 0.0f, onsetMs = 0.0f, decayMs = 100.0f, loopMs = 100.0f, wet = 0.0f;
    float lowDbPerLoop = 0.0f, highDbPerLoop = 0.0f;
    float erScale = 1.0f, erLevel = 0.0f;
    bool supported = true, hallClassic = false;

    explicit ReverbTailTarget (const ReverbState& s) noexcept
    {
        namespace rm = synthyboy::synth::reverbmodel;
        const int type = std::clamp (s.type, 0, 5);
        const float size = std::clamp (s.size, 0.0f, 1.0f);
        const float angle = 0.5f * kPi * std::clamp (s.mix, 0.0f, 1.0f);
        wet = std::sin (angle);
        // Relative to the full-wet level of the selected network; Classic Mix squares sine.
        if (s.classic)
            wet *= wet;
        supported = !(s.classic && type == 3); // imported Vintage uses a separate tank and Feedback, not Decay
        hallClassic = s.classic && type == 2;
        predelayMs = std::clamp (s.predelayMs, 0.0f, 300.0f);
        decayMs = 1000.0f * rm::decaySeconds (type, s.decayMs * 0.001f, std::clamp (s.feedback, 0.0f, 1.0f));
        const float scale = rm::coreScale (size, false);
        if (hallClassic)
        {
            // The imported Hall is fitted to the 30 dB fall below the note-off level.
            // Express that target on the common -60 dB axis, without adding native shelf damping twice.
            decayMs = 2000.0f * rm::classicHallT30 (size, s.decayMs * 0.001f, s.lowCutHz, s.dampDb);
            return;
        }
        if (type == 0)
        {
            const float m = 1000.0f / 44100.0f * rm::fdnScale (size);
            // FDN input enters the fixed all-pass bank; Size only rescales the feedback lines.
            const float sr = std::max (s.sampleRate, 8000.0f);
            int apScale = 1;
            while (static_cast<float> (apScale) < sr / 44100.0f && apScale < 64) apScale <<= 1;
            onsetMs = static_cast<float> (*std::min_element (std::begin (rm::kFdnAllpass), std::end (rm::kFdnAllpass)) * apScale) * 1000.0f / sr;
            float total = 0.0f;
            for (float d : rm::kFdnLengths) total += d;
            loopMs = total * m / 16.0f;
        }
        else if (type == 1)
        {
            onsetMs = 1000.0f * rm::kPlateOutL[0] / 29761.0f * scale;
            loopMs = 500.0f * (rm::plateLoopSeconds (0, scale) + rm::plateLoopSeconds (1, scale));
            if (s.classic) decayMs *= 0.75f;
        }
        else if (type == 3)
        {
            const float m = 1000.0f / 44100.0f * scale;
            onsetMs = static_cast<float> (rm::kVintageComb[0]) * m;
            float total = 0.0f;
            for (int d : rm::kVintageComb) total += static_cast<float> (d) + 11.5f; // right bank adds 23 samples
            loopMs = total * m / 8.0f;
        }
        else
        {
            float base[8];
            if (type == 4) rm::roomDelaysSeconds (s.room, base);
            else for (int k = 0; k < 8; ++k)
                base[k] = (type == 5 ? rm::kBasin[k] : rm::kHall[k]) * 0.001f;
            onsetMs = 500.0f;
            float total = 0.0f;
            for (int k = 0; k < 8; ++k)
            {
                const float delayMs = std::clamp (base[k] * scale * 1000.0f, 4000.0f / std::max (s.sampleRate, 8000.0f), 500.0f);
                onsetMs = std::min (onsetMs, delayMs);
                total += delayMs + (type == 5 ? rm::kApBasin[k] : (type == 2 ? rm::kApHall[k] : 0.5f * rm::kApHall[k]));
            }
            loopMs = total / 8.0f;
        }
        lowDbPerLoop = std::clamp (s.lowDampDb, -24.0f, 0.0f);
        highDbPerLoop = 20.0f * std::log10 (std::max (1.0e-6f, std::abs (rm::highShelfGain (type, s.room, s.dampDb))));
        // The FDN has no separate ER bank.
        erLevel = type == 0 ? 0.0f : rm::earlyReflectionLevel (type, s.room, s.classic);
        erScale = rm::earlyReflectionScale (std::clamp (s.erSize, 0.0f, 1.0f));
    }

    float tailStartMs() const noexcept { return predelayMs + onsetMs; }
    float spanMs() const noexcept
    {
        // A labelled adaptive linear axis keeps both short rooms and long ambient tails readable.
        return std::max (300.0f, tailStartMs() + decayMs);
    }
    float db (float ms, int band = 0) const noexcept
    {
        if (!supported || wet <= 0.0f || ms < tailStartMs()) return -120.0f;
        const float t = ms - tailStartMs();
        const float perLoop = band < 0 ? lowDbPerLoop : (band > 0 ? highDbPerLoop : 0.0f);
        return 20.0f * std::log10 (wet) - 60.0f * t / decayMs + perLoop * t / loopMs;
    }
    float earlyMs (int channel, int k) const noexcept
    {
        namespace rm = synthyboy::synth::reverbmodel;
        return predelayMs + (channel == 0 ? rm::kErL[k] : rm::kErR[k]) * erScale;
    }
};

inline void drawReverb (Pen& p, gpu::SceneBuilder&, const Rect&, const Rect& plot, const ReverbState& s)
{
    namespace rm = synthyboy::synth::reverbmodel;
    const theme::Look& T = theme::L();
    const ReverbTailTarget m (s);
    const auto textCol = p.c (T.textDim, 255);
    if (!m.supported)
    {
        p.textCentered (plot, "IMPORTED VINTAGE: TAIL MODEL UNAVAILABLE", T.fLabel, textCol, T.fMin, T.faceLabel);
        return;
    }
    const int labelH = std::max (1, static_cast<int> (std::ceil (std::max (T.fLabel, T.fSmall))) + std::max (0, T.gap));
    const int labelW = std::max (1, static_cast<int> (std::ceil (2.5f * T.fSmall)) + std::max (0, T.pad));
    const int timeLabelW = std::max (1, static_cast<int> (std::ceil (5.0f * T.fSmall)) + std::max (0, T.pad));
    const Rect g { plot.x + labelW, plot.y + 2 * labelH, plot.w - labelW, plot.h - 3 * labelH };
    if (g.w < timeLabelW || g.h < labelH) return;
    const bool legend = !m.hallClassic && plot.w >= 9 * labelW;
    p.textLeft ({ plot.x, plot.y, plot.w - (legend ? 3 * labelW : 0), labelH }, m.hallClassic ? "HALL FALL TARGET (WET dB)" : "WET DECAY (dB) / ER TAPS", T.fLabel, textCol, T.fMin, T.faceLabel);
    if (legend)
    {
        p.textCentered ({ plot.right() - 3 * labelW, plot.y, labelW, labelH }, "LOW", T.fSmall, p.c (T.flow[1], 255), T.fMin, T.faceSmall);
        p.textCentered ({ plot.right() - 2 * labelW, plot.y, labelW, labelH }, "MID", T.fSmall, p.c (T.flow[0], 255), T.fMin, T.faceSmall);
        p.textCentered ({ plot.right() - labelW, plot.y, labelW, labelH }, "HIGH", T.fSmall, p.c (T.flow[3], 255), T.fMin, T.faceSmall);
    }
    const float span = m.spanMs();
    const auto x = [&] (float ms) { return static_cast<float> (g.x) + std::clamp (ms / span, 0.0f, 1.0f) * g.w; };
    const auto y = [&] (float db) { return static_cast<float> (g.bottom()) - std::clamp ((db + 60.0f) / 60.0f, 0.0f, 1.0f) * g.h; };
    for (int level = 0; level >= -60; level -= 30)
    {
        const float yy = y (static_cast<float> (level));
        char label[12];
        std::snprintf (label, sizeof label, "%d", level);
        p.textRight ({ plot.x, static_cast<int> (yy) - labelH / 2, std::max (1, labelW - T.gap), labelH }, label, T.fSmall, textCol, T.fMin, T.faceSmall);
        p.line (static_cast<float> (g.x), yy, static_cast<float> (g.right()), yy, T.hair, p.c (T.grid, 160));
    }
    const int ticks = g.w >= 3 * timeLabelW ? 2 : 1;
    for (int i = 0; i <= ticks; ++i)
    {
        const float time = span * static_cast<float> (i) / static_cast<float> (ticks);
        const int center = static_cast<int> (x (time));
        char label[20];
        if (span >= 1000.0f) std::snprintf (label, sizeof label, "%.2fs", time * 0.001f);
        else std::snprintf (label, sizeof label, "%.0fms", time);
        const int left = std::clamp (center - timeLabelW / 2, g.x, std::max (g.x, g.right() - timeLabelW));
        p.textCentered ({ left, g.bottom(), std::min (timeLabelW, g.w), labelH }, label, T.fSmall, textCol, T.fMin, T.faceSmall);
        if (i < ticks && i > 0)
            p.line (static_cast<float> (center), static_cast<float> (g.y), static_cast<float> (center), static_cast<float> (g.bottom()), T.hair, p.c (T.grid, 100));
    }
    // Draw only the wet portion. At zero MIX there is no wet curve or reflection marker.
    if (m.wet <= 0.001f) return;
    if (m.erLevel > 0.0f)
    {
        for (int channel = 0; channel < 2; ++channel)
            for (int k = 0; k < 6; ++k)
            {
                const float ms = m.earlyMs (channel, k);
                if (ms > span) continue;
                // Tap gain relative to full wet, not an absolute audio level (the input filters, stereo width
                // and tank output have different reference scales).
                const float amp = m.wet * 0.5f * m.erLevel * std::abs (rm::kErG[k]);
                if (amp <= 0.001f) continue;
                const float xx = x (ms);
                p.line (xx, static_cast<float> (g.bottom()), xx, y (20.0f * std::log10 (std::max (1.0e-6f, amp))),
                        T.hair, p.c (T.flow[2], 200));
            }
    }
    const auto curve = [&] (int band, uint32_t col)
    {
        const float begin = m.tailStartMs();
        const float end = std::min (span, begin + m.decayMs);
        const float y0 = y (m.db (begin, band)), y1 = y (m.db (end, band));
        // All targets are straight in dB. Clip at -60 dB before drawing; no curve is invented beyond it.
        const float slope = (m.db (end, band) - m.db (begin, band)) / std::max (end - begin, 1.0f);
        const float visibleEnd = slope < 0.0f ? std::clamp (begin + (-60.0f - m.db (begin, band)) / slope, begin, end) : end;
        if (visibleEnd > begin)
            p.line (x (begin), y0, x (visibleEnd), visibleEnd < end ? static_cast<float> (g.bottom()) : y1, band == 0 ? T.curve : T.curveBack, p.c (col, 255));
    };
    if (m.lowDbPerLoop < -0.01f) curve (-1, T.flow[1]);
    if (m.highDbPerLoop < -0.01f) curve (1, T.flow[3]);
    curve (0, T.flow[0]);
}

}}} // namespace synthyboy_mpc::ui::fxdisp

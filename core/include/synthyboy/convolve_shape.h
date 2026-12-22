// SynthyBoy - Convolve's parameter-to-IR-shaping law, shared by the engine and display.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace synthyboy::fx
{
inline constexpr int kConvolveMaxIrFrames = 524288;
inline constexpr double kConvolvePi = 3.14159265358979323846;

struct ConvolveShape
{
    float size = 1.0f, attack = 0.0f, decay = 0.0f;
};

/** The quantised shaping key. The size is used unquantised when deriving the native decay time. */
inline ConvolveShape convolveShape (float sizeKnob, float attackMs, float decayKnob, float sourceSeconds, bool classic) noexcept
{
    sizeKnob = std::clamp (sizeKnob, 0.0f, 1.0f);
    decayKnob = std::clamp (decayKnob, 0.0f, 1.0f);
    ConvolveShape p;
    // The source law's stretch factor 5 ^ ((knob - 50) / 50) follows the measured impulse duration.
    p.size = classic ? std::pow (5.0f, (sizeKnob * 100.0f - 50.0f) / 50.0f) : 0.25f * std::pow (16.0f, sizeKnob);
    p.attack = attackMs * 0.001f;
    if (decayKnob < 0.9999f)
        p.decay = classic ? decayKnob * 40.0f : std::max (0.01f, decayKnob * sourceSeconds * p.size);
    // Keep the relative 0.005 % source-law steps and absolute 1/200 native-law steps.
    p.size = classic ? std::exp (std::round (std::log (p.size) / 0.00005f) * 0.00005f) : std::round (p.size * 200.0f) / 200.0f;
    p.attack = std::round (p.attack * 1000.0f) / 1000.0f;
    p.decay = std::round (p.decay * 100.0f) / 100.0f;
    return p;
}

inline int convolveTargetFrames (int rawFrames, double rawRate, double sampleRate, float size, bool classic) noexcept
{
    if (rawFrames <= 0 || rawRate <= 0.0 || sampleRate <= 0.0)
        return 0;
    const float factor = classic ? std::clamp (size, 0.1f, 10.0f) : std::clamp (size, 0.25f, 4.0f);
    const double ratio = (rawRate / sampleRate) / static_cast<double> (factor);
    return static_cast<int> (std::clamp (std::round (static_cast<double> (std::min (rawFrames, kConvolveMaxIrFrames)) / ratio), 1.0,
                                         static_cast<double> (kConvolveMaxIrFrames)));
}

/** The gain-envelope display model: scalar attack and decay applied to the stretched IR, then IR gain
    and the wet coefficient. This is not the selected waveform, and deliberately excludes the time-varying
    damp filter, tone filter, minimum-phase conversion, peak normalisation and output LEVEL trim. */
struct ConvolveGainEnvelope
{
    int frames = 0, attackFrames = 0, predelayFrames = 0, peakFrame = 0;
    double sampleRate = 48000.0, decayPerFrame = 0.0, wetGain = 0.0;
    bool classic = false;

    ConvolveGainEnvelope (int rawFrames, double rawRate, double sr, const ConvolveShape& shape, float predelayMs,
                          float irGainDb, float mix, bool classicLaw, bool classicMix) noexcept
        : sampleRate (sr > 0.0 ? sr : 48000.0), classic (classicLaw)
    {
        frames = convolveTargetFrames (rawFrames, rawRate, sampleRate, shape.size, classic);
        attackFrames = std::min (frames, static_cast<int> (std::round (std::max (0.0f, shape.attack) * sampleRate)));
        predelayFrames = static_cast<int> (std::round (std::clamp (static_cast<double> (predelayMs) * 0.001, 0.0, 2.0) * sampleRate));
        if (shape.decay > 0.0f)
            decayPerFrame = (classic ? 6.907755278982137 : 3.0)
                            / (std::max (classic ? 0.0005 : 0.001, static_cast<double> (shape.decay)) * sampleRate);
        // The attack x exponential is unimodal, including the zero-attack / full-decay edges.
        double peak = attackFrames;
        if (decayPerFrame > 0.0 && attackFrames > 0)
            peak = classic ? std::min (peak, 0.6 / decayPerFrame)
                           : (2.0 * attackFrames / kConvolvePi) * std::atan (kConvolvePi / (attackFrames * decayPerFrame));
        peakFrame = predelayFrames + std::clamp (static_cast<int> (std::round (peak)), 0, std::max (0, frames - 1));
        wetGain = std::sin (std::clamp (static_cast<double> (mix), 0.0, 1.0) * kConvolvePi * 0.5);
        if (classicMix)
            wetGain *= wetGain;
        wetGain *= std::pow (10.0, std::clamp (static_cast<double> (irGainDb), -40.0, 24.0) / 20.0);
    }

    double lengthSeconds() const noexcept { return (predelayFrames + frames) / sampleRate; }
    double atFrame (int outputFrame) const noexcept
    {
        const int i = outputFrame - predelayFrames;
        if (i < 0 || i >= frames || wetGain == 0.0)
            return 0.0;
        double attack = 1.0;
        if (i < attackFrames)
        {
            const double t = static_cast<double> (i) / attackFrames;
            attack = classic ? std::pow (t, 0.6) : 0.5 * (1.0 - std::cos (kConvolvePi * t));
        }
        return wetGain * attack * std::exp (-decayPerFrame * i);
    }

    /** Max gain in a display bin. A short IR or non-grid pre-delay cannot disappear between curve samples. */
    double maxInFrames (int first, int last) const noexcept
    {
        first = std::max (first, predelayFrames);
        last = std::min (last, predelayFrames + frames - 1);
        if (first > last)
            return 0.0;
        return std::max ({ atFrame (first), atFrame (last), atFrame (std::clamp (peakFrame, first, last)),
                           atFrame (std::clamp (peakFrame - 1, first, last)), atFrame (std::clamp (peakFrame + 1, first, last)) });
    }
};
} // namespace synthyboy::fx

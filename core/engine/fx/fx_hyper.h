// SynthyBoy - engine: classic Hyper chorus DSP path (stereo-independent multi-voice delay modulation).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "fx_dsp.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace synthyboy::synth
{

/** Stereo-independent multi-voice chorus and wide Dimension delay stage used for classic Hyper/Dimension imports.
    Unlike native HyperDimension (which sums input to mono and pans voices across channels), each
    Hyper channel processes through its own DelayLine so a hard-panned input stays on its side, and
    the Dimension stage sums the mono post-Hyper signal into two alternating-polarity pure-Side tap pairs (`L = -R`) whose gains rotate as cos and sin of a 0.455 Hz LFO that starts on the first audio sample.
    The Hyper voices follow the measured source law: delay is `1 sample + 0.2 ms * (1 + detune in percent) * triangle(phase)` (up to 20.2 ms and one sample at detune 100 %),
    advancing in double precision at `rate` Hz (per-voice L/R multipliers around `x^2` Hz from knob `x`) only once audio starts, from measured per-voice start phases (`kInitPhasesL/R`); the wet signal is `0.45 * input + 0.93 * sum of the voices` (1-pole 180 Hz HPF), crossfaded with `sin^2 / (1 - sin^2)`. */
class ClassicHyper
{
public:
    static constexpr int kMaxUnison = 7;

    void prepare (double sr)
    {
        sampleRate = sr > 8000.0 ? sr : 44100.0;
        const int capSamples = static_cast<int> (0.040 * sampleRate) + 16;
        line[0].prepare (capSamples);
        line[1].prepare (capSamples);
        const int dimCap = static_cast<int> (0.250 * sampleRate) + 16;
        dimLine.prepare (dimCap);
        voiceHp[0].design (Biquad::highpass, kVoiceHighPassHz, 0.70710678f, 0.0f, sampleRate);
        voiceHp[1].copyCoefficients (voiceHp[0]);
        reset();
    }

    void reset() noexcept
    {
        line[0].reset();
        line[1].reset();
        dimLine.reset();
        voiceHp[0].reset();
        voiceHp[1].reset();
        wetHpX[0] = wetHpX[1] = 0.0f;
        wetHpY[0] = wetHpY[1] = 0.0f;
        dimPhase = 0.75;
        retrigger();
        primed = false;
        started = false;
    }

    // Measured L/R triangle start phases (0..1) and per-voice relative LFO rate multipliers
    // from continuous white-noise deconvolution at unison counts 1..7.
    static constexpr std::array<float, kMaxUnison> kInitPhasesL = {
        0.1408f, 0.7298f, 0.3296f, 0.3081f, 0.8068f, 0.3745f, 0.1753f
    };
    static constexpr std::array<float, kMaxUnison> kInitPhasesR = {
        0.1314f, 0.2131f, 0.2919f, 0.8840f, 0.3558f, 0.4433f, 0.8246f
    };
    static constexpr std::array<double, kMaxUnison> kRateMultL = {
        0.9805, 1.0622, 0.8900, 1.29684, 0.70711, 1.54221, 0.59460
    };
    static constexpr std::array<double, kMaxUnison> kRateMultR = {
        1.0199, 0.9371, 1.1074, 0.77389, 1.41421, 0.64842, 1.68179
    };
    static constexpr float kDelayBaseMs = 0.2f;
    static constexpr float kDelayPerDetuneMs = 20.0f;
    static constexpr float kMinDelaySamples = 1.0f;
    static constexpr float kDryTap = 0.45f;
    static constexpr float kVoiceGain = 1.00f;
    static constexpr float kVoiceHighPassHz = 240.0f;
    // Dimension: two tap pairs (P, Q) of alternating polarity whose gains rotate as cos / sin of an LFO that starts at -90 degrees on the first audio sample
    static constexpr float kDimLfoHz = 0.4550f;
    static constexpr float kDimTapGain = 0.4765f;
    static constexpr float kDimP1Ms = 15.020f, kDimP1PerSize = 100.00f;
    static constexpr float kDimP2Ms = 20.9075f, kDimP2PerSize = 139.24f;
    static constexpr float kDimQ1Ms = 17.7225f, kDimQ1PerSize = 118.00f;
    static constexpr float kDimQ2Ms = 24.6675f, kDimQ2PerSize = 164.30f;

    // The start phase of every voice triangle is stored in the source preset (field `lfo`, one row of eight per channel); the voice delay starts at 1 - tri(stored), that is
    // tri(stored + 0.5). A negative entry keeps the built-in table.
    void setStartPhases (const float* left, const float* right) noexcept
    {
        for (size_t v = 0; v < static_cast<size_t> (kMaxUnison); ++v)
        {
            startL[v] = left[v] >= 0.0f ? static_cast<double> (left[v]) - std::floor (static_cast<double> (left[v])) + 0.5 : static_cast<double> (kInitPhasesL[v]);
            startR[v] = right[v] >= 0.0f ? static_cast<double> (right[v]) - std::floor (static_cast<double> (right[v])) + 0.5 : static_cast<double> (kInitPhasesR[v]);
            if (startL[v] >= 1.0 && left[v] >= 0.0f) startL[v] -= 1.0;
            if (startR[v] >= 1.0 && right[v] >= 0.0f) startR[v] -= 1.0;
        }
        if (!started)
            retrigger();
    }

    void retrigger() noexcept
    {
        phases = startL;
        phasesR = startR;
    }

    void set (float mix01, int unisonCount, float detune01, float rateHz,
              float dimMix01 = 0.0f, float dimSize01 = 0.0f) noexcept
    {
        mixTarget = std::clamp (mix01, 0.0f, 1.0f);
        unison = std::clamp (unisonCount, 0, kMaxUnison);
        detune = std::clamp (detune01, 0.0f, 1.0f);
        rate = std::clamp (rateHz, 0.0f, 20.0f);
        dimMixTarget = std::clamp (dimMix01, 0.0f, 1.0f);
        dimSize = std::clamp (dimSize01, 0.0f, 1.0f);
        if (!primed)
        {
            mixCur = mixTarget;
            dimMixCur = dimMixTarget;
            primed = true;
        }
    }

    void process (float* l, float* r, int n, int period) noexcept
    {
        if (n <= 0)
            return;

        const float sr = static_cast<float> (sampleRate);
        const float stepDen = static_cast<float> (std::max (period > 0 ? n : 1, 1));
        const float mixStep = (mixTarget - mixCur) / stepDen;
        const float dimStep = (dimMixTarget - dimMixCur) / stepDen;
        const bool hypActive = mixCur > 0.0f || mixTarget > 0.0f;
        const bool dimActive = dimMixCur > 0.0f || dimMixTarget > 0.0f;

        const double ppSamples = 0.001 * (static_cast<double> (kDelayBaseMs) + static_cast<double> (kDelayPerDetuneMs) * static_cast<double> (detune)) * sampleRate;
        const double baseInc = static_cast<double> (rate) / sampleRate;
        auto tri = [] (double ph) { ph -= std::floor (ph); return 1.0 - std::fabs (2.0 * ph - 1.0); };

        // Dimension pure-Side tap pairs P (dTap1, dTap2) and Q (dTap3, dTap4), measured over the full Dimension Size range
        const float dTap1 = 0.001f * (kDimP1Ms + kDimP1PerSize * dimSize) * sr;
        const float dTap2 = 0.001f * (kDimP2Ms + kDimP2PerSize * dimSize) * sr;
        const float dTap3 = 0.001f * (kDimQ1Ms + kDimQ1PerSize * dimSize) * sr;
        const float dTap4 = 0.001f * (kDimQ2Ms + kDimQ2PerSize * dimSize) * sr;
        const double dimInc = kDimLfoHz / sampleRate;

        for (int i = 0; i < n; ++i)
        {
            const float inL = l[i];
            const float inR = r[i];
            if (!started)
            {
                if (inL == 0.0f && inR == 0.0f) continue;
                started = true;
            }
            line[0].push (inL);
            line[1].push (inR);

            float hypL = 0.0f;
            float hypR = 0.0f;

            if (unison > 0)
            {
                for (int v = 0; v < unison; ++v)
                {
                    const size_t uv = static_cast<size_t> (v);
                    if (hypActive)
                    {
                        hypL += line[0].read (kMinDelaySamples + static_cast<float> (ppSamples * tri (phases[uv])));
                        hypR += line[1].read (kMinDelaySamples + static_cast<float> (ppSamples * tri (phasesR[uv])));
                    }
                    phases[uv] += baseInc * kRateMultL[uv];
                    phasesR[uv] += baseInc * kRateMultR[uv];
                    if (phases[uv] >= 2.0) phases[uv] -= 2.0;
                    if (phasesR[uv] >= 2.0) phasesR[uv] -= 2.0;
                }
                if (hypActive)
                {
                    hypL = kDryTap * inL + kVoiceGain * voiceHp[0].process (hypL);
                    hypR = kDryTap * inR + kVoiceGain * voiceHp[1].process (hypR);
                }
            }

            float outL = inL;
            float outR = inR;
            if (hypActive)
            {
                const float s = std::sin (0.5f * kPif * mixCur);
                const float wetG = s * s;
                const float dryG = 1.0f - wetG;
                outL = inL * dryG + hypL * wetG;
                outR = inR * dryG + hypR * wetG;
            }

            dimLine.push (0.5f * (outL + outR));
            if (dimActive)
            {
                const float pairP = dimLine.readCubic (std::max (dTap1, 1.0f)) - dimLine.readCubic (std::max (dTap2, 1.0f));
                const float pairQ = dimLine.readCubic (std::max (dTap3, 1.0f)) - dimLine.readCubic (std::max (dTap4, 1.0f));
                const double ang = 2.0 * 3.14159265358979323846 * dimPhase;
                const float dim = kDimTapGain * (static_cast<float> (std::cos (ang)) * pairP + static_cast<float> (std::sin (ang)) * pairQ) * dimMixCur;
                outL += dim;
                outR -= dim;
            }

            l[i] = outL;
            r[i] = outR;
            dimPhase += dimInc;
            if (dimPhase >= 1.0) dimPhase -= 1.0;
            mixCur += mixStep;
            dimMixCur += dimStep;
        }
        mixCur = mixTarget;
        dimMixCur = dimMixTarget;
    }

private:
    static constexpr std::array<double, kMaxUnison> widen (const std::array<float, kMaxUnison>& a) noexcept
    {
        std::array<double, kMaxUnison> out {};
        for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<double> (a[i]);
        return out;
    }
    DelayLine line[2];
    DelayLine dimLine;
    Biquad voiceHp[2];
    std::array<float, 2> wetHpX {};
    std::array<float, 2> wetHpY {};
    std::array<double, kMaxUnison> phases {};
    std::array<double, kMaxUnison> phasesR {};
    std::array<double, kMaxUnison> startL = widen (kInitPhasesL);
    std::array<double, kMaxUnison> startR = widen (kInitPhasesR);
    double sampleRate = 44100.0;
    float mixTarget = 0.0f;
    float mixCur = 0.0f;
    float dimMixTarget = 0.0f;
    float dimMixCur = 0.0f;
    float dimSize = 0.0f;
    double dimPhase = 0.75;   // cycles; 0.75 = -90 degrees
    float detune = 0.25f;
    float rate = 4.0f;
    int unison = 4;
    bool primed = false;
    bool started = false;
};

} // namespace synthyboy::synth

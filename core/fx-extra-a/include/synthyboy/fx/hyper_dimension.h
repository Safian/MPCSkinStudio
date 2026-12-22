// SynthyBoy - Hyper/Dimension effect (unison micro-delay chorus and 4-tap out-of-phase expander).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "dsp_utils.h"

namespace synthyboy::fx
{
class HyperDimension
{
public:
    static constexpr int kMaxUnison = 7;
    static constexpr int kDimensionTaps = 4;
    static constexpr float kDimensionTapGain = 0.5f;
    static constexpr float kDimensionAmplitudeMod = 0.12f;

    // Nominal delay layout shared by the signal path and the parameter display.
    static float voiceCenterSeconds (int voice, int count) noexcept
    {
        return 0.012f + 0.0025f * (static_cast<float> (voice) - static_cast<float> (count - 1) * 0.5f);
    }
    static float voiceExcursionSeconds (float detune) noexcept { return detune * 0.003f; }
    static float voiceNorm (int count) noexcept { return count > 0 ? 1.0f / std::sqrt (static_cast<float> (count)) : 0.0f; }
    static std::array<float, 2> voicePanGains (int voice, int count) noexcept
    {
        float pan = 0.0f;
        if (count > 1)
            pan = -1.0f + 2.0f * static_cast<float> (voice) / static_cast<float> (count - 1);
        const float angle = (pan + 1.0f) * (0.25f * kPi);
        return { std::cos (angle), std::sin (angle) };
    }
    static float dimensionDelaySeconds (int tap, float size) noexcept
    {
        constexpr float base[kDimensionTaps] = { 0.0050f, 0.0085f, 0.0125f, 0.0175f };
        constexpr float range[kDimensionTaps] = { 0.0120f, 0.0180f, 0.0150f, 0.0220f };
        return base[tap] + range[tap] * size;
    }

    struct Params
    {
        bool  enabled = true;
        float hyperRate = 1.0f;       // 0.05 .. 10.0 Hz
        int   hyperUnison = 4;        // 0 .. 7 (0 = off)
        float hyperDetune = 0.25f;    // 0.0 .. 1.0
        bool  hyperRetrig = false;    // note-on reset
        float hyperMix = 0.5f;        // 0.0 .. 1.0 (0 = 100% dry)
        float dimSize = 0.5f;         // 0.0 .. 1.0
        float dimMix = 0.5f;          // 0.0 .. 1.0 (0 = 100% dry)
        float levelDb = 0.0f;         // -24.0 .. +24.0 dB
    };

    HyperDimension() = default;

    void prepare (double sampleRate, int maxBlock);
    void reset() noexcept;
    void retrigger() noexcept;

    void setParams (const Params& p) noexcept { params_ = p; }
    const Params& params() const noexcept { return params_; }

    void process (float* l, float* r, int n) noexcept;

    int latency() const noexcept { return 0; }
    int tailSamples() const noexcept;
    float tailLength() const noexcept;

    /** The heap bytes of the delay buffer (one buffer serves every Hyper voice and every Dimension tap: they all hold the same mono input). */
    size_t memoryBytes() const noexcept { return buf_.size() * sizeof (float); }

private:
    Params params_;
    double sampleRate_ = 44100.0;
    int maxBlock_ = 512;

    // The mono input delay line every Hyper voice and every Dimension tap reads (they used to write eleven copies of it)
    std::vector<float> buf_;
    int wr_ = 0;
    int mask_ = 0;

    // Hyper voice LFOs
    std::array<float, kMaxUnison> hyperLfoPhases_ {};

    // Dimension LFO
    float dimLfoPhase_ = 0.0f;

    // Parameter smoothing targets
    float currentHyperMix_ = 0.5f;
    float currentDimMix_ = 0.5f;
    float currentLevel_ = 1.0f;
};

} // namespace synthyboy::fx

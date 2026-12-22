// SynthyBoy - Hyper/Dimension effect implementation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/fx/hyper_dimension.h"

#include <algorithm>
#include <cmath>

#include "synthyboy/fx/dsp_utils.h"

namespace synthyboy::fx
{
namespace
{
constexpr std::array<float, HyperDimension::kMaxUnison> kRateSpreads = {
    0.85f, 0.93f, 1.0f, 1.07f, 1.15f, 1.22f, 1.30f
};

struct CubicTap
{
    int dInt = 1;
    float frac = 0.0f;
};

inline CubicTap makeCubicTap (float delaySamples) noexcept
{
    if (delaySamples < 1.0f)
        delaySamples = 1.0f;
    const int dInt = static_cast<int> (delaySamples);
    return { dInt, delaySamples - static_cast<float> (dInt) };
}

inline float readCubicTap (const float* buf, int mask, int writeIdx, const CubicTap& tap) noexcept
{
    const int i0 = (writeIdx - 1 - tap.dInt) & mask;
    const int im1 = (i0 + 1) & mask;
    const int i1 = (i0 - 1) & mask;
    const int i2 = (i0 - 2) & mask;

    const float y_m1 = buf[im1];
    const float y_0  = buf[i0];
    const float y_1  = buf[i1];
    const float y_2  = buf[i2];

    const float c0 = y_0;
    const float c1 = 0.5f * (y_1 - y_m1);
    const float c2 = y_m1 - 2.5f * y_0 + 2.0f * y_1 - 0.5f * y_2;
    const float c3 = 0.5f * (y_2 - y_m1) + 1.5f * (y_0 - y_1);

    return ((c3 * tap.frac + c2) * tap.frac + c1) * tap.frac + c0;
}

inline float readCubicFromBuffer (const float* buf, int mask, int writeIdx, float delaySamples) noexcept
{
    return readCubicTap (buf, mask, writeIdx, makeCubicTap (delaySamples));
}
} // namespace

void HyperDimension::prepare (double sampleRate, int maxBlock)
{
    sampleRate_ = (sampleRate > 8000.0) ? sampleRate : 44100.0;
    maxBlock_ = (maxBlock > 0) ? maxBlock : 512;

    // Maximum delay: ~60ms
    const int minCapacity = static_cast<int> (0.070 * sampleRate_) + 32;
    int cap = 64;
    while (cap < minCapacity)
        cap <<= 1;

    mask_ = cap - 1;
    buf_.assign (static_cast<size_t> (cap), 0.0f);

    reset();
}

void HyperDimension::reset() noexcept
{
    std::fill (buf_.begin(), buf_.end(), 0.0f);
    wr_ = 0;

    dimLfoPhase_ = 0.0f;
    retrigger();

    currentHyperMix_ = params_.hyperMix;
    currentDimMix_ = params_.dimMix;
    currentLevel_ = dbToGain (params_.levelDb);
}

void HyperDimension::retrigger() noexcept
{
    for (int v = 0; v < kMaxUnison; ++v)
    {
        hyperLfoPhases_[static_cast<size_t> (v)] = kTwoPi * static_cast<float> (v) / static_cast<float> (kMaxUnison);
    }
}

int HyperDimension::tailSamples() const noexcept
{
    return static_cast<int> (0.060 * sampleRate_);
}

float HyperDimension::tailLength() const noexcept
{
    return 0.060f;
}

void HyperDimension::process (float* l, float* r, int n) noexcept
{
    if (n <= 0)
        return;

    if (! params_.enabled)
        return;

    const float targetHyperMix = std::clamp (params_.hyperMix, 0.0f, 1.0f);
    const float targetDimMix = std::clamp (params_.dimMix, 0.0f, 1.0f);
    const float targetLevel = (params_.levelDb == 0.0f) ? 1.0f : dbToGain (params_.levelDb);

    // Bypass check: if mix is 0 and level is unity (0 dB), output is bit-for-bit identical to dry
    const bool isBypassed = (targetHyperMix == 0.0f && targetDimMix == 0.0f && targetLevel == 1.0f
                             && currentHyperMix_ == 0.0f && currentDimMix_ == 0.0f && currentLevel_ == 1.0f);
    if (isBypassed)
        return;

    const float invN = 1.0f / static_cast<float> (n);
    const float stepHyperMix = (targetHyperMix - currentHyperMix_) * invN;
    const float stepDimMix = (targetDimMix - currentDimMix_) * invN;
    const float stepLevel = (targetLevel - currentLevel_) * invN;

    const int unison = std::clamp (params_.hyperUnison, 0, kMaxUnison);
    const float rate = std::clamp (params_.hyperRate, 0.05f, 20.0f);
    const float detune = std::clamp (params_.hyperDetune, 0.0f, 1.0f);
    const float invFs = 1.0f / static_cast<float> (sampleRate_);
    const float dimLfoInc = kTwoPi * 0.25f * invFs;

    const float hyperVoiceNorm = voiceNorm (unison);

    // Dimension base delays (fixed for the block: pre-split int/frac once instead of 4x per sample)
    const float srF = static_cast<float> (sampleRate_);
    const float dimSize = std::clamp (params_.dimSize, 0.0f, 1.0f);
    const CubicTap dimTap1 = makeCubicTap (dimensionDelaySeconds (0, dimSize) * srF);
    const CubicTap dimTap2 = makeCubicTap (dimensionDelaySeconds (1, dimSize) * srF);
    const CubicTap dimTap3 = makeCubicTap (dimensionDelaySeconds (2, dimSize) * srF);
    const CubicTap dimTap4 = makeCubicTap (dimensionDelaySeconds (3, dimSize) * srF);

    // What depends only on the parameters, once per call (the same expressions as per sample before): the voice delays, pans and LFO increments
    const float maxExcursion = voiceExcursionSeconds (detune) * srF;
    const bool hasExcursion = maxExcursion != 0.0f;
    float baseDelay[kMaxUnison] = {}, panL[kMaxUnison] = {}, panR[kMaxUnison] = {}, lfoStep[kMaxUnison] = {};
    CubicTap baseTap[kMaxUnison];
    for (int v = 0; v < unison; ++v)
    {
        const size_t uv = static_cast<size_t> (v);
        const float vCenter = voiceCenterSeconds (v, unison);
        baseDelay[uv] = vCenter * srF;
        baseTap[uv] = makeCubicTap (baseDelay[uv]);
        const auto pan = voicePanGains (v, unison);
        panL[uv] = pan[0];
        panR[uv] = pan[1];
        const float lfoFreq = rate * kRateSpreads[uv];
        lfoStep[uv] = kTwoPi * lfoFreq; // the per sample increment is lfoStep * invFs, written as before so that the compiler contracts the accumulation the same way (bit identical phases)
    }
    // A mix that is 0 now and stays 0 makes its part of the sum exactly 0 (the output is the same bit for bit): the work is skipped, the phases still advance
    const bool hypActive = currentHyperMix_ != 0.0f || targetHyperMix != 0.0f; // (with unison 0 the voices add nothing, and the blend still pulls the dry signal down)
    const bool dimActive = currentDimMix_ != 0.0f || targetDimMix != 0.0f;

    float* const buf = buf_.data();
    const int mask = mask_;
    int wr = wr_;
    float curHyperMix = currentHyperMix_;
    float curDimMix = currentDimMix_;
    float curLevel = currentLevel_;
    float dimPhase = dimLfoPhase_;

    for (int i = 0; i < n; ++i)
    {
        const float inL = l[i];
        const float inR = r[i];
        const float monoIn = 0.5f * (inL + inR);

        // Advance smoothers
        curHyperMix += stepHyperMix;
        curDimMix += stepDimMix;
        curLevel += stepLevel;

        // The one delay line: written before the voices and the taps read it
        buf[static_cast<size_t> (wr)] = monoIn;
        wr = (wr + 1) & mask;

        // Process Hyper
        float hypL = 0.0f;
        float hypR = 0.0f;

        if (hypActive && unison > 0)
        {
            for (int v = 0; v < unison; ++v)
            {
                const size_t uv = static_cast<size_t> (v);
                float& phase = hyperLfoPhases_[uv];

                const float voiceSample = hasExcursion
                    ? readCubicFromBuffer (buf, mask, wr, baseDelay[uv] + maxExcursion * std::sin (phase))
                    : readCubicTap (buf, mask, wr, baseTap[uv]);

                // Stereo spread
                hypL += voiceSample * panL[uv];
                hypR += voiceSample * panR[uv];

                // Advance LFO
                phase += lfoStep[uv] * invFs;
                if (phase >= kTwoPi)
                    phase -= kTwoPi;
            }

            hypL *= hyperVoiceNorm;
            hypR *= hyperVoiceNorm;
        }
        else if (unison > 0)
        {
            for (int v = 0; v < unison; ++v)
            {
                float& phase = hyperLfoPhases_[static_cast<size_t> (v)];
                phase += lfoStep[static_cast<size_t> (v)] * invFs;
                if (phase >= kTwoPi)
                    phase -= kTwoPi;
            }
        }

        // Hyper blend
        const float hyperOutL = hypActive ? inL + (hypL - inL) * curHyperMix : inL;
        const float hyperOutR = hypActive ? inR + (hypR - inR) * curHyperMix : inR;

        // Process Dimension: feeds from the input signal (mono sum), which is in the delay line
        float dimL = 0.0f, dimR = 0.0f;
        if (dimActive)
        {
            const float tap1 = readCubicTap (buf, mask, wr, dimTap1);
            const float tap2 = readCubicTap (buf, mask, wr, dimTap2);
            const float tap3 = readCubicTap (buf, mask, wr, dimTap3);
            const float tap4 = readCubicTap (buf, mask, wr, dimTap4);

            // Slow subtle amplitude modulation
            const float modSin = std::sin (dimPhase);
            const float modCos = std::cos (dimPhase);
            dimL = (tap1 * (1.0f + kDimensionAmplitudeMod * modSin) - tap2 * (1.0f + kDimensionAmplitudeMod * modCos)) * kDimensionTapGain;
            dimR = (-tap3 * (1.0f - kDimensionAmplitudeMod * modSin) + tap4 * (1.0f - kDimensionAmplitudeMod * modCos)) * kDimensionTapGain;
        }
        dimPhase += dimLfoInc;
        if (dimPhase >= kTwoPi)
            dimPhase -= kTwoPi;

        // Dimension blend
        const float wetL = dimActive ? hyperOutL + dimL * curDimMix : hyperOutL;
        const float wetR = dimActive ? hyperOutR + dimR * curDimMix : hyperOutR;

        // Apply final level
        l[i] = flushDenormal (wetL * curLevel);
        r[i] = flushDenormal (wetR * curLevel);
    }

    wr_ = wr;
    dimLfoPhase_ = dimPhase;

    currentHyperMix_ = targetHyperMix;
    currentDimMix_ = targetDimMix;
    currentLevel_ = targetLevel;
}

} // namespace synthyboy::fx

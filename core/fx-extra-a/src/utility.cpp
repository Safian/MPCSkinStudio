// SynthyBoy - Utility effect implementation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/fx/utility.h"

#include <algorithm>
#include <cmath>

namespace synthyboy::fx
{
void Utility::prepare (double sampleRate, int maxBlock)
{
    sampleRate_ = (sampleRate > 8000.0) ? sampleRate : 44100.0;
    maxBlock_ = (maxBlock > 0) ? maxBlock : 512;

    dcBlockerL_.prepare (sampleRate_);
    dcBlockerR_.prepare (sampleRate_);

    reset();
}

void Utility::reset() noexcept
{
    dcBlockerL_.reset();
    dcBlockerR_.reset();

    hpfL_.reset();
    hpfR_.reset();
    lastHpfFreq_ = -1.0f;

    lpfL_.reset();
    lpfR_.reset();
    lastLpfFreq_ = -1.0f;

    monoBassLpL_.reset();
    monoBassLpR_.reset();
    monoBassHpL_.reset();
    monoBassHpR_.reset();
    lastMonoBassFreq_ = -1.0f;

    currentWidth_ = params_.width;
    currentPan_ = params_.pan;
    currentMix_ = params_.mix;
    currentLevel_ = dbToGain (params_.levelDb);
}

int Utility::tailSamples() const noexcept
{
    // Filter ring-down tail (~10ms)
    return static_cast<int> (0.010 * sampleRate_);
}

float Utility::tailLength() const noexcept
{
    return 0.010f;
}

void Utility::process (float* l, float* r, int n) noexcept
{
    if (n <= 0)
        return;

    if (! params_.enabled)
        return;

    const float targetMix = std::clamp (params_.mix, 0.0f, 1.0f);
    const float targetLevel = (params_.levelDb == 0.0f) ? 1.0f : dbToGain (params_.levelDb);
    const float targetWidth = std::clamp (params_.width, 0.0f, 2.0f);
    const float targetPan = std::clamp (params_.pan, -1.0f, 1.0f);

    // Bypass check: if mix is 0 and level is unity (0 dB), output is bit-for-bit identical to dry
    const bool isBypassed = (targetMix == 0.0f && targetLevel == 1.0f
                             && currentMix_ == 0.0f && currentLevel_ == 1.0f);
    if (isBypassed)
        return;

    // Update filter coefficients if frequencies changed
    if (params_.hpfEnabled && params_.hpfFreq != lastHpfFreq_)
    {
        lastHpfFreq_ = params_.hpfFreq;
        hpfL_.setButterworthHP (lastHpfFreq_, sampleRate_);
        hpfR_.setButterworthHP (lastHpfFreq_, sampleRate_);
    }

    if (params_.lpfEnabled && params_.lpfFreq != lastLpfFreq_)
    {
        lastLpfFreq_ = params_.lpfFreq;
        lpfL_.setButterworthLP (lastLpfFreq_, sampleRate_);
        lpfR_.setButterworthLP (lastLpfFreq_, sampleRate_);
    }

    if (params_.monoBassEnabled && params_.monoBassFreq != lastMonoBassFreq_)
    {
        lastMonoBassFreq_ = params_.monoBassFreq;
        monoBassLpL_.setCutoff (lastMonoBassFreq_, sampleRate_);
        monoBassLpR_.setCutoff (lastMonoBassFreq_, sampleRate_);
        monoBassHpL_.setCutoff (lastMonoBassFreq_, sampleRate_);
        monoBassHpR_.setCutoff (lastMonoBassFreq_, sampleRate_);
    }

    const float invN = 1.0f / static_cast<float> (n);
    float cMix = currentMix_;
    float cLevel = currentLevel_;
    float cWidth = currentWidth_;
    float cPan = currentPan_;
    const float stepMix = (targetMix - cMix) * invN;
    const float stepLevel = (targetLevel - cLevel) * invN;
    const float stepWidth = (targetWidth - cWidth) * invN;
    const float stepPan = (targetPan - cPan) * invN;

    // Hoist mode flags & smoothers into local registers (avoids aliasing reloads against l/r on every sample).
    const bool dcOn = params_.dcFilter;
    const bool invL = params_.invertL;
    const bool invR = params_.invertR;
    const bool hpfOn = params_.hpfEnabled;
    const bool lpfOn = params_.lpfEnabled;
    const bool monoBassOn = params_.monoBassEnabled;
    const bool needWidth = !(stepWidth == 0.0f && cWidth == 1.0f);
    const bool needPan = !(stepPan == 0.0f && cPan == 0.0f);
    const bool fullWet = (stepMix == 0.0f && cMix == 1.0f);
    const bool unityLevel = (stepLevel == 0.0f && cLevel == 1.0f);

    for (int i = 0; i < n; ++i)
    {
        const float inL = l[i];
        const float inR = r[i];

        cMix += stepMix;
        cLevel += stepLevel;
        cWidth += stepWidth;
        cPan += stepPan;

        float sigL = inL;
        float sigR = inR;

        // 1. DC Filter
        if (dcOn)
        {
            sigL = dcBlockerL_.process (sigL);
            sigR = dcBlockerR_.process (sigR);
        }

        // 2. Polarity inversion
        if (invL)
            sigL = -sigL;
        if (invR)
            sigR = -sigR;

        // 3. High-Pass Filter
        if (hpfOn)
        {
            sigL = hpfL_.process (sigL);
            sigR = hpfR_.process (sigR);
        }

        // 4. Low-Pass Filter
        if (lpfOn)
        {
            sigL = lpfL_.process (sigL);
            sigR = lpfR_.process (sigR);
        }

        // 5. Mono Bass
        if (monoBassOn)
        {
            const float lowL = monoBassLpL_.process (sigL);
            const float lowR = monoBassLpR_.process (sigR);
            const float highL = monoBassHpL_.process (sigL);
            const float highR = monoBassHpR_.process (sigR);

            const float monoLow = 0.5f * (lowL + lowR);
            sigL = monoLow + highL;
            sigR = monoLow + highR;
        }

        // 6. Stereo Width
        if (needWidth)
        {
            const float mid = 0.5f * (sigL + sigR);
            const float side = 0.5f * (sigL - sigR);
            const float modSide = side * cWidth;
            sigL = mid + modSide;
            sigR = mid - modSide;
        }

        // 7. Pan balance
        if (needPan)
        {
            if (cPan < 0.0f)
                sigR *= 1.0f + cPan;
            else if (cPan > 0.0f)
                sigL *= 1.0f - cPan;
        }

        // 8. Mix & Level
        const float wetL = fullWet ? sigL : (inL + (sigL - inL) * cMix);
        const float wetR = fullWet ? sigR : (inR + (sigR - inR) * cMix);

        l[i] = flushDenormal (unityLevel ? wetL : (wetL * cLevel));
        r[i] = flushDenormal (unityLevel ? wetR : (wetR * cLevel));
    }

    currentMix_ = targetMix;
    currentLevel_ = targetLevel;
    currentWidth_ = targetWidth;
    currentPan_ = targetPan;
}

} // namespace synthyboy::fx

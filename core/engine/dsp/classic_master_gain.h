// SynthyBoy - gain response of the imported master level.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "util.h"

namespace synthyboy::synth
{
constexpr double kClassicMasterTrimDb = 2.98;

/** A fresh source instance starts at a quarter of full gain. Its linear gain follows a one-pole recurrence
    once per host sample at 44.1, 48 and 96 kHz. Single-precision steps determine the last sample of the ramp. */
class ClassicMasterGain
{
public:
    void reset() noexcept
    {
        current = target = 0.25f * stateScale;
        gainTarget = current * gainPerUnit;
    }
    void setTarget (float gain) noexcept
    {
        gainTarget = gain;
        target = gain * unitsPerGain;
    }
    float targetValue() const noexcept { return gainTarget; }
    bool settled() const noexcept { return current == target; }
    float next() noexcept
    {
        if (std::abs (current - target) < 0.0025f)
        {
            current = target;
            return gainTarget;
        }
        const float value = current * gainPerUnit;
        current += (target - current) * 0.00019999f;
        return value;
    }

private:
    // Scale derived from the float spacing of settled-approach steps at different target levels.
    static constexpr float stateScale = 1.170759f;
    const float gainPerUnit = dbToGain (static_cast<float> (kClassicMasterTrimDb)) / stateScale;
    const float unitsPerGain = 1.0f / gainPerUnit;
    float current = 0.25f * stateScale, target = current, gainTarget = current * gainPerUnit;
};
} // namespace synthyboy::synth

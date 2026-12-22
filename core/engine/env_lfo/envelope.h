// SynthyBoy - engine: DAHDSR envelope with curved segments (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include "../dsp/util.h"

namespace synthyboy
{
namespace synth
{
struct EnvSettings
{
    float delay = 0, attack = 0, hold = 0, decay = 0, sustain = 1, release = 0; // seconds / 0 .. 1
    float attackCurve = 0, decayCurve = 0, releaseCurve = 0;
    /** With `dens` (settings that a voice keeps for many periods): expm1 () of each curve, the constant denominator of powerShape (), computed once (unused for a
        curve below 1e-4 in size, which powerShape () treats as linear); and a decay to a sustain of exactly 1 is 1 without its shape. Without `dens` the stages compute as before. */
    float attackDen = 0, decayDen = 0, releaseDen = 0;
    bool dens = false;
    void fillDens() noexcept
    {
        attackDen = std::fabs (attackCurve) < 1.0e-4f ? 0.0f : std::expm1 (attackCurve);
        decayDen = std::fabs (decayCurve) < 1.0e-4f ? 0.0f : std::expm1 (decayCurve);
        releaseDen = std::fabs (releaseCurve) < 1.0e-4f ? 0.0f : std::expm1 (releaseCurve);
        dens = true;
    }
    /** powerShape (x, curve) with its denominator expm1 (curve) given: the same operations on the same values. */
    float shape (float x, float curve, float den) const noexcept
    {
        if (!dens)
            return powerShape (x, curve);
        if (den == 0.0f) // fillDens () already tested |curve| < 1e-4
            return x;
        return std::expm1 (curve * x) / den;
    }
};

/** Stages: delay (0), attack ramps up with attackCurve, hold at 1, decay to the sustain level, sustain, release to 0. The output is evaluated
    once per control period (advance) and interpolated by the caller. */
class Envelope
{
public:
    enum Stage : int { idle, delay, attack, hold, decay, sustain, release, done };

    void noteOn (float startValue = 0.0f) noexcept
    {
        stage = Stage::delay;
        pos = 0.0;
        value = startValue;
        startLevel = startValue;
        gate = true;
        delayStarted = false;
        delayProgress = 0.0;
        delaySteps = 0;
    }

    void noteOff() noexcept { noteOff (value); }

    void noteOff (float atLevel) noexcept
    {
        if (!gate)
            return;
        gate = false;
        if (stage != Stage::done && stage != Stage::idle)
        {
            stage = Stage::release;
            pos = 0.0;
            value = releaseFrom = atLevel;
        }
    }

    bool finished() const noexcept { return stage == Stage::done || stage == Stage::idle; }
    bool held() const noexcept { return gate; }
    /** 0 idle, 1 delay / attack, 2 hold, 3 decay / sustain, 4 release, 5 finished (read-out of the display). */
    int stageCode() const noexcept
    {
        switch (stage)
        {
            case Stage::delay: case Stage::attack: return 1;
            case Stage::hold: return 2;
            case Stage::decay: case Stage::sustain: return 3;
            case Stage::release: return 4;
            case Stage::done: return 5;
            default: return 0;
        }
    }
    double stageSeconds() const noexcept { return pos; }
    /** Read-out for displays (no effect on the sound): the stage as the enum above (idle 0, delay 1, attack 2, hold 3, decay 4, sustain 5, release 6, done 7) and the
        fraction 0 .. 1 of that stage that has run (`len` = the length of the stage in seconds; the delay uses its own progress, the sustain has none). */
    int fineStage() const noexcept { return static_cast<int> (stage); }
    float fineFraction (float len) const noexcept
    {
        switch (stage)
        {
            case Stage::delay: return delayStarted ? static_cast<float> (std::min (delayProgress, 1.0)) : 0.0f;
            case Stage::attack: case Stage::hold: case Stage::decay: case Stage::release: return len > 0.0f ? clamp01 (static_cast<float> (pos / len)) : 0.0f;
            default: return 0.0f;
        }
    }
    float current() const noexcept { return value; }

    /** Advances `seconds` and returns the value at the end of the step. The delay stage follows the delay time is read once per chunk (four steps of 32
        samples = 128 samples, counted from the note start) and the stage can only end at the end of a chunk, where the attack starts at the next step. */
    float advance (const EnvSettings& s, double seconds) noexcept
    {
        double left = seconds;
        // a stage that is shorter than the step hands the remainder to the next one
        for (int guard = 0; guard < 8 && left >= 0.0; ++guard)
        {
            switch (stage)
            {
                case Stage::idle:
                case Stage::done:
                    value = 0.0f;
                    return value;
                case Stage::delay:
                {
                    if (!delayStarted)
                    {
                        // whether there is a delay stage at all is decided at the note start: exactly 0 means the attack starts at once
                        if (!(s.delay > 0.0f))
                        {
                            stage = Stage::attack;
                            pos = 0.0;
                            break;
                        }
                        delayStarted = true;
                        delayProgress = 0.0;
                        heldDelay = std::max (static_cast<double> (s.delay), 1.0e-7);
                    }
                    else if (left > 0.0 && (delaySteps & 3) == 0)
                        heldDelay = std::max (static_cast<double> (s.delay), 1.0e-7);
                    delayProgress += left / heldDelay;
                    value = startLevel;
                    if (left > 0.0)
                    {
                        const bool chunkEnd = (delaySteps & 3) == 3;
                        ++delaySteps;
                        if (chunkEnd && delayProgress >= 1.0)
                        {
                            stage = Stage::attack;
                            pos = 0.0;
                        }
                    }
                    return value;
                }
                case Stage::attack:
                    if (!(s.attack > 0.0f) || pos + left >= s.attack)
                    {
                        left -= std::max (0.0, s.attack - pos);
                        stage = Stage::hold;
                        pos = 0.0;
                        value = 1.0f;
                        break;
                    }
                    pos += left;
                    if (s.dens && startLevel == 1.0f && std::fabs (s.attackCurve) <= 80.0f)
                        value = 1.0f;
                    else
                        value = lerp (startLevel, 1.0f, s.shape (static_cast<float> (pos / s.attack), s.attackCurve, s.attackDen));
                    return value;
                case Stage::hold:
                    if (!(s.hold > 0.0f) || pos + left >= s.hold)
                    {
                        left -= std::max (0.0, s.hold - pos);
                        stage = Stage::decay;
                        pos = 0.0;
                        value = 1.0f;
                        break;
                    }
                    pos += left;
                    value = 1.0f;
                    return value;
                case Stage::decay:
                    if (!(s.decay > 0.0f) || pos + left >= s.decay)
                    {
                        left = 0.0;
                        stage = Stage::sustain;
                        pos = 0.0;
                        value = s.sustain;
                        return value;
                    }
                    pos += left;
                    // a decay to a sustain of exactly 1: 1 + (1 - 1) * shape = 1 for every finite shape, and the shape is finite for |curve| <= 80 (x = pos / decay is in 0 .. 1)
                    if (s.dens && s.sustain == 1.0f && std::fabs (s.decayCurve) <= 80.0f)
                        value = 1.0f;
                    else
                        value = lerp (1.0f, s.sustain, s.shape (static_cast<float> (pos / s.decay), s.decayCurve, s.decayDen));
                    return value;
                case Stage::sustain:
                    value = s.sustain; // follows the (modulated) sustain level
                    return value;
                case Stage::release:
                    if (!(s.release > 0.0f) || pos + left >= s.release)
                    {
                        stage = Stage::done;
                        value = 0.0f;
                        return value;
                    }
                    pos += left;
                    if (s.dens && releaseFrom == 0.0f && std::fabs (s.releaseCurve) <= 80.0f)
                        value = releaseFrom;
                    else
                        value = releaseFrom * (1.0f - s.shape (static_cast<float> (pos / s.release), s.releaseCurve, s.releaseDen));
                    return value;
            }
        }
        return value;
    }

    void kill() noexcept
    {
        stage = Stage::done;
        gate = false;
        pos = 0.0;
        value = 0.0f;
    }

private:
    Stage stage = Stage::idle;
    bool gate = false;
    double pos = 0.0, delayProgress = 0.0, heldDelay = 1.0e-7;
    bool delayStarted = false;
    int delaySteps = 0;
    float value = 0.0f, startLevel = 0.0f, releaseFrom = 0.0f;
};
} // namespace synth
} // namespace synthyboy

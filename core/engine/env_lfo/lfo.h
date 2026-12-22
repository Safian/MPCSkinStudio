// SynthyBoy - engine: LFO shapes and random LFOs (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include "../dsp/util.h"
#include "classic_sh_stream.h"
#include "classic_sh_stream_lfo5.h"
#include "synthyboy/params.h"

namespace synthyboy
{
namespace synth
{
/** The shape of a cycle position 0 .. 1 (bipolar -1 .. 1). Shapes: the first kNumLfoShapes entries of lfoN.shape; `stepSeed` selects the value of Random Steps. */
inline float lfoShape (int shape, float p, uint32_t stepSeed) noexcept
{
    switch (shape)
    {
        case 0: return -std::cos (kTwoPif * p);                                   // starts at the bottom
        case 1: return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;           // triangle starting at -1
        case 2: return 2.0f * p - 1.0f;                                         // saw up
        case 3: return 1.0f - 2.0f * p;                                         // saw down
        case 4: return p < 0.5f ? 1.0f : -1.0f;                                 // square
        case 5: return p < 0.25f ? 1.0f : -1.0f;                                // pulse 25 %
        case 6: return 2.0f * ffloor (p * 4.0f) / 3.0f - 1.0f;             // 4 steps up
        case 7: return 1.0f - 2.0f * ffloor (p * 4.0f) / 3.0f;             // 4 steps down
        case 8: // eight fixed levels over eighths of a cycle
        {
            static constexpr float kBipolar[8] = {
                2.0f * 0.2f - 1.0f, 2.0f * 0.9f - 1.0f, 2.0f * 0.5f - 1.0f, 2.0f * 1.0f - 1.0f,
                2.0f * 0.1f - 1.0f, 2.0f * 0.7f - 1.0f, 2.0f * 0.35f - 1.0f, 2.0f * 0.8f - 1.0f
            };
            (void) stepSeed;
            return kBipolar[std::clamp (static_cast<int> (p * 8.0f), 0, 7)];
        }
        case 9: return 2.0f * p * p * p - 1.0f;                        // exp up
        case 10: { const float q = 1.0f - p; return 2.0f * q * q * q - 1.0f; } // exp down
        case 11: return std::sin (kPif * p) * 2.0f - 1.0f;                      // half sine (rectified), spans -1 .. 1
        default: return 0.0f;
    }
}

/** The rate in Hz of an LFO or random LFO from its sync mode: 0 free, 1 tempo, 2 dotted, 3 triplet, 4 key follow. */
inline float lfoRateHz (int sync, float rateHz, int division, double bpm, float concertA, float keyNote, float keyTranspose, float keyTuneCents) noexcept
{
    // Exact IEEE-754 power-of-two reciprocals of { 0, 128 .. 0.0625 }: bit-identical to dividing by kBeats without FP divide.
    static constexpr float kInvBeats[13] = { 0.0f, 1.0f / 128.0f, 1.0f / 64.0f, 1.0f / 32.0f, 1.0f / 16.0f, 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };
    if (sync == 0)
        return rateHz;
    if (sync == 4)
        return concertA * std::exp2 ((keyNote + keyTranspose + keyTuneCents * 0.01f - 69.0f) * (1.0f / 12.0f));
    const float invB = kInvBeats[std::clamp (division, 0, 12)];
    if (invB == 0.0f)
        return 0.0f; // Freeze
    const float bps = static_cast<float> (std::max (bpm, 0.0) / 60.0);
    return (bps * invB) * (sync == 2 ? 1.0f / 1.5f : (sync == 3 ? 1.5f : 1.0f));
}

/** Imported rate modulation: Free Hz adds normalized modulation along the fourth-root dial (pos^4 * 100 Hz);
    BeatSync shifts along the 42-step division table across tempo, dotted and triplet entries. */
inline float lfoRateHzClassic (int sync, float rateHz, int division, float baseRateHz, float modNorm,
                               double bpm, float concertA, float keyNote, float keyTranspose, float keyTuneCents) noexcept
{
    if (modNorm == 0.0f)
        return lfoRateHz (sync, rateHz, division, bpm, concertA, keyNote, keyTranspose, keyTuneCents);
    if (sync == 0)
    {
        const float maxHz = baseRateHz > 100.0f ? 1000.0f : 100.0f;
        const float basePos = std::pow (std::max (0.0f, std::min (1.0f, baseRateHz / maxHz)), 0.25f);
        const float pos = std::max (0.0f, std::min (1.0f, basePos + modNorm));
        const float p2 = pos * pos;
        return std::max (0.005f, maxHz * p2 * p2);
    }
    if (sync >= 1 && sync <= 3)
    {
        static constexpr float kInvBeats[13] = { 0.0f, 1.0f / 128.0f, 1.0f / 64.0f, 1.0f / 32.0f, 1.0f / 16.0f, 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };
        const int baseStep = sync == 2 ? std::max (0, 3 * (division - 2) + 1) : (sync == 3 ? 3 * (division - 1) + 2 : 3 * (division - 1));
        const int step = std::clamp (static_cast<int> (std::lround ((static_cast<float> (baseStep) * (1.0f / 42.0f) + modNorm) * 42.0f)), 0, 42);
        int effDiv = 1 + step / 3;
        int effSync = 1;
        if (sync == 3 && step % 3 == 2) effSync = 3;
        else if (sync == 2 && step % 3 != 0) { effSync = 2; ++effDiv; }
        const float invB = effDiv <= 0 ? 0.0f : (effDiv <= 12 ? kInvBeats[effDiv] : 16.0f * std::exp2 (static_cast<float> (effDiv - 12)));
        if (invB == 0.0f)
            return 0.0f;
        const float bps = static_cast<float> (std::max (bpm, 0.0) / 60.0);
        return (bps * invB) * (effSync == 2 ? 1.0f / 1.5f : (effSync == 3 ? 1.5f : 1.0f));
    }
    return lfoRateHz (sync, rateHz, division, bpm, concertA, keyNote, keyTranspose, keyTuneCents);
}

/** Swing: the cycle is four pairs of slots; inside a pair the boundary between the two halves moves from 1/2 to 1/2 + sw / 4. */
inline float lfoSwing (float u, float sw) noexcept
{
    if (!(sw > 0.0f))
        return u;
    const float b = 0.5f + 0.25f * std::min(sw, 1.0f);
    const float x = u * 4.0f;
    const float k = ffloor (x);
    const float w = x - k;
    const float w2 = w < b ? 0.5f * w / b : 0.5f + 0.5f * (w - b) / (1.0f - b);
    return (k + w2) * 0.25f;
}

/** Imported BeatSync delay uses the delay dial's 120 BPM coordinate. Advance that clock
    in musical time up to the boundary, then count the fade in real seconds. */
inline float lfoDelayClockScale (bool classic, int sync, double bpm) noexcept
{
    return classic && sync >= 1 && sync <= 3 ? static_cast<float> (bpm / 120.0) : 0.0f;
}

inline float advanceLfoDelayClock (float& age, float delay, float scale, float dt) noexcept
{
    if (scale <= 0.0f || age >= delay)
    {
        age += dt;
        return age < delay ? 0.0f : dt;
    }
    const float next = age + dt * scale;
    if (next < delay)
    {
        age = next;
        return 0.0f;
    }
    const float active = (next - delay) / scale;
    age = delay + active;
    return active;
}

/** A synced gate reads the age at the first frame of the voice update. The
    scheduler ends that update at the gate when it falls inside a control period. */
inline float lfoGateAge (float& age, float delay, float scale, float dt) noexcept
{
    const float start = age;
    advanceLfoDelayClock (age, delay, scale, dt);
    return scale > 0.0f && delay > 0.0f ? start : age;
}

/** The running offset of an LFO in its sync type: 0 retrigger, 1 free-run (the clock decides, see Voice), 2 envelope,
    3 sustain envelope, 4 loop at point, 5 loop and hold. `position()` is the position on the cycle that the shape is read at (before swing and direction). */
struct LfoCore
{
    float offset = 0.0f, age = 0.0f;

    void restart() noexcept { offset = 0.0f; age = 0.0f; }

    /** `knob` is the phase knob in cycles (0 .. 1), `held` is the key (or pedal) state. */
    void advance (int syncType, float knob, float rateHz, float delaySeconds, float dt, bool held, float delayScale = 0.0f) noexcept
    {
        const float active = advanceLfoDelayClock (age, delaySeconds, delayScale, dt);
        if (active <= 0.0f)
            return; // the offset does not advance during the delay
        const float inc = rateHz * active;
        switch (syncType)
        {
            case 2:
                offset = std::min (offset + inc, 1.0f);
                break;
            case 3:
                if (held)
                {
                    if (offset < knob)
                        offset = std::min (offset + inc, knob); // waits at the sustain point
                }
                else
                    offset = std::min (offset + inc, 1.0f);
                break;
            case 4:
                offset += inc;
                if (offset >= 1.0f)
                    offset = std::min (offset - 1.0f + knob, 1.0f);
                break;
            case 5:
                if (held)
                {
                    offset += inc;
                    if (knob > 1.0e-4f && offset >= knob)
                    {
                        if (offset < 2.0f * knob)
                            offset -= knob; // common single-wrap case: bit-identical to loop
                        else
                        {
                            offset -= knob * ffloor (offset / knob); // O(1) wrap for huge rate / tiny knob
                            if (offset < 0.0f) offset = 0.0f;
                            else if (offset >= knob) offset -= knob;
                        }
                    }
                }
                else
                    offset = std::min (offset + inc, 1.0f);
                break;
            default:
                offset += inc;
                offset -= ffloor (offset);
                break;
        }
    }

    float position (int syncType, float knob) const noexcept
    {
        switch (syncType)
        {
            case 2: return std::min (offset + knob, 1.0f);
            case 3: case 4: case 5: return std::min (offset, 1.0f);
            default: { const float u = offset + knob; return u - ffloor (u); }
        }
    }
};

/** The place of an imported sample and hold LFO in the measured streams of the source instrument: `source` is the position (0 .. 9) of the LFO there (position 0 has its own stream, positions 1 .. 9 share
    one, measured at all nine), `serial` the number of starts of its clock (the clock restarts at a note on while no voice sounds; start 1 reads the first
    stream, later starts one row each), `step` the index of the held value, -1 before the first read. The engine keeps one per random LFO, outside of RandomLfo (the voice holds eight of them). */
struct ClassicSampleHoldState
{
    int step = -1, serial = 0, source = 0;

    /** The held value (-1 .. 1 = n / 512 - 1) of the current step; `fallback` beyond the measured starts and steps. */
    float held (float fallback) const noexcept
    {
        int n = -1;
        if (source == 0)
        {
            if (serial <= 1)
                n = step < kClassicSampleHoldFirstCount ? kClassicSampleHoldFirst[step] : -1;
            else if (serial - 2 < kClassicSampleHoldRestartsCount && step < kClassicSampleHoldRestartsLength)
                n = kClassicSampleHoldRestarts[serial - 2][step];
        }
        else // positions 1 .. 9 read the same stream
        {
            if (serial <= 1)
                n = step < kClassicSampleHoldLfo5FirstCount ? kClassicSampleHoldLfo5First[step] : -1;
            else if (serial - 2 < kClassicSampleHoldLfo5RestartsCount && step < kClassicSampleHoldLfo5RestartsLength)
                n = kClassicSampleHoldLfo5Restarts[serial - 2][step];
        }
        return n >= 0 ? static_cast<float> (n - 512) * (1.0f / 512.0f) : fallback;
    }
};

/** The Y output of an imported Lorenz LFO is 0.04 (z - 27.5) of the third coordinate, bipolar (the unipolar readout is 0.02 z - 0.05). */
inline constexpr float kLorenzYScale = 0.04f;
inline constexpr float kLorenzYCentre = 27.5f;
/** Where a free running Lorenz LFO of the imported mode stands when a voice reads it: every note starts the attractor from its start state and the first reading is this many system time units
    into the run (the same distance as the held clock before the first note). */
inline constexpr float kFreeLorenzStart = 0.1875f;
/** The Rossler LFO of the imported mode: the system dx = -y - z, dy = x + 0.15 y, dz = 0.2 + z (x - 10) from the start state (0, 1, 1.05) runs 5.82 system time units per cycle of the rate;
    X = -0.1014 + 0.05792 x and Y = 0.0386 + 0.05792 y (bipolar); a free running one stands 0.582 units into the run at the first note (the 0.08 s head start of the render is capped there). */
inline constexpr float kRosslerA = 0.15f, kRosslerB = 0.2f, kRosslerC = 10.0f;
inline constexpr float kRosslerUnitsPerCycle = 5.82f;
inline constexpr float kRosslerScale = 0.05792f, kRosslerXOffset = -0.1014f, kRosslerYOffset = 0.0386f;
inline constexpr float kFreeRosslerStart = 0.582f;
inline constexpr float kLorenzUnitsPerCycle = 2.0f;
/** The 0.08 s head start of a free running imported attractor LFO at the start of a render. */
inline constexpr float kFreeLfoHeadSeconds = 0.08f;
/** The distance into the run (system units) a free running imported attractor LFO (style 3 Lorenz, 4 Rossler) stands at a note, and its head start at a rate (Hz) at the start of a render. */
inline constexpr float freeAttractorStart (int style) noexcept { return style == 4 ? kFreeRosslerStart : kFreeLorenzStart; }
inline constexpr float freeAttractorHead (int style, float rate) noexcept { return kFreeLfoHeadSeconds * rate * (style == 4 ? kRosslerUnitsPerCycle : kLorenzUnitsPerCycle); }
/** The start of a note of a free running attractor LFO: as far into the run as the global clock has come (the first note of a render), at most the measured cap. */
inline float freeAttractorStartAt (int style, const float* globalUnits, int lfo) noexcept { return globalUnits != nullptr ? (globalUnits[lfo] < freeAttractorStart (style) ? globalUnits[lfo] : freeAttractorStart (style)) : freeAttractorStart (style); }

/** The random LFO styles of rlfoN.style, one value per control period. */
class RandomLfo
{
public:
    void seed (uint32_t s) noexcept
    {
        rng.seed (s);
        prev = rng.bi();
        held = prev;
        next = rng.bi();
        lx = 0.1f + 0.1f * rng.uni();
        ly = 0.0f;
        lz = 0.0f;
        phase = 0.0f;
        outY = -1.0f;
        unitsDone = headUnits = holdAt = 0.0f;
        grad0 = rng.bi();
        grad1 = rng.bi();
    }

    /** The mono sample and hold LFO of the imported mode starts its clock (a note on while no voice sounds): the first step is 1 / rate after the note, and the held values are the
        row of this start of the measured streams. */
    void restartClassic (ClassicSampleHoldState& sh) noexcept
    {
        ++sh.serial;
        phase = 0.0f;
        sh.step = 0;
        prev = sh.held (prev);
        held = prev;
    }

    /** The imported sample and hold glides to each new value over this fraction of the step (cosine ease): 0 holds. */
    void setSmooth (float fraction) noexcept { smooth = fraction; }

    /** The Y output (-1 .. 1) of the last advance: the z coordinate of the Lorenz LFO, -1 for every other style. */
    float yOutput() const noexcept { return outY; }

    /** The system units the imported attractor clock has run since its start state. */
    float unitsRun() const noexcept { return unitsDone; }

    /** The imported free running Lorenz LFO: its clock starts `units` system time units ahead of the start state (the time of the render before the first note) and, while `hold` is above 0,
        never runs further than `hold` units from the start state (the clock before the first note). */
    void classicClock (float units, float hold) noexcept
    {
        headUnits = units;
        holdAt = hold;
    }

    /** Advances `cycles` (rate * time) and returns -1 .. 1. */
    float advance (int style, float cycles, bool classic = false, ClassicSampleHoldState* sh = nullptr) noexcept
    {
        if (style == 3 || style == 4)
        {
            // The Lorenz attractor of the imported random LFO: with the classic transfer the system runs 2 time units per cycle of the LFO rate (the Rossler one keeps 8), from a fixed start state: the instrument's
            // free-running Lorenz LFO starts at (2.4, 4.75, 0.95) at the first sample of the render, whatever its rate.
            float head = 0.0f;
            if (classic && phase == 0.0f)
            {
                lx = 0.0f; ly = 1.0f; lz = 1.05f; // the start state of the source instrument
                unitsDone = 0.0f;
                head = headUnits;
            }
            phase = 1.0f; // the phase is unused by the attractors: 0 marks a fresh start
            float totalT = classic ? std::clamp (cycles, 0.0f, 1.0f) * (style == 3 ? kLorenzUnitsPerCycle : kRosslerUnitsPerCycle) + head : std::clamp (cycles, 0.0f, 0.25f) * 8.0f;
            if (classic)
            {
                if (holdAt > 0.0f)
                    totalT = std::clamp (holdAt - unitsDone, 0.0f, totalT); // before the first note the clock of a free running LFO stops at a fixed distance from the start state
                unitsDone += totalT;
            }
            const float hMax = (style == 3) ? 0.01f : classic ? 0.02f : 0.05f;
            const int steps = totalT > 0.0f ? std::clamp (static_cast<int> (std::ceil (totalT / hMax)), 1, 64) : 0;
            const float h = steps > 0 ? totalT / static_cast<float> (steps) : 0.0f;
            const float halfH = 0.5f * h;
            const float sixthH = h * (1.0f / 6.0f);
            float x = lx, y = ly, z = lz;
            if (style == 3) // Lorenz attractor
            {
                constexpr float kBeta = 8.0f / 3.0f;
                for (int i = 0; i < steps; ++i)
                {
                    const float k1x = 10.0f * (y - x), k1y = x * (28.0f - z) - y, k1z = x * y - kBeta * z;
                    const float x2 = x + halfH * k1x, y2 = y + halfH * k1y, z2 = z + halfH * k1z;
                    const float k2x = 10.0f * (y2 - x2), k2y = x2 * (28.0f - z2) - y2, k2z = x2 * y2 - kBeta * z2;
                    const float x3 = x + halfH * k2x, y3 = y + halfH * k2y, z3 = z + halfH * k2z;
                    const float k3x = 10.0f * (y3 - x3), k3y = x3 * (28.0f - z3) - y3, k3z = x3 * y3 - kBeta * z3;
                    const float x4 = x + h * k3x, y4 = y + h * k3y, z4 = z + h * k3z;
                    const float k4x = 10.0f * (y4 - x4), k4y = x4 * (28.0f - z4) - y4, k4z = x4 * y4 - kBeta * z4;
                    x += sixthH * (k1x + 2.0f * (k2x + k3x) + k4x);
                    y += sixthH * (k1y + 2.0f * (k2y + k3y) + k4y);
                    z += sixthH * (k1z + 2.0f * (k2z + k3z) + k4z);
                }
            }
            else // Rossler attractor (the imported mode runs the measured parameters)
            {
                const float ra = classic ? kRosslerA : 0.2f, rb = classic ? kRosslerB : 0.2f, rc = classic ? kRosslerC : 5.7f;
                for (int i = 0; i < steps; ++i)
                {
                    const float k1x = -y - z, k1y = x + ra * y, k1z = rb + z * (x - rc);
                    const float x2 = x + halfH * k1x, y2 = y + halfH * k1y, z2 = z + halfH * k1z;
                    const float k2x = -y2 - z2, k2y = x2 + ra * y2, k2z = rb + z2 * (x2 - rc);
                    const float x3 = x + halfH * k2x, y3 = y + halfH * k2y, z3 = z + halfH * k2z;
                    const float k3x = -y3 - z3, k3y = x3 + ra * y3, k3z = rb + z3 * (x3 - rc);
                    const float x4 = x + h * k3x, y4 = y + h * k3y, z4 = z + h * k3z;
                    const float k4x = -y4 - z4, k4y = x4 + ra * y4, k4z = rb + z4 * (x4 - rc);
                    x += sixthH * (k1x + 2.0f * (k2x + k3x) + k4x);
                    y += sixthH * (k1y + 2.0f * (k2y + k3y) + k4y);
                    z += sixthH * (k1z + 2.0f * (k2z + k3z) + k4z);
                }
            }
            if (!std::isfinite (x) || !std::isfinite (y) || !std::isfinite (z)
                || std::fabs (x) > 100.0f || std::fabs (y) > 100.0f || std::fabs (z) > 200.0f)
            {
                x = 0.1f;
                y = z = 0.0f;
            }
            lx = x; ly = y; lz = z;
            // The Y output of the Lorenz LFO follows the z coordinate; the other styles have no Y: the source reads its bottom value.
            // The imported Rossler LFO reads its y coordinate as Y and an offset x as X.
            outY = style == 3 ? std::clamp (kLorenzYScale * (z - kLorenzYCentre), -1.0f, 1.0f) : classic ? std::clamp (kRosslerYOffset + kRosslerScale * y, -1.0f, 1.0f) : -1.0f;
            if (style == 4 && classic)
                return std::clamp (kRosslerXOffset + kRosslerScale * x, -1.0f, 1.0f);
            return std::clamp (x * (style == 3 ? 0.05f : 0.09f), -1.0f, 1.0f);
        }
        phase += cycles;
        int wraps = 0;
        const bool streamed = classic && style == 1 && sh != nullptr;
        if (streamed && sh->step < 0)
        {
            sh->step = 0; // before the first start of the clock the held value is the first one of the measured stream of the source
            prev = sh->held (prev);
            held = prev;
        }
        while (phase >= 1.0f && wraps < 64)
        {
            phase -= 1.0f;
            ++wraps;
            held = prev;
            prev = next;
            next = rng.bi();
            if (streamed)
            {
                ++sh->step;
                prev = sh->held (prev);
            }
            grad0 = grad1;
            grad1 = rng.bi();
        }
        if (phase >= 1.0f)
            phase = 0.0f;
        switch (style)
        {
            case 0: // Perlin: gradient noise with the quintic fade
            {
                const float t = phase;
                const float f = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
                const float a = grad0 * t, b = grad1 * (t - 1.0f);
                return std::clamp (2.0f * lerp (a, b, f), -1.0f, 1.0f);
            }
            case 1: // sample and hold
                return smooth > 1.0e-4f ? lerp (held, prev, 0.5f - 0.5f * std::cos (kPif * std::min (1.0f, phase / smooth))) : prev;
            case 2: // sine interpolation between random values
                return lerp (prev, next, 0.5f - 0.5f * std::cos (kPif * phase));
            default:
                return 0.0f;
        }
    }

private:
    Rng rng;
    float prev = 0, next = 0, phase = 0, grad0 = 0, grad1 = 0, lx = 0.1f, ly = 0, lz = 0;
    float outY = -1.0f, unitsDone = 0.0f, headUnits = 0.0f, holdAt = 0.0f;
    float smooth = 0.0f, held = 0.0f;
};
} // namespace synth
} // namespace synthyboy

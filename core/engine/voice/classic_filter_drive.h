// SynthyBoy - calibration of the drive and output gain of imported voice filters.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>

namespace synthyboy::synth
{
struct ClassicFilterDrive
{
    double driveDb, makeupDb;
};

/** The input drive and the output makeup that match the measured transfer at the source's drive setting. */
inline ClassicFilterDrive classicFilterDrive (double setting) noexcept
{
    static constexpr double positions[] = { 0.0, 10.0, 25.0, 50.0, 75.0, 100.0 };
    static constexpr ClassicFilterDrive values[] = { { 0.0, 0.0 }, { 0.0, 3.3 }, { 0.0, 7.7 }, { 2.0, 10.7 }, { 6.0, 11.0 }, { 12.0, 10.2 } };
    if (!(setting > positions[0])) return values[0];
    if (setting >= positions[5]) return values[5];
    int i = 0;
    while (i < 4 && setting > positions[i + 1])
        ++i;
    const auto& a = values[i];
    const auto& b = values[i + 1];
    const double t = (setting - positions[i]) / (positions[i + 1] - positions[i]);
    return { a.driveDb + t * (b.driveDb - a.driveDb), a.makeupDb + t * (b.makeupDb - a.makeupDb) };
}
inline constexpr float kClassicMgLow12WetHeadroomDb = 20.0f;

inline float classicMgLow12ResonanceGain (float resonance, float variation) noexcept
{
    return 1.0f + 4.0f * std::clamp (resonance, 0.0f, 1.0f) * std::clamp (variation, 0.0f, 1.0f);
}

/** Cutoff correction obtained from the complex response of the imported model. */
inline float classicMgLow12CutoffHz (float controlHz) noexcept
{
    static constexpr float controls[] = { 9.177f, 15.840f, 29.559f, 64.469f, 207.652f, 1349.33f, 4346.16f, 20000.0f };
    static constexpr float ratios[] = { 0.896f, 0.901f, 0.909f, 0.9185f, 0.9327f, 0.9542f, 0.964f, 0.982f };
    if (controlHz <= controls[0])
        return controls[0] * ratios[0];
    const float hz = std::min (controlHz, controls[7]);
    int i = 0;
    while (i < 6 && hz > controls[i + 1])
        ++i;
    const float t = (hz - controls[i]) / (controls[i + 1] - controls[i]);
    return hz * (ratios[i] + t * (ratios[i + 1] - ratios[i]));
}

inline float classicFilterDriveSample (float input, float knee) noexcept
{
    const float scaled = std::clamp (input * knee, -1.0f, 1.0f);
    return scaled * (1.0f - scaled * scaled / 3.0f);
}

struct ClassicFilterDryDrive
{
    float gain, knee;
};

/** Small-signal gain and cubic saturation knee, measured in filter input units. */
inline ClassicFilterDryDrive classicFilterDryDrive (float setting) noexcept
{
    static constexpr float positions[] = { 0, 5, 10, 20, 25, 32.5f, 40, 50, 60, 75, 90, 100 };
    static constexpr ClassicFilterDryDrive values[] = {
        { 1.0f, .192f }, { 1.215f, .234f }, { 1.464f, .281f }, { 2.073f, .399f },
        { 2.440f, .469f }, { 3.081f, .593f }, { 3.839f, .741f }, { 5.057f, .997f },
        { 6.543f, 1.300f }, { 9.350f, 1.864f }, { 12.958f, 2.587f }, { 15.864f, 3.166f },
    };
    constexpr int last = sizeof (positions) / sizeof (positions[0]) - 1;
    if (!(setting > positions[0])) return values[0];
    if (setting >= positions[last]) return values[last];
    int i = 0;
    while (setting > positions[i + 1])
        ++i;
    const auto& a = values[i];
    const auto& b = values[i + 1];
    const float t = (setting - positions[i]) / (positions[i + 1] - positions[i]);
    return { a.gain + t * (b.gain - a.gain), a.knee + t * (b.knee - a.knee) };
}

/** The imported phaser of the voice path saturates the sum of its drive-scaled input and the resonance feedback with the cubic of the input stage, at this factor of the
    knee of that stage (kneeLoop = factor * knee / gain in the units of the sum): measured on the pluck oscillator 0 through Phase48N over Reso 0 / 25 / 54.7, oscillator
    volume 0.15 / 0.336 / 0.7 and Drive 35.5 / 75 / 100: the level step of the native render against the reference falls from rms 0.32 / 0.74 / 0.95 dB to 0.10 / 0.21 / 0.24 dB. */
inline constexpr float kClassicPhaserLoopKneeScale = 1.1f;
} // namespace synthyboy::synth

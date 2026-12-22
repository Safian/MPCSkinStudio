// SynthyBoy - output-gain calibration of the imported voice filters.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <string_view>

namespace synthyboy::synth
{
struct ClassicFilterGainRow
{
    const char* type;
    float db[4][7];
};

// Keep the order stable because imported presets store a one-based row number.
inline constexpr ClassicFilterGainRow kClassicFilterGains[] = {
#include "classic_filter_gain.inc"
};
inline constexpr int kNumClassicFilterGains = sizeof (kClassicFilterGains) / sizeof (kClassicFilterGains[0]);

/** The rows below the grid (cutoff 0.15 / 0.2 / 0.25 / 0.3) of the types that were measured there; the others fade to zero below 0.35. */
inline constexpr ClassicFilterGainRow kClassicFilterGainsLow[] = {
#include "classic_filter_gain_low.inc"
};
inline constexpr int kNumClassicFilterGainsLow = sizeof (kClassicFilterGainsLow) / sizeof (kClassicFilterGainsLow[0]);

inline constexpr int classicFilterGainId (std::string_view type) noexcept
{
    for (int i = 0; i < kNumClassicFilterGains; ++i)
        if (type == kClassicFilterGains[i].type)
            return i + 1;
    return 0;
}

inline constexpr const ClassicFilterGainRow* classicFilterGainLowRow (int id) noexcept
{
    for (int i = 0; i < kNumClassicFilterGainsLow; ++i)
        if (std::string_view (kClassicFilterGainsLow[i].type) == kClassicFilterGains[id - 1].type)
            return &kClassicFilterGainsLow[i];
    return nullptr;
}

inline double classicFilterGainDb (int id, double cutoff, double resonance) noexcept
{
    if (id <= 0 || id > kNumClassicFilterGains)
        return 0.0;
    static constexpr double frequencies[] = { 0.35, 0.5, 0.65, 0.8 };
    static constexpr double lowFrequencies[] = { 0.15, 0.2, 0.25, 0.3, 0.35 };
    static constexpr double resonances[] = { 0.0, 10.0, 20.0, 35.0, 50.0, 75.0, 100.0 };
    const auto& row = kClassicFilterGains[id - 1];
    const double r = std::clamp (resonance, resonances[0], resonances[6]);
    int ri = 0;
    while (ri < 5 && r > resonances[ri + 1]) ++ri;
    const double tr = (r - resonances[ri]) / (resonances[ri + 1] - resonances[ri]);
    const auto atRes = [&] (const float* cells) { return cells[ri] + (cells[ri + 1] - cells[ri]) * tr; };
    if (const ClassicFilterGainRow* low = cutoff < frequencies[0] ? classicFilterGainLowRow (id) : nullptr)
    {
        // a type measured below the grid: the four low rows and the 0.35 row; the calibration fades to zero from 0.15 to 0.1
        const double c = std::max (cutoff, 0.1);
        const double edge = std::clamp ((c - 0.1) / (lowFrequencies[0] - 0.1), 0.0, 1.0);
        const double fc = std::clamp (c, lowFrequencies[0], lowFrequencies[4]);
        int li = 0;
        while (li < 3 && fc > lowFrequencies[li + 1]) ++li;
        const double t = (fc - lowFrequencies[li]) / (lowFrequencies[li + 1] - lowFrequencies[li]);
        const double a = atRes (low->db[li]);
        const double b = li < 3 ? atRes (low->db[li + 1]) : atRes (row.db[0]);
        return (a + (b - a) * t) * edge;
    }
    // The below-grid calibration fades to zero as the measured band reaches the stop band.
    const double edge = std::clamp ((cutoff - 0.2) / (frequencies[0] - 0.2), 0.0, 1.0);
    const double f = std::clamp (cutoff, frequencies[0], frequencies[3]);
    int fi = 0;
    while (fi < 2 && f > frequencies[fi + 1]) ++fi;
    const double tf = (f - frequencies[fi]) / (frequencies[fi + 1] - frequencies[fi]);
    const double a = atRes (row.db[fi]);
    const double b = atRes (row.db[fi + 1]);
    return (a + (b - a) * tf) * edge;
}
} // namespace synthyboy::synth

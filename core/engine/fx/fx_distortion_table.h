// SynthyBoy - the measured drive and wet gain table of the imported distortion modes.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstring>

namespace synthyboy
{
struct DistortionTablePoint { double d, k, g; };
struct DistortionTableRow { const char* mode; DistortionTablePoint pts[11]; };

inline const DistortionTableRow* distortionTableRows (int& count) noexcept
{
    static const DistortionTableRow rows[] = {
#include "fx_distortion_rows.inc"
    };
    count = static_cast<int> (sizeof (rows) / sizeof (rows[0]));
    return rows;
}

/** The row of a source mode name, -1 when the mode has none. */
inline int distortionTableRowOf (const char* mode) noexcept
{
    int n = 0;
    const DistortionTableRow* rows = distortionTableRows (n);
    for (int i = 0; i < n; ++i)
        if (std::strcmp (mode, rows[i].mode) == 0)
            return i;
    return -1;
}

/** Our drive (dB) and the gain of the wet signal (dB) of the source drive 0 .. 100 in row `row`. */
inline void distortionTableLaw (int row, double drivePercent, double& ourDrive, double& wetGainDb) noexcept
{
    int n = 0;
    const DistortionTableRow* rows = distortionTableRows (n);
    const DistortionTableRow& r = rows[std::clamp (row, 0, n - 1)];
    const double d = std::clamp (drivePercent, 0.0, 100.0);
    int i = 0;
    while (i + 2 < 11 && d > r.pts[i + 1].d) ++i;
    const DistortionTablePoint& a = r.pts[i];
    const DistortionTablePoint& b = r.pts[i + 1];
    const double t = b.d > a.d ? (d - a.d) / (b.d - a.d) : 0.0;
    ourDrive = a.k + (b.k - a.k) * t;
    wetGainDb = a.g + (b.g - a.g) * t;
}

/** The value of distortion.classic_curve of a table mode: 5 + the row. The curves 1 .. 4 are the limiter and saturators of fx_classic_curve.h. */
inline constexpr int kDistortionTableCurveBase = 5;
} // namespace synthyboy

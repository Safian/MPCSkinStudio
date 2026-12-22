// SynthyBoy - engine: the imported DJ Mixer FX filter (one second order section, low pass below the centre of the Freq knob, high pass above it, a dead zone at the centre).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Measured on the reference runner (noise through the unit alone, a free second order section fitted to the complex transfer function: residual 0.00 dB):
// the source is one exact biquad per knob position. The poles are a matched-z pair (corner and Q in the table rows), the low pass numerator is b0 [1, c, r] with r the pole radius and
// the DC gain 1, the high pass numerator is b0 [1, -2, 1] with the gain at Nyquist given in the rows. The Reso knob raises the Q (table kDjResoQ).
// Knob positions 0 .. 0.42 are low pass, 0.425 .. 0.51 pass the input unchanged, 0.515 .. 1 are high pass.
#pragma once

#include <algorithm>
#include <cmath>

namespace synthyboy
{
namespace synth
{
struct DjRow
{
    float knob, hz, q, extra;
};
#include "fx_djmixer_rows.inc"
// The Q of the section against the Reso knob (fraction 0 .. 1), measured at knob 0.3 (the Q at the other knob positions differs from it by the offset the rows carry at Reso 0, which fades with
// sqrt (1 - R)): damping 1 - R^(1/4) over most of the range, the Q grows to about 200 at the top.
struct DjResoKnot { float reso, q; };
static constexpr DjResoKnot kDjResoQ[] = {
    { 0.0f, 0.6883f }, { 0.0025f, 0.7079f }, { 0.005f, 0.7258f }, { 0.01f, 0.7576f }, { 0.02f, 0.8121f }, { 0.03f, 0.8596f }, { 0.05f, 0.9441f }, { 0.07f, 1.0211f }, { 0.10f, 1.1305f },
    { 0.15f, 1.3086f }, { 0.20f, 1.4920f }, { 0.25f, 1.6878f }, { 0.35f, 2.1423f }, { 0.40f, 2.4153f }, { 0.50f, 3.1048f }, { 0.60f, 4.1087f }, { 0.70f, 5.7380f }, { 0.75f, 7.0143f },
    { 0.80f, 8.8920f }, { 0.85f, 11.9346f }, { 0.90f, 17.7281f }, { 0.95f, 33.1154f }, { 0.98f, 66.6553f }, { 0.99f, 99.7594f }, { 0.995f, 132.4913f }, { 1.0f, 197.0535f } };


struct DjMixerSection
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

/** The knob position (0 .. 1) to the coefficients of the section at sample rate `rate`; the section for the dead zone is the identity. */
inline DjMixerSection djMixerSection (float knob, float reso, double rate) noexcept
{
    DjMixerSection s;
    const bool low = knob <= 0.4225f;
    const bool high = knob >= 0.5125f;
    if (! low && ! high)
        return s;
    const DjRow* rows = low ? kDjLowRows : kDjHighRows;
    const int count = low ? static_cast<int> (sizeof (kDjLowRows) / sizeof (DjRow)) : static_cast<int> (sizeof (kDjHighRows) / sizeof (DjRow));
    const float k = std::clamp (knob, rows[0].knob, rows[count - 1].knob);
    int i = 0;
    while (i + 2 < count && k > rows[i + 1].knob)
        ++i;
    const float u = std::clamp ((k - rows[i].knob) / std::max (rows[i + 1].knob - rows[i].knob, 1e-6f), 0.0f, 1.0f);
    const double hz = std::exp (std::log (static_cast<double> (rows[i].hz)) * (1.0 - u) + std::log (static_cast<double> (rows[i + 1].hz)) * u);
    const double q0 = rows[i].q + (rows[i + 1].q - rows[i].q) * u;
    const double extra = rows[i].extra + (rows[i + 1].extra - rows[i].extra) * u;
    const float r = std::clamp (reso, 0.0f, 1.0f);
    constexpr int knots = static_cast<int> (sizeof (kDjResoQ) / sizeof (DjResoKnot));
    int j = 0;
    while (j + 2 < knots && r > kDjResoQ[j + 1].reso)
        ++j;
    const float v = (r - kDjResoQ[j].reso) / (kDjResoQ[j + 1].reso - kDjResoQ[j].reso);
    const double qAbs = std::exp (std::log (static_cast<double> (kDjResoQ[j].q)) * (1.0 - v) + std::log (static_cast<double> (kDjResoQ[j + 1].q)) * v);
    const double q = qAbs + (q0 - kDjResoQ[0].q) * std::sqrt (std::max (1.0 - static_cast<double> (r), 0.0));
    const double zeta = 0.5 / q;
    const double w0 = 6.283185307179586 * std::min (hz, 0.49 * rate) / rate;
    const double sigma = zeta * w0;
    const double radius = std::exp (-sigma);
    const double theta = std::sqrt (std::max (w0 * w0 - sigma * sigma, 0.0));
    s.a1 = -2.0 * radius * std::cos (theta);
    s.a2 = radius * radius;
    if (low)
    {
        const double g = (1.0 + s.a1 + s.a2) / (1.0 + extra + radius);
        s.b0 = g;
        s.b1 = g * extra;
        s.b2 = g * radius;
    }
    else
    {
        const double g = std::pow (10.0, extra * 0.05) * (1.0 - s.a1 + s.a2) * 0.25;
        s.b0 = g;
        s.b1 = -2.0 * g;
        s.b2 = g;
    }
    return s;
}

/** One channel: transposed direct form II in double precision (the low corners need it). */
struct DjMixerChannel
{
    double z1 = 0.0, z2 = 0.0;
    float process (float x, const DjMixerSection& s) noexcept
    {
        const double in = static_cast<double> (x);
        const double y = s.b0 * in + z1;
        z1 = s.b1 * in - s.a1 * y + z2;
        z2 = s.b2 * in - s.a2 * y;
        if (std::fabs (z1) < 1e-30) z1 = 0.0;
        if (std::fabs (z2) < 1e-30) z2 = 0.0;
        return static_cast<float> (y);
    }
};
} // namespace synth
} // namespace synthyboy

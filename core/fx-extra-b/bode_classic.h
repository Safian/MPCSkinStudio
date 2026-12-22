// SynthyBoy - core/fx-extra-b: the allpass pair of the imported (classic) Bode shifter.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cmath>

namespace synthyboy::fx::bode_classic
{
/** The in-phase and the quadrature path of the source frequency shifter: two cascades of first-order allpass sections (a + z^-1) / (1 + a z^-1), a = (tan (pi fc / rate) - 1) / (tan (pi fc / rate) + 1),
    in front of which the input runs through a delay of kInputDelay samples at 48 kHz.
    The in-phase cascade is fitted to the measured phase of the source at zero shift (noise through the shifter) AND to the waveform of the source after the shifter on the h-bass phrase,
    so that the slow tail after a note is the source tail (the slowest corner 1.46 Hz: a corner below 1 Hz rings for seconds and the source tail decays at 77 dB per second); then both cascades are refitted together
   : the quadrature phase is the in-phase phase minus 90 degrees within 0.03 degrees
    from 30 Hz to 18 kHz (image rejection at least 72 dB) and the in-phase phase moved by at most 1.4 degrees.
    Corners are Hz at 48 kHz and are mapped to the rate of the module through the tangent, so the poles stay where they are in Hz. */
inline constexpr int kInPhaseSections = 22;
inline constexpr int kQuadratureSections = 30;
inline constexpr double kInPhaseCorners[kInPhaseSections] = {
    1.4577327580483039, 4.6588646975696415, 5.3687511955640499, 15.875724957831569, 22.536610596278056, 35.744126980247479, 79.189850601985924, 107.06196696054874, 216.97515753916974,
    352.37201978818047, 626.88799779410135, 1011.9434500237207, 2398.3240576287417, 2400.9430295720917, 5558.5717248803157, 12575.901776406019, 17354.691958898551, 22752.862269456804,
    22752.862306233637, 22752.863340591084, 22752.863547340708, 23519.99998401049 };
inline constexpr double kQuadratureCorners[kQuadratureSections] = {
    0.1575883084695717, 0.20434637246651965, 0.21051855822969198, 0.23804039981513153, 0.24996430093152699, 1.7540051173446591, 5.586041305658167, 8.9483488996850848, 23.694557203487598,
    23.742258716397675, 51.501891701416355, 105.33810828420553, 132.12688586152157, 321.10422818302987, 410.50306090098582, 858.76317077179669, 1352.7497809708757, 3039.9631453060038,
    3039.9650092858319, 8786.4715527855187, 15579.198352163787, 19396.177749578168, 23519.945344837153, 23519.945346755205, 23519.945483225671, 23519.980850132728, 23519.99998318388,
    23519.999983332138, 23519.99998402549, 23519.999984218728 };
/** The delay in front of both cascades (samples at 48 kHz): the integer part runs in a ring, the fraction in a first-order allpass (Thiran). */
inline constexpr double kInputDelay = 5;
/** The dry path of the module is delayed by this many samples at 48 kHz (measured, the source delays the dry signal as long as the wet path at high frequencies). */
inline constexpr double kDryDelay = 11.0;

/** One channel of the pair. States are doubles: the lowest corners are at 1 Hz, where the coefficient is within 1e-4 of -1. */
class Channel
{
public:
    void prepare (double sampleRate) noexcept
    {
        const double scale = sampleRate / 48000.0;
        const double limit = 0.49 * sampleRate;
        for (int i = 0; i < kInPhaseSections; ++i)
            coefA[i] = coefficient (std::min (kInPhaseCorners[i], limit), sampleRate);
        for (int i = 0; i < kQuadratureSections; ++i)
            coefB[i] = coefficient (std::min (kQuadratureCorners[i], limit), sampleRate);
        const double delay = kInputDelay * scale;
        intDelay = static_cast<int> (delay);
        const double frac = delay - intDelay;
        thiran = (1.0 - frac) / (1.0 + frac);
        reset();
    }
    void reset() noexcept
    {
        ring.fill (0.0);
        pos = 0;
        tx = ty = 0.0;
        xa.fill (0.0);
        ya.fill (0.0);
        xb.fill (0.0);
        yb.fill (0.0);
    }
    /** One sample: the in-phase and the quadrature output for the input x. */
    void process (double x, double& inPhase, double& quadrature) noexcept
    {
        ring[static_cast<size_t> (pos & kRingMask)] = x;
        const double d = ring[static_cast<size_t> ((pos - intDelay) & kRingMask)];
        ++pos;
        double v = thiran * d + tx - thiran * ty; // the fractional delay: (c + z^-1) / (1 + c z^-1)
        tx = d;
        ty = v;
        double a = v, b = v;
        for (int i = 0; i < kInPhaseSections; ++i)
        {
            const double y = coefA[i] * a + xa[i] - coefA[i] * ya[i];
            xa[i] = a;
            ya[i] = y;
            a = y;
        }
        for (int i = 0; i < kQuadratureSections; ++i)
        {
            const double y = coefB[i] * b + xb[i] - coefB[i] * yb[i];
            xb[i] = b;
            yb[i] = y;
            b = y;
        }
        inPhase = a;
        quadrature = b;
    }
    /** Flushes the states that decayed to nothing (a long silence leaves denormals in the slow poles). */
    void flushTiny() noexcept
    {
        for (double& s : ya) if (std::fabs (s) < 1.0e-30) s = 0.0;
        for (double& s : yb) if (std::fabs (s) < 1.0e-30) s = 0.0;
    }

private:
    static double coefficient (double hz, double sampleRate) noexcept
    {
        const double t = std::tan (3.14159265358979323846 * hz / sampleRate);
        return (t - 1.0) / (t + 1.0);
    }
    static constexpr int kRingMask = 63;
    std::array<double, kInPhaseSections> coefA {}, xa {}, ya {};
    std::array<double, kQuadratureSections> coefB {}, xb {}, yb {};
    std::array<double, 64> ring {};
    int pos = 0, intDelay = 6;
    double thiran = 0.0, tx = 0.0, ty = 0.0;
};
} // namespace synthyboy::fx::bode_classic

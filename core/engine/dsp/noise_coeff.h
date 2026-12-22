// SynthyBoy - engine: the per period coefficients of the noise source (noise.pitch and noise.filter) and their cache, and the noise colour
// generator with its per sample rate constants (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "util.h"

namespace synthyboy
{
namespace synth
{
struct NoiseCoeffs
{
    float pitchGain = 1.0f, lpC = 1.0f, fC = 0.0f;
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
};

/** The generator played at another rate (down: the band shrinks, up: white but quieter) and the noise.filter pole: six library calls that depend on the pitch, the filter
    amount and the sample rate only. */
inline void computeNoisePitchCoeffs (float pitchSemis, float& pitchGain, float& lpC) noexcept
{
    if (pitchSemis == 0.0f)
    {
        pitchGain = 1.0f;
        lpC = 1.0f;
        return;
    }
    const float rate = std::exp2 (pitchSemis * (1.0f / 12.0f));
    if (pitchSemis <= 0.0f)
    {
        pitchGain = 1.0f;
        lpC = rate < 0.999f ? 1.0f - std::exp (-kTwoPif * std::min (0.45f, 0.4f * rate)) : 1.0f;
    }
    else
    {
        const float oct = std::log2 (std::max (rate, 1.0e-3f));
        pitchGain = oct <= 0.0f ? 1.0f : (oct <= 1.0f ? lerp (1.0f, 0.757f, oct) : (oct <= 2.0f ? lerp (0.757f, 0.628f, oct - 1.0f) : 0.628f * std::pow (0.83f, oct - 2.0f)));
        lpC = 1.0f;
    }
}

inline float computeNoiseFilterCoeff (float filterAmount, double sampleRate) noexcept
{
    const float fa = filterAmount;
    const float fHz = fa < 0.0f ? 20000.0f * std::pow (0.002f, -fa) : (fa > 0.0f ? 20.0f * std::pow (800.0f, fa) : 20.0f);
    const float srf = static_cast<float> (sampleRate);
    return std::min (0.99f, 1.0f - std::exp (-kTwoPif * std::min (fHz, 0.45f * srf) / srf));
}

inline void computeClassicNoiseBiquad (float filterAmount, double sampleRate, NoiseCoeffs& c) noexcept
{
    const float fa = std::clamp (filterAmount, -1.0f, 1.0f);
    if (std::fabs (fa) <= 1.0e-4f)
    {
        c.b0 = 1.0f; c.b1 = 0.0f; c.b2 = 0.0f; c.a1 = 0.0f; c.a2 = 0.0f;
        return;
    }
    const float col = 0.5f + 0.5f * fa;
    const float srf = static_cast<float> (std::max (1000.0, sampleRate));
    if (fa < 0.0f)
    {
        // The classic noise low-pass uses Q=0.7071 with 2x-oversampled analog-like Nyquist response (fc = 20.1 * 2^(22.15 * col)).
        // Matched 1x Vicanek Butterworth biquad reproduces 0.07..0.32 dB RMSE across 100 Hz..20 kHz without extra noise draws.
        const float fc = 20.1f * std::exp2 (22.15f * col);
        if (fc > 0.36f * srf)
        {
            // Above this the matched design rises into a hump of up to 10 dB (dial 0.46 .. 0.5, where the reference passes the noise unfiltered): the bilinear Butterworth
            // stays monotone and tends to the identity as the corner nears Nyquist
            const float wc = kTwoPif * std::min (fc, 0.4995f * srf) / srf;
            const float cwc = std::cos (wc), swc = std::sin (wc);
            const float alphaLp = swc * 0.70710678f;
            const float invA = 1.0f / (1.0f + alphaLp);
            c.b0 = (1.0f - cwc) * 0.5f * invA;
            c.b1 = (1.0f - cwc) * invA;
            c.b2 = c.b0;
            c.a1 = -2.0f * cwc * invA;
            c.a2 = (1.0f - alphaLp) * invA;
            return;
        }
        const float fcClamped = std::min (fc, 0.495f * srf);
        const float w0 = kTwoPif * fcClamped / srf;
        const float k = w0 * 0.70710678f;
        const float r = std::exp (-k);
        const float a1 = -2.0f * r * std::cos (k);
        const float a2 = r * r;
        const float nyqTan = 1.0f / std::tan (static_cast<float> (3.14159265358979323846 * 0.5) * fc / srf);
        const float hNyq2 = 1.0f / (1.0f + nyqTan * nyqTan * nyqTan * nyqTan);
        const float s0 = 1.0f + a1 + a2;
        const float s1 = std::sqrt (hNyq2) * (1.0f - a1 + a2);
        const float phi0 = std::sin (0.5f * w0);
        const float p0 = phi0 * phi0;
        const float cw0 = 1.0f - 2.0f * p0;
        const float d2w0 = 1.0f + a1 * a1 + a2 * a2 + 2.0f * a1 * (1.0f + a2) * cw0 + 2.0f * a2 * (2.0f * cw0 * cw0 - 1.0f);
        const float linW0 = s0 * (1.0f - p0) - s1 * p0;
        const float diff = std::max (0.0f, 0.5f * d2w0 - linW0 * linW0);
        const float delta = std::sqrt (diff / std::max (1.0e-12f, 4.0f * p0 * (1.0f - p0)));
        c.b0 = 0.25f * (s0 + s1) + 0.5f * delta;
        c.b2 = 0.25f * (s0 + s1) - 0.5f * delta;
        c.b1 = 0.5f * (s0 - s1);
        c.a1 = a1;
        c.a2 = a2;
        return;
    }
    const float fc = 20.0f * std::exp2 (22.05f * (col - 0.5f));
    const float nyqLimit = 0.495f * srf;
    const float fcClamped = std::min (fc, nyqLimit);
    const float w0 = kTwoPif * fcClamped / srf;
    const float cw = std::cos (w0), sw = std::sin (w0);
    // The classic noise high-pass uses a 2-pole Butterworth Q=0.7071 with extra attenuation when fc exceeds Nyquist.
    const float alpha = sw * 0.70710678f;
    const float invA0 = 1.0f / (1.0f + alpha);
    const float nyqScale = fc > nyqLimit ? std::pow (nyqLimit / fc, 4.0f) : 1.0f;
    c.b0 = ((1.0f + cw) * 0.5f) * invA0 * nyqScale;
    c.b1 = -(1.0f + cw) * invA0 * nyqScale;
    c.b2 = c.b0;
    c.a1 = (-2.0f * cw) * invA0;
    c.a2 = (1.0f - alpha) * invA0;
}

inline NoiseCoeffs computeNoiseCoeffs (float pitchSemis, float filterAmount, double sampleRate, bool classicBiquad = false) noexcept
{
    NoiseCoeffs c;
    computeNoisePitchCoeffs (pitchSemis, c.pitchGain, c.lpC);
    if (classicBiquad)
        computeClassicNoiseBiquad (filterAmount, sampleRate, c);
    else
        c.fC = computeNoiseFilterCoeff (filterAmount, sampleRate);
    return c;
}

/** Caches pitch and filter noise coefficients independently (compared by bits): modulating pitch no longer recomputes filter pow/exp and vice versa. */
class NoiseCoeffCache
{
public:
    const NoiseCoeffs& get (float pitchSemis, float filterAmount, double sampleRate, bool classicBiquad = false) noexcept
    {
        if (!pitchOk || !same (pitch, pitchSemis))
        {
            computeNoisePitchCoeffs (pitchSemis, coeffs.pitchGain, coeffs.lpC);
            pitch = pitchSemis;
            pitchOk = true;
        }
        if (!filterOk || !same (filter, filterAmount) || rate != sampleRate || classic != classicBiquad)
        {
            if (classicBiquad)
                computeClassicNoiseBiquad (filterAmount, sampleRate, coeffs);
            else
                coeffs.fC = computeNoiseFilterCoeff (filterAmount, sampleRate);
            filter = filterAmount;
            rate = sampleRate;
            classic = classicBiquad;
            filterOk = true;
        }
        return coeffs;
    }

private:
    static bool same (float a, float b) noexcept { uint32_t x, y; std::memcpy (&x, &a, 4); std::memcpy (&y, &b, 4); return x == y; }
    bool pitchOk = false, filterOk = false, classic = false;
    float pitch = 0.0f, filter = 0.0f;
    double rate = 0.0;
    NoiseCoeffs coeffs;
};

/** The constants of the noise colours (noiseSample () below) for one engine sample rate. The defaults are the values the colours were tuned with at 44.1 kHz; makeNoiseColour ()
    returns them untouched at that rate (the same bits as the code with the literals) and at any other rate the values that keep the spectrum, the event rate and the decay time:
    with r = 44100 / rate, a pole a becomes a^r (the same corner frequency) and its input gain keeps the gain at 0 Hz, a probability per sample p becomes p * r (the same events
    per second), a single sample impulse grows by 1 / r (the same area, so the same spectrum below the old Nyquist), a hold of n samples becomes n / r, and white noise grows by
    sqrt (1 / r) (the same power per Hz). Computed where the sample rate is set (Voice::prepare), never per sample. */
struct NoiseColour
{
    float white = 1.0f;                                              // gain of the white noise (colour 0)
    float pinkA[3] = { 0.99765f, 0.96300f, 0.57000f };               // pink: the three poles
    float pinkB[3] = { 0.0990460f, 0.2965164f, 1.0526913f };         //       their input gains
    float pinkDirect = 0.1848f;                                      //       the unfiltered part
    float brownIn = 0.02f, brownA = 1.0f / 1.02f;                    // brown: s = (s + in * w) * a
    float geigerP = 0.0008f, geigerAmp = 6.3f;                       // Geiger: click probability per sample, click height
    int tapeDelay = 1;                                               // tape hiss: w (t) - w (t - 1 / 44100 s), the delay in whole samples ...
    float tapeFrac = 0.0f, tapeGain = 0.5f;                          //            ... and its fraction (linear between two samples); the gain
    float vinylClickP = 0.0004f, vinylDecay = 0.96f;                 // vinyl: click probability, decay per sample
    float vinylDustP = 0.02f, vinylDust = 0.05f;                     //        dust probability, dust gain
    float hashHold = 6.0f;                                           // digital hash: hold length in samples (may be fractional: the remainder is carried)
    float velvetP = 0.015f, velvetAmp = 1.76f;                       // velvet: impulse probability, height
    float atmosK = 0.02f, atmosIn = 1.0f;                            // atmosphere: the coefficient of the two low passes, the input gain
};

/** Samples of the tape hiss delay line a generator keeps (NoiseColour::tapeDelay + 1 at most): 44.1 kHz up to 6 x 44.1 kHz. */
constexpr int kNoiseTapeMax = 6;
/** Floats of state of one noise generator. */
constexpr int kNoiseStateSize = 8;

inline NoiseColour makeNoiseColour (double sampleRate) noexcept
{
    NoiseColour c;
    if (sampleRate == 44100.0 || !(sampleRate > 0.0))
        return c; // the tuning rate: the literals themselves
    const double r = 44100.0 / sampleRate;
    const double white = std::sqrt (1.0 / r);
    const NoiseColour ref;
    auto pole = [r] (float a) noexcept { return std::pow (static_cast<double> (a), r); };
    c.white = static_cast<float> (white);
    for (int i = 0; i < 3; ++i)
    {
        const double a = pole (ref.pinkA[i]);
        c.pinkA[i] = static_cast<float> (a);
        c.pinkB[i] = static_cast<float> (static_cast<double> (ref.pinkB[i]) * (1.0 - a) / (1.0 - static_cast<double> (ref.pinkA[i])) * white);
    }
    c.pinkDirect = static_cast<float> (static_cast<double> (ref.pinkDirect) * white);
    {
        // s = (s + in * w) * a is the pole a with the input gain in * a
        const double a0 = static_cast<double> (ref.brownA), b0 = static_cast<double> (ref.brownIn) * a0;
        const double a = pole (ref.brownA), b = b0 * (1.0 - a) / (1.0 - a0) * white;
        c.brownA = static_cast<float> (a);
        c.brownIn = static_cast<float> (b / a);
    }
    c.geigerP = static_cast<float> (static_cast<double> (ref.geigerP) * r);
    c.geigerAmp = static_cast<float> (static_cast<double> (ref.geigerAmp) / r);
    {
        const double d = std::min (1.0 / r, static_cast<double> (kNoiseTapeMax));
        c.tapeDelay = static_cast<int> (d);
        c.tapeFrac = static_cast<float> (d - static_cast<double> (c.tapeDelay));
        c.tapeGain = static_cast<float> (static_cast<double> (ref.tapeGain) * white);
    }
    c.vinylClickP = static_cast<float> (static_cast<double> (ref.vinylClickP) * r);
    c.vinylDecay = static_cast<float> (pole (ref.vinylDecay));
    c.vinylDustP = static_cast<float> (static_cast<double> (ref.vinylDustP) * r);
    c.vinylDust = static_cast<float> (static_cast<double> (ref.vinylDust) / r);
    c.hashHold = static_cast<float> (static_cast<double> (ref.hashHold) / r);
    c.velvetP = static_cast<float> (static_cast<double> (ref.velvetP) * r);
    c.velvetAmp = static_cast<float> (static_cast<double> (ref.velvetAmp) / r);
    c.atmosK = static_cast<float> (1.0 - std::pow (1.0 - static_cast<double> (ref.atmosK), r));
    c.atmosIn = static_cast<float> (white);
    return c;
}

/** One sample of the noise generator of `colour` (noise.type 0 .. 8); `s`: kNoiseStateSize floats of state, zero at a note start. */
inline float noiseSample (int colour, float* s, Rng& r, const NoiseColour& c, bool fast) noexcept
{
    // approximately Gaussian white noise (sum of six uniform numbers), level matched to the reference engine by measurement
    float w;
    if (fast)
    {
        // tier low: the six uniform numbers come from three draws of the generator (a 16 bit uniform number from each half of a draw): the same sum, half the generator work
        const uint32_t x0 = r.next(), x1 = r.next(), x2 = r.next();
        const float u = static_cast<float> (x0 >> 16) + static_cast<float> (x0 & 0xffffu) + static_cast<float> (x1 >> 16) + static_cast<float> (x1 & 0xffffu)
                      + static_cast<float> (x2 >> 16) + static_cast<float> (x2 & 0xffffu);
        w = (u * (1.0f / 65536.0f) - 3.0f) * 0.78f;
    }
    else
        w = (r.uni() + r.uni() + r.uni() + r.uni() + r.uni() + r.uni() - 3.0f) * 0.78f;
    // (the factor 0.78: in band density of the reference, its noise is band limited at the top: bands 20 .. 20 kHz measured +0.7 dB at equal total power)
    switch (colour)
    {
        case 1: // pink (three pole filter of white noise)
        {
            s[0] = c.pinkA[0] * s[0] + w * c.pinkB[0];
            s[1] = c.pinkA[1] * s[1] + w * c.pinkB[1];
            s[2] = c.pinkA[2] * s[2] + w * c.pinkB[2];
            return (s[0] + s[1] + s[2] + w * c.pinkDirect) * 0.25f * 0.82f;
        }
        case 2: // brown
            s[0] = (s[0] + c.brownIn * w) * c.brownA;
            return s[0] * 3.5f * 1.12f;
        case 3: // Geiger counter: sparse clicks
            return r.uni() < c.geigerP ? r.bi() * c.geigerAmp : 0.0f;
        case 4: // tape hiss: high passed white noise, w (t) - w (t - 1 / 44100 s); s[j] is the sample j + 1 periods ago
        {
            const int k = c.tapeDelay;
            float d = k > 0 ? s[k - 1] : w;
            if (c.tapeFrac != 0.0f)
                d += c.tapeFrac * (s[k] - d);
            const float y = (w - d) * c.tapeGain;
            for (int j = k; j > 0; --j)
                s[j] = s[j - 1];
            s[0] = w;
            return y * 0.8f;
        }
        case 5: // vinyl: crackle with a decaying click
        {
            if (r.uni() < c.vinylClickP)
                s[0] = r.bi();
            s[0] *= c.vinylDecay;
            return (s[0] + (r.uni() < c.vinylDustP ? w * c.vinylDust : 0.0f)) * 1.93f;
        }
        case 6: // digital hash: sample and hold at 7350 Hz (a sixth of 44.1 kHz); the count goes down by one per sample and a new hold adds its length to what is left of it
        {
            if (--s[1] <= 0.0f)
            {
                s[0] = w;
                s[1] = s[1] <= -1.0f ? c.hashHold : s[1] + c.hashHold; // (-1: the first sample of a note, the count starts from zero)
            }
            return s[0];
        }
        case 7: // velvet noise
            return r.uni() < c.velvetP ? (r.next() & 1u ? c.velvetAmp : -c.velvetAmp) : 0.0f;
        case 8: // atmosphere: low passed noise
        {
            s[0] += c.atmosK * (w * c.atmosIn - s[0]);
            s[1] += c.atmosK * (s[0] - s[1]);
            return s[1] * 6.0f;
        }
        default:
            return w * c.white;
    }
}
} // namespace synth
} // namespace synthyboy

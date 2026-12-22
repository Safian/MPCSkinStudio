// SynthyBoy - core/filters-extra: DSP building blocks.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace synthyboy::filters
{

#ifndef M_PI
constexpr float kPi = 3.14159265358979323846f;
#else
constexpr float kPi = static_cast<float> (M_PI);
#endif

/** 0 for a NaN, an infinity and a magnitude below 1e-18, else x. Written on the bit pattern: x is kept where its magnitude bits m satisfy
    bits (1e-18) <= m < bits (infinity) (a NaN has m above the bits of infinity), one unsigned compare after a subtraction. The same result as the float tests
    (isnan || isinf, then |x| < 1e-18) for every input (test_filter_pair checks all 2^32), without the float compares, which 32 bit ARM makes through the VFP
    flags (vcmp, vmrs) with a branch each. */
inline float sanitize (float x) noexcept
{
    const float tinyF = 1e-18f;
    uint32_t u, tiny;
    std::memcpy (&u, &x, 4);
    std::memcpy (&tiny, &tinyF, 4); // (folded to a constant by the compiler)
    return ((u & 0x7fffffffu) - tiny < 0x7f800000u - tiny) ? x : 0.0f;
}

inline float softClip (float x) noexcept
{
    // Fast polynomial tanh approximation for small inputs, clamp at extremes.
    // Bit-pattern range check for |x| >= 3.0f (0x40400000) and not NaN (<= 0x7f800000):
    // bit-identical to float compares for all 2^32 floats, avoiding 2 VFP flag transfers on ARMv7.
    uint32_t u;
    std::memcpy (&u, &x, 4);
    if ((u & 0x7fffffffu) - 0x40400000u <= 0x7f800000u - 0x40400000u)
        return (u >> 31) != 0u ? -1.0f : 1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/** softClip (x) and its slope 9 (9 - x^2)^2 / (27 + 9 x^2)^2 (0 outside (-3, 3)) with one division: both share r = 1 / (27 + 9 x^2). */
inline float softClipAndSlope (float x, float& slope) noexcept
{
    uint32_t u;
    std::memcpy (&u, &x, 4);
    if ((u & 0x7fffffffu) - 0x40400000u <= 0x7f800000u - 0x40400000u)
    {
        slope = 0.0f;
        return (u >> 31) != 0u ? -1.0f : 1.0f;
    }
    const float x2 = x * x;
    const float r = 1.0f / (27.0f + 9.0f * x2);
    const float nmx2 = 9.0f - x2;
    slope = 9.0f * nmx2 * nmx2 * r * r;
    return x * (27.0f + x2) * r;
}

/** TPT 1-pole stage (trapezoidal integration). */
struct OnePoleTPT
{
    float s = 0.0f;
    float lastG = 0.0f, lastCoef = 0.0f; // g / (1 + g) for the g of the last call (a held or constant cutoff asks for the same g again and again)
    bool haveCoef = false;

    void reset() noexcept { s = 0.0f; }

    void processLP (float in, float g, float& lp, float& hp) noexcept
    {
        s = sanitize (s);
        if (!(haveCoef && g == lastG))
        {
            lastCoef = g / (1.0f + g);
            lastG = g;
            haveCoef = true;
        }
        const float G = lastCoef;
        const float v = G * (in - s);
        lp = v + s;
        s = sanitize (v + lp);
        hp = in - lp;
    }

    float processLPOnly (float in, float g) noexcept
    {
        float lp = 0.0f;
        float hp = 0.0f;
        processLP (in, g, lp, hp);
        return lp;
    }

    float processHPOnly (float in, float g) noexcept
    {
        float lp = 0.0f;
        float hp = 0.0f;
        processLP (in, g, lp, hp);
        return hp;
    }
};

/** TPT 2-pole State-Variable Filter (SVF) with feedback saturation (FAT). */
struct SVFTPT
{
    float s1 = 0.0f;
    float s2 = 0.0f;
    float dG = 0.0f, dR = 0.0f, dCached = 1.0f; // the momentary division of process () for the last g and R (valid without FAT)
    bool haveD = false;

    void reset() noexcept
    {
        s1 = 0.0f;
        s2 = 0.0f;
    }

    void process (float in, float g, float R, float fat,
                  float& lp, float& bp, float& hp, float& notch, float& peak) noexcept
    {
        s1 = sanitize (s1);
        s2 = sanitize (s2);

        // Clamping g to avoid extreme numerical issues near Nyquist
        const float gSafe = std::max (1e-5f, std::min (g, 50.0f));
        // FAT: the damping grows with the band-pass amplitude (a dissipative nonlinearity in the feedback path), so the resonance saturates instead
        // of growing; the earlier version clipped the integrator input, which broke the trapezoidal relation and ran away at high resonance
        float damping, dEff;
        if (fat > 0.001f)
        {
            damping = 2.0f * R * (1.0f + std::min (4.0f * fat * s1 * s1, 30.0f));
            dEff = 1.0f / (1.0f + damping * gSafe + gSafe * gSafe); // the same linear filter with the momentary damping: stable for any damping > 0
        }
        else
        {
            damping = 2.0f * R;
            // without FAT the damping is a function of R alone: the division is redone only when g or R change
            if (!(haveD && gSafe == dG && R == dR))
            {
                dCached = 1.0f / (1.0f + damping * gSafe + gSafe * gSafe);
                dG = gSafe;
                dR = R;
                haveD = true;
            }
            dEff = dCached;
        }
        const float hp_val = (in - (damping + gSafe) * s1 - s2) * dEff;
        const float v1 = gSafe * hp_val;
        float bp_val = v1 + s1;
        s1 = sanitize (v1 + bp_val);

        float v2 = gSafe * bp_val;
        float lp_val = v2 + s2;
        s2 = sanitize (v2 + lp_val);

        lp = lp_val;
        bp = bp_val;
        hp = hp_val;
        notch = hp_val + lp_val;
        peak = lp_val - hp_val;
    }
};

/** Moog 4-pole transistor ladder model. */
struct Ladder4Pole
{
    float s[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float lastG = 0.0f, cG = 0.0f, cG0 = 0.0f, cG2 = 0.0f, cG3 = 0.0f, cG4 = 0.0f;
    bool haveG = false;

    void reset() noexcept
    {
        for (int i = 0; i < 4; ++i)
            s[i] = 0.0f;
    }

    void process (float in, float g, float res, float fat, float drive,
                  float& y1, float& y2, float& y3, float& y4, bool linearFeedback = false, bool clipInput = true) noexcept
    {
        for (int i = 0; i < 4; ++i)
            s[i] = sanitize (s[i]);

        // the coefficients are a function of g alone: kept while g stays the same (a held or constant cutoff)
        if (!(haveG && g == lastG))
        {
            const float gSafe = std::max (1e-5f, std::min (g, 50.0f)); // never binds: the cutoff is clamped to 0.49 * sampleRate before, so g <= tan (0.49 * pi) = 31.8
            cG = gSafe / (1.0f + gSafe);
            cG0 = 1.0f / (1.0f + gSafe);
            cG2 = cG * cG;
            cG3 = cG2 * cG;
            cG4 = cG3 * cG;
            lastG = g;
            haveG = true;
        }
        const float G = cG, G0 = cG0, G2 = cG2, G3 = cG3, G4 = cG4;

        // Exact ZDF feedback prediction
        const float S = G0 * (G3 * s[0] + G2 * s[1] + G * s[2] + s[3]);

        // Feedback coefficient: k safely below runaway threshold (k < 4.0)
        const float k = linearFeedback ? 3.99f * res : 3.85f * res * (1.0f - 0.05f * res);
        const float driveGain = 1.0f + 2.0f * drive;

        // Feedback saturation (FAT tames large resonance excursions without inflating small-signal gain)
        float fb = softClip (S);
        if (fat > 0.001f)
            fb = fb / (1.0f + 2.0f * fat * (S * S));

        const float rawU = (driveGain * in - k * fb) / (1.0f + k * G4);
        const float u = clipInput ? softClip (rawU) : rawU;

        // Stage 1
        float v0 = G * (u - s[0]);
        y1 = v0 + s[0];
        s[0] = sanitize (v0 + y1);

        // Stage 2
        float v1 = G * (y1 - s[1]);
        y2 = v1 + s[1];
        s[1] = sanitize (v1 + y2);

        // Stage 3
        float v2 = G * (y2 - s[2]);
        y3 = v2 + s[2];
        s[2] = sanitize (v2 + y3);

        // Stage 4
        float v3 = G * (y3 - s[3]);
        y4 = v3 + s[3];
        s[3] = sanitize (v3 + y4);
    }
};

/** TB-303 diode ladder model with highpass in resonance feedback. The feedback is delay-free: with the four (uncoupled) stage states fixed the output is linear in the
    loop input u, so the loop u = sc (D - k sc (hp (y4 (u)))) is solved in the same sample: a linear solve for the start and one Newton step on the exact scalar equation
    (3.3). The coefficients are cached on (g, res, sampleRate). */
struct DiodeLadder
{
    float s[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float hpState = 0.0f;

    // cache: the key (a value that cannot be a real one until the first call) and what is derived from it
    bool haveCoef = false;
    float lastG = -1.0f, lastRes = -1.0f, lastSr = -1.0f;
    float cG = 0.0f, cG0 = 0.0f, cG2 = 0.0f, cG3 = 0.0f, cG4 = 0.0f;
    float cA = 0.0f, cTwoGHp = 0.0f, cK = 0.0f, cC = 0.0f, cInvDen = 0.0f;

    void reset() noexcept
    {
        for (int i = 0; i < 4; ++i)
            s[i] = 0.0f;
        hpState = 0.0f;
        haveCoef = false;
    }

    float process (float in, float g, float res, float drive, float sampleRate) noexcept
    {
        for (int i = 0; i < 4; ++i)
            s[i] = sanitize (s[i]);
        hpState = sanitize (hpState);

        if (!(haveCoef && g == lastG && res == lastRes && sampleRate == lastSr))
        {
            const float gSafe = std::max (1e-5f, std::min (g, 50.0f)); // as Ladder4Pole: never binds, the caller clamps the cutoff to 0.49 * sampleRate
            cG = gSafe / (1.0f + gSafe);
            cG0 = 1.0f / (1.0f + gSafe);
            cG2 = cG * cG;
            cG3 = cG2 * cG;
            cG4 = cG3 * cG;

            // 303 feedback high-pass around 30 Hz
            const float gHp = std::tan (kPi * 30.0f / sampleRate);
            const float gHpSafe = std::max (1e-5f, std::min (gHp, 0.5f));
            const float GHp = gHpSafe / (1.0f + gHpSafe);
            cA = 1.0f / (1.0f + gHpSafe);
            cTwoGHp = 2.0f * GHp;

            cK = 3.82f * res;
            cC = cA * cG4;
            cInvDen = 1.0f / (1.0f + cK * cC);
            lastG = g;
            lastRes = res;
            lastSr = sampleRate;
            haveCoef = true;
        }
        const float G = cG, G2 = cG2, G3 = cG3;
        const float k = cK, c = cC;

        const float D = (1.0f + 4.0f * drive) * in;
        float u;
        if (k == 0.0f)
            u = softClip (D);
        else
        {
            // the output of the stages for u = 0, then the feedback high-pass on it: fbHP = p + c u
            const float S = cG0 * (G3 * s[0] + G2 * s[1] + G * s[2] + s[3]);
            const float p = cA * (S - hpState);
            // the linear solve is the start value; two Newton steps on f (u) = u - sc (D - k sc (p + c u)) correct it (f' >= 1, so u stays a convex mix of u0 and sc (A), inside [-1, 1])
            const float u0 = std::max (-1.0f, std::min ((D - k * softClip (p)) * cInvDen, 1.0f));
            float d1 = 0.0f, d2 = 0.0f;
            const float sc1 = softClipAndSlope (p + c * u0, d1);
            const float sc2 = softClipAndSlope (D - k * sc1, d2);
            const float f = u0 - sc2;
            const float fd = 1.0f + d2 * k * d1 * c;
            u = u0 - f / fd;
            // a second Newton step (risks: "the Newton step is not accurate enough on the real signal"): one more pair of softClip evaluations
            // and one division; near the Nyquist (g up to 31.8) the first step leaves 3e-3 of relative error, two steps bring it below 1e-3
            const float sc1b = softClipAndSlope (p + c * u, d1);
            const float sc2b = softClipAndSlope (D - k * sc1b, d2);
            u -= (u - sc2b) / (1.0f + d2 * k * d1 * c);
        }

        float y = u;
        for (int i = 0; i < 4; ++i)
        {
            const float v = G * (y - s[i]);
            y = v + s[i];
            s[i] = sanitize (v + y);
        }
        hpState = sanitize (hpState + cTwoGHp * (y - hpState));
        return y;
    }
};

/** Standard biquad filter section (Audio EQ Cookbook) with bit-exact coefficient memoization. */
struct Biquad
{
    enum class CoefKind : uint8_t { none = 0, lowShelf, peaking, highShelf, highpass, lowpass, bandpass, importedHigh2, importedLow2, importedBand2 };

    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
    float x1 = 0.0f, x2 = 0.0f;
    float y1 = 0.0f, y2 = 0.0f;
    CoefKind coefKind = CoefKind::none;
    uint32_t kFc = 0, kSr = 0, kGain = 0, kQ = 0;

    void reset() noexcept
    {
        x1 = 0.0f;
        x2 = 0.0f;
        y1 = 0.0f;
        y2 = 0.0f;
    }

    bool coefHit (CoefKind kind, float fc, float sampleRate, float gainDb, float Q) noexcept
    {
        uint32_t bFc, bSr, bGain, bQ;
        std::memcpy (&bFc, &fc, 4);
        std::memcpy (&bSr, &sampleRate, 4);
        std::memcpy (&bGain, &gainDb, 4);
        std::memcpy (&bQ, &Q, 4);
        if (coefKind == kind && kFc == bFc && kSr == bSr && kGain == bGain && kQ == bQ)
            return true;
        coefKind = kind;
        kFc = bFc;
        kSr = bSr;
        kGain = bGain;
        kQ = bQ;
        return false;
    }

    float process (float in) noexcept
    {
        x1 = sanitize (x1);
        x2 = sanitize (x2);
        y1 = sanitize (y1);
        y2 = sanitize (y2);

        const float out = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = in;
        y2 = y1;
        y1 = sanitize (out);
        return y1;
    }

    void setLowShelf (float fc, float sampleRate, float gainDb, float Q) noexcept
    {
        if (coefHit (CoefKind::lowShelf, fc, sampleRate, gainDb, Q))
            return;
        const float A = (gainDb == 0.0f) ? 1.0f : std::pow (10.0f, gainDb / 40.0f);
        const float sqrtA = (gainDb == 0.0f) ? 1.0f : std::sqrt (A);
        const float w0 = 2.0f * kPi * std::max (20.0f, std::min (fc, sampleRate * 0.49f)) / sampleRate;
        const float cosw0 = std::cos (w0);
        const float sinw0 = std::sin (w0);
        const float alpha = sinw0 / (2.0f * std::max (0.1f, Q));
        const float twoSqrtAAlpha = 2.0f * sqrtA * alpha;

        const float a0 = (A + 1.0f) + (A - 1.0f) * cosw0 + twoSqrtAAlpha;
        b0 = (A * ((A + 1.0f) - (A - 1.0f) * cosw0 + twoSqrtAAlpha)) / a0;
        b1 = (2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw0)) / a0;
        b2 = (A * ((A + 1.0f) - (A - 1.0f) * cosw0 - twoSqrtAAlpha)) / a0;
        a1 = (-2.0f * ((A - 1.0f) + (A + 1.0f) * cosw0)) / a0;
        a2 = ((A + 1.0f) + (A - 1.0f) * cosw0 - twoSqrtAAlpha) / a0;
    }

    void setPeakingEQ (float fc, float sampleRate, float gainDb, float Q) noexcept
    {
        if (coefHit (CoefKind::peaking, fc, sampleRate, gainDb, Q))
            return;
        const float A = (gainDb == 0.0f) ? 1.0f : std::pow (10.0f, gainDb / 40.0f);
        const float w0 = 2.0f * kPi * std::max (20.0f, std::min (fc, sampleRate * 0.49f)) / sampleRate;
        const float cosw0 = std::cos (w0);
        const float sinw0 = std::sin (w0);
        const float alpha = sinw0 / (2.0f * std::max (0.1f, Q));

        const float a0 = 1.0f + alpha / A;
        b0 = (1.0f + alpha * A) / a0;
        b1 = (-2.0f * cosw0) / a0;
        b2 = (1.0f - alpha * A) / a0;
        a1 = (-2.0f * cosw0) / a0;
        a2 = (1.0f - alpha / A) / a0;
    }

    /** Cookbook second order low-pass (unit gain below the corner). */
    void setLowpass (float fc, float sampleRate, float Q) noexcept
    {
        if (coefHit (CoefKind::lowpass, fc, sampleRate, 0.0f, Q))
            return;
        const float w0 = 2.0f * kPi * std::max (20.0f, std::min (fc, sampleRate * 0.49f)) / sampleRate;
        const float cosw0 = std::cos (w0);
        const float alpha = std::sin (w0) / (2.0f * std::max (0.1f, Q));
        const float a0 = 1.0f + alpha;
        b0 = (1.0f - cosw0) * 0.5f / a0;
        b1 = (1.0f - cosw0) / a0;
        b2 = b0;
        a1 = -2.0f * cosw0 / a0;
        a2 = (1.0f - alpha) / a0;
    }

    /** The band section of the second order imported equaliser types (measured, see docs/dsp-knowledge/voice-control.md): the poles of the analog resonator at (fc, Q) sampled by
        pole matching (z = exp (s T)) and the numerator of the type with the gain matched at low frequency: high-pass dc / (w0 T)^2 (1 - z^-1)^2, band-pass 0.68 dc / (w0 T) (1, -1/2, -1/2),
        low-pass dc (0.1, 0.8, 0.1). dc is the DC gain of the denominator. fc may reach the Nyquist frequency (the source corner runs up to 22 kHz). Q below one half gives two
        real poles. */
    void setImportedSection (CoefKind kind, float fc, float sampleRate, float Q) noexcept
    {
        if (coefHit (kind, fc, sampleRate, 0.0f, Q))
            return;
        const double w0t = 2.0 * 3.14159265358979323846 * std::max (5.0, std::min (static_cast<double> (fc), 0.5 * static_cast<double> (sampleRate))) / static_cast<double> (sampleRate);
        const double q = std::max (0.2, static_cast<double> (Q));
        const double k = 1.0 / (2.0 * q);
        double den1 = 0.0, den2 = 0.0;
        if (q >= 0.5)
        {
            const double r = std::exp (-w0t * k);
            const double th = w0t * std::sqrt (std::max (0.0, 1.0 - k * k));
            den1 = -2.0 * r * std::cos (th);
            den2 = r * r;
        }
        else
        {
            const double d = std::sqrt (k * k - 1.0);
            const double p1 = std::exp (w0t * (-k + d)), p2 = std::exp (w0t * (-k - d));
            den1 = -(p1 + p2);
            den2 = p1 * p2;
        }
        const double dc = 1.0 + den1 + den2;
        double n0 = 0.0, n1 = 0.0, n2 = 0.0;
        switch (kind)
        {
            case CoefKind::importedHigh2: n0 = dc / (w0t * w0t); n1 = -2.0 * n0; n2 = n0; break;
            case CoefKind::importedBand2: n0 = 0.68 * dc / w0t; n1 = -0.5 * n0; n2 = -0.5 * n0; break;
            default: n0 = 0.1 * dc; n1 = 0.8 * dc; n2 = 0.1 * dc; break;
        }
        b0 = static_cast<float> (n0);
        b1 = static_cast<float> (n1);
        b2 = static_cast<float> (n2);
        a1 = static_cast<float> (den1);
        a2 = static_cast<float> (den2);
    }

    /** Cookbook second order band-pass with the constant skirt gain (peak gain Q at the corner). */
    void setBandpass (float fc, float sampleRate, float Q) noexcept
    {
        if (coefHit (CoefKind::bandpass, fc, sampleRate, 0.0f, Q))
            return;
        const float w0 = 2.0f * kPi * std::max (20.0f, std::min (fc, sampleRate * 0.49f)) / sampleRate;
        const float cosw0 = std::cos (w0);
        const float sinw0 = std::sin (w0);
        const float alpha = sinw0 / (2.0f * std::max (0.1f, Q));
        const float a0 = 1.0f + alpha;
        b0 = sinw0 * 0.5f / a0;
        b1 = 0.0f;
        b2 = -b0;
        a1 = -2.0f * cosw0 / a0;
        a2 = (1.0f - alpha) / a0;
    }

    /** Cookbook second order high-pass (unit gain above the corner). */
    void setHighpass (float fc, float sampleRate, float Q) noexcept
    {
        if (coefHit (CoefKind::highpass, fc, sampleRate, 0.0f, Q))
            return;
        const float w0 = 2.0f * kPi * std::max (20.0f, std::min (fc, sampleRate * 0.49f)) / sampleRate;
        const float cosw0 = std::cos (w0);
        const float alpha = std::sin (w0) / (2.0f * std::max (0.1f, Q));
        const float a0 = 1.0f + alpha;
        b0 = (1.0f + cosw0) * 0.5f / a0;
        b1 = -(1.0f + cosw0) / a0;
        b2 = b0;
        a1 = -2.0f * cosw0 / a0;
        a2 = (1.0f - alpha) / a0;
    }

    void setHighShelf (float fc, float sampleRate, float gainDb, float Q) noexcept
    {
        if (coefHit (CoefKind::highShelf, fc, sampleRate, gainDb, Q))
            return;
        const float A = (gainDb == 0.0f) ? 1.0f : std::pow (10.0f, gainDb / 40.0f);
        const float sqrtA = (gainDb == 0.0f) ? 1.0f : std::sqrt (A);
        const float w0 = 2.0f * kPi * std::max (20.0f, std::min (fc, sampleRate * 0.49f)) / sampleRate;
        const float cosw0 = std::cos (w0);
        const float sinw0 = std::sin (w0);
        const float alpha = sinw0 / (2.0f * std::max (0.1f, Q));
        const float twoSqrtAAlpha = 2.0f * sqrtA * alpha;

        const float a0 = (A + 1.0f) - (A - 1.0f) * cosw0 + twoSqrtAAlpha;
        b0 = (A * ((A + 1.0f) + (A - 1.0f) * cosw0 + twoSqrtAAlpha)) / a0;
        b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw0)) / a0;
        b2 = (A * ((A + 1.0f) + (A - 1.0f) * cosw0 - twoSqrtAAlpha)) / a0;
        a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cosw0)) / a0;
        a2 = ((A + 1.0f) - (A - 1.0f) * cosw0 - twoSqrtAAlpha) / a0;
    }
};

/** Circular delay line with fractional interpolation. */
class DelayLine
{
public:
    /** Owning form: the line allocates its own storage (maxSamples + 4 floats). */
    void prepare (size_t maxSamples)
    {
        owned_.assign (maxSamples + 4, 0.0f);
        data_ = owned_.data();
        size_ = owned_.size();
        writeIndex_ = 0;
        written_ = false;
    }

    /** Adopts pre-allocated, zeroed storage off the audio thread without allocating or freeing when currently empty. */
    void adopt (std::vector<float>&& buf) noexcept
    {
        if (!owned_.empty() || buf.empty())
            return;
        owned_ = std::move (buf);
        data_ = owned_.data();
        size_ = owned_.size();
        writeIndex_ = 0;
        written_ = false;
    }

    /** Non-owning form: the line runs on `length` floats of storage somebody else owns (FilterImpl's delay arena; a length is what prepare () would allocate: maxSamples + 4).
        The storage must be zero and outlive the line; the line does not clear it here. Every read / write below is the one of the owning form. */
    void bind (float* externalBuf, size_t length) noexcept
    {
        owned_.clear();
        owned_.shrink_to_fit();
        data_ = externalBuf;
        size_ = externalBuf != nullptr ? length : 0;
        writeIndex_ = 0;
        written_ = false;
    }

    /** Forgets what was written without touching the storage (the owner has zeroed it already). */
    void rewind() noexcept
    {
        writeIndex_ = 0;
        written_ = false;
    }

    /** Heap bytes this line owns (0 for a bound line). */
    size_t ownedBytes() const noexcept { return owned_.capacity() * sizeof (float); }
    size_t ownedAllocs() const noexcept { return owned_.capacity() != 0 ? 1u : 0u; }

    /** A line that was never written is all zero at index 0 already: only a written one is cleared (a voice resets its filters at every
        note and most filter types never touch their delay lines). */
    void reset() noexcept
    {
        if (!written_)
            return;
        std::fill (data_, data_ + size_, 0.0f);
        writeIndex_ = 0;
        written_ = false;
    }

    void write (float in) noexcept
    {
        if (size_ == 0)
            return;
        written_ = true;
        data_[writeIndex_] = sanitize (in);
        // (writeIndex_ + 1) % size without the integer division, which 32 bit ARM makes through a library call
        if (++writeIndex_ == size_)
            writeIndex_ = 0;
    }
    /** write () of a value the caller has sanitized already (the pair kernels sanitize in the lanes): the same store without the scalar compares. */
    void writeSanitized (float in) noexcept
    {
        if (size_ == 0)
            return;
        written_ = true;
        data_[writeIndex_] = in;
        if (++writeIndex_ == size_)
            writeIndex_ = 0;
    }

    /** Where a delay of `delaySamples` reads: the whole samples and the fraction, as read () works them out. A caller that reads the same delay sample after sample
        keeps the tap (pair kernels of filter.cpp). The line must not be empty. */
    struct Tap
    {
        size_t intD = 1;
        float frac = 0.0f;
    };
    bool empty() const noexcept { return size_ == 0; }
    Tap tapFor (float delaySamples) const noexcept
    {
        const float maxD = static_cast<float> (size_ - 2);
        const float d = std::max (1.0f, std::min (delaySamples, maxD));
        Tap t;
        t.intD = static_cast<size_t> (d);
        t.frac = d - static_cast<float> (t.intD);
        return t;
    }
    float readInt (size_t intD) const noexcept
    {
        if (size_ == 0)
            return 0.0f;
        const size_t size = size_;
        size_t i1 = writeIndex_ + size - intD;
        if (i1 >= size)
            i1 -= size;
        return data_[i1];
    }

    float readTap (const Tap& t) const noexcept
    {
        const size_t intD = t.intD;
        const float frac = t.frac;
        const size_t size = size_;
        size_t i1 = writeIndex_ + size - intD;
        if (i1 >= size)
            i1 -= size;
        const size_t i2 = (i1 == 0 ? size : i1) - 1;
        return data_[i1] * (1.0f - frac) + data_[i2] * frac;
    }

    float read (float delaySamples) const noexcept
    {
        if (size_ == 0)
            return 0.0f;

        const float maxD = static_cast<float> (size_ - 2);
        const float d = std::max (1.0f, std::min (delaySamples, maxD));
        const auto intD = static_cast<size_t> (d);
        const float frac = d - static_cast<float> (intD);

        const size_t size = size_;
        // intD <= size - 2 and writeIndex_ < size, so i1 is in [0, size) and i2 = (i1 - 1) mod size.
        size_t i1 = writeIndex_ + size - intD;
        if (i1 >= size)
            i1 -= size;
        const size_t i2 = (i1 == 0 ? size : i1) - 1;

        return data_[i1] * (1.0f - frac) + data_[i2] * frac;
    }

    /** Four-point Catmull-Rom cubic interpolation at delaySamples in [2, size - 3]. */
    float readCubic (float delaySamples) const noexcept
    {
        if (size_ < 6)
            return read (delaySamples);
        const float maxD = static_cast<float> (size_ - 3);
        const float d = std::max (2.0f, std::min (delaySamples, maxD));
        const auto intD = static_cast<size_t> (d);
        const float frac = d - static_cast<float> (intD);
        const size_t size = size_;
        size_t i1 = writeIndex_ + size - intD;
        if (i1 >= size)
            i1 -= size;
        const size_t i0 = (i1 + 1 == size) ? 0 : (i1 + 1);
        const size_t i2 = (i1 == 0 ? size : i1) - 1;
        const size_t i3 = (i2 == 0 ? size : i2) - 1;
        const float y0 = data_[i0], y1 = data_[i1], y2 = data_[i2], y3 = data_[i3];
        const float c0 = y1;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * frac + c2) * frac + c1) * frac + c0;
    }

private:
    std::vector<float> owned_;
    float* data_ = nullptr;
    size_t size_ = 0;
    size_t writeIndex_ = 0;
    bool written_ = false;
};

/** Allpass filter diffuser stage with feedback. */
struct AllpassDiffuser
{
    DelayLine delay;
    float gain = 0.5f;

    void prepare (size_t samples, float g)
    {
        delay.prepare (samples);
        gain = g;
    }

    /** The delay on `length` floats of somebody else's storage (see DelayLine::bind). */
    void bind (float* externalBuf, size_t length, float g) noexcept
    {
        delay.bind (externalBuf, length);
        gain = g;
    }

    void reset() noexcept
    {
        delay.reset();
    }

    float process (float in) noexcept
    {
        const float delayed = delay.readInt (1);
        const float x = in - gain * delayed;
        const float out = delayed + gain * x;
        delay.write (x);
        return sanitize (out);
    }
};

} // namespace synthyboy::filters

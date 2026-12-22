// SynthyBoy - core/fx-extra-b: classic wavetable synth FX 'Bode' implementation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "bode.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace synthyboy::fx
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

inline float sanitize (float v) noexcept
{
    // Bit-pattern range check: keeps finite |v| >= 1e-15f, zeroes NaN/Inf/subnormals/tiny values without VFP flag stalls on ARMv7.
    constexpr float kTiny = 1.0e-15f;
    uint32_t u, tiny;
    std::memcpy (&u, &v, 4);
    std::memcpy (&tiny, &kTiny, 4);
    return ((u & 0x7fffffffu) - tiny < 0x7f800000u - tiny) ? v : 0.0f;
}

// Loop limit matching the engine's delay effects (fx_effects.h: loopLimit bound = 8.0).
// Bounds the feedback loop while preserving linear headroom up to +-8.0.
constexpr float kLoopLimit = 8.0f;

inline float softLimit (float v) noexcept
{
    return kLoopLimit * std::clamp (v * (1.0f / kLoopLimit), -1.0f, 1.0f);
}
} // namespace

Bode::Bode() noexcept
{
    initHilbertFilter();
}

void Bode::initHilbertFilter() noexcept
{
    // Kaiser-windowed (beta = 4.5) FIR Hilbert transformer of odd length kHilbertTaps:
    // preserves 64-sample latency while narrowing the <800 Hz transition band (600 Hz image <-50 dBc vs -28 dBc Blackman).
    auto besselI0 = [] (double x) noexcept -> double
    {
        double sum = 1.0, term = 1.0;
        const double halfX = 0.5 * x;
        for (int m = 1; term > 1e-16 * sum && m < 64; ++m)
        {
            const double ratio = halfX / static_cast<double> (m);
            term *= ratio * ratio;
            sum += term;
        }
        return sum;
    };
    constexpr double kKaiserBeta = 4.5;
    const double invDenom = 1.0 / besselI0 (kKaiserBeta);
    const int M = kHilbertLatency;
    for (int i = 0; i < kHilbertTaps; ++i)
    {
        const int k = i - M;
        if (k == 0 || (k % 2) == 0)
        {
            m_hilbertCoeffs[static_cast<size_t> (i)] = 0.0f;
        }
        else
        {
            // Ideal impulse response: h[k] = 2 / (pi * k) for odd k
            const double idealH = 2.0 / (kPi * static_cast<double> (k));
            const double norm = static_cast<double> (k) / static_cast<double> (M);
            const double w = besselI0 (kKaiserBeta * std::sqrt (std::max (0.0, 1.0 - norm * norm))) * invDenom;
            m_hilbertCoeffs[static_cast<size_t> (i)] = static_cast<float> (idealH * w);
        }
    }
    for (int j = 0; j < kHilbertLatency / 2; ++j)
        m_hilbertOdd[static_cast<size_t> (j)] = m_hilbertCoeffs[static_cast<size_t> (M + 2 * j + 1)];
}

void Bode::prepare (double sampleRate, int maxBlock)
{
    m_sampleRate = std::clamp (sampleRate, 22050.0, 192000.0);
    m_maxBlock = std::clamp (maxBlock, 1, 4096);

    m_histL.assign (static_cast<size_t> (2 * kHilbertTaps), 0.0f);
    m_histR.assign (static_cast<size_t> (2 * kHilbertTaps), 0.0f);
    m_histPos = 0;

    m_dryDelayL.assign (static_cast<size_t> (kHilbertLatency), 0.0f);
    m_dryDelayR.assign (static_cast<size_t> (kHilbertLatency), 0.0f);
    m_dryPos = 0;

    // Up to 2.5 seconds delay buffer
    m_delayCapacity = static_cast<int> (std::ceil (2.5 * m_sampleRate));
    m_delayBufL.assign (static_cast<size_t> (m_delayCapacity), 0.0f);
    m_delayBufR.assign (static_cast<size_t> (m_delayCapacity), 0.0f);
    m_delayWritePos = 0;

    m_classicL.prepare (m_sampleRate);
    m_classicR.prepare (m_sampleRate);
    classicDryDelay = std::clamp (static_cast<int> (std::lround (bode_classic::kDryDelay * m_sampleRate / 48000.0)), 1, 63);

    reset();
}

void Bode::reset() noexcept
{
    std::fill (m_histL.begin(), m_histL.end(), 0.0f);
    std::fill (m_histR.begin(), m_histR.end(), 0.0f);
    m_histPos = 0;

    std::fill (m_dryDelayL.begin(), m_dryDelayL.end(), 0.0f);
    std::fill (m_dryDelayR.begin(), m_dryDelayR.end(), 0.0f);
    m_dryPos = 0;

    std::fill (m_delayBufL.begin(), m_delayBufL.end(), 0.0f);
    std::fill (m_delayBufR.begin(), m_delayBufR.end(), 0.0f);
    m_delayWritePos = 0;

    m_classicL.reset();
    m_classicR.reset();
    m_classicDryL.fill (0.0f);
    m_classicDryR.fill (0.0f);
    m_classicDryPos = 0;

    m_carrierPhase = 0.0;
    m_blurPhaseL = 0.0;
    m_blurPhaseR = 0.0;
}

void Bode::retrig() noexcept
{
    m_carrierPhase = 0.0;
}

void Bode::process (float* l, float* r, int n) noexcept
{
    if (l == nullptr || r == nullptr || n <= 0)
        return;

    const bool classic = params.classic;
    // classic: Direction carries the sign of the source Shift, the Shift knob is 0 .. 1
    const float shiftNorm = classic ? std::clamp (params.shift, 0.0f, 1.0f) * (params.dir < 0.0f ? -1.0f : 1.0f) : std::clamp (params.shift, -1.0f, 1.0f);
    const float rangeHz = std::clamp (params.range, 0.0f, 5000.0f);
    const double deltaFreq = static_cast<double> (shiftNorm * rangeHz);
    const double phaseInc = kTwoPi * deltaFreq / m_sampleRate;

    // DIR and WIDTH sideband gains
    const float dir = std::clamp (params.dir, -1.0f, 1.0f);
    const float width = std::clamp (params.width, 0.0f, 1.0f);
    const float u = 0.5f * (dir + 1.0f);
    const float w = 0.5f * width * (1.0f - std::abs (dir));
    // classic: Width alone weighs the sidebands, the left channel takes the lower one (Width 1: left down, right up; Width 0: both sidebands in both channels)
    // the Output Mix m moves the sideband weights: upper U = (1 + m) / 2, the width splits them by p = Width (1 - |m|) / 2 (L: upper U - p, R: upper U + p; the lower weights are the complements)
    const float outMix = std::clamp (params.outMix, -1.0f, 1.0f);
    const float classicU = 0.5f * (1.0f + outMix);
    const float classicP = 0.5f * width * (1.0f - std::abs (outMix));
    const float wUpL = classic ? classicU - classicP : std::clamp (u + w, 0.0f, 1.0f);
    const float wUpR = classic ? classicU + classicP : std::clamp (u - w, 0.0f, 1.0f);

    // Feedback and balance
    const float feedback = std::clamp (params.feedback, -0.95f, 0.95f);
    const float balance = std::clamp (params.balance, -1.0f, 1.0f);
    const float b = 0.5f * (balance + 1.0f);

    // Delay time in seconds
    double delaySec = 0.0;
    if (params.bpm && params.tempoBpm > 10.0)
        delaySec = params.delayBeats * (60.0 / params.tempoBpm);
    else
        delaySec = static_cast<double> (params.delay);
    delaySec = std::clamp (delaySec, 0.0001, 2.0);

    const float blurAmount = std::clamp (params.blur, 0.0f, 1.0f);
    const bool blurOff = blurAmount == 0.0f; // (a NaN is not 0)
    const double blurIncL = kTwoPi * 1.3 / m_sampleRate;
    const double blurIncR = kTwoPi * 1.9 / m_sampleRate;

    // Output trim and wet/dry mix
    const float mix = std::clamp (params.mix, 0.0f, 1.0f);
    const float omMix = 1.0f - mix;
    const float clampedLevel = std::clamp (params.level, -60.0f, 24.0f);
    const float outGain = (clampedLevel == 0.0f) ? 1.0f : std::pow (10.0f, clampedLevel * 0.05f);
    const float omWUpL = 1.0f - wUpL, omWUpR = 1.0f - wUpR, omB = 1.0f - b;
    const bool monoInput = params.monoInput;
    const bool hasFeedback = feedback != 0.0f;

    static_assert ((kHilbertLatency & (kHilbertLatency - 1)) == 0, "kHilbertLatency must be a power of two");
    constexpr int kDryMask = kHilbertLatency - 1;
    constexpr int M = kHilbertLatency;

    float* const histL = m_histL.data();
    float* const histR = m_histR.data();
    float* const dryDelayL = m_dryDelayL.empty() ? nullptr : m_dryDelayL.data();
    float* const dryDelayR = m_dryDelayR.empty() ? nullptr : m_dryDelayR.data();
    float* const delayBufL = m_delayCapacity > 0 ? m_delayBufL.data() : nullptr;
    float* const delayBufR = m_delayCapacity > 0 ? m_delayBufR.data() : nullptr;
    const float* const hOdd = m_hilbertOdd.data();

    int histPos = m_histPos;
    int dryPos = m_dryPos;
    int delayWritePos = m_delayWritePos;
    const int delayCap = m_delayCapacity;
    const double delayCapD = static_cast<double> (delayCap);
    const double sr = m_sampleRate;

    // Precompute constant delay split when blur is off (bit-identical, eliminates fmod/floor/div in the loop)
    const double fixedDelay = delaySec * sr;
    const int fixedDelayCeil = static_cast<int> (std::ceil (fixedDelay));
    const float fixedDelayFrac = static_cast<float> (static_cast<double> (fixedDelayCeil) - fixedDelay);
    const float fixedDelayOmFrac = 1.0f - fixedDelayFrac;

    // Double-precision phasor recurrence for carrier & blur LFOs (re-anchored every 64 samples: bit-identical in float, eliminates per-sample libm sin/cos)
    double carrierPhase = m_carrierPhase;
    double oscCos = std::cos (carrierPhase), oscSin = std::sin (carrierPhase);
    const bool carrierMoves = phaseInc != 0.0;
    const double oscStepCos = carrierMoves ? std::cos (phaseInc) : 1.0;
    const double oscStepSin = carrierMoves ? std::sin (phaseInc) : 0.0;

    double blurPhaseL = m_blurPhaseL, blurPhaseR = m_blurPhaseR;
    const bool needBlurTrig = hasFeedback && !blurOff && delayCap > 0;
    double bLCos = needBlurTrig ? std::cos (blurPhaseL) : 1.0;
    double bLSin = needBlurTrig ? std::sin (blurPhaseL) : 0.0;
    double bRCos = needBlurTrig ? std::cos (blurPhaseR) : 1.0;
    double bRSin = needBlurTrig ? std::sin (blurPhaseR) : 0.0;
    const double bLStepCos = needBlurTrig ? std::cos (blurIncL) : 1.0;
    const double bLStepSin = needBlurTrig ? std::sin (blurIncL) : 0.0;
    const double bRStepCos = needBlurTrig ? std::cos (blurIncR) : 1.0;
    const double bRStepSin = needBlurTrig ? std::sin (blurIncR) : 0.0;
    const double blurDepth = static_cast<double> (blurAmount) * 0.002;

    for (int i = 0; i < n; ++i)
    {
        if (i != 0 && (i & 63) == 0)
        {
            if (carrierMoves)
            {
                oscCos = std::cos (carrierPhase);
                oscSin = std::sin (carrierPhase);
            }
            if (needBlurTrig)
            {
                bLCos = std::cos (blurPhaseL);
                bLSin = std::sin (blurPhaseL);
                bRCos = std::cos (blurPhaseR);
                bRSin = std::sin (blurPhaseR);
            }
        }

        float inL = sanitize (l[i]);
        float inR = sanitize (r[i]);

        if (monoInput)
        {
            const float mono = 0.5f * (inL + inR);
            inL = mono;
            inR = mono;
        }

        // Align dry signal with Hilbert filter latency
        float dryL = inL;
        float dryR = inR;
        if (classic)
        {
            const int rp = (m_classicDryPos - classicDryDelay) & 63;
            m_classicDryL[static_cast<size_t> (m_classicDryPos)] = inL;
            m_classicDryR[static_cast<size_t> (m_classicDryPos)] = inR;
            dryL = m_classicDryL[static_cast<size_t> (rp)];
            dryR = m_classicDryR[static_cast<size_t> (rp)];
            m_classicDryPos = (m_classicDryPos + 1) & 63;
        }
        else if (dryDelayL != nullptr)
        {
            dryL = dryDelayL[dryPos];
            dryR = dryDelayR[dryPos];
            dryDelayL[dryPos] = inL;
            dryDelayR[dryPos] = inR;
            dryPos = (dryPos + 1) & kDryMask;
        }

        // Delay line reading with Blur modulation
        float delOutL = 0.0f;
        float delOutR = 0.0f;
        if (delayCap > 0)
        {
            if (hasFeedback)
            {
                if (blurOff)
                {
                    int idx0 = delayWritePos - fixedDelayCeil;
                    if (idx0 < 0) idx0 += delayCap;
                    const int idx1 = (idx0 + 1 == delayCap) ? 0 : (idx0 + 1);
                    delOutL = delayBufL[idx0] * fixedDelayOmFrac + delayBufL[idx1] * fixedDelayFrac;
                    delOutR = delayBufR[idx0] * fixedDelayOmFrac + delayBufR[idx1] * fixedDelayFrac;
                }
                else
                {
                    const double totalDelayL = std::clamp (delaySec + blurDepth * bLSin, 0.0001, 2.2) * sr;
                    const double totalDelayR = std::clamp (delaySec + blurDepth * bRCos, 0.0001, 2.2) * sr;

                    auto readDelay = [delayCap, delayCapD, delayWritePos] (const float* buf, double delaySamples) noexcept -> float
                    {
                        // delaySamples < delayCap, so rpos lies in (-delayCap, delayCap): one add wraps without fmod/floor; clamp idx0 against rounding to delayCap.
                        double wrapPos = static_cast<double> (delayWritePos) - delaySamples;
                        if (wrapPos < 0.0) wrapPos += delayCapD;
                        int idx0 = static_cast<int> (wrapPos);
                        if (idx0 >= delayCap) idx0 = 0;
                        const int idx1 = (idx0 + 1 == delayCap) ? 0 : (idx0 + 1);
                        const float frac = static_cast<float> (wrapPos - static_cast<double> (idx0));
                        return buf[idx0] * (1.0f - frac) + buf[idx1] * frac;
                    };

                    delOutL = readDelay (delayBufL, totalDelayL);
                    delOutR = readDelay (delayBufR, totalDelayR);

                    const double nbLC = bLCos * bLStepCos - bLSin * bLStepSin;
                    const double nbLS = bLSin * bLStepCos + bLCos * bLStepSin;
                    bLCos = nbLC;
                    bLSin = nbLS;
                    const double nbRC = bRCos * bRStepCos - bRSin * bRStepSin;
                    const double nbRS = bRSin * bRStepCos + bRCos * bRStepSin;
                    bRCos = nbRC;
                    bRSin = nbRS;
                }
            }
            blurPhaseL += blurIncL;
            if (blurPhaseL > kTwoPi) blurPhaseL -= kTwoPi;
            blurPhaseR += blurIncR;
            if (blurPhaseR > kTwoPi) blurPhaseR -= kTwoPi;
        }

        // Add feedback to input before Hilbert frequency shifter
        const float shiftInL = hasFeedback ? softLimit (inL + feedback * delOutL) : softLimit (inL);
        const float shiftInR = hasFeedback ? softLimit (inR + feedback * delOutR) : softLimit (inR);

        float iL, iR, qL = 0.0f, qR = 0.0f;
        if (classic)
        {
            // the allpass pair of the source: the in-phase and the quadrature path of both channels
            double ia, qa, ib, qb;
            m_classicL.process (static_cast<double> (shiftInL), ia, qa);
            m_classicR.process (static_cast<double> (shiftInR), ib, qb);
            iL = static_cast<float> (ia);
            qL = static_cast<float> (qa);
            iR = static_cast<float> (ib);
            qR = static_cast<float> (qb);
            if ((i & 1023) == 1023)
            {
                m_classicL.flushTiny();
                m_classicR.flushTiny();
            }
        }
        else
        {
            // Store into Hilbert history ring buffers (mirrored: write at pos and pos + kHilbertTaps)
            histL[histPos] = shiftInL;
            histR[histPos] = shiftInR;
            histL[histPos + kHilbertTaps] = shiftInL;
            histR[histPos + kHilbertTaps] = shiftInR;

            // In-phase signal is the center tap (delayed by M)
            const int centerIdx = histPos - M + kHilbertTaps;
            const float* const cL = histL + centerIdx;
            const float* const cR = histR + centerIdx;
            iL = cL[0];
            iR = cR[0];

            // Quadrature signal is the anti-symmetric odd-tap FIR convolution (32 taps)
            for (int j = 0; j < M / 2; ++j)
            {
                const int k = 2 * j + 1;
                const float c = hOdd[j];
                qL += c * (cL[-k] - cL[k]);
                qR += c * (cR[-k] - cR[k]);
            }

            if (++histPos == kHilbertTaps)
                histPos = 0;
        }

        // Single-sideband modulation
        const float cosOsc = static_cast<float> (oscCos);
        const float sinOsc = static_cast<float> (oscSin);
        if (carrierMoves)
        {
            carrierPhase += phaseInc;
            if (carrierPhase >= kTwoPi) carrierPhase -= kTwoPi;
            if (carrierPhase < 0.0) carrierPhase += kTwoPi;
            const double nextC = oscCos * oscStepCos - oscSin * oscStepSin;
            const double nextS = oscSin * oscStepCos + oscCos * oscStepSin;
            oscCos = nextC;
            oscSin = nextS;
        }

        const float upL = iL * cosOsc - qL * sinOsc;
        const float downL = iL * cosOsc + qL * sinOsc;

        const float upR = iR * cosOsc - qR * sinOsc;
        const float downR = iR * cosOsc + qR * sinOsc;

        // Direction and Width mixing
        const float shiftedL = wUpL * upL + omWUpL * downL;
        const float shiftedR = wUpR * upR + omWUpR * downR;

        // Write to delay buffer based on BALANCE parameter
        if (delayCap > 0)
        {
            delayBufL[delayWritePos] = omB * downL + b * upL;
            delayBufR[delayWritePos] = omB * downR + b * upR;
            if (++delayWritePos == delayCap)
                delayWritePos = 0;
        }

        // Wet/Dry mix and output level
        l[i] = sanitize ((omMix * dryL + mix * shiftedL) * outGain);
        r[i] = sanitize ((omMix * dryR + mix * shiftedR) * outGain);
    }

    m_histPos = histPos;
    m_dryPos = dryPos;
    m_delayWritePos = delayWritePos;
    m_carrierPhase = carrierPhase;
    m_blurPhaseL = blurPhaseL;
    m_blurPhaseR = blurPhaseR;
}
} // namespace synthyboy::fx

// SynthyBoy - engine: the multiband compressor with the look-ahead limiter and the peak compressor of classic wavetable synth.
// Original code.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include "fx_dsp.h"
#include "fx_makeup.h"

namespace synthyboy
{
namespace synth
{
class Compressor
{
public:
    bool fast = false; // tier low: the per sample powers by dsp/fastmath.h (relative error about 1e-6)
    struct Band { float lowerDb = -40, upperDb = -20, lowerRatio = 0, upperRatio = 0.5f, gainDb = 0; };
    /** mode 0 Compress, 1 Limit (look-ahead brickwall at the upper threshold), 2 classic wavetable synth (peak compressor). */
    struct Params { float mix = 1.0f, attack = 0.5f, release = 0.5f, crossLow = 120.0f, crossHigh = 2500.0f; int bands = 0, mode = 0; Band band[3]; bool classicLimit = false; };
    static constexpr float kLookAheadSeconds = 0.0015f;
    static constexpr float kClassicAttackTau = 0.492f;  // single band peak compressor: gain reduction attack time constant / Attack knob
    static constexpr float kClassicReleaseTau = 0.949f; // and the release time constant / Release knob
    static constexpr float kClassicLimitCeiling =3.3244f; // +10.434 dBFS pre-master (+7.394 dBFS = 2.3425 post-master) post-makeup hard ceiling in the imported classic limiter before its 12 Hz HPF
    static constexpr float kClassicBandGainCap = 63.0f;  // classic three band peak compressor: the largest gain of a band (its upward and its expansion stages together), measured as the plateau of a deep input

    /** The look-ahead in samples (the latency of the limit mode). */
    static int lookAheadFor (double sr) noexcept { return std::max (1, static_cast<int> (std::lround (kLookAheadSeconds * sr))); }

    void prepare (double sr)
    {
        sampleRate = sr;
        // Two components of the cold wet gain, fitted on saved three-band captures.
        wetFastDecay = static_cast<float> (std::exp (-48000.0 / (101.0 * sr)));
        wetSlowDecay = static_cast<float> (std::exp (-48000.0 / (729.0 * sr)));
        // The three-band peak mode removes DC at 12 Hz after the dry/wet blend.
        const float dc = std::tan (kPif * 12.0f / static_cast<float> (sr));
        for (auto& f : outputHighPass)
            f.set (1.0f, -1.0f, 0.0f, 1.0f + dc, dc - 1.0f, 0.0f);
        designValid = false;
        preValid = false;
        lookAhead = limiterWindow (p);
        const int cap = lookAheadFor (sr) + 8;
        const int singleBandCap = std::max (cap, std::min (kClassicDelayPeriod - 1, classicDelayFrames (1000.0)) + 8);
        for (int b = 0; b < 3; ++b)
            lim[b].prepare (b == 1 ? singleBandCap : cap);
        for (auto& channel : dry)
            channel.prepare (singleBandCap);
        reset();
    }
    void reset() noexcept
    {
        for (auto& c : lr) for (auto& b : c) b.reset();
        for (auto& b : lowAp) b.reset();
        for (auto& b : outputHighPass) b.reset();
        for (auto& e : envHi) e = 0.0f;
        for (auto& e : envLo) e = 1.0f;
        for (auto& b : lim) b.reset();
        for (auto& d : dry) d.reset();
        for (auto& x : compPower) x = 0.0f;
        for (auto& x : compPeak) x = 0.0f;
        for (auto& x : compFresh) x = true;
        for (auto& x : compGr) x = 0.0f;
        resetPeakWetGain();
        mixRamp.reset();
    }
    void set (const Params& np) noexcept
    {
        const bool mbPrev = p.mode == 2 && p.bands == 0, mbNext = np.mode == 2 && np.bands == 0;
        const bool hpPrev = mbPrev || (p.mode == 1 && p.classicLimit), hpNext = mbNext || (np.mode == 1 && np.classicLimit);
        if (hpPrev != hpNext)
            for (auto& f : outputHighPass)
                f.reset();
        if (mbPrev != mbNext)
        {
            designValid = false;
            resetPeakWetGain();
            for (auto& f : lowAp)
                f.reset();
            for (auto& x : compPower) x = 0.0f;
            for (auto& x : compPeak) x = 0.0f;
            for (auto& x : compFresh) x = true;
            for (auto& x : compGr) x = 0.0f;
        }
        if (p.mode != np.mode || p.bands != np.bands || p.classicLimit != np.classicLimit || p.attack != np.attack)
            lookAhead = limiterWindow (np);
        p = np;
        mixRamp.set (p.mix);
        // one split (two bands) for the Low / High band modes, two splits for Multiband; the single band mode uses no crossover
        const float f1 = p.bands == 2 ? p.crossHigh : p.crossLow, f2 = p.crossHigh;
        const int need = p.bands == 3 ? 0 : (p.bands == 0 ? 2 : 1); // the splits this mode runs
        // the designs (cos, sin and a power per filter) are made again only when a frequency or the mode's need changed (the exact bits); what the mode does not run is not designed
        if (designValid && need <= designNeed && (need == 0 || sameBits (f1, designF1)) && (need < 2 || sameBits (f2, designF2)))
            return;
        designValid = true;
        designNeed = need;
        designF1 = f1;
        designF2 = f2;
        if (need == 0)
            return;
        // designed once, for the left channel; the right channel copies the coefficients (the states stay apart)
        const float q = mbNext ? 0.70710678f : 0.7071f;
        lr[0][0].design (Biquad::lowpass, f1, q, 0.0f, sampleRate, 0.499f);
        lr[0][1].copyCoefficients (lr[0][0]);
        lr[0][2].design (Biquad::highpass, f1, q, 0.0f, sampleRate, 0.499f);
        lr[0][3].copyCoefficients (lr[0][2]);
        if (need == 2)
        {
            lr[0][4].design (Biquad::lowpass, f2, q, 0.0f, sampleRate, 0.499f);
            lr[0][5].copyCoefficients (lr[0][4]);
            lr[0][6].design (Biquad::highpass, f2, q, 0.0f, sampleRate, 0.499f);
            lr[0][7].copyCoefficients (lr[0][6]);
            // Outside peak mode, the low band passes an all-pass of the upper crossover so the three bands sum flat: one second order all pass with the poles of the crossover filters. It replaces
            // LP (f2)^2 + HP (f2)^2 (four biquads), which is this all pass for the exact Butterworth Q of 1 / sqrt (2); the Q of 0.7071 here makes the two differ by about -100 dB
            // (CPU review item 2; docs/MPC.md "Sound differences")
            lowAp[0].design (Biquad::allpass, f2, 0.7071f, 0.0f, sampleRate, 0.499f);
        }
        const int lastLr = need == 2 ? 8 : 4;
        for (int k = 0; k < lastLr; ++k)
            lr[1][k].copyCoefficients (lr[0][k]);
        if (need == 2)
            lowAp[1].copyCoefficients (lowAp[0]);
    }
    /** Test only: run the limiter as it was before the CPU review item M1. */
    void setReferenceLimiter (bool on) noexcept { for (auto& b : lim) b.reference = on; }
    int latencySamples() const noexcept { return p.mode == 1 ? lookAhead : 0; }

    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        const float sr = static_cast<float> (sampleRate);
        int use[3] = { 0, 1, 2 };
        if (p.bands == 1) { use[0] = 0; use[1] = 1; use[2] = 1; }
        if (p.bands == 2) { use[0] = 1; use[1] = 2; use[2] = 2; }
        if (p.bands == 3) { use[0] = use[1] = use[2] = 1; }
        const bool limitMode = p.mode == 1, compMode = p.mode == 2;
        // what the call needs of libm (the envelope times, the thresholds, the makeup and the ceiling, the classic wavetable synth smoothing constants) depends on the parameters only: made again only when
        // one of the keys changed (the exact bits), and only what the mode reads
        PreKey key {};
        key.attack = p.attack;
        key.release = p.release;
        key.srf = sr;
        key.mode = p.mode;
        key.bands = p.bands;
        key.classicLimit = p.classicLimit;
        for (int b = 0; b < 3; ++b)
            key.band[b] = p.band[b];
        if (!preValid || std::memcmp (&key, &preKey, sizeof key) != 0)
        {
            preKey = key;
            preValid = true;
            buildPre (use, sr, limitMode, compMode);
        }
        const float compAtkCo = pre.compAtkCo, compRelCo = pre.compRelCo, peakDecay = pre.peakDecay;
        const bool multibandPeak = compMode && p.bands == 0;
        const BandConst* const bc = pre.bc;
        const int bFirst = (p.bands == 3) ? 1 : 0;
        const int bLast = (p.bands == 0) ? 3 : 2;
        const bool fastMode = fast;
        const float mixV = p.mix;
        const bool rampMix = mixRamp.active (period);
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        auto powG = [fastMode] (float x, float y) noexcept { return fastMode ? (y == 0.0f ? 1.0f : fastmath::pow (x, y)) : std::pow (x, y); }; // tier low: exp2 / log2 forms
        if (limitMode)
            for (int b = bFirst; b < bLast; ++b)
                lim[b].resumNext(); // the running sum of the limiter's box filter is made exactly once per call (at most one control period of samples between two exact sums)
        for (int i = 0; i < n; ++i)
        {
            const float in[2] = { l[i], r[i] };
            float sig[3][2], out[2] = { 0.0f, 0.0f };
            if (p.bands == 3)
            {
                for (int c = 0; c < 2; ++c)
                {
                    sig[0][c] = 0.0f;
                    sig[1][c] = in[c];
                    sig[2][c] = 0.0f;
                }
            }
            else
            {
                for (int c = 0; c < 2; ++c)
                {
                    const float x = in[c];
                    float lowS = lr[c][1].process (lr[c][0].process (x));
                    float restS = lr[c][3].process (lr[c][2].process (x));
                    float midS = 0.0f, highS = 0.0f;
                    if (p.bands == 0)
                    {
                        midS = lr[c][5].process (lr[c][4].process (restS));
                        highS = lr[c][7].process (lr[c][6].process (restS));
                        if (! multibandPeak)
                            lowS = lowAp[c].process (lowS);
                    }
                    else midS = restS;
                    sig[0][c] = lowS; sig[1][c] = midS; sig[2][c] = highS;
                }
            }
            for (int b = bFirst; b < bLast; ++b)
            {
                const BandConst& k = bc[b];
                const float thrUdb = k.thrUdb, thrU = k.thrU, thrL = k.thrL;
                const float x2 = 0.5f * (sig[b][0] * sig[b][0] + sig[b][1] * sig[b][1]);
                const float Na = k.Na, Nr = k.Nr;
                // the lower (upward) envelope: the same in all the modes (skip div + pow when ratio is 0 or envelope is at thrL)
                float gLo = 1.0f;
                if (! multibandPeak && k.lowerExp != 0.0f)
                {
                    float& el = envLo[b];
                    const bool rising = x2 > el;
                    const float N = rising ? Na : Nr;
                    const float nextEl = fastMode ? (x2 + el * N) * (rising ? k.invNa1 : k.invNr1) : (x2 + el * N) / (N + 1.0f);
                    el = flushDenormal (std::max (std::min (nextEl, thrL), 1.0e-20f));
                    gLo = (el == thrL) ? 1.0f : powG (thrL / el, k.lowerExp);
                }
                float gHi = 1.0f;
                if (!limitMode && !compMode)
                {
                    float& eh = envHi[b];
                    const bool rising = x2 > eh;
                    const float N = rising ? Na : Nr;
                    const float nextEh = fastMode ? (x2 + eh * N) * (rising ? k.invNa1 : k.invNr1) : (x2 + eh * N) / (N + 1.0f);
                    eh = flushDenormal (std::max (nextEh, thrU));
                    gHi = (eh == thrU || k.upperExp == 0.0f) ? 1.0f : powG (thrU / eh, k.upperExp);
                }
                else if (multibandPeak)
                {
                    // Smooth stereo power first, then hold its peak with a linear dB release.
                    float& power = compPower[b];
                    if (compFresh[b])
                    {
                        // a fresh instance of the source stays neutral until its first sample (a note 0.2 s after the start reads -2.1 dB in the first 2 ms, ours +10.2 dB at the gain cap): the detector sits at the lower threshold
                        if (x2 > 0.0f) compFresh[b] = false;
                        else { power = thrL; compPeak[b] = thrL; }
                    }
                    power = flushDenormal (power + (x2 - power) * pre.powerCo);
                    float& peak = compPeak[b];
                    peak = flushDenormal (std::max (power, peak * pre.powerDecay[b]));
                    // Both knees follow the same held stereo power in this mode.
                    if (k.lowerExp != 0.0f && peak < thrL)
                        gLo = powG (thrL / std::max (peak, 1.0e-20f), k.lowerExp);
                    gHi = k.upperRatio > 0.0f && peak > thrU ? powG (thrU / peak, k.upperExp) : 1.0f;
                }
                else if (compMode && ! multibandPeak)
                {
                    const float inst = std::max (std::fabs (sig[b][0]), std::fabs (sig[b][1]));
                    float& pk = compPeak[b];
                    pk = flushDenormal (std::max (inst, pk * peakDecay));
                    float target = 0.0f;
                    if (k.upperRatio > 0.0f && pk > k.compLogThr)
                    {
                        const float pks = std::max (pk, 1.0e-9f);
                        const float levelDb = fastMode ? (6.0205999f * fastmath::log2 (pks)) : (20.0f * std::log10 (pks));
                        target = k.upperRatio * std::max (levelDb - thrUdb, 0.0f);
                    }
                    float& gr = compGr[b];
                    gr = flushDenormal (gr + (target - gr) * (target > gr ? compAtkCo : compRelCo));
                    gHi = (gr == 0.0f) ? 1.0f : (fastMode ? fastmath::pow10 (-gr * 0.05f) : std::pow (10.0f, -gr * 0.05f));
                }
                const float makeup = k.makeup;
                if (limitMode)
                {
                    // the look-ahead limiter at the ceiling thrU (the downward stage is replaced), stereo linked; the makeup comes after the limiter
                    float lo[2];
                    lim[b].process (sig[b][0] * gLo, sig[b][1] * gLo, k.ceilAmp, k.invNr, lookAhead, lo[0], lo[1]);
                    out[0] += lo[0] * makeup;
                    out[1] += lo[1] * makeup;
                }
                else
                {
                    const float totalGain = std::clamp (gHi * gLo, 0.0f, multibandPeak ? kClassicBandGainCap : 32.0f) * makeup;
                    out[0] += sig[b][0] * totalGain;
                    out[1] += sig[b][1] * totalGain;
                }
            }
            if (limitMode && p.classicLimit)
            {
                out[0] = std::clamp (out[0], -kClassicLimitCeiling, kClassicLimitCeiling);
                out[1] = std::clamp (out[1], -kClassicLimitCeiling, kClassicLimitCeiling);
            }
            float d[2] = { p.bands == 3 ? in[0] : sig[0][0] + sig[1][0] + sig[2][0],
                           p.bands == 3 ? in[1] : sig[0][1] + sig[1][1] + sig[2][1] };
            if (limitMode)
                for (int c = 0; c < 2; ++c)
                {
                    dry[c].push (d[c]);
                    d[c] = dry[c].readInt (lookAhead);
                }
            if (multibandPeak)
            {
                const float wetGain = peakWetGain (in[0], in[1]);
                out[0] *= wetGain;
                out[1] *= wetGain;
            }
            const float mNow = rampMix ? mixRamp.at (t0, i, invP) : mixV;
            l[i] = d[0] + (out[0] - d[0]) * mNow;
            r[i] = d[1] + (out[1] - d[1]) * mNow;
            if (multibandPeak || (limitMode && p.classicLimit))
            {
                l[i] = outputHighPass[0].process (l[i]);
                r[i] = outputHighPass[1].process (r[i]);
            }
        }
    }

private:
    // The three bands share the same measured wet gain before the output DC blocker.
    static constexpr float kPeakWetSettled = 1.0005605f;
    static constexpr float kPeakWetSlowWeight = 0.00525f;
    void resetPeakWetGain() noexcept
    {
        wetStarted = false;
        wetFastRemaining = 1.0f - kPeakWetSlowWeight;
        wetSlowRemaining = kPeakWetSlowWeight;
    }
    float peakWetGain (float left, float right) noexcept
    {
        if (wetSlowRemaining == 0.0f)
            return kPeakWetSettled;
        if (!wetStarted)
        {
            if (left == 0.0f && right == 0.0f)
                return 0.0f;
            wetStarted = true;
        }
        wetFastRemaining = flushDenormal (wetFastRemaining * wetFastDecay);
        wetSlowRemaining *= wetSlowDecay;
        if (wetSlowRemaining < 1.0e-8f)
            wetSlowRemaining = 0.0f;
        return kPeakWetSettled * (1.0f - wetFastRemaining - wetSlowRemaining);
    }

    // Isolated single-band limiter transport wraps at this many host frames.
    static constexpr int kClassicDelayPeriod = 1024;
    int classicDelayFrames (double attackMs) const noexcept
    {
        return static_cast<int> (sampleRate * (0.00099 + 0.000005 * attackMs));
    }
    int limiterWindow (const Params& params) const noexcept
    {
        if (params.classicLimit && params.mode == 1 && params.bands == 3)
            return classicDelayFrames (0.1 * std::pow (10.0, 4.0 * std::clamp (params.attack, 0.0f, 1.0f))) % kClassicDelayPeriod;
        return lookAheadFor (sampleRate);
    }
    friend struct CompressorOptTest;
    /** The look-ahead brickwall limiter of one band: min filter of the required gain over the look-ahead, release, a box filter of the look-ahead length.
        The min filter is a monotone deque of the entries below 1 (an empty deque is the minimum 1.0f), the box filter a running sum in double that is made exactly again at least every
        kSumPeriod samples and while the window may hold a gain outside kMinGain .. 1. The box filter is not bit identical to the serial float sum it replaces (CPU review item 1): the
        gain differs by at most 1.4e-6 relative (measured, test_compressor_opt.cpp); the min filter, the release and the required gain stay bit identical, and nothing feeds the gain back. */
    struct Limiter
    {
        std::vector<float> xl, xr, req, g1;
        std::vector<float> dqVal;
        std::vector<uint32_t> dqTick;
        int pos = 0, cap = 8;
        float relGain = 1.0f, prevL = 0.0f, prevR = 0.0f, prev2L = 0.0f, prev2R = 0.0f;
        void prepare (int c)
        {
            cap = c;
            xl.assign (static_cast<size_t> (c), 0.0f);
            xr.assign (static_cast<size_t> (c), 0.0f);
            req.assign (static_cast<size_t> (c), 1.0f);
            g1.assign (static_cast<size_t> (c), 1.0f);
            dqVal.assign (static_cast<size_t> (c), 1.0f);
            dqTick.assign (static_cast<size_t> (c), 0u);
            reset();
        }
        void reset() noexcept
        {
            std::fill (xl.begin(), xl.end(), 0.0f);
            std::fill (xr.begin(), xr.end(), 0.0f);
            std::fill (req.begin(), req.end(), 1.0f);
            std::fill (g1.begin(), g1.end(), 1.0f);
            pos = 0;
            oddLeft = 0;
            relGain = 1.0f;
            prevL = prevR = prev2L = prev2R = 0.0f;
            dqValid = false;
            sumValid = false;
            sumOddLeft = 0;
            onesRun = cap; // the ring holds only ones
            lastGain = 1.0f;
        }
        /** True: the code as it was before the CPU review item M1 (a `%` per index), kept for the comparison test only. */
        bool reference = false;
        /** Samples for which the window may still hold a value the min filter does not treat like std::min (a NaN, an infinity, a subnormal or a negative zero). */
        int oddLeft = 0;
        /** The next sample sums the window again exactly (Compressor::process calls it at the start of every call: at most one control period of samples between two exact sums). */
        void resumNext() noexcept { sumValid = false; }
        /** The box filter output (the gain) of the last sample; the test compares it with the reference. */
        float lastGain = 1.0f;
        static constexpr int kSumPeriod = 32;
        static constexpr float kMinGain = 1.0f / 65536.0f; // a window that holds a smaller released gain is summed serially in float, as the reference does

        /** The old process (): the same arithmetic in the same order, kept as the reference and for a look-ahead that is not below the capacity. */
        void processReference (float inL, float inR, float ceilAmp, float relCoef, int la, float& outL, float& outR) noexcept
        {
            // the required gain of this sample: the peak of the stereo pair with an estimate between the samples
            const float mL = -0.125f * prev2L + 0.75f * prevL + 0.375f * inL, mR = -0.125f * prev2R + 0.75f * prevR + 0.375f * inR;
            const float pk = std::max ({ std::fabs (inL), std::fabs (inR), std::fabs (mL), std::fabs (mR) });
            prev2L = prevL; prev2R = prevR; prevL = inL; prevR = inR;
            const float r = pk > ceilAmp ? ceilAmp / pk : 1.0f;
            pos = (pos + 1) % cap;
            xl[static_cast<size_t> (pos)] = inL;
            xr[static_cast<size_t> (pos)] = inR;
            req[static_cast<size_t> (pos)] = r;
            // min over the look-ahead window (this sample and the la before it)
            float m = 1.0f;
            for (int k = 0; k <= la; ++k)
                m = std::min (m, req[static_cast<size_t> ((pos - k + cap * 4) % cap)]);
            relGain = std::min (m, relGain + (1.0f - relGain) * relCoef);
            g1[static_cast<size_t> (pos)] = relGain;
            float sum = 0.0f;
            for (int k = 0; k <= la; ++k)
                sum += g1[static_cast<size_t> ((pos - k + cap * 4) % cap)];
            const float gSm = sum / static_cast<float> (la + 1);
            lastGain = gSm;
            const size_t di = static_cast<size_t> ((pos - la + cap * 4) % cap);
            outL = xl[di] * gSm;
            outR = xr[di] * gSm;
        }

        /** True for a value that is not a normal number and not +0: the min filter (flush to zero, the sign of a zero) could differ from std::min on it. */
        static bool oddValue (float v) noexcept
        {
            uint32_t u;
            std::memcpy (&u, &v, 4);
            const uint32_t e = (u >> 23) & 0xffu;
            return (e == 0xffu || e == 0u) && u != 0u;
        }

        void process (float inL, float inR, float ceilAmp, float relCoef, int la, float& outL, float& outR) noexcept
        {
            // the old code wrapped with `% cap` (a library call on 32 bit ARM); for la >= cap it wrapped several times, which only the reference reproduces (never reached: cap = la + 8)
            if (reference || la >= cap || la < 0)
            {
                oddLeft = cap; // conservative if the fast path runs again later
                dqValid = false;
                sumValid = false;
                sumOddLeft = cap;
                onesRun = 0;
                processReference (inL, inR, ceilAmp, relCoef, la, outL, outR);
                return;
            }
            const float mL = -0.125f * prev2L + 0.75f * prevL + 0.375f * inL, mR = -0.125f * prev2R + 0.75f * prevR + 0.375f * inR;
            const float pk = std::max ({ std::fabs (inL), std::fabs (inR), std::fabs (mL), std::fabs (mR) });
            prev2L = prevL; prev2R = prevR; prevL = inL; prevR = inR;
            const float r = pk > ceilAmp ? ceilAmp / pk : 1.0f;
            pos = pos + 1 == cap ? 0 : pos + 1;
            ++tick;
            xl[static_cast<size_t> (pos)] = inL;
            xr[static_cast<size_t> (pos)] = inR;
            req[static_cast<size_t> (pos)] = r;
            if (oddValue (r))
                oddLeft = cap;
            const int W = la + 1;
            // the window (this sample and the la before it) is at most two contiguous runs of the ring: [lo1, pos] and, when it wraps, [cap - wrapped, cap - 1]
            const int lo1 = pos - la < 0 ? 0 : pos - la;
            const int wrapped = pos - la < 0 ? la - pos : 0;
            float m = 1.0f;
            if (oddLeft > 0)
            {
                --oddLeft;
                dqValid = false;
                for (int j = pos; j >= lo1; --j)
                    m = std::min (m, req[static_cast<size_t> (j)]);
                for (int j = cap - 1; j >= cap - wrapped; --j)
                    m = std::min (m, req[static_cast<size_t> (j)]);
            }
            else
            {
                // every value of the window is a normal number or +0: the minimum is the same bits in any order, so the deque of the entries below 1 gives it (1.0f when it is empty)
                if (!dqValid || dqLa != la)
                    rebuildDeque (la);
                else
                {
                    while (dqCount > 0 && tick - dqTick[static_cast<size_t> (dqHead)] >= static_cast<uint32_t> (W))
                        popFront();
                    if (r < 1.0f)
                        pushBack (r);
                }
                if (dqCount > 0)
                    m = dqVal[static_cast<size_t> (dqHead)];
            }
            relGain = std::min (m, relGain + (1.0f - relGain) * relCoef);
            const float g = relGain;
            const bool oddG = !(g >= kMinGain && g <= 1.0f); // outside the range where a running sum keeps its relative accuracy (a gain 96 dB down or more, negative, NaN, infinity)
            const int dLeave = pos - W < 0 ? pos - W + cap : pos - W; // the entry that leaves the window with this sample (read before the write: for la = cap - 1 it is the same cell)
            const float leaving = g1[static_cast<size_t> (dLeave)];
            g1[static_cast<size_t> (pos)] = g;
            onesRun = g == 1.0f ? std::min (onesRun + 1, cap) : 0;
            if (oddG)
                sumOddLeft = cap;
            float gSm;
            if (sumOddLeft > 0)
            {
                // a gain outside kMinGain .. 1 (tiny, negative, NaN, infinity) may be in the window: the serial float sum of the reference
                --sumOddLeft;
                sumValid = false;
                float sum = 0.0f;
                for (int j = pos; j >= lo1; --j)
                    sum += g1[static_cast<size_t> (j)];
                for (int j = cap - 1; j >= cap - wrapped; --j)
                    sum += g1[static_cast<size_t> (j)];
                gSm = sum / static_cast<float> (W);
            }
            else if (onesRun >= W)
            {
                // the whole window is exactly 1.0f: the sum and the gain are exact
                runSum = static_cast<double> (W);
                sumValid = true;
                sinceSum = 0;
                sumLa = la;
                gSm = 1.0f;
            }
            else
            {
                if (!sumValid || sumLa != la || sinceSum >= kSumPeriod)
                {
                    double s = 0.0;
                    for (int j = pos; j >= lo1; --j)
                        s += static_cast<double> (g1[static_cast<size_t> (j)]);
                    for (int j = cap - 1; j >= cap - wrapped; --j)
                        s += static_cast<double> (g1[static_cast<size_t> (j)]);
                    runSum = s;
                    sumValid = true;
                    sinceSum = 0;
                    sumLa = la;
                }
                else
                {
                    runSum += static_cast<double> (g) - static_cast<double> (leaving);
                    ++sinceSum;
                }
                gSm = static_cast<float> (runSum) / static_cast<float> (W);
            }
            lastGain = gSm;
            const int di = pos - la < 0 ? pos - la + cap : pos - la;
            outL = xl[static_cast<size_t> (di)] * gSm;
            outR = xr[static_cast<size_t> (di)] * gSm;
        }

        // the monotone deque (a ring of cap entries, the sample number and the value; the values rise from the front to the back) and the running sum
        uint32_t tick = 0;
        int dqHead = 0, dqCount = 0, dqLa = -1;
        bool dqValid = false;
        double runSum = 0.0;
        bool sumValid = false;
        int sumLa = -1, sinceSum = 0, sumOddLeft = 0, onesRun = 0;
        void popFront() noexcept { dqHead = dqHead + 1 == cap ? 0 : dqHead + 1; --dqCount; }
        void pushBack (float v) noexcept
        {
            while (dqCount > 0)
            {
                const int back = dqHead + dqCount - 1 >= cap ? dqHead + dqCount - 1 - cap : dqHead + dqCount - 1;
                if (dqVal[static_cast<size_t> (back)] < v)
                    break;
                --dqCount;
            }
            const int at = dqHead + dqCount >= cap ? dqHead + dqCount - cap : dqHead + dqCount;
            dqVal[static_cast<size_t> (at)] = v;
            dqTick[static_cast<size_t> (at)] = tick;
            ++dqCount;
        }
        /** The deque of the window that ends at the current sample, oldest entry first (every value of the window is a normal number or +0). */
        void rebuildDeque (int la) noexcept
        {
            dqHead = 0;
            dqCount = 0;
            const uint32_t now = tick;
            for (int age = la; age >= 0; --age)
            {
                const int j = pos - age < 0 ? pos - age + cap : pos - age;
                const float v = req[static_cast<size_t> (j)];
                if (v < 1.0f)
                {
                    tick = now - static_cast<uint32_t> (age);
                    pushBack (v);
                }
            }
            tick = now;
            dqValid = true;
            dqLa = la;
        }
    };

    /** Per band, the same for every sample of a call: the thresholds, the make-up gain, the ceiling and the time constants of the two envelopes. */
    struct BandConst { float thrUdb = 0.0f, thrLdb = 0.0f, thrU = 1.0f, thrL = 1.0f, makeup = 1.0f, ceilAmp = 1.0f, compLogThr = 0.0f, Na = 5.0f, Nr = 5.0f, invNa1 = 1.0f / 6.0f, invNr1 = 1.0f / 6.0f, invNr = 0.2f, lowerExp = 0.0f, upperExp = 0.0f, upperRatio = 0.0f; };
    struct Pre { float compAtkCo = 0.0f, compRelCo = 0.0f, peakDecay = 0.0f, powerCo = 0.0f, powerDecay[3] = {}; BandConst bc[3]; };
    /** The parameters Pre is made from (floats and ints only: compared with memcmp). */
    struct PreKey { float attack = 0.0f, release = 0.0f, srf = 0.0f; int mode = 0, bands = 0; Band band[3]; bool classicLimit = false; };
    static bool sameBits (float a, float b) noexcept { return std::memcmp (&a, &b, 4) == 0; }
    void buildPre (const int* use, float sr, bool limitMode, bool compMode) noexcept
    {
        static const float kAtk[3] = { 2.8f, 1.4f, 0.7f }, kRel[3] = { 40.0f, 28.0f, 15.0f };
        const float expoA = std::exp (8.0f * p.attack - 4.0f), expoR = std::exp (8.0f * p.release - 4.0f);
        const bool multibandPeak = compMode && p.bands == 0;
        if (compMode)
        {
            const float compAtkMs = 0.1f * std::pow (10.0f, 4.0f * p.attack), compRelMs = 0.1f * std::pow (10.0f, 4.0f * p.release);
            const float releaseSamples = std::max (compRelMs * 0.001f * sr, 1.0f);
            if (multibandPeak)
            {
                pre.powerCo = -std::expm1 (-1000.0f / (compAtkMs * sr));
                pre.powerDecay[0] = pre.powerDecay[1] = std::pow (10.0f, -0.868f / releaseSamples);
                pre.powerDecay[2] = std::pow (10.0f, -1.854f / releaseSamples);
            }
            else
            {
                // single band: the gain reduction in dB follows the instantaneous stereo peak through two one pole smoothers, the time constants are proportional to the Attack and Release knobs
                // (kClassicAttackTau, kClassicReleaseTau); the settled depth then depends on both because the target falls to zero between the waveform peaks
                const float compAtkTau = kClassicAttackTau * compAtkMs;
                pre.compAtkCo = 1.0f - std::exp (-1.0f / std::max (compAtkTau * 0.001f * sr, 1.0e-3f));
                pre.compRelCo = 1.0f - std::exp (-1.0f / std::max (kClassicReleaseTau * releaseSamples, 1.0f));
                pre.peakDecay = 0.0f;
            }
        }
        for (int b = 0; b < 3; ++b)
        {
            const bool skip = (p.bands == 1 && b == 2) || (p.bands == 2 && b == 2) || (p.bands == 3 && b != 1); // the bands the loop of process () skips
            if (skip)
                continue;
            const int tb = use[b];
            const Band& bd = p.band[tb];
            BandConst& k = pre.bc[b];
            k.thrUdb = std::clamp (bd.upperDb, -120.0f, 12.0f);
            k.thrLdb = std::clamp (bd.lowerDb, -120.0f, 12.0f);
            k.thrU = (limitMode || (compMode && ! multibandPeak)) ? 1.0f : std::pow (10.0f, k.thrUdb * 0.1f);
            k.thrL = bd.lowerRatio != 0.0f ? std::pow (10.0f, k.thrLdb * 0.1f) : 1.0f;   // read when the lower ratio is not 0
            k.makeup = bd.gainDb != 0.0f ? std::pow (10.0f, bd.gainDb * 0.05f) : 1.0f;    // (the power of 0 is exactly 1)
            k.ceilAmp = (limitMode || compMode) ? std::pow (10.0f, k.thrUdb * 0.05f) : 1.0f;
            k.compLogThr = k.ceilAmp * 0.99999f;
            k.Na = std::max (5.0f, kAtk[tb] * sr * 0.001f * expoA);
            k.Nr = std::max (5.0f, kRel[tb] * sr * 0.001f * expoR);
            k.invNa1 = 1.0f / (k.Na + 1.0f);
            k.invNr1 = 1.0f / (k.Nr + 1.0f);
            k.invNr = 1.0f / k.Nr;
            k.lowerExp = std::clamp (bd.lowerRatio, -1.0f, 1.0f) * 0.5f;
            k.upperRatio = clamp01 (bd.upperRatio);
            k.upperExp = k.upperRatio * 0.5f;
        }
    }

    Params p;
    double sampleRate = 48000.0;
    int lookAhead = 72;
    bool designValid = false, preValid = false;
    int designNeed = 0;
    float designF1 = 0.0f, designF2 = 0.0f;
    PreKey preKey {};
    Pre pre;
    Biquad lr[2][8], lowAp[2], outputHighPass[2];
    float envHi[3] = {}, envLo[3] = { 1.0f, 1.0f, 1.0f }, compPower[3] = {}, compPeak[3] = {}, compGr[3] = {};
    float wetFastDecay = 1.0f, wetSlowDecay = 1.0f;
    float wetFastRemaining = 1.0f - kPeakWetSlowWeight, wetSlowRemaining = kPeakWetSlowWeight;
    bool wetStarted = false;
    bool compFresh[3] = { true, true, true };   // the peak detector of a band has not seen a sample since the reset (the imported multiband peak mode primes it with the first sample)
    Limiter lim[3];
    DelayLine dry[2];
    ControlRamp mixRamp;
};
} // namespace synth
} // namespace synthyboy

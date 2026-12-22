// SynthyBoy - engine: the reverb with its six algorithms. Original code.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "classic_reverb_cut.h"
#include "classic_vintage_rate.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

#if defined(__ARM_NEON) && !defined(SB_NO_NEON)
 #include <arm_neon.h>
 #define SB_REVERB_NEON 1
#else
 #define SB_REVERB_NEON 0
#endif

#include "fx_dsp.h"
#include "synthyboy/reverb_model.h"

namespace synthyboy
{
namespace synth
{
/** The equal power dry / wet crossfade of the effects. */
inline float mixLaw (float dry, float wet, float mix) noexcept
{
    const float a = clamp01 (mix) * (kPif * 0.5f);
    return dry * std::cos (a) + wet * std::sin (a);
}

/** mixLaw () for a mix that stays the same over a block: the cosine and the sine once (the same values, the same arithmetic per sample). */
struct MixGains
{
    float dry, wet;
    explicit MixGains (float mix, float classicWetGain = -1.0f) noexcept
    {
        const float a = clamp01 (mix) * (kPif * 0.5f);
        wet = std::sin (a);
        if (classicWetGain >= 0.0f)
        {
            wet *= wet;
            dry = 1.0f - wet * wet;
            wet *= classicWetGain;
        }
        else dry = std::cos (a);
    }
    float apply (float d, float w) const noexcept { return d * dry + w * wet; }
};

// Fourth-order expansion of the fractional-delay all-pass coefficient about half a tick.
// The small endpoint offsets are present even on a stationary Vintage tap.
constexpr float vintageTapCoefficient (float fraction) noexcept
{
    const float s = (1.0f - 2.0f * fraction) / 3.0f;
    return (4.0f / 3.0f) * (1.0f + s * (1.0f + s * (1.0f + s * (1.0f + s)))) - 1.0f;
}

/** Schroeder all-pass: `w = in - c z; store w; out = z + c w` with z read `delay` samples back. */
struct AllPassLine
{
    DelayLine line;
    void prepare (int maxSamples) { line.prepare (maxSamples); }
    void bind (float* buf, int pow2Size) noexcept { line.bind (buf, pow2Size); }
    void reset() noexcept { line.reset(); }
    float process (float x, float delay, float c) noexcept
    {
        const float z = line.readCubic (std::max (delay - 1.0f, 1.0f));
        const float v = x - c * z;
        line.push (flushDenormal (v));
        return z + c * v;
    }
    float processInteger (float x, int delay, float c) noexcept
    {
        const float z = line.readInt (delay);
        const float v = x - c * z;
        line.push (flushDenormal (v));
        return z + c * v;
    }
    /** process () for a delay that stays the same over a call: `tap` is DelayLine::cubicTap (std::max (delay - 1.0f, 1.0f)), the split process () makes on every sample (the same values and
        arithmetic: bit identical). */
    float processTap (float x, const DelayLine::CubicTap& tap, float c) noexcept
    {
        const float z = line.readCubicAt (tap);
        const float v = x - c * z;
        line.push (flushDenormal (v));
        return z + c * v;
    }
};

/** The damping stage of the cores of 9.4: a zero delay one pole low pass of the stage input gives the high shelf `lp + A_h (x - lp)`, then the low shelf
    `y - lpl (1 - 10^(low_gain / 20))` with the same kind of low pass of y. */
struct DampStage
{
    TrapLp hs, ls;
    void reset() noexcept { hs.reset(); ls.reset(); }
    float process (float x, float aH, float aHs, float aL, float aLs) noexcept
    {
        const float lp = hs.process (x, aHs);
        const float y = lp + aH * (x - lp);
        return y - aL * ls.process (y, aLs);
    }
};

class Reverb
{
public:
    static constexpr int kLines = 16;
    struct Params
    {
        float mix = 0.25f, size = 0.5f, decay = 1.5f, predelay = 0.0f, lowCut = 20.0f, highCut = 8000.0f, highShelfDb = -1.0f, highShelfHz = 1400.0f,
              lowShelfDb = 0.0f, lowShelfHz = 100.0f, chorusAmount = 0.2f, chorusRate = 0.25f, width = 1.0f, diffA = 0.7f, diffB = 0.6f, erSize = 0.5f, feedback = 0.5f;
        int type = 0, room = 2;
        float classicWetGain = -1.0f;
        float vintageBandwidth = 0.12f;
    };

    Reverb() = default;
    // the delay lines point into `arena`: a copy would point into the arena of the other reverb (a move keeps the heap block)
    Reverb (const Reverb&) = delete;
    Reverb& operator= (const Reverb&) = delete;
    Reverb (Reverb&&) noexcept = default;
    Reverb& operator= (Reverb&&) noexcept = default;

    /** One block of storage holds every delay line: the two pre-delay lines (always used) and then, overlapping, the lines of the four mutually exclusive cores (activeGroup). */
    void prepare (double sr)
    {
        sampleRate = sr;
        vintageRate.prepare (sr);
        vintageWakeFrames = static_cast<int> (147 + 146 * std::max (sr, 44100.0) / kVintageClock);
        scale = 1;
        while (static_cast<double> (scale) < sr / 44100.0)
            scale <<= 1;
        layoutLines (nullptr);   // measures: coreOffset and groupFloats
        const size_t most = std::max ({ groupFloats[0], groupFloats[1], groupFloats[2], groupFloats[3] });
        arena.assign (coreOffset + most, 0.0f);
        layoutLines (arena.data());
        activeGroup = -1;
        fdnValid = shelfValid = cutValid = coreValid = false;
        reset();
    }
    /** The heap bytes of the delay lines (one block) and the number of blocks. */
    size_t memoryBytes() const noexcept { return arena.size() * sizeof (float); }
    int bufferAllocCount() const noexcept { return arena.empty() ? 0 : 1; }
    /** The imported Hall's delays start at the default size and glide to the target while the stage is active (hallClassicSample); this puts them at the target at once,
        for a measurement of the settled response. */
    void settleHallGlide() noexcept { hallGlideOff = true; hallGlide = 0.0f; }

    void reset() noexcept
    {
        // the pre-delay lines, and the lines of the core that holds the arena (all of it while no core has run yet)
        pre[0].reset();
        pre[1].reset();
        const size_t from = coreOffset, count = activeGroup < 0 ? arena.size() - coreOffset : groupFloats[activeGroup];
        if (! arena.empty())
            std::fill (arena.begin() + static_cast<std::ptrdiff_t> (from), arena.begin() + static_cast<std::ptrdiff_t> (from + count), 0.0f);
        for (int c = 0; c < 2; ++c)
        {
            for (auto& v : hallEarlyBuf[c]) v = 0.0f;
        }
        hallEarlyPos = 0;
        vintageRate.reset();
        vintageCos = 1.0;
        vintageSin = 0.0;
        vintageWake = vintageWakeFrames;
        vintagePrevL = vintagePrevR = 0.0f;
        vintageTapState = {};
        hallLfoC = 1.0;
        hallLfoS = 0.0;
        hallGlide = hallGlideOff ? 0.0f : 1.0f;
        rewindLines();
        for (int b = 0; b < 2; ++b)
        {
            plDamp[b].reset(); plFeed[b] = vintageLp[b] = 0.0f;
        }
        for (int c = 0; c < 2; ++c)
        {
            vLp[c] = 0.0f;
            for (int k = 0; k < 8; ++k)
                vHs[c][k] = vLs[c][k] = 0.0f;
        }
        for (auto& x : hsLp) x = 0.0f;
        for (auto& x : lsLp) x = 0.0f;
        for (auto& x : inLp) x = 0.0f;
        for (int c = 0; c < 2; ++c)
        {
            hallLoZ1[c] = hallLoZ2[c] = 0.0f;
            hallHiZ1[c] = hallHiZ2[c] = 0.0f;
            hallCrossLp[c] = hallOneSample[c] = 0.0f;
            for (int k = 0; k < 3; ++k)
                hallApY[c][k] = 0.0f;
            hallCorrX[c][0] = hallCorrX[c][1] = hallCorrY[c][0] = hallCorrY[c][1] = 0.0f;
        }
        for (int k = 0; k < 8; ++k)
        {
            netHs[k] = netLs[k] = 0.0f;
            netLen[k] = -1.0f;
        }
        netSettled = false;
        coreValid = false;
        phase = 0.0f;
        pdCur = -1.0f;
        mixDryRamp.reset();
        mixWetRamp.reset();
    }
    void set (const Params& np) noexcept
    {
        p = np;
        const MixGains mg (p.mix, p.classicWetGain);
        mixDryRamp.set (mg.dry);
        mixWetRamp.set (mg.wet);
    }
    /** Advances the phase of the tail's modulation by n samples without processing (the module is skipped): the same steps as the sample loops take. */
    void idle (int n) noexcept
    {
        const float inc = std::min (p.chorusRate, 16.0f) / static_cast<float> (sampleRate);
        for (int s = 0; s < n; ++s)
        {
            phase += inc;
            phase -= ffloor (phase);
        }
    }

    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        const MixGains mg (p.mix, p.classicWetGain);
        const bool rampMix = mixDryRamp.active (period) || mixWetRamp.active (period);
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        const float sr = static_cast<float> (sampleRate);
        const bool importedVintage = p.type == 3 && p.classicWetGain >= 0.0f;
        const float vintageTransport = importedVintage ? static_cast<float> (147.0 + std::floor (146.0 * sr / kVintageClock) + 15.0 * sr / kVintageClock - vintageRate.latencySamples()) : 0.0f;
        const float pdTarget = std::clamp (p.predelay, 0.0f, 0.3f) * sr + vintageTransport;
        if (pdCur < 0.0f)
            pdCur = pdTarget;
        // the read position moves a few percent of the error per chunk
        pdCur += (pdTarget - pdCur) * 0.04f;
        const bool useWidth = std::fabs (p.width - 1.0f) > 1.0e-4f;
        const int type = std::clamp (p.type, 0, 5);
        const int group = importedVintage ? 1 : groupOf (type);
        if (group != activeGroup || importedVintage != vintageActive)
        {
            if (vintageActive != importedVintage)
            {
                pre[0].reset();
                pre[1].reset();
                pdCur = pdTarget;
            }
            enterGroup (group);
            vintageActive = importedVintage;
        }
        // what a call needs of libm depends on the settings and the rate alone: made again only when one of them changed (the exact bits). The two shelf coefficients (a tan each) are
        // the cores' (types 1 .. 5) and are not made for the 16 line network; the input band pass (two exp) and the network's lengths, gains and shelves (17 pow / exp2, 4 exp) are kept
        float aHs = 0.0f, aLs = 0.0f;
        if (type != 0)
        {
            if (!shelfValid || !sameBits (p.highShelfHz, shelfKey[0]) || !sameBits (p.lowShelfHz, shelfKey[1]) || shelfRate != sampleRate)
            {
                shelfCoef[0] = TrapLp::coefficient (p.highShelfHz, sampleRate);
                shelfCoef[1] = TrapLp::coefficient (p.lowShelfHz, sampleRate);
                shelfKey[0] = p.highShelfHz;
                shelfKey[1] = p.lowShelfHz;
                shelfRate = sampleRate;
                shelfValid = true;
            }
            aHs = shelfCoef[0];
            aLs = shelfCoef[1];
        }
        if (!cutValid || !sameBits (p.highCut, cutKey[0]) || !sameBits (p.lowCut, cutKey[1]) || cutRate != sampleRate)
        {
            coefs.cHi = OnePole::coefficient (p.highCut, sampleRate);
            coefs.cLo = OnePole::coefficient (p.lowCut, sampleRate);
            cutKey[0] = p.highCut;
            cutKey[1] = p.lowCut;
            cutRate = sampleRate;
            cutValid = true;
        }
        if (type == 0)
        {
            const float key[7] = { p.size, p.decay, p.highShelfDb, p.lowShelfDb, p.highShelfHz, p.lowShelfHz, p.chorusAmount };
            if (!fdnValid || std::memcmp (key, fdnKey, sizeof key) != 0 || fdnRate != sampleRate)
            {
                prepareFdn();
                std::memcpy (fdnKey, key, sizeof key);
                fdnRate = sampleRate;
                fdnValid = true;
            }
        }
        else
        {
            const float ckey[15] = { static_cast<float> (type), static_cast<float> (p.room), p.size, p.decay, p.feedback, p.highShelfDb, p.lowShelfDb, aHs, aLs, p.erSize, p.chorusAmount, p.diffA, p.lowCut, p.classicWetGain, p.vintageBandwidth };
            if (!coreValid || std::memcmp (ckey, coreKey, sizeof ckey) != 0 || !sameBits (p.diffB, coreDiffB) || !sameBits (p.width, coreWidth) || coreRate != sampleRate)
            {
                prepareCore (type, aHs, aLs);
                std::memcpy (coreKey, ckey, sizeof ckey);
                coreDiffB = p.diffB;
                coreWidth = p.width;
                coreRate = sampleRate;
                coreValid = true;
            }
        }
        const float pd = pdCur;
        const bool usePd = pd > 0.5f;
        const DelayLine::CubicTap pdTap = usePd ? DelayLine::cubicTap (pd) : DelayLine::CubicTap {};
        const bool hallPre = (type == 2 && p.classicWetGain >= 0.0f);
        const float phaseInc = (hallPre ? 0.85f : std::min (p.chorusRate, 16.0f)) / sr;
        const bool needTrig = type == 0 ? fdnDepth != 0.0f : (!hallPre && !importedVintage && cfg.depth != 0.0f); // the imported Hall runs its own sweep (hallClassicSample)
        if (needTrig && (!trigStepValid || !sameBits (phaseInc, trigStepKey)))
        {
            const double wInc = static_cast<double> (kTwoPif) * static_cast<double> (phaseInc);
            trigDc = std::cos (wInc);
            trigDs = std::sin (wInc);
            trigStepKey = phaseInc;
            trigStepValid = true;
        }
        const float cHi = (p.classicWetGain >= 0.0f && p.highCut >= 11999.0f) ? 1.0f : coefs.cHi;
        const float cLo = (p.classicWetGain >= 0.0f && p.lowCut <= 20.1f) ? 0.0f : coefs.cLo;
        const float erHalf = 0.5f * cfg.erLevel;
        const bool hasEr = cfg.erLevel > 0.0f;

        // Dispatch once per process() call: FDN runs in its own helper (1 cosf/sinf per sample to stay within 1.5e-5f ref parity);
        // cores share Quad16 quadrature rotation (16x fewer trig calls) inside a compact loop so all locals stay in registers.
        if (type == 0)
        {
            processFdn (l, r, n, t0, invP, rampMix, usePd, useWidth, needTrig, phaseInc, cHi, cLo, mg, pdTap);
            return;
        }
        if (importedVintage)
        {
            const double angle = 2.0 * 3.14159265358979323846 * 16.0 / 44100.0 * p.chorusAmount * p.chorusAmount;
            const double dc = std::cos (angle), ds = std::sin (angle);
            auto tank = [&] (float x, float& wl, float& wr)
            {
                if (cfg.hallLoActive) x = cfg.hallLo.step (x, hallLoZ1[0], hallLoZ2[0]);
                if (cfg.hallHiActive) x = cfg.hallHi.step (x, hallHiZ1[0], hallHiZ2[0]);
                plateSample<true> (x, static_cast<float> (vintageSin), wl, wr, static_cast<float> (vintageCos));
                const double next = vintageCos * dc - vintageSin * ds;
                vintageSin = vintageSin * dc + vintageCos * ds;
                vintageCos = next;
            };
            for (int i = 0; i < n; ++i)
            {
                const float inL = l[i], inR = r[i];
                float wl = 0.0f, wr = 0.0f;
                if (vintageRunning (inL, inR))
                {
                    if (vintageWake == vintageWakeFrames)
                    {
                        // The modulation clock leads the first input tick at wake-up.
                        vintageCos = std::cos (15.0 * angle);
                        vintageSin = std::sin (15.0 * angle);
                    }
                    vintageRate.process (0.5f * (inL + inR), tank, wl, wr);
                }
                const auto out = applyOutput (inL, inR, wl, wr, false, usePd, rampMix, t0, i, invP, mg, pdTap);
                // Wet-only pulse and dry-only music controls give the same settled slot gain.
                constexpr float kVintageOutputGain = 0.99985f;
                l[i] = out.l * kVintageOutputGain;
                r[i] = out.r * kVintageOutputGain;
            }
            return;
        }
        auto runCoreLoop = [&] (auto&& kernel) noexcept
        {
            double oc = 1.0, os = 0.0;
            const double dc = trigDc, ds = trigDs;
            float ph = phase;
            for (int i = 0; i < n; ++i)
            {
                float c0 = 1.0f, s0 = 0.0f;
                if (needTrig)
                {
                    if ((i & 15) == 0)
                    {
                        const double w = static_cast<double> (kTwoPif) * (static_cast<double> (ph) + static_cast<double> (phaseInc));
                        oc = std::cos (w);
                        os = std::sin (w);
                    }
                    c0 = static_cast<float> (oc);
                    s0 = static_cast<float> (os);
                    const double nc = oc * dc - os * ds;
                    os = os * dc + oc * ds;
                    oc = nc;
                }
                ph += phaseInc;
                ph -= ffloor (ph);
                const float inL = l[i], inR = r[i];
                float wl = 0.0f, wr = 0.0f;
                if (hallPre)
                {
                    float xL = inL, xR = inR;
                    if (cfg.hallLoActive)
                    {
                        xL = cfg.hallLo.step (xL, hallLoZ1[0], hallLoZ2[0]);
                        xR = cfg.hallLo.step (xR, hallLoZ1[1], hallLoZ2[1]);
                    }
                    if (cfg.hallHiActive)
                    {
                        xL = cfg.hallHi.step (xL, hallHiZ1[0], hallHiZ2[0]);
                        xR = cfg.hallHi.step (xR, hallHiZ1[1], hallHiZ2[1]);
                    }
                    if (p.highCut < 11999.0f)
                    {
                        inLp[0] = flushDenormal (inLp[0] + cHi * (xL - inLp[0]));
                        inLp[1] = flushDenormal (inLp[1] + cHi * (xR - inLp[1]));
                        xL = inLp[0];
                        xR = inLp[1];
                    }
                    hallClassicSample (xL, xR, wl, wr);
                }
                else
                {
                    const StereoPair bp = bandpassInput (inL, inR, cHi, cLo);
                    const float mono = 0.5f * (bp.l + bp.r) * kCoreIn;
                    float erL = 0.0f, erR = 0.0f;
                    coreEr (mono, hasEr, erL, erR);
                    kernel (mono, c0, s0, wl, wr);
                    wl += erHalf * erL;
                    wr += erHalf * erR;
                }
                const StereoPair out = applyOutput (inL, inR, wl, wr, useWidth, usePd, rampMix, t0, i, invP, mg, pdTap);
                l[i] = out.l;
                r[i] = out.r;
            }
            phase = ph;
        };

        if (type == 2 || type == 4 || type == 5)
            runCoreLoop ([&] (float mono, float c0, float s0, float& wl, float& wr) noexcept { netSample (mono, c0, s0, wl, wr); });
        else if (type == 1)
            runCoreLoop ([&] (float mono, float, float s0, float& wl, float& wr) noexcept { plateSample (mono, s0, wl, wr); });
        else
            runCoreLoop ([&] (float mono, float c0, float s0, float& wl, float& wr) noexcept { vintageSample (mono, c0, s0, wl, wr); });
    }

private:
#if defined(__GNUC__) || defined(__clang__)
    #define SB_REVERB_ALWAYS_INLINE __attribute__ ((always_inline)) inline
    #define SB_REVERB_NOINLINE __attribute__ ((noinline))
#else
    #define SB_REVERB_ALWAYS_INLINE inline
    #define SB_REVERB_NOINLINE
#endif

    // A sub-threshold attack must not start the free-running sample-rate converter.
    // Once started, the clock keeps its phase through silence and the reverb tail.
    bool vintageRunning (float l, float r) const noexcept
    {
        return vintageWake != vintageWakeFrames || std::max (std::abs (l), std::abs (r)) > 1.0e-8f;
    }

    struct StereoPair { float l, r; };

    SB_REVERB_ALWAYS_INLINE StereoPair bandpassInput (float inL, float inR, float cHi, float cLo) noexcept
    {
        inLp[0] = flushDenormal (inLp[0] + cHi * (inL - inLp[0]));
        inLp[2] = flushDenormal (inLp[2] + cLo * (inL - inLp[2]));
        inLp[1] = flushDenormal (inLp[1] + cHi * (inR - inLp[1]));
        inLp[3] = flushDenormal (inLp[3] + cLo * (inR - inLp[3]));
        return { inLp[2] - inLp[0], inLp[3] - inLp[1] }; // polarity-inverted band pass
    }

    SB_REVERB_ALWAYS_INLINE StereoPair applyOutput (float inL, float inR, float wl, float wr, bool useWidth, bool usePd, bool rampMix,
                                                    int t0, int i, float invP, MixGains mg, DelayLine::CubicTap pdTap) noexcept
    {
        float m = 0.5f * (wl + wr), sd = 0.5f * (wl - wr);
        if (p.classicWetGain >= 0.0f && p.type == 2)
            sd *= (0.97f + 0.08f * std::clamp (p.width, 0.0f, 2.0f));
        else if (useWidth && !(p.classicWetGain >= 0.0f && p.type == 3))
            sd *= p.width;
        const float xl = m + sd, xr = m - sd;
        pre[0].push (xl);
        pre[1].push (xr);
        float ol = usePd ? pre[0].readCubicAt (pdTap) : xl, orr = usePd ? pre[1].readCubicAt (pdTap) : xr;
        if (p.type == 3 && p.classicWetGain >= 0.0f && vintageWake > 0)
        {
            ol = vintagePrevL;
            orr = vintagePrevR;
            vintagePrevL = inL;
            vintagePrevR = inR;
            if (vintageRunning (inL, inR)) --vintageWake;
        }
        const float dryG = rampMix ? mixDryRamp.at (t0, i, invP) : mg.dry;
        const float wetG = rampMix ? mixWetRamp.at (t0, i, invP) : mg.wet;
        return { inL * dryG + ol * wetG, inR * dryG + orr * wetG };
    }

    SB_REVERB_NOINLINE void processFdn (float* l, float* r, int n, int t0, float invP, bool rampMix, bool usePd, bool useWidth,
                                        bool needTrig, float phaseInc, float cHi, float cLo, MixGains mg, DelayLine::CubicTap pdTap) noexcept
    {
        float ph = phase;
        for (int i = 0; i < n; ++i)
        {
            ph += phaseInc;
            ph -= ffloor (ph);
            float c0 = 1.0f, s0 = 0.0f;
            if (needTrig)
            {
                const float w = kTwoPif * ph;
                c0 = std::cos (w);
                s0 = std::sin (w);
            }
            const float inL = l[i], inR = r[i];
            const StereoPair bp = bandpassInput (inL, inR, cHi, cLo);
            float wl = 0.0f, wr = 0.0f;
            fdnSample (bp.l * 0.25f, bp.r * 0.25f, c0, s0, wl, wr);
            const StereoPair out = applyOutput (inL, inR, wl, wr, useWidth, usePd, rampMix, t0, i, invP, mg, pdTap);
            l[i] = out.l;
            r[i] = out.r;
        }
        phase = ph;
    }
#undef SB_REVERB_ALWAYS_INLINE
#undef SB_REVERB_NOINLINE
    static constexpr float kVintageClock = static_cast<float> (ClassicVintageRate::kRate);
    static constexpr float kLn1000 = 6.907755279f;
    // ---------------------------------------------------------------- the storage
    /** The core group of a type: 0 the 16 line network (type 0), 1 the plate, 2 the 8 line networks (Hall, Nitrous, Basin), 3 the vintage. */
    static int groupOf (int type) noexcept { return type == 0 ? 0 : (type == 1 ? 1 : (type == 3 ? 3 : 2)); }

    /** Gives every line its place in the arena (base null: nothing is bound, the sizes are measured). The lengths are the ones a line allocated for itself when each line had its own block. */
    void layoutLines (float* base) noexcept
    {
        const double sr = sampleRate;
        size_t cur = 0;
        const auto place = [&] (DelayLine& d, int maxSamples)
        {
            const int n = DelayLine::storageSize (maxSamples);
            if (base != nullptr)
                d.bind (base + cur, n);
            cur += static_cast<size_t> (n);
        };
        const int preMax = static_cast<int> (sr * 0.32);
        place (pre[0], preMax);
        place (pre[1], preMax);
        coreOffset = cur;

        // group 0: the 16 line network (no early reflections)
        cur = coreOffset;
        {
            const int lSz = DelayLine::storageSize (static_cast<int> (sr / 44100.0 * 2.0 * 11400.0) + 4096);
            const int aSz = DelayLine::storageSize (1100 * scale);
            fdnMask = lSz - 1;
            fdnApMask = aSz - 1;
            for (int k = 0; k < kLines; ++k)
            {
                if (base != nullptr)
                    fdnPtr[k] = base + cur;
                cur += static_cast<size_t> (lSz);
                if (base != nullptr)
                    fdnApPtr[k] = base + cur;
                cur += static_cast<size_t> (aSz);
            }
        }
        groupFloats[0] = cur - coreOffset;

        // group 1: the plate
        cur = coreOffset;
        place (erLine, static_cast<int> (sr * 0.17) + 64);
        const float pr = std::max (2.0f, static_cast<float> (sr / kVintageClock) * 2.83f * 1.2f);
        for (int b = 0; b < 2; ++b)
        {
            place (plModAp[b].line, static_cast<int> (1000.0f * pr) + 64);
            place (plDel1[b], static_cast<int> (4500.0f * pr) + 64);
            place (plAp2[b].line, static_cast<int> (2700.0f * pr) + 64);
            place (plDel2[b], static_cast<int> (3800.0f * pr) + 64);
        }
        for (auto& a : plIn)
            place (a.line, static_cast<int> (400.0f * pr) + 64);
        groupFloats[1] = cur - coreOffset;

        // group 2: the 8 line networks (Hall, Nitrous, Basin)
        cur = coreOffset;
        place (erLine, static_cast<int> (sr * 0.17) + 64);
        {
            const int nSz = DelayLine::storageSize (static_cast<int> (sr * 0.72) + 64);
            const int aSz = DelayLine::storageSize (static_cast<int> (sr * 0.045) + 64);
            netMask = nSz - 1;
            netApMask = aSz - 1;
            for (int k = 0; k < 8; ++k)
            {
                if (base != nullptr)
                    netPtr[k] = base + cur;
                cur += static_cast<size_t> (nSz);
                if (base != nullptr)
                    netApPtr[k] = base + cur;
                cur += static_cast<size_t> (aSz);
            }
        }
        for (auto& a : inAp)
            place (a.line, static_cast<int> (sr * 0.02) + 64);
        groupFloats[2] = cur - coreOffset;

        // group 3: the vintage
        cur = coreOffset;
        place (erLine, static_cast<int> (sr * 0.17) + 64);
        const int vmax = static_cast<int> (1700.0 * sr / 44100.0 * 2.83 * 1.2) + 128;
        const int vcSz = DelayLine::storageSize (vmax);
        vCombMask = vcSz - 1;
        for (int c = 0; c < 2; ++c)
        {
            place (vInAp[c].line, static_cast<int> (200.0 * sr / 44100.0 * 2.83) + 64);
            for (int k = 0; k < 8; ++k)
            {
                if (base != nullptr)
                    vCombPtr[c][k] = base + cur;
                cur += static_cast<size_t> (vcSz);
            }
            for (int k = 0; k < 4; ++k)
                place (vAp[c][k].line, static_cast<int> (600.0 * sr / 44100.0 * 2.83) + 64);
        }
        groupFloats[3] = cur - coreOffset;
    }

    /** The write position of every line of the cores back to 0 (the pre-delay lines are reset by reset ()). */
    void rewindLines() noexcept
    {
        fdnPos = 0;
        fdnApPos = 0;
        netPos = 0;
        netApPos = 0;
        vCombPos = 0;
        for (auto& d : inAp) d.line.rewind();
        for (auto& d : plIn) d.line.rewind();
        for (int b = 0; b < 2; ++b)
        {
            plModAp[b].line.rewind(); plDel1[b].rewind(); plAp2[b].line.rewind(); plDel2[b].rewind();
        }
        for (int c = 0; c < 2; ++c)
        {
            vInAp[c].line.rewind();
            for (auto& d : vAp[c]) d.line.rewind();
        }
        erLine.rewind();
    }

    /** Another core takes the arena over (the type of the reverb changed to another group): it starts from silence, whatever the core before it left in the lines and in its filters. */
    void enterGroup (int g) noexcept
    {
        if (! arena.empty())
            std::fill (arena.begin() + static_cast<std::ptrdiff_t> (coreOffset), arena.begin() + static_cast<std::ptrdiff_t> (coreOffset + groupFloats[g]), 0.0f);
        for (int c = 0; c < 2; ++c)
        {
            for (auto& v : hallEarlyBuf[c]) v = 0.0f;
        }
        hallEarlyPos = 0;
        vintageRate.reset();
        vintageCos = 1.0;
        vintageSin = 0.0;
        vintageWake = vintageWakeFrames;
        vintagePrevL = vintagePrevR = 0.0f;
        vintageTapState = {};
        hallLfoC = 1.0;
        hallLfoS = 0.0;
        hallGlide = hallGlideOff ? 0.0f : 1.0f;
        rewindLines();
        switch (g)
        {
            case 0:
                for (auto& x : hsLp) x = 0.0f;
                for (auto& x : lsLp) x = 0.0f;
                break;
            case 1:
                for (int b = 0; b < 2; ++b)
                {
                    hallLoZ1[b] = hallLoZ2[b] = 0.0f;
                    hallHiZ1[b] = hallHiZ2[b] = 0.0f;
                    plDamp[b].reset();
                    plFeed[b] = vintageLp[b] = 0.0f;
                }
                break;
            case 2:
                for (int k = 0; k < 8; ++k)
                {
                    netHs[k] = netLs[k] = 0.0f;
                    netLen[k] = -1.0f;
                }
                for (int c = 0; c < 2; ++c)
                {
                    hallLoZ1[c] = hallLoZ2[c] = 0.0f;
                    hallHiZ1[c] = hallHiZ2[c] = 0.0f;
                    hallCrossLp[c] = hallOneSample[c] = 0.0f;
                    for (int k = 0; k < 3; ++k)
                        hallApY[c][k] = 0.0f;
                    hallCorrX[c][0] = hallCorrX[c][1] = hallCorrY[c][0] = hallCorrY[c][1] = 0.0f;
                    for (auto& v : hallEarlyBuf[c]) v = 0.0f;
                }
                hallEarlyPos = 0;
                hallLfoC = 1.0;
                hallLfoS = 0.0;
                hallGlide = hallGlideOff ? 0.0f : 1.0f;
                netSettled = false;
                coreValid = false;
                break;
            default:
                for (int c = 0; c < 2; ++c)
                {
                    vLp[c] = 0.0f;
                    for (int k = 0; k < 8; ++k)
                        vHs[c][k] = vLs[c][k] = 0.0f;
                }
                break;
        }
        activeGroup = g;
    }
    // ---------------------------------------------------------------- type 0: the 16 line network
#if SB_REVERB_NEON
    static inline float32x4_t flushDenormal4 (float32x4_t v) noexcept
    {
        const uint32x4_t absBits = vandq_u32 (vreinterpretq_u32_f32 (v), vdupq_n_u32 (0x7fffffffu));
        const uint32x4_t keep = vcgeq_u32 (absBits, vdupq_n_u32 (0x219392efu));
        return vreinterpretq_f32_u32 (vandq_u32 (vreinterpretq_u32_f32 (v), keep));
    }
    static inline float hsum4 (float32x4_t v) noexcept
    {
        const float32x2_t p = vadd_f32 (vget_low_f32 (v), vget_high_f32 (v));
        return vget_lane_f32 (vpadd_f32 (p, p), 0);
    }
    static inline float32x4_t readCubic4 (float* const* ptrs, int pos, int mask, const int32_t* off, float32x4_t t) noexcept
    {
        alignas (16) float a0[4], a1[4], a2[4], a3[4];
        for (int j = 0; j < 4; ++j)
        {
            const float* pl = ptrs[j];
            const int idx = pos - off[j];
            a0[j] = pl[(idx + 1) & mask];
            a1[j] = pl[idx & mask];
            a2[j] = pl[(idx - 1) & mask];
            a3[j] = pl[(idx - 2) & mask];
        }
        const float32x4_t y0 = vld1q_f32 (a0), y1 = vld1q_f32 (a1), y2 = vld1q_f32 (a2), y3 = vld1q_f32 (a3);
        const float32x4_t half = vdupq_n_f32 (0.5f);
        const float32x4_t c1 = vmulq_f32 (half, vsubq_f32 (y2, y0));
        const float32x4_t c2 = vsubq_f32 (vaddq_f32 (vsubq_f32 (y0, vmulq_f32 (vdupq_n_f32 (2.5f), y1)), vmulq_f32 (vdupq_n_f32 (2.0f), y2)), vmulq_f32 (half, y3));
        const float32x4_t c3 = vaddq_f32 (vmulq_f32 (half, vsubq_f32 (y3, y0)), vmulq_f32 (vdupq_n_f32 (1.5f), vsubq_f32 (y1, y2)));
        return vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (c3, t), c2), t), c1), t), y1);
    }
    static inline float32x4_t dampStage4 (float32x4_t x, float32x4_t& hs, float32x4_t& ls, float32x4_t aH, float32x4_t aHs, float32x4_t aL, float32x4_t aLs) noexcept
    {
        const float32x4_t vH = vmulq_f32 (vsubq_f32 (x, hs), aHs);
        const float32x4_t lpH = vaddq_f32 (vH, hs);
        hs = flushDenormal4 (vaddq_f32 (lpH, vH));
        const float32x4_t y = vaddq_f32 (lpH, vmulq_f32 (aH, vsubq_f32 (x, lpH)));
        const float32x4_t vL = vmulq_f32 (vsubq_f32 (y, ls), aLs);
        const float32x4_t lpL = vaddq_f32 (vL, ls);
        ls = flushDenormal4 (vaddq_f32 (lpL, vL));
        return vsubq_f32 (y, vmulq_f32 (aL, lpL));
    }
#endif
    static inline float readCubicPtr (const float* pLine, int pos, int mask, const DelayLine::CubicTap& k) noexcept
    {
        const int idx = pos - k.i;
        const float t = k.t;
        const float y0 = pLine[(idx + 1) & mask], y1 = pLine[idx & mask];
        const float y2 = pLine[(idx - 1) & mask], y3 = pLine[(idx - 2) & mask];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    }
    static inline float dampStageScalar (float x, float& hs, float& ls, float aH, float aHs, float aL, float aLs) noexcept
    {
        const float vH = (x - hs) * aHs;
        const float lpH = vH + hs;
        hs = flushDenormal (lpH + vH);
        const float y = lpH + aH * (x - lpH);
        const float vL = (y - ls) * aLs;
        const float lpL = vL + ls;
        ls = flushDenormal (lpL + vL);
        return y - aL * lpL;
    }

    void prepareFdn() noexcept
    {
        const auto& kD = reverbmodel::kFdnLengths;
        const float rate = static_cast<float> (sampleRate) / 44100.0f;
        const float sizeMult = reverbmodel::fdnScale (p.size);
        const float T = reverbmodel::decaySeconds (0, p.decay, p.feedback);
        for (int k = 0; k < kLines; ++k)
        {
            fdnLen[k] = sizeMult * kD[k] * rate;
            fdnGain[k] = std::pow (0.001f, sizeMult * kD[k] / (T * 44100.0f));
            const float dd = std::max (fdnLen[k] - 1.0f, 1.0f);
            const int i = static_cast<int> (dd);
            const float t = dd - static_cast<float> (i);
            const float tm1 = t - 1.0f, tm2 = t - 2.0f, tp1 = t + 1.0f;
            fdnLagI[k] = i;
            fdnLagC0[k] = -t * tm1 * tm2 * (1.0f / 6.0f);
            fdnLagC1[k] = tp1 * tm1 * tm2 * 0.5f;
            fdnLagC2[k] = -tp1 * t * tm2 * 0.5f;
            fdnLagC3[k] = tp1 * t * tm1 * (1.0f / 6.0f);
        }
        fdnAHs = std::pow (10.0f, std::clamp (p.highShelfDb, -24.0f, 0.0f) * 0.05f);
        fdnALs = 1.0f - std::pow (10.0f, std::clamp (p.lowShelfDb, -24.0f, 0.0f) * 0.05f);
        fdnCHs = OnePole::coefficient (p.highShelfHz, sampleRate);
        fdnCLs = OnePole::coefficient (p.lowShelfHz, sampleRate);
        fdnDepth = p.chorusAmount * p.chorusAmount * 2500.0f * rate;
    }
    void fdnSample (float inL, float inR, float c0, float s0, float& outL, float& outR) noexcept
    {
        const auto& kA = reverbmodel::kFdnAllpass;
        const int lPos = fdnPos, lMask = fdnMask;
        const int aPos = fdnApPos, aMask = fdnApMask;
        const int nextAPos = (aPos + 1) & aMask;
        const int nextLPos = (lPos + 1) & lMask;
        const float* const ap0 = fdnApPtr[0];
        (void) ap0;

        float lcos[4], lsin[4];
        if (fdnDepth != 0.0f)
        {
            constexpr float kCosPi8 = 0.9238795325f;
            constexpr float kSinPi8 = 0.3826834324f;
            constexpr float kInvSqrt2 = 0.7071067812f;
            lcos[0] = c0;
            lsin[0] = s0;
            lcos[1] = c0 * kCosPi8 - s0 * kSinPi8;
            lsin[1] = s0 * kCosPi8 + c0 * kSinPi8;
            lcos[2] = (c0 - s0) * kInvSqrt2;
            lsin[2] = (s0 + c0) * kInvSqrt2;
            lcos[3] = c0 * kSinPi8 - s0 * kCosPi8;
            lsin[3] = s0 * kSinPi8 + c0 * kCosPi8;
        }

#if SB_REVERB_NEON
        float32x4_t vVec[4];
        const float32x4_t vSix = vdupq_n_f32 (0.6f);
        const float32x4_t vInL = vdupq_n_f32 (inL), vInR = vdupq_n_f32 (inR);
        if (fdnDepth == 0.0f)
        {
            for (int g = 0; g < 4; ++g)
            {
                const int b = g * 4;
                alignas (16) float a0[4], a1[4], a2[4], a3[4], ar[4];
                for (int j = 0; j < 4; ++j)
                {
                    const int k = b + j;
                    const float* pl = fdnPtr[k];
                    const int idx = lPos - fdnLagI[k];
                    a0[j] = pl[(idx + 1) & lMask];
                    a1[j] = pl[idx & lMask];
                    a2[j] = pl[(idx - 1) & lMask];
                    a3[j] = pl[(idx - 2) & lMask];
                    ar[j] = fdnApPtr[k][(aPos - (kA[k] * scale - 1)) & aMask];
                }
                const float32x4_t rd = vaddq_f32 (
                    vaddq_f32 (vmulq_f32 (vld1q_f32 (fdnLagC0 + b), vld1q_f32 (a0)), vmulq_f32 (vld1q_f32 (fdnLagC1 + b), vld1q_f32 (a1))),
                    vaddq_f32 (vmulq_f32 (vld1q_f32 (fdnLagC2 + b), vld1q_f32 (a2)), vmulq_f32 (vld1q_f32 (fdnLagC3 + b), vld1q_f32 (a3))));
                const float32x4_t aRead = vld1q_f32 (ar);
                const float32x4_t w = vsubq_f32 (rd, vmulq_f32 (vSix, aRead));
                const float32x4_t apIn = flushDenormal4 (vaddq_f32 (g < 2 ? vInL : vInR, w));
                alignas (16) float apOut[4];
                vst1q_f32 (apOut, apIn);
                for (int j = 0; j < 4; ++j)
                    fdnApPtr[b + j][nextAPos] = apOut[j];
                vVec[g] = vaddq_f32 (aRead, vmulq_f32 (vSix, w));
            }
        }
        else
        {
            const float32x4_t vDepth = vdupq_n_f32 (fdnDepth);
            const float32x4_t vOne = vdupq_n_f32 (1.0f), vTwo = vdupq_n_f32 (2.0f), vMinLen = vdupq_n_f32 (32.0f);
            const float32x4_t vHalf = vdupq_n_f32 (0.5f), vSixth = vdupq_n_f32 (1.0f / 6.0f);
            const float32x4_t mods[4] = {
                vmulq_f32 (vDepth, vld1q_f32 (lcos)),
                vnegq_f32 (vmulq_f32 (vDepth, vld1q_f32 (lcos))),
                vmulq_f32 (vDepth, vld1q_f32 (lsin)),
                vnegq_f32 (vmulq_f32 (vDepth, vld1q_f32 (lsin)))
            };
            for (int g = 0; g < 4; ++g)
            {
                const int b = g * 4;
                const float32x4_t lenK = vmaxq_f32 (vaddq_f32 (vld1q_f32 (fdnLen + b), mods[g]), vMinLen);
                const float32x4_t dd = vmaxq_f32 (vsubq_f32 (lenK, vOne), vOne);
                const int32x4_t vi = vcvtq_s32_f32 (dd);
                const float32x4_t t = vsubq_f32 (dd, vcvtq_f32_s32 (vi));
                alignas (16) int32_t off[4];
                vst1q_s32 (off, vi);
                alignas (16) float a0[4], a1[4], a2[4], a3[4], ar[4];
                for (int j = 0; j < 4; ++j)
                {
                    const int k = b + j;
                    const float* pl = fdnPtr[k];
                    const int idx = lPos - off[j];
                    a0[j] = pl[(idx + 1) & lMask];
                    a1[j] = pl[idx & lMask];
                    a2[j] = pl[(idx - 1) & lMask];
                    a3[j] = pl[(idx - 2) & lMask];
                    ar[j] = fdnApPtr[k][(aPos - (kA[k] * scale - 1)) & aMask];
                }
                const float32x4_t tm1 = vsubq_f32 (t, vOne), tm2 = vsubq_f32 (t, vTwo), tp1 = vaddq_f32 (t, vOne);
                const float32x4_t c0w = vmulq_f32 (vmulq_f32 (vmulq_f32 (vnegq_f32 (t), tm1), tm2), vSixth);
                const float32x4_t c1w = vmulq_f32 (vmulq_f32 (vmulq_f32 (tp1, tm1), tm2), vHalf);
                const float32x4_t c2w = vmulq_f32 (vmulq_f32 (vmulq_f32 (vnegq_f32 (tp1), t), tm2), vHalf);
                const float32x4_t c3w = vmulq_f32 (vmulq_f32 (vmulq_f32 (tp1, t), tm1), vSixth);
                const float32x4_t rd = vaddq_f32 (
                    vaddq_f32 (vmulq_f32 (c0w, vld1q_f32 (a0)), vmulq_f32 (c1w, vld1q_f32 (a1))),
                    vaddq_f32 (vmulq_f32 (c2w, vld1q_f32 (a2)), vmulq_f32 (c3w, vld1q_f32 (a3))));
                const float32x4_t aRead = vld1q_f32 (ar);
                const float32x4_t w = vsubq_f32 (rd, vmulq_f32 (vSix, aRead));
                const float32x4_t apIn = flushDenormal4 (vaddq_f32 (g < 2 ? vInL : vInR, w));
                alignas (16) float apOut[4];
                vst1q_f32 (apOut, apIn);
                for (int j = 0; j < 4; ++j)
                    fdnApPtr[b + j][nextAPos] = apOut[j];
                vVec[g] = vaddq_f32 (aRead, vmulq_f32 (vSix, w));
            }
        }
        const float32x4_t C = vaddq_f32 (vaddq_f32 (vVec[0], vVec[1]), vaddq_f32 (vVec[2], vVec[3]));
        const float S = hsum4 (C);
        const float32x4_t vBaseBias = vsubq_f32 (vdupq_n_f32 (0.25f * S), vmulq_f32 (vdupq_n_f32 (0.5f), C));
        const float32x4_t vCHs = vdupq_n_f32 (fdnCHs), vAHs = vdupq_n_f32 (fdnAHs);
        const float32x4_t vCLs = vdupq_n_f32 (fdnCLs), vALs = vdupq_n_f32 (fdnALs);
        float32x4_t sideL = vdupq_n_f32 (0.0f), sideR = vdupq_n_f32 (0.0f);
        for (int g = 0; g < 4; ++g)
        {
            const int b = g * 4;
            const float Rg = hsum4 (vVec[g]);
            float32x4_t y = vaddq_f32 (vVec[g], vsubq_f32 (vBaseBias, vdupq_n_f32 (0.5f * Rg)));
            float32x4_t hs = vld1q_f32 (hsLp + b);
            hs = vaddq_f32 (hs, vmulq_f32 (vCHs, vsubq_f32 (y, hs)));
            y = vaddq_f32 (hs, vmulq_f32 (vAHs, vsubq_f32 (y, hs)));
            float32x4_t ls = vld1q_f32 (lsLp + b);
            ls = vaddq_f32 (ls, vmulq_f32 (vCLs, vsubq_f32 (y, ls)));
            y = vsubq_f32 (y, vmulq_f32 (vALs, ls));
            vst1q_f32 (hsLp + b, flushDenormal4 (hs));
            vst1q_f32 (lsLp + b, flushDenormal4 (ls));
            if (g < 2)
                sideL = vaddq_f32 (sideL, y);
            else
                sideR = vaddq_f32 (sideR, y);
            const float32x4_t pushed = flushDenormal4 (vmulq_f32 (y, vld1q_f32 (fdnGain + b)));
            alignas (16) float pOut[4];
            vst1q_f32 (pOut, pushed);
            for (int j = 0; j < 4; ++j)
                fdnPtr[b + j][nextLPos] = pOut[j];
        }
        fdnApPos = nextAPos;
        fdnPos = nextLPos;
        outL = hsum4 (sideL) * kOutFdn;
        outR = hsum4 (sideR) * kOutFdn;
#else
        float v[kLines];
        for (int k = 0; k < kLines; ++k)
        {
            float rd;
            if (fdnDepth == 0.0f)
            {
                const float* pl = fdnPtr[k];
                const int idx = lPos - fdnLagI[k];
                rd = fdnLagC0[k] * pl[(idx + 1) & lMask] + fdnLagC1[k] * pl[idx & lMask]
                   + fdnLagC2[k] * pl[(idx - 1) & lMask] + fdnLagC3[k] * pl[(idx - 2) & lMask];
            }
            else
            {
                const int group = k >> 2, lane = k & 3;
                const float mod = fdnDepth * (group == 0 ? lcos[lane] : (group == 1 ? -lcos[lane] : (group == 2 ? lsin[lane] : -lsin[lane])));
                const float lenK = std::max (fdnLen[k] + mod, 32.0f);
                const float dd = std::max (lenK - 1.0f, 1.0f);
                const int i = static_cast<int> (dd);
                const float t = dd - static_cast<float> (i);
                const float* pl = fdnPtr[k];
                const int idx = lPos - i;
                const float y0 = pl[(idx + 1) & lMask], y1 = pl[idx & lMask], y2 = pl[(idx - 1) & lMask], y3 = pl[(idx - 2) & lMask];
                const float tm1 = t - 1.0f, tm2 = t - 2.0f, tp1 = t + 1.0f;
                rd = (-t * tm1 * tm2 * (1.0f / 6.0f)) * y0 + (tp1 * tm1 * tm2 * 0.5f) * y1
                   + (-tp1 * t * tm2 * 0.5f) * y2 + (tp1 * t * tm1 * (1.0f / 6.0f)) * y3;
            }
            // kA[k] * scale - 1 is an exact integer >= 566: readInt is bit-identical to readCubic (t == 0 -> y1) and skips 16 cubic interpolations per sample.
            const float aRead = fdnApPtr[k][(aPos - (kA[k] * scale - 1)) & aMask];
            const float w = rd - 0.6f * aRead;
            fdnApPtr[k][nextAPos] = flushDenormal ((k < 8 ? inL : inR) + w);
            v[k] = aRead + 0.6f * w;
        }
        fdnApPos = nextAPos;
        float S = 0.0f, C[4] = {}, R[4] = {};
        for (int g = 0; g < 4; ++g)
            for (int j = 0; j < 4; ++j)
            {
                S += v[g * 4 + j];
                C[j] += v[g * 4 + j];
                R[g] += v[g * 4 + j];
            }
        float side[2] = { 0.0f, 0.0f };
        for (int k = 0; k < kLines; ++k)
        {
            const int g = k / 4, j = k % 4;
            float y = v[k] + 0.25f * S - 0.5f * C[j] - 0.5f * R[g];
            hsLp[k] += fdnCHs * (y - hsLp[k]);
            y = hsLp[k] + fdnAHs * (y - hsLp[k]);
            lsLp[k] += fdnCLs * (y - lsLp[k]);
            y -= fdnALs * lsLp[k];
            hsLp[k] = flushDenormal (hsLp[k]);
            lsLp[k] = flushDenormal (lsLp[k]);
            side[k < 8 ? 0 : 1] += y; // the output taps the line BEFORE the decay gain: the level does not depend on decay or size
            fdnPtr[k][nextLPos] = flushDenormal (y * fdnGain[k]);
        }
        fdnPos = nextLPos;
        outL = side[0] * kOutFdn;
        outR = side[1] * kOutFdn;
#endif
    }

    struct HallShelf
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        void set (double sr, double fc, double S, double gainDb, bool high) noexcept
        {
            const double A = std::pow (10.0, gainDb / 40.0);
            const double w0 = 2.0 * 3.14159265358979323846 * fc / sr;
            const double cw = std::cos (w0), sw = std::sin (w0);
            const double alpha = sw * 0.5 * std::sqrt (std::max (1e-6, (A + 1.0 / A) * (1.0 / S - 1.0) + 2.0));
            const double sqA2 = 2.0 * std::sqrt (A) * alpha;
            double rb0, rb1, rb2, ra0, ra1, ra2;
            if (!high)
            {
                rb0 = A * ((A + 1.0) - (A - 1.0) * cw + sqA2);
                rb1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
                rb2 = A * ((A + 1.0) - (A - 1.0) * cw - sqA2);
                ra0 = (A + 1.0) + (A - 1.0) * cw + sqA2;
                ra1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
                ra2 = (A + 1.0) + (A - 1.0) * cw - sqA2;
            }
            else
            {
                rb0 = A * ((A + 1.0) + (A - 1.0) * cw + sqA2);
                rb1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
                rb2 = A * ((A + 1.0) + (A - 1.0) * cw - sqA2);
                ra0 = (A + 1.0) - (A - 1.0) * cw + sqA2;
                ra1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
                ra2 = (A + 1.0) - (A - 1.0) * cw - sqA2;
            }
            const double inv = 1.0 / ra0;
            b0 = static_cast<float> (rb0 * inv);
            b1 = static_cast<float> (rb1 * inv);
            b2 = static_cast<float> (rb2 * inv);
            a1 = static_cast<float> (ra1 * inv);
            a2 = static_cast<float> (ra2 * inv);
        }
        float step (float x, float& z1, float& z2) const noexcept
        {
            const float y = b0 * x + z1;
            z1 = flushDenormal (b1 * x - a1 * y + z2);
            z2 = flushDenormal (b2 * x - a2 * y);
            return y;
        }
    };

    // The imported Hall and Vintage read their fractional delays through a first-order all-pass interpolator (source impulse responses: the tap of a fractional delay rings with alternating sign,
    // Hall uses the rational coefficient; Vintage uses vintageTapCoefficient for its moving and stationary reads.
    struct FractionalApTap
    {
        int i = 0;
        float eta = 0.0f;

        float read (float x0, float x1, float& previous) const noexcept
        {
            previous = flushDenormal (eta * (x0 - previous) + x1);
            return previous;
        }
    };
    static FractionalApTap fractionalApTap (float d) noexcept
    {
        const float dd = std::max (d, 1.0f);
        FractionalApTap k;
        k.i = static_cast<int> (dd);
        const float f = dd - static_cast<float> (k.i);
        k.eta = (1.0f - f) / (1.0f + f);
        return k;
    }
    static inline float readHallApPtr (const float* pLine, int pos, int mask, const FractionalApTap& k, float& y1) noexcept
    {
        const float x0 = pLine[(pos - k.i) & mask], x1 = pLine[(pos - k.i - 1) & mask];
        return k.read (x0, x1, y1);
    }

    // ---------------------------------------------------------------- types 1 .. 5
    struct CoreCfg
    {
        float sizeScale = 1.0f, T = 1.0f, aH = 1.0f, aL = 0.0f, aHs = 0.5f, aLs = 0.5f, erScale = 1.0f, erLevel = 0.3f, outScale = 1.0f;
        float apIn = 0.5f, apLine = 0.3f, depth = 0.0f;
        bool hallLoActive = false, hallHiActive = false;
        int hallEarlyDelay = 154;
        HallShelf hallLo, hallHi;
        float hallApDelay[2][3] = {};
        float hallFbDelay[2] = {};
        float hallApExtra[2][3] = {}, hallFbExtra[2] = {}, hallGlideDecay = 0.0f;   // the delay glide of the imported Hall: delay = target + extra * glide state
        FractionalApTap hallApTap[2][3] = {};
        DelayLine::CubicTap hallFbTap[2] = {};
        float hallFbGain = 0.0f, hallLpCoef = 0.5f, hallModDepth = 0.0f;
        float hallModCos[2][3] = {}, hallModSin[2][3] = {}; // per allpass: cos / sin of the start phase of its delay sweep (right: left + pi)
        double hallLfoDc = 1.0, hallLfoDs = 0.0;            // one step of the sweep (rotation per sample)
        float hallCorrB0[2] = {}, hallCorrB1[2] = {}, hallCorrA1[2] = {};   // two first order shelves in the loop that shape its loss per pass
        // type 3 (vintage): everything that depends only on the parameters and the sample rate, once per call of process ()
        float vRatio = 1.0f, vInDelay = 0.0f, vInC = 0.3f, vApC = 0.3f, vLpCoef = 0.0f, vApDelay[4] = {}, vLen[2][8] = {}, vGain[2][8] = {};
        DelayLine::CubicTap vInTap, vApTap[4], vCombTap[2][8]; // the cubic read positions of the input all-pass, four in the row, and unmodulated combs
        DelayLine::CubicTap erTapL[6], erTapR[6];
        // type 1 (plate): hoisted per-block constants and fixed cubic taps (avoids per-sample exp + 22 tap splits)
        float vintageAlpha = 1.0f;
        float plInC0 = 0.73f, plInC1 = 0.63f, plApMod = -0.67f, plApFix = 0.5025f, plGain = 0.5f, plModBase[2] = {};
        DelayLine::CubicTap plInTap[4], plModTap[2], plD1Tap[2], plAp2Tap[2], plD2Tap[2], plOutTapL[7], plOutTapR[7];
    };
    static constexpr auto& kC = reverbmodel::kVintageComb;
    static constexpr int kAp[4] = { 556, 441, 341, 225 }; // its all-pass lengths
    static float gainFor (float roundTrip, float T) noexcept { return std::min (std::exp (-kLn1000 * roundTrip / T), 0.9996f); }

    static constexpr int kPlateIn[] = { 142, 107, 379, 277 };
    static constexpr auto& kPlateMod = reverbmodel::kPlateMod;
    static constexpr auto& kPlateD1 = reverbmodel::kPlateD1;
    static constexpr auto& kPlateAp = reverbmodel::kPlateAp;
    static constexpr auto& kPlateD2 = reverbmodel::kPlateD2;

    void prepareClassicVintage (CoreCfg& c) noexcept
    {
        // In the source the full-length read position wraps inside each active delay.
        // Dattorro Fig. 1 / Table 2, checked with isolated signed taps at four rates.
        const double lo = classicReverbLowCutPosition (3, p.lowCut);
        const double hi2 = std::clamp (-p.highShelfDb / 6.0f, 0.0f, 1.0f);
        const auto shelf = [&] (HallShelf& filter, double freq, double gain, bool high)
        {
            const double a = std::pow (10.0, gain / 40.0);
            const double sum = a + 1.0 / a;
            const double slope = sum / (sum + 1.0 / (0.3 * 0.3) - 2.0);
            filter.set (kVintageClock, freq, slope, gain, high);
        };
        c.hallLoActive = lo > 0.0;
        c.hallHiActive = hi2 > 0.0;
        if (c.hallLoActive) shelf (c.hallLo, 60.5 + 181.9 * lo, -24.0 * lo * lo, false);
        if (c.hallHiActive) shelf (c.hallHi, 2247.15 - 674.9 * hi2, -24.0 * hi2, true);
        const auto activeLength = [] (int maximum, float size)
        {
            return size >= 1.0f ? maximum : std::max (12, static_cast<int> ((maximum - 1) * size));
        };
        const auto wrapped = [&] (int maximum, float size, int output = 0)
        {
            const int length = activeLength (maximum, size);
            const int behind = maximum - static_cast<int> (output * size);
            const int offset = length - behind % length;
            return output && offset == length ? 0 : offset;
        };
        const auto delayed = [] (int n) { return DelayLine::cubicTap (static_cast<float> (std::max (1, n - 1))); };
        for (int i = 0; i < 4; ++i) c.plInTap[i] = delayed (wrapped (2 * kPlateIn[i], p.erSize));
        c.plInC0 = p.diffA;
        c.plInC1 = p.diffB;
        c.plApMod = -p.diffB;
        c.plGain = p.feedback;
        c.plApFix = std::clamp (c.plGain + 0.15f, 0.25f, 0.5f);
        c.vintageAlpha = std::sqrt (clamp01 (p.vintageBandwidth));
        c.depth = 16.0f * p.width;
        for (int b = 0; b < 2; ++b)
        {
            c.plModBase[b] = kPlateMod[b];
            c.plD1Tap[b] = DelayLine::cubicTap (activeLength (2 * kPlateD1[b], p.size));
            c.plAp2Tap[b] = delayed (wrapped (2 * kPlateAp[b], p.size));
            // The write has already advanced the line when the cross-feedback return is read.
            c.plD2Tap[b] = b == 0 ? delayed (activeLength (2 * kPlateD2[b], p.size))
                                  : delayed (wrapped (2 * kPlateD2[b], p.size));
        }
        static constexpr int out[2][7] = { { 266, 2974, 1913, 1996, 1990, 187, 1066 }, { 353, 3627, 1228, 2673, 2111, 335, 121 } };
        for (int ch = 0; ch < 2; ++ch)
        {
            const int b = 1 - ch;
            const int lines[] = { kPlateD1[b], kPlateD1[b], kPlateAp[b], kPlateD2[b], kPlateD1[ch], kPlateAp[ch], kPlateD2[ch] };
            auto& taps = ch == 0 ? c.plOutTapL : c.plOutTapR;
            for (int i = 0; i < 7; ++i)
                taps[i] = DelayLine::cubicTap (wrapped (2 * lines[i], p.size, out[ch][i]));
        }
    }

    void prepareCore (int type, float aHsC, float aLsC) noexcept
    {
        const float sr = static_cast<float> (sampleRate);
        CoreCfg& c = cfg;
        const bool hallClassic = (type == 2 && p.classicWetGain >= 0.0f);
        c.sizeScale = reverbmodel::coreScale (p.size, hallClassic);
        const float T = reverbmodel::decaySeconds (type, p.decay, p.feedback);
        c.hallLoActive = c.hallHiActive = false;
        if (hallClassic)
        {
            if (p.lowCut > 20.1f)
            {
                const float x2 = std::clamp (std::log (std::max (p.lowCut, 20.0f) / 20.0f) / std::log (600.0f), 0.0f, 1.0f);
                const double gLo = -28.47 * std::pow (static_cast<double> (x2), 1.053);
                c.hallLo.set (sampleRate, 290.14, 0.3185, gLo, false);
                c.hallLoActive = true;
            }
            const float fbX2 = p.highShelfDb < -1e-4f ? std::clamp (-p.highShelfDb / 6.0f, 0.0f, 1.0f) : 0.0f;
            if (fbX2 > 0.0f)
            {
                const double gHi = -24.53 * std::pow (static_cast<double> (fbX2), 1.028);
                c.hallHi.set (sampleRate, 2091.05, 0.3026, gHi, true);
                c.hallHiActive = true;
            }
            const float sizeNorm = std::clamp (p.size, 0.0f, 1.0f);
            const float sizeMul = std::exp2 (5.0f * sizeNorm);
            static constexpr float kHallApL[3] = { 0.013620f, 0.017160f, 0.021621f };
            static constexpr float kHallApR[3] = { 0.012134f, 0.015288f, 0.019262f };
            static constexpr float kHallFb[2] = { 0.0006022f, 0.0006758f };
            static constexpr float kHallApLead = 0.9f; // samples the engine tap sits behind the source tap at the nominal delay
            static constexpr float kHallModDepthSec = 0.0019535f, kHallModPhase0 = -0.187f, kHallModPhaseStep = 0.451f;
            static constexpr double kHallModRate = 0.5;
            static constexpr float kHallLoopGainTrim = 1.026f;   // +0.22 dB per pass: the source decays slower than ours at 100 .. 800 Hz
            static constexpr double kHallLoopCutHz = 1486.0, kHallLoopCutDb = -1.18, kHallLoopBoostHz = 13458.0, kHallLoopBoostDb = 4.5;
            for (int k = 0; k < 3; ++k)
            {
                c.hallApDelay[0][k] = kHallApL[k] * sr * sizeMul - kHallApLead;
                c.hallApDelay[1][k] = kHallApR[k] * sr * sizeMul - kHallApLead;
                c.hallApTap[0][k] = fractionalApTap (std::max (c.hallApDelay[0][k], 2.0f));
                c.hallApTap[1][k] = fractionalApTap (std::max (c.hallApDelay[1][k], 2.0f));
            }
            c.hallFbDelay[0] = kHallFb[0] * sr * sizeMul;
            c.hallFbDelay[1] = kHallFb[1] * sr * sizeMul;
            c.hallFbTap[0] = DelayLine::cubicTap (std::max (c.hallFbDelay[0], 2.0f));
            c.hallFbTap[1] = DelayLine::cubicTap (std::max (c.hallFbDelay[1], 2.0f));
            {
                static constexpr double kTau = 0.065;   // seconds of the glide while the stage is active (fitted, no mechanism)
                static constexpr float kS0 = 0.44f;      // the size the delays start from (fitted, no mechanism)
                const float mul0 = std::exp2 (5.0f * kS0);
                for (int k = 0; k < 3; ++k)
                {
                    c.hallApExtra[0][k] = kHallApL[k] * sr * (mul0 - sizeMul);
                    c.hallApExtra[1][k] = kHallApR[k] * sr * (mul0 - sizeMul);
                }
                c.hallFbExtra[0] = kHallFb[0] * sr * (mul0 - sizeMul);
                c.hallFbExtra[1] = kHallFb[1] * sr * (mul0 - sizeMul);
                c.hallGlideDecay = kTau > 0.0 ? static_cast<float> (std::exp (-1.0 / (kTau * sampleRate))) : 0.0f;
            }
            // Time the tail needs to fall by 30 dB below its level at the note-off (source, noise through the Hall, Size 15..85 x Delay 0..100):
            // t30^2 = ts^2 + td^2, ts = 0.190 s * 2^(5 Size) (the Size term, the whole tail at Delay 0), td = p.decay (the Delay term, seconds).
            // The feedback gain that gives this fall time in the figure-8 loop (loop time tLoop): amplitude gain exp(-kappa tLoop / t30)
            // with kappa = 2 + 1 / (t30 / tLoop - 2), fitted on the fall times of this network over the same grid.
            const float t30 = reverbmodel::classicHallT30 (p.size, p.decay, p.lowCut, p.highShelfDb);
            const float tLoopSec = 0.08568f * sizeMul;
            const float ratio = std::max (t30 / tLoopSec, 2.25f);
            const float kappa = 2.0f + 1.0f / (ratio - 2.0f);
            c.hallFbGain = std::clamp (std::exp (-kappa * tLoopSec / t30) * kHallLoopGainTrim, 0.0f, 0.992f);
            c.hallLpCoef = OnePole::coefficient (8800.0, sampleRate);
            // The delay sweep of the three allpasses per channel (source clicks through the Hall at Size 0 and 35, Delay 0, Width 20 .. 100, each tap fitted per click): a sine of 0.5 Hz, amplitude
            // 1.9535 ms per unit Width (18.75 samples at Width 20, independent of Size), the same phase offsets for every Size: -0.187 rad for the first allpass of the left channel and
            // 0.451 rad less for each following one, the right channel opposite (+ pi). The sweep runs only while the stage is active and starts at its first input.
            c.hallModDepth = clamp01 (p.width) * kHallModDepthSec * sr;
            for (int k = 0; k < 3; ++k)
            {
                const double phiL = kHallModPhase0 - kHallModPhaseStep * k;
                c.hallModCos[0][k] = static_cast<float> (std::cos (phiL));
                c.hallModSin[0][k] = static_cast<float> (std::sin (phiL));
                c.hallModCos[1][k] = -c.hallModCos[0][k];
                c.hallModSin[1][k] = -c.hallModSin[0][k];
            }
            for (int s = 0; s < 2; ++s)
            {
                const double gainDb = s == 0 ? kHallLoopCutDb : kHallLoopBoostDb;
                const double fc = s == 0 ? kHallLoopCutHz : kHallLoopBoostHz;
                const double k = std::pow (10.0, gainDb / 20.0);
                const double wp = std::tan (3.14159265358979323846 * fc / sampleRate), wz = wp / k;
                const double norm = 1.0 / (1.0 + wp);
                c.hallCorrB0[s] = static_cast<float> ((wp / wz) * (1.0 + wz) * norm);
                c.hallCorrB1[s] = static_cast<float> ((wp / wz) * (wz - 1.0) * norm);
                c.hallCorrA1[s] = static_cast<float> ((wp - 1.0) * norm);
            }
            c.hallLfoDc = std::cos (6.283185307179586 * kHallModRate / sampleRate);
            c.hallLfoDs = std::sin (6.283185307179586 * kHallModRate / sampleRate);
            c.T = t30;
            c.erLevel = 0.0f;
            // The source keeps the level of its steady tail nearly constant when the loop gain rises: the sum of the loop (1 / (1 - g^2)) is followed at 0.18 of its dB above 4 dB.
            const float loopDb = -10.0f * std::log10 (std::max (1.0f - c.hallFbGain * c.hallFbGain, 1.0e-4f));
            c.outScale = 1.075f * std::pow (10.0f, -0.18f * std::max (loopDb - 4.0f, 0.0f) * 0.05f);
            return;
        }
        else
        {
            c.T = T;
            c.aH = reverbmodel::highShelfGain (type, p.room, p.highShelfDb);
            c.aL = 1.0f - std::pow (10.0f, std::clamp (p.lowShelfDb, -24.0f, 0.0f) * 0.05f);
            c.aHs = aHsC;
            c.aLs = aLsC;
        }
        c.erScale = hallClassic ? std::exp2 ((p.size - 0.5f) * 3.5f) : reverbmodel::earlyReflectionScale (p.erSize);
        c.erLevel = reverbmodel::earlyReflectionLevel (type, p.room, p.classicWetGain >= 0.0f);
        {
            const auto& kL = reverbmodel::kErL;
            const auto& kR = reverbmodel::kErR;
            const float erMul = 0.001f * sr * c.erScale;
            for (int t = 0; t < 6; ++t)
            {
                c.erTapL[t] = DelayLine::cubicTap (std::max (kL[t] * erMul, 1.0f));
                c.erTapR[t] = DelayLine::cubicTap (std::max (kR[t] * erMul, 1.0f));
            }
        }
        const float ca = clamp01 (p.chorusAmount);
        const float chorus = ca * ca; // the stored value of the squared knob
        if (type == 2 || type == 4 || type == 5)
        {
            c.apIn = hallClassic ? 0.55f : ((type == 5 ? 0.55f : 0.30f) + 0.40f * p.diffA);
            c.apLine = hallClassic ? 0.58f : (0.2f + 0.5f * p.diffB);
            const float depthMs = hallClassic ? 4.5f : (type == 2 ? 1.2f : (type == 4 ? 0.6f : 2.4f));
            c.depth = chorus * depthMs * 0.001f * sr;
            if (hallClassic)
            {
                const float sizeDelayScale = c.sizeScale / std::exp2 ((0.54695f - 0.5f) * 4.6f);
                const float sizeTimeScale = (p.size <= 0.30f)
                    ? 0.66f + (p.size / 0.30f) * 0.27f
                    : (p.size <= 0.54695f
                        ? 0.93f + ((p.size - 0.30f) / 0.24695f) * 0.07f
                        : std::exp2 ((p.size - 0.54695f) * 1.95f));
                const float sizeTiltDb = 0.0f - 2.6f * (p.size - 0.54695f);
                const float outComp = std::sqrt (sizeDelayScale / std::max (sizeTimeScale, 0.05f)) * std::pow (10.0f, (1.85f + sizeTiltDb) * 0.05f);
                c.outScale = kOutHall * outComp;
            }
            else
                c.outScale = type == 2 ? kOutHall : (type == 4 ? kOutNitrous : kOutBasin);
            coreNetTargets (type);
        }
        else if (type == 3 && p.classicWetGain >= 0.0f)
            prepareClassicVintage (c);
        else if (type == 1)
        {
            c.depth = chorus * 16.0f * sr / 29761.0f;
            const float sc = std::max (sr / 29761.0f * c.sizeScale, 0.0f);
            auto S = [sc] (float v) noexcept { return std::max (v * sc, 2.0f); };
            c.plInC0 = 0.45f + 0.40f * p.diffA;
            c.plInC1 = 0.35f + 0.40f * p.diffA;
            c.plApMod = -(0.4f + 0.45f * p.diffB);
            c.plApFix = 0.75f * (0.4f + 0.45f * p.diffB);
            const float p0 = reverbmodel::plateLoopSeconds (0, c.sizeScale);
            const float p1 = reverbmodel::plateLoopSeconds (1, c.sizeScale);
            c.plGain = gainFor (0.5f * (p0 + p1), p.classicWetGain >= 0.0f ? c.T * 0.75f : c.T);
            for (int i = 0; i < 4; ++i)
                c.plInTap[i] = DelayLine::cubicTap (std::max (S (kPlateIn[i]) - 1.0f, 1.0f));
            for (int b = 0; b < 2; ++b)
            {
                c.plModBase[b] = S (kPlateMod[b]);
                c.plModTap[b] = DelayLine::cubicTap (std::max (c.plModBase[b] - 1.0f, 1.0f));
                c.plD1Tap[b] = DelayLine::cubicTap (std::max (S (kPlateD1[b]) - 1.0f, 1.0f));
                c.plAp2Tap[b] = DelayLine::cubicTap (std::max (S (kPlateAp[b]) - 1.0f, 1.0f));
                c.plD2Tap[b] = DelayLine::cubicTap (std::max (S (kPlateD2[b]) - 1.0f, 1.0f));
            }
            const auto& kOutL = reverbmodel::kPlateOutL;
            const auto& kOutR = reverbmodel::kPlateOutR;
            for (int t = 0; t < 7; ++t)
            {
                c.plOutTapL[t] = DelayLine::cubicTap (std::max (kOutL[t] * sc, 1.0f));
                c.plOutTapR[t] = DelayLine::cubicTap (std::max (kOutR[t] * sc, 1.0f));
            }
        }
        else
        {
            c.depth = chorus * 0.8f * 0.001f * sr;
            c.vRatio = sr / 44100.0f * c.sizeScale;
            c.vInDelay = 142.0f * c.vRatio;
            c.vInC = 0.3f + 0.4f * p.diffA;
            c.vApC = 0.3f + 0.4f * p.diffB;
            c.vLpCoef = p.classicWetGain >= 0.0f ? 1.0f : OnePole::coefficient (7000.0f, sampleRate);
            for (int k = 0; k < 4; ++k)
            {
                c.vApDelay[k] = static_cast<float> (kAp[k]) * c.vRatio;
                c.vApTap[k] = DelayLine::cubicTap (std::max (c.vApDelay[k] - 1.0f, 1.0f));
            }
            c.vInTap = DelayLine::cubicTap (std::max (c.vInDelay - 1.0f, 1.0f));
            for (int ch = 0; ch < 2; ++ch)
                for (int k = 0; k < 8; ++k)
                {
                    c.vLen[ch][k] = (static_cast<float> (kC[k]) + (ch == 1 ? 23.0f : 0.0f)) * c.vRatio;
                    c.vGain[ch][k] = gainFor (c.vLen[ch][k] / sr, c.T);
                    c.vCombTap[ch][k] = DelayLine::cubicTap (std::max (c.vLen[ch][k] - 1.0f, 2.0f));
                }
        }
    }

    void coreNetTargets (int type) noexcept
    {
        const float sr = static_cast<float> (sampleRate);
        const auto& kHall = reverbmodel::kHall;
        // L/R-balanced Hall tank lengths so even (L) and odd (R) injections share identical average delay (~77 ms)
        // Logarithmic-prime Hall lengths and deeper tank all-passes remove arithmetic comb nulls and add the ~350 ms diffusion build-up
        static const float kHallClassic[8] = { 37.3f, 44.9f, 64.1f, 53.3f, 91.9f, 76.9f, 109.3f, 127.7f };
        const auto& kBasin = reverbmodel::kBasin;
        const auto& kApHall = reverbmodel::kApHall;
        static const float kApHallClassic[8] = { 11.3f, 13.7f, 17.3f, 19.9f, 23.3f, 27.1f, 31.3f, 37.9f };
        const auto& kApBasin = reverbmodel::kApBasin;
        static const float kInHall[4] = { 5.3f, 7.9f, 11.3f, 13.7f };
        static const float kInHallClassic[4] = { 5.9f, 10.7f, 5.9f, 10.7f };
        static const float kInBasin[4] = { 2.9f, 4.1f, 5.7f, 7.3f };
        const bool hallClassic = (type == 2 && p.classicWetGain >= 0.0f);
        const float apSizeScale = std::clamp (std::pow (std::max (cfg.sizeScale / std::exp2 ((0.54695f - 0.5f) * 4.6f), 0.02f), 0.80f), 0.28f, 1.35f);
        float base[8];
        for (int k = 0; k < 8; ++k)
        {
            if (hallClassic)
                apDelay[k] = std::max (2.0f, std::round (kApHallClassic[k] * apSizeScale * 0.001f * sr)); // integer samples avoid fractional-cubic Nyquist droop
            else
                apDelay[k] = (type == 5 ? kApBasin[k] : (type == 2 ? kApHall[k] : 0.5f * kApHall[k])) * 0.001f * sr;
            netApTap[k] = DelayLine::cubicTap (std::clamp (apDelay[k] - 1.0f, 1.0f, static_cast<float> (netApMask - 4)));
        }
        for (int k = 0; k < 4; ++k)
        {
            if (hallClassic)
                inDelay[k] = std::max (2.0f, std::round (kInHallClassic[k] * 0.001f * sr));
            else
                inDelay[k] = (type == 5 ? kInBasin[k] : kInHall[k]) * 0.001f * sr;
            inApTap[k] = DelayLine::cubicTap (std::max (inDelay[k] - 1.0f, 1.0f));
        }
        if (type == 4)
            reverbmodel::roomDelaysSeconds (p.room, base);
        else if (hallClassic)
        {
            for (int k = 0; k < 8; ++k)
                base[k] = kHallClassic[k] * 0.001f;
        }
        else
            for (int k = 0; k < 8; ++k)
                base[k] = (type == 5 ? kBasin[k] : kHall[k]) * 0.001f;
        netSettled = true;
        const float maxDelay = hallClassic ? 0.495f * sr : 0.5f * sr;
        for (int k = 0; k < 8; ++k)
        {
            netTarget[k] = std::clamp (base[k] * cfg.sizeScale * sr, 4.0f, maxDelay);
            if (netLen[k] < 0.0f)
                netLen[k] = netTarget[k];
            if (netLen[k] != netTarget[k])
                netSettled = false;
            netTap[k] = DelayLine::cubicTap (std::clamp (netTarget[k] - 1.0f, 2.0f, maxDelay));
            netGain[k] = gainFor ((netTarget[k] + apDelay[k]) / sr, cfg.T);
        }
    }

    /** Eight phase-offset sines sin(w + k*pi/4) from precomputed cos(w), sin(w) (0 libm calls). */
    static void octSinesFrom (float c0, float s0, float (&s)[8]) noexcept
    {
        constexpr float kInvSqrt2 = 0.70710678f;
        const float s1 = (s0 + c0) * kInvSqrt2;
        const float s3 = (c0 - s0) * kInvSqrt2;
        s[0] = s0; s[1] = s1; s[2] = c0; s[3] = s3;
        s[4] = -s0; s[5] = -s1; s[6] = -c0; s[7] = -s3;
    }

    void coreEr (float mono, bool hasEr, float& erL, float& erR) noexcept
    {
        erLine.push (mono);
        if (hasEr)
        {
            const auto& kG = reverbmodel::kErG;
            float l = 0.0f, r = 0.0f;
            for (int t = 0; t < 6; ++t)
            {
                l += kG[t] * erLine.readCubicAt (cfg.erTapL[t]);
                r -= kG[t] * erLine.readCubicAt (cfg.erTapR[t]);
            }
            erL = l;
            erR = r;
        }
    }

    void hallClassicSample (float inL, float inR, float& outL, float& outR) noexcept
    {
        // Imported Hall (kHall): per-channel 3 series Schroeder allpasses (g=0.620, 2^(1/3) ratio, R = L*2^(-1/6))
        // cross-coupled in a damped Figure-8 feedback loop (netApPtr[0..1]), with 1-sample output delay.
        constexpr float kApG = 0.620f;
        const int nextPos = (netPos + 1) & netMask;
        const int nextFbPos = (netApPos + 1) & netApMask;
        const float stageLevel = std::max (std::max (std::fabs (inL), std::fabs (inR)), std::max (std::fabs (hallOneSample[0]), std::fabs (hallOneSample[1]))) * cfg.outScale;
        const bool stageActive = stageLevel > kRackRestLevel;
        if (hallGlide > 0.0f && stageActive)
        {
            hallGlide = cfg.hallGlideDecay > 0.0f ? hallGlide * cfg.hallGlideDecay : 0.0f;
            if (hallGlide < 1.0e-3f)
                hallGlide = 0.0f;
        }
        const bool gliding = hallGlide > 0.0f;
        const DelayLine::CubicTap fbTapL = gliding ? DelayLine::cubicTap (std::max (cfg.hallFbDelay[0] + cfg.hallFbExtra[0] * hallGlide, 2.0f)) : cfg.hallFbTap[0];
        const DelayLine::CubicTap fbTapR = gliding ? DelayLine::cubicTap (std::max (cfg.hallFbDelay[1] + cfg.hallFbExtra[1] * hallGlide, 2.0f)) : cfg.hallFbTap[1];
        const float fbRawL = readCubicPtr (netApPtr[0], netApPos, netApMask, fbTapL);
        const float fbRawR = readCubicPtr (netApPtr[1], netApPos, netApMask, fbTapR);
        hallCrossLp[0] = flushDenormal (hallCrossLp[0] + cfg.hallLpCoef * (fbRawL - hallCrossLp[0]));
        hallCrossLp[1] = flushDenormal (hallCrossLp[1] + cfg.hallLpCoef * (fbRawR - hallCrossLp[1]));
        float fbShaped[2] = { hallCrossLp[0], hallCrossLp[1] };
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 2; ++s)
            {
                const float y = flushDenormal (cfg.hallCorrB0[s] * fbShaped[c] + cfg.hallCorrB1[s] * hallCorrX[c][s] - cfg.hallCorrA1[s] * hallCorrY[c][s]);
                hallCorrX[c][s] = fbShaped[c];
                hallCorrY[c][s] = y;
                fbShaped[c] = y;
            }
        const bool mod = cfg.hallModDepth > 0.0f;
        // the sweep runs only while the stage is active: the input or the output of the stage above 1e-7 (the source pauses it in silence and continues from the same phase)
        const float sLfo = static_cast<float> (hallLfoS), cLfo = static_cast<float> (hallLfoC);
        if (mod)
        {
            if (stageActive)
            {
                const double nc = hallLfoC * cfg.hallLfoDc - hallLfoS * cfg.hallLfoDs;
                hallLfoS = hallLfoS * cfg.hallLfoDc + hallLfoC * cfg.hallLfoDs;
                hallLfoC = nc;
            }
        }
        float uL = inL + cfg.hallFbGain * fbShaped[0];
        float uR = inR + cfg.hallFbGain * fbShaped[1];
        for (int k = 0; k < 3; ++k)
        {
            const float modL = cfg.hallModDepth * (cfg.hallModCos[0][k] * sLfo + cfg.hallModSin[0][k] * cLfo);
            const float modR = cfg.hallModDepth * (cfg.hallModCos[1][k] * sLfo + cfg.hallModSin[1][k] * cLfo);
            const bool moving = mod || gliding;
            const FractionalApTap tapL = moving ? fractionalApTap (std::max (cfg.hallApDelay[0][k] + cfg.hallApExtra[0][k] * hallGlide + modL, 2.0f)) : cfg.hallApTap[0][k];
            const FractionalApTap tapR = moving ? fractionalApTap (std::max (cfg.hallApDelay[1][k] + cfg.hallApExtra[1][k] * hallGlide + modR, 2.0f)) : cfg.hallApTap[1][k];
            const float dL = readHallApPtr (netPtr[k], netPos, netMask, tapL, hallApY[0][k]);
            const float vL = flushDenormal (uL + kApG * dL);
            netPtr[k][nextPos] = vL;
            uL = dL - kApG * vL;
            const float dR = readHallApPtr (netPtr[3 + k], netPos, netMask, tapR, hallApY[1][k]);
            const float vR = flushDenormal (uR + kApG * dR);
            netPtr[3 + k][nextPos] = vR;
            uR = dR - kApG * vR;
        }
        netPos = nextPos;
        netApPtr[0][nextFbPos] = flushDenormal (uR);
        netApPtr[1][nextFbPos] = flushDenormal (uL);
        netApPos = nextFbPos;
        outL = hallOneSample[0] * cfg.outScale;
        outR = hallOneSample[1] * cfg.outScale;
        hallOneSample[0] = uL;
        hallOneSample[1] = uR;
    }

    void netSample (float mono, float c0, float s0, float& outL, float& outR) noexcept
    {
        float x = mono;
        for (int i = 0; i < 4; ++i)
            x = inAp[i].processTap (x, inApTap[i], cfg.apIn);
        netTankStep (x, x, c0, s0, outL, outR);
    }

    void netSampleStereo (float inL, float inR, float c0, float s0, float& outL, float& outR) noexcept
    {
        float xL = inAp[0].processTap (inL, inApTap[0], cfg.apIn);
        xL = inAp[1].processTap (xL, inApTap[1], cfg.apIn);
        float xR = inAp[2].processTap (inR, inApTap[2], cfg.apIn);
        xR = inAp[3].processTap (xR, inApTap[3], cfg.apIn);
        netTankStep (xL, xR, c0, s0, outL, outR);
    }

    void netTankStep (float xL, float xR, float c0, float s0, float& outL, float& outR) noexcept
    {
        const float maxD = 0.5f * static_cast<float> (sampleRate);
        float s8[8] = {};
        if (cfg.depth != 0.0f)
            octSinesFrom (c0, s0, s8);

        const int nPos = netPos, nMask = netMask;
        const int aPos = netApPos, aMask = netApMask;
        const int nextNPos = (nPos + 1) & nMask;
        const int nextAPos = (aPos + 1) & aMask;
        float y[8];
        if (netSettled && cfg.depth == 0.0f)
        {
            for (int k = 0; k < 8; ++k)
                y[k] = readCubicPtr (netPtr[k], nPos, nMask, netTap[k]);
        }
        else
        {
#if SB_REVERB_NEON
            const float32x4_t vSmooth = vdupq_n_f32 (0.002f), vDepth = vdupq_n_f32 (cfg.depth);
            const float32x4_t vOne = vdupq_n_f32 (1.0f), vTwo = vdupq_n_f32 (2.0f), vMaxD = vdupq_n_f32 (maxD);
            bool allSame = true;
            for (int g = 0; g < 2; ++g)
            {
                const int b = g * 4;
                float32x4_t nl = vld1q_f32 (netLen + b);
                if (!netSettled)
                {
                    const float32x4_t nt = vld1q_f32 (netTarget + b);
                    nl = vaddq_f32 (nl, vmulq_f32 (vsubq_f32 (nt, nl), vSmooth));
                    vst1q_f32 (netLen + b, nl);
                    if (netLen[b] != netTarget[b] || netLen[b + 1] != netTarget[b + 1] || netLen[b + 2] != netTarget[b + 2] || netLen[b + 3] != netTarget[b + 3])
                        allSame = false;
                }
                const float32x4_t d = vaddq_f32 (nl, vmulq_f32 (vDepth, vld1q_f32 (s8 + b)));
                const float32x4_t dd = vmaxq_f32 (vminq_f32 (vsubq_f32 (d, vOne), vMaxD), vTwo);
                const int32x4_t vi = vcvtq_s32_f32 (dd);
                const float32x4_t vt = vsubq_f32 (dd, vcvtq_f32_s32 (vi));
                alignas (16) int32_t off[4];
                vst1q_s32 (off, vi);
                vst1q_f32 (y + b, readCubic4 (netPtr + b, nPos, nMask, off, vt));
            }
            if (!netSettled && allSame)
                netSettled = true;
#else
            bool allSame = true;
            for (int k = 0; k < 8; ++k)
            {
                if (!netSettled)
                {
                    netLen[k] += (netTarget[k] - netLen[k]) * 0.002f;
                    if (netLen[k] != netTarget[k])
                        allSame = false;
                }
                const float d = netLen[k] + cfg.depth * s8[k];
                const float dd = std::clamp (d - 1.0f, 2.0f, maxD);
                const int i = static_cast<int> (dd);
                const float t = dd - static_cast<float> (i);
                const float* pl = netPtr[k];
                const int idx = nPos - i;
                const float y0 = pl[(idx + 1) & nMask], y1 = pl[idx & nMask], y2 = pl[(idx - 1) & nMask], y3 = pl[(idx - 2) & nMask];
                const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                y[k] = ((c3 * t + c2) * t + c1) * t + y1;
            }
            if (!netSettled && allSame)
                netSettled = true;
#endif
        }
        const bool hallClassic = (p.type == 2 && p.classicWetGain >= 0.0f);
        const float l = (y[0] + y[1] - y[2] - y[3]) + (y[4] + y[5] - y[6] - y[7]);
        const float r = hallClassic
            ? (y[0] - y[1] - y[2] + y[3]) + (y[4] - y[5] - y[6] + y[7])
            : (y[0] - y[1] + y[2] - y[3]) + (-y[4] + y[5] - y[6] + y[7]);
        // 3-stage Fast Walsh-Hadamard Transform (24 adds/subs instead of 64-iteration bit-parity loop)
        const float a0 = y[0] + y[1], a1 = y[0] - y[1], a2 = y[2] + y[3], a3 = y[2] - y[3];
        const float a4 = y[4] + y[5], a5 = y[4] - y[5], a6 = y[6] + y[7], a7 = y[6] - y[7];
        const float b0 = a0 + a2, b1 = a1 + a3, b2 = a0 - a2, b3 = a1 - a3;
        const float b4 = a4 + a6, b5 = a5 + a7, b6 = a4 - a6, b7 = a5 - a7;
        constexpr float kHScale = 0.35355339f;
        const float cxL = hallClassic ? 0.25f * (0.9238795f * xL + 0.3826834f * xR) : (kHScale * xL);
        const float cxR = hallClassic ? 0.25f * (0.9238795f * xR - 0.3826834f * xL) : (kHScale * xR);
        alignas (16) const float h[8] = {
            (b0 + b4) * kHScale + (hallClassic ? (cxL + cxR) : cxL),
            (b1 + b5) * kHScale - (hallClassic ? (cxL + cxR) : cxR),
            (b2 + b6) * kHScale + (hallClassic ? (cxL - cxR) : cxL),
            (b3 + b7) * kHScale + (hallClassic ? (-cxL + cxR) : -cxR),
            (b0 - b4) * kHScale + (hallClassic ? (cxL - cxR) : -cxL),
            (b1 - b5) * kHScale + (hallClassic ? (-cxL + cxR) : cxR),
            (b2 - b6) * kHScale + (hallClassic ? (cxL + cxR) : -cxL),
            (b3 - b7) * kHScale - (hallClassic ? (cxL + cxR) : -cxR)
        };
#if SB_REVERB_NEON
        const float32x4_t vApC = vdupq_n_f32 (cfg.apLine);
        const float32x4_t vaH = vdupq_n_f32 (cfg.aH), vaHs = vdupq_n_f32 (cfg.aHs), vaL = vdupq_n_f32 (cfg.aL), vaLs = vdupq_n_f32 (cfg.aLs);
        for (int g = 0; g < 2; ++g)
        {
            const int base = g * 4;
            alignas (16) float zArr[4];
            for (int j = 0; j < 4; ++j)
                zArr[j] = readCubicPtr (netApPtr[base + j], aPos, aMask, netApTap[base + j]);
            const float32x4_t z = vld1q_f32 (zArr);
            const float32x4_t w = vsubq_f32 (vld1q_f32 (h + base), vmulq_f32 (vApC, z));
            const float32x4_t wFlush = flushDenormal4 (w);
            alignas (16) float wOut[4];
            vst1q_f32 (wOut, wFlush);
            for (int j = 0; j < 4; ++j)
                netApPtr[base + j][nextAPos] = wOut[j];
            const float32x4_t v = vaddq_f32 (z, vmulq_f32 (vApC, w));
            float32x4_t hs = vld1q_f32 (netHs + base);
            float32x4_t ls = vld1q_f32 (netLs + base);
            const float32x4_t d = dampStage4 (v, hs, ls, vaH, vaHs, vaL, vaLs);
            vst1q_f32 (netHs + base, hs);
            vst1q_f32 (netLs + base, ls);
            const float32x4_t pushed = flushDenormal4 (vmulq_f32 (d, vld1q_f32 (netGain + base)));
            alignas (16) float pOut[4];
            vst1q_f32 (pOut, pushed);
            for (int j = 0; j < 4; ++j)
                netPtr[base + j][nextNPos] = pOut[j];
        }
#else
        for (int k = 0; k < 8; ++k)
        {
            const float z = readCubicPtr (netApPtr[k], aPos, aMask, netApTap[k]);
            const float w = h[k] - cfg.apLine * z;
            netApPtr[k][nextAPos] = flushDenormal (w);
            float v = z + cfg.apLine * w;
            v = dampStageScalar (v, netHs[k], netLs[k], cfg.aH, cfg.aHs, cfg.aL, cfg.aLs);
            netPtr[k][nextNPos] = flushDenormal (v * netGain[k]);
        }
#endif
        netApPos = nextAPos;
        netPos = nextNPos;
        outL = 0.5f * l * cfg.outScale;
        outR = 0.5f * r * cfg.outScale;
    }

    template<bool ImportedVintage = false>
    void plateSample (float mono, float s0, float& outL, float& outR, float c0 = 0.0f) noexcept
    {
        float x = ImportedVintage ? mono : 0.5f * mono;
        for (int i = 0; i < 4; ++i)
        {
            const float coefficient = i < 2 ? cfg.plInC0 : cfg.plInC1;
            if constexpr (ImportedVintage) x = plIn[i].processInteger (x, cfg.plInTap[i].i, coefficient);
            else x = plIn[i].processTap (x, cfg.plInTap[i], coefficient);
        }
        const float modS = cfg.depth * s0;
        float outBranch[2];
        for (int b = 0; b < 2; ++b)
        {
            const float in = x + plFeed[1 - b];
            float v;
            if constexpr (ImportedVintage)
            {
                auto& line = plModAp[b].line;
                const float modulation = b == 0 ? modS : cfg.depth * c0;
                const float delay = cfg.plModBase[b] + modulation - 1.0f;
                const int index = static_cast<int> (delay);
                const FractionalApTap tap { index, vintageTapCoefficient (delay - static_cast<float> (index)) };
                const float z = tap.read (line.readInt (index), line.readInt (index + 1), vintageTapState[b]);
                const float w = in - cfg.plApMod * z;
                line.push (flushDenormal (w));
                v = z + cfg.plApMod * w;
            }
            else if (cfg.depth == 0.0f)
                v = plModAp[b].processTap (in, cfg.plModTap[b], cfg.plApMod);
            else
                v = plModAp[b].process (in, cfg.plModBase[b] + (b == 0 ? modS : -modS), cfg.plApMod);
            plDel1[b].push (flushDenormal (v));
            if constexpr (ImportedVintage)
            {
                v = plDel1[b].readInt (cfg.plD1Tap[b].i);
                vintageLp[b] = flushDenormal (vintageLp[b] + cfg.vintageAlpha * (v - vintageLp[b]));
                v = vintageLp[b] * cfg.plGain;
            }
            else
                v = plDamp[b].process (plDel1[b].readCubicAt (cfg.plD1Tap[b]), cfg.aH, cfg.aHs, cfg.aL, cfg.aLs) * cfg.plGain;
            if constexpr (ImportedVintage) v = plAp2[b].processInteger (v, cfg.plAp2Tap[b].i, cfg.plApFix);
            else v = plAp2[b].processTap (v, cfg.plAp2Tap[b], cfg.plApFix);
            plDel2[b].push (flushDenormal (v));
            if constexpr (ImportedVintage) outBranch[b] = plDel2[b].readInt (cfg.plD2Tap[b].i);
            else outBranch[b] = plDel2[b].readCubicAt (cfg.plD2Tap[b]);
        }
        if constexpr (ImportedVintage)
        {
            for (int b = 0; b < 2; ++b) plFeed[b] = outBranch[b] * cfg.plGain;
            auto output = [&] (int b, const DelayLine::CubicTap (&t)[7])
            {
                return plDel1[b].readInt (t[0].i) + plDel1[b].readInt (t[1].i)
                     - plAp2[b].line.readInt (t[2].i) + plDel2[b].readInt (t[3].i)
                     - plDel1[1 - b].readInt (t[4].i) - plAp2[1 - b].line.readInt (t[5].i)
                     - plDel2[1 - b].readInt (t[6].i);
            };
            outL = 0.6f * output (1, cfg.plOutTapL);
            outR = 0.6f * output (0, cfg.plOutTapR);
            return;
        }
        plFeed[0] = outBranch[0];
        plFeed[1] = outBranch[1];
        const float l = plDel1[0].readCubicAt (cfg.plOutTapL[0]) + plDel1[0].readCubicAt (cfg.plOutTapL[1])
                      - plModAp[0].line.readCubicAt (cfg.plOutTapL[2]) + plDel2[0].readCubicAt (cfg.plOutTapL[3])
                      - plDel1[1].readCubicAt (cfg.plOutTapL[4]) - plAp2[1].line.readCubicAt (cfg.plOutTapL[5])
                      - plDel2[1].readCubicAt (cfg.plOutTapL[6]);
        const float r = plDel1[1].readCubicAt (cfg.plOutTapR[0]) + plDel1[1].readCubicAt (cfg.plOutTapR[1])
                      - plAp2[1].line.readCubicAt (cfg.plOutTapR[2]) + plDel2[1].readCubicAt (cfg.plOutTapR[3])
                      - plDel1[0].readCubicAt (cfg.plOutTapR[4]) - plAp2[0].line.readCubicAt (cfg.plOutTapR[5])
                      - plDel2[0].readCubicAt (cfg.plOutTapR[6]);
        outL = l * 0.75f * kOutPlate;
        outR = r * 0.75f * kOutPlate;
    }

    void vintageSample (float mono, float c0, float s0, float& outL, float& outR) noexcept
    {
        float s8[8] = {};
        if (cfg.depth != 0.0f)
            octSinesFrom (c0, s0, s8);
        const int cPos = vCombPos, cMask = vCombMask;
        const int nextCPos = (cPos + 1) & cMask;
        float out[2];
        for (int c = 0; c < 2; ++c)
        {
            const float x = vInAp[c].processTap (mono, cfg.vInTap, cfg.vInC);
            float sum = 0.0f;
#if SB_REVERB_NEON
            const float32x4_t vX = vdupq_n_f32 (x);
            const float32x4_t vaH = vdupq_n_f32 (cfg.aH), vaHs = vdupq_n_f32 (cfg.aHs), vaL = vdupq_n_f32 (cfg.aL), vaLs = vdupq_n_f32 (cfg.aLs);
            const float32x4_t vSignedDepth = vdupq_n_f32 (c == 0 ? cfg.depth : -cfg.depth);
            const float32x4_t vOne = vdupq_n_f32 (1.0f), vTwo = vdupq_n_f32 (2.0f);
            float32x4_t vSum = vdupq_n_f32 (0.0f);
            for (int g = 0; g < 2; ++g)
            {
                const int b = g * 4;
                float32x4_t rd;
                if (cfg.depth == 0.0f)
                {
                    alignas (16) float rArr[4];
                    for (int j = 0; j < 4; ++j)
                        rArr[j] = readCubicPtr (vCombPtr[c][b + j], cPos, cMask, cfg.vCombTap[c][b + j]);
                    rd = vld1q_f32 (rArr);
                }
                else
                {
                    const float32x4_t len = vld1q_f32 (cfg.vLen[c] + b);
                    const float32x4_t mod = vmulq_f32 (vSignedDepth, vld1q_f32 (s8 + b));
                    const float32x4_t dd = vmaxq_f32 (vsubq_f32 (vaddq_f32 (len, mod), vOne), vTwo);
                    const int32x4_t vi = vcvtq_s32_f32 (dd);
                    const float32x4_t vt = vsubq_f32 (dd, vcvtq_f32_s32 (vi));
                    alignas (16) int32_t off[4];
                    vst1q_s32 (off, vi);
                    rd = readCubic4 (vCombPtr[c] + b, cPos, cMask, off, vt);
                }
                vSum = vaddq_f32 (vSum, rd);
                float32x4_t hs = vld1q_f32 (vHs[c] + b);
                float32x4_t ls = vld1q_f32 (vLs[c] + b);
                const float32x4_t damped = dampStage4 (rd, hs, ls, vaH, vaHs, vaL, vaLs);
                vst1q_f32 (vHs[c] + b, hs);
                vst1q_f32 (vLs[c] + b, ls);
                const float32x4_t pushed = flushDenormal4 (vaddq_f32 (vX, vmulq_f32 (damped, vld1q_f32 (cfg.vGain[c] + b))));
                alignas (16) float pOut[4];
                vst1q_f32 (pOut, pushed);
                for (int j = 0; j < 4; ++j)
                    vCombPtr[c][b + j][nextCPos] = pOut[j];
            }
            sum = hsum4 (vSum);
#else
            const float cSign = c == 0 ? 1.0f : -1.0f;
            for (int k = 0; k < 8; ++k)
            {
                float rd;
                if (cfg.depth == 0.0f)
                    rd = readCubicPtr (vCombPtr[c][k], cPos, cMask, cfg.vCombTap[c][k]);
                else
                {
                    const float mod = cfg.depth * (cSign * s8[k]);
                    const float dd = std::max (cfg.vLen[c][k] + mod - 1.0f, 2.0f);
                    const int i = static_cast<int> (dd);
                    const float t = dd - static_cast<float> (i);
                    const float* pl = vCombPtr[c][k];
                    const int idx = cPos - i;
                    const float y0 = pl[(idx + 1) & cMask], y1 = pl[idx & cMask], y2 = pl[(idx - 1) & cMask], y3 = pl[(idx - 2) & cMask];
                    const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                    rd = ((c3 * t + c2) * t + c1) * t + y1;
                }
                const float damped = dampStageScalar (rd, vHs[c][k], vLs[c][k], cfg.aH, cfg.aHs, cfg.aL, cfg.aLs);
                vCombPtr[c][k][nextCPos] = flushDenormal (x + damped * cfg.vGain[c][k]);
                sum += rd;
            }
#endif
            for (int k = 0; k < 4; ++k)
                sum = vAp[c][k].processTap (sum, cfg.vApTap[k], cfg.vApC);
            vLp[c] += cfg.vLpCoef * (sum - vLp[c]);
            vLp[c] = flushDenormal (vLp[c]);
            out[c] = vLp[c] * 0.14f * kOutVintage;
        }
        vCombPos = nextCPos;
        outL = out[0];
        outR = out[1];
    }

public:
    // output scale calibration of the cores (tuned against the level vectors)
    static inline float kCoreIn = 0.922f; // the mono input of the cores of 9.4 (calibrated on a measured live level)
    static inline float kOutFdn = 1.17f, kOutHall = 1.546f, kOutNitrous = 1.5f, kOutBasin = 1.1f, kOutPlate = 1.02f, kOutVintage = 1.08f;

private:
    Params p;
    CoreCfg cfg;
    struct { float cHi = 0.1f, cLo = 0.001f; } coefs;
    ClassicVintageRate vintageRate;
    bool vintageActive = false;
    double vintageSin = 0.0, vintageCos = 1.0;
    int vintageWakeFrames = 0, vintageWake = 0;
    std::array<float, 2> vintageTapState {};
    float vintagePrevL = 0.0f, vintagePrevR = 0.0f, vintageLp[2] = {};
    double sampleRate = 48000.0;
    int scale = 2;
    std::vector<float> arena;          // the storage of every delay line (see prepare ())
    size_t coreOffset = 0;             // the start of the lines of the cores: the two pre-delay lines come first
    size_t groupFloats[4] = {};        // the floats the lines of each core group use from coreOffset on
    int activeGroup = -1;              // the core group that holds the arena (-1: none yet)
    DelayLine pre[2];
    float* fdnPtr[kLines] = {};
    float* fdnApPtr[kLines] = {};
    int fdnMask = 15, fdnApMask = 15, fdnPos = 0, fdnApPos = 0;
    alignas (16) float hsLp[kLines] = {}, lsLp[kLines] = {}, fdnLen[kLines] = {}, fdnGain[kLines] = {};
    alignas (16) float fdnLagC0[kLines] = {}, fdnLagC1[kLines] = {}, fdnLagC2[kLines] = {}, fdnLagC3[kLines] = {};
    int fdnLagI[kLines] = {};
    float inLp[4] = {}, hallLoZ1[2] = {}, hallLoZ2[2] = {}, hallHiZ1[2] = {}, hallHiZ2[2] = {};
    float hallEarlyBuf[2][256] = {};
    int hallEarlyPos = 0;
    float hallCrossLp[2] = {}, hallOneSample[2] = {}, hallApY[2][3] = {};
    double hallLfoC = 1.0, hallLfoS = 0.0; // the sweep of the imported Hall (cos, sin of its phase)
    float hallGlide = 1.0f;                // the glide of the imported Hall's delays from the default size to the target: 1 at the start, 0 when settled; it runs while the stage is active
    bool hallGlideOff = false;             // set by settleHallGlide (): the delays start at the target (measurements of the settled response)
    float hallCorrX[2][2] = {}, hallCorrY[2][2] = {};   // the loop shelves: previous input and output per channel and shelf
    float fdnAHs = 1.0f, fdnALs = 0.0f, fdnCHs = 0.1f, fdnCLs = 0.01f, fdnDepth = 0.0f;
    // the settings the per call coefficients were made for (process ())
    static bool sameBits (float a, float b) noexcept { return std::memcmp (&a, &b, 4) == 0; }
    float fdnKey[7] = {}, shelfKey[2] = {}, shelfCoef[2] = {}, cutKey[2] = {}, coreKey[15] = {}, coreDiffB = 0.0f, coreWidth = -1.0f, trigStepKey = -1.0f;
    double fdnRate = 0.0, shelfRate = 0.0, cutRate = 0.0, coreRate = 0.0, trigDc = 1.0, trigDs = 0.0;
    bool fdnValid = false, shelfValid = false, cutValid = false, coreValid = false, trigStepValid = false;
    float phase = 0.0f, pdCur = -1.0f;
    // network cores
    DelayLine erLine;
    AllPassLine inAp[4];
    float* netPtr[8] = {};
    float* netApPtr[8] = {};
    int netMask = 15, netApMask = 15, netPos = 0, netApPos = 0;
    bool netSettled = false;
    alignas (16) float netHs[8] = {}, netLs[8] = {}, netLen[8] = {}, netTarget[8] = {}, netGain[8] = {};
    float apDelay[8] = {}, inDelay[4] = {};
    DelayLine::CubicTap netTap[8], netApTap[8], inApTap[4];
    // plate
    AllPassLine plIn[4], plModAp[2], plAp2[2];
    DelayLine plDel1[2], plDel2[2];
    DampStage plDamp[2];
    float plFeed[2] = {};
    // vintage
    AllPassLine vInAp[2], vAp[2][4];
    float* vCombPtr[2][8] = {};
    int vCombMask = 15, vCombPos = 0;
    alignas (16) float vHs[2][8] = {}, vLs[2][8] = {};
    float vLp[2] = {};
    ControlRamp mixDryRamp, mixWetRamp;
};
} // namespace synth
} // namespace synthyboy

// SynthyBoy - engine: the nine effects of the standard chain (chorus, compressor, delay, distortion, EQ, filter, flanger, phaser, reverb).
// Written from public DSP knowledge and tuned against the oracle (tools/oracle); original code.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "../dsp/fastmath.h"
#include "../dsp/simd.h"
#include "../dsp/neon_cmp.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <cstdint>
#include <cstring>

#include "../osc/warp.h"
#include "synthyboy/aa_switch.h"
#include "../voice/filter_unit.h"
#include "fx_classic_curve.h"
#include "fx_compressor.h"
#include "fx_dsp.h"
#include "fx_adaa.h"
#include "fx_oversampler.h"
#include "fx_eq.h"
#include "fx_makeup.h"
#include "fx_phaser_spread.h"
#include "fx_reverb.h"

namespace synthyboy
{
namespace synth
{
/** The soft limit inside the feedback loops: hardtanh with a knee at 1/8 of the range. */
inline float loopLimit (float v) noexcept
{
    return 8.0f * std::clamp (v * 0.125f, -1.0f, 1.0f);
}

/** The loop filter of the delay type effects: a band pass in the feedback path, a low pass at the upper corner minus a low pass at the lower one, with the
    compensation gain f_lo / f_hi + 1. */
struct LoopBand
{
    OnePole hi, lo;
    Biquad importedBand;
    float aHi = 1.0f, aLo = 1.0f, gain = 1.0f;
    bool imported = false;
    void reset() noexcept { hi.reset(); lo.reset(); importedBand.reset(); }
    /** The imported echo uses a constant-peak band pass. Its normalized frequency stays fixed when
        the host rate changes. Bandwidth is expressed in octaves between the half-power frequencies. */
    void setImported (float freqHz, float bwOctaves) noexcept
    {
        const double angle = (6.283185307179586 / 44100.0) * std::clamp (freqHz, 40.0f, 18000.0f);
        const double width = std::clamp (bwOctaves, 0.75f, 8.25f) * (26.0 / 15.0);
        const double alpha = std::sin (angle) * std::sinh (0.5 * std::log (2.0) * width);
        importedBand.set (alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * std::cos (angle), 1.0 - alpha);
        imported = true;
    }
    void set (float cutoffHz, float spread, double sr) noexcept
    {
        imported = false;
        const float radius = spread * 96.0f;
        const float nyq = static_cast<float> (sr) * 0.4535f;
        const float fHi = std::clamp (cutoffHz * std::exp2 ((radius) / 12.0f), 1.0f, nyq), fLo = std::clamp (cutoffHz * std::exp2 (-radius / 12.0f), 1.0f, nyq);
        aHi = OnePole::coefficient (fHi, sr);
        aLo = OnePole::coefficient (fLo, sr);
        gain = fLo / fHi + 1.0f;
    }
    void copyCoefficients (const LoopBand& o) noexcept { imported = o.imported; aHi = o.aHi; aLo = o.aLo; gain = o.gain; importedBand.copyCoefficients (o.importedBand); }
    float process (float x) noexcept
    {
        if (imported)
            return importedBand.process (x);
        const float l = hi.process (x * gain, aHi);
        return l - lo.process (l, aLo);
    }
};

/** Gain of the first echo of an imported delay (flat band): settled notes (after the 0.1 s load transient) match 0.00 dB. */
inline constexpr float kImportedEchoGain = 1.0f;

/** Every effect: prepare once, setParams once per control period, process in place. `mix` is 0 .. 1; the level (dB) is applied by the chain. */
class Delay
{
public:
    struct Params
    {
        float mix = 0.3f, feedback = 0.4f, timeL = 0.3f, timeR = 0.3f, cutoff = 260.0f, spread = 1.0f, offsetL = 1.0f, offsetR = 1.0f;
        int style = 1;
        bool hq = false, classicMix = false, classicFreeTime = false;
    };
    void prepare (double sr)
    {
        sampleRate = sr;
        for (auto& d : line)
            d.prepare (static_cast<int> (sr * 4.2));
        for (auto& k : tapCache)
            k.valid = false;
        glideValid = bandValid = false;
        reset();
    }
    void reset() noexcept
    {
        for (auto& d : line) d.reset();
        for (auto& b : band) b.reset();
        primed = false;
        previousRead = {};
        mixDryRamp.reset();
        mixWetRamp.reset();
        fbRamp.reset();
    }
    void set (const Params& np) noexcept
    {
        p = np;
        const MixGains mg (p.mix, p.classicMix ? 1.0f : -1.0f);
        mixDryRamp.set (mg.dry);
        mixWetRamp.set (mg.wet);
        fbRamp.set (std::clamp (p.feedback, -1.0f, 1.0f));
    }
    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        const bool rampMix = mixDryRamp.active (period) || mixWetRamp.active (period);
        const bool rampFb = fbRamp.active (period);
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        const MixGains mg (p.mix, p.classicMix ? 1.0f : -1.0f);
        const float sr = static_cast<float> (sampleRate);
        // the target periods (seconds) of the two sides; Mid ping pong adds the right time to the left side
        float tL = p.timeL * p.offsetL, tR = (p.style == 0 ? p.timeL : p.timeR) * p.offsetR;
        const bool importedStereo = p.classicMix && p.style == 1;
        if (p.classicFreeTime)
        {
            const float freeOffset = 0.001f + (importedStereo ? 0.0f : 2.0f / sr);
            tL -= freeOffset;
            tR -= freeOffset;
        }
        if (p.style == 3 && !p.classicMix)
            tL = tL + tR;
        const float minSec = (p.classicFreeTime && (! importedStereo || p.hq) ? 8.0f : 3.0f) / sr;
        const float fTarget[2] = { 1.0f / std::clamp (tL, minSec, 4.0f), 1.0f / std::clamp (tR, minSec, 4.0f) };
        if (!primed)
        {
            fLast[0] = fTarget[0];
            fLast[1] = fTarget[1];
            primed = true;
        }
        // what depends on the sample rate and the filter settings only is made again when they changed (the exact bits): the glide (a power) and the coefficients of the two loop filters (4 exp2
        // and 4 exp; both sides have the same coefficients: designed once)
        if (!glideValid || !sameBits (sr, glideSr))
        {
            glide = 1.0f - std::pow (0.5f, 1.0f / (0.02f * sr)); // half life of 20 ms: a change of the time bends the echoes like a tape
            glideSr = sr;
            glideValid = true;
        }
        if (!bandValid || !sameBits (p.cutoff, bandCutoff) || !sameBits (p.spread, bandSpread) || !sameBits (sr, bandSr) || p.classicMix != bandClassic)
        {
            if (p.classicMix) // the imported spread is the source BW knob in octaves over 8.25
                band[0].setImported (p.cutoff, p.spread * 8.25f);
            else
                band[0].set (p.cutoff, p.spread, sampleRate);
            bandClassic = p.classicMix;
            band[1].copyCoefficients (band[0]);
            bandCutoff = p.cutoff;
            bandSpread = p.spread;
            bandSr = sr;
            bandValid = true;
        }
        const float echoGain = p.classicMix ? kImportedEchoGain : 1.0f;
        const float fb = std::clamp (p.feedback, -1.0f, 1.0f);
        // Classic Normal mode scales the longer lane's feedback to match the shorter lane's decay rate per second; classic Ping-Pong does the same for its loop when the left time is the longer one (source: the echo
        // step of a click at Feedback 20 / 60 is -14.81 / -4.92 dB per loop with the left time 1.0039 and the right 0.96875, and -14.30 / -4.76 dB with the times swapped or equal, which is the Normal law F^(tL / tR)).
        const float fbExpL = (p.classicMix && (p.style == 1 || p.style == 2) && tL > tR && tR > 0.0f) ? (tL / tR) : 1.0f;
        const float fbExpR = (p.classicMix && p.style == 1 && tR > tL && tL > 0.0f) ? (tR / tL) : 1.0f;
        const auto scaleFb = [] (float f, float exp) noexcept {
            if (exp == 1.0f) return f;
            const float a = std::abs (f);
            return a > 0.0f ? std::copysign (std::pow (a, exp), f) : 0.0f;
        };
        const float fbLStatic = scaleFb (fb, fbExpL), fbRStatic = scaleFb (fb, fbExpR);
        // Reads precede the write. Normal mode's first tap leads nominal time by two samples
        // in HQ and by one otherwise. Feedback returns one sample after the audible tap.
        const int readOffset = importedStereo ? (p.hq ? 3 : 2) : 0;
        const float minimumRead = importedStereo ? (p.hq ? 5.0f : 1.0f) : 3.0f;
        const float glideNow = glide; // (a member: copied, the stores to l and r may alias it as far as the compiler knows)
        for (int i = 0; i < n; ++i)
        {
            float rd[2];
            for (int c = 0; c < 2; ++c)
            {
                fLast[c] += (fTarget[c] - fLast[c]) * glideNow;
                // the read position, its split and the Lagrange weights are functions of fLast alone: once the glide has settled (the float no longer changes) they are the same as the
                // sample before, so they are kept (the quotient sr / fLast, the clamp, the truncation and the weights are not redone)
                TapCache& k = tapCache[c];
                uint32_t bits;
                std::memcpy (&bits, &fLast[c], sizeof bits);
                if (!k.valid || bits != k.fBits || k.offset != readOffset)
                {
                    k.fBits = bits;
                    k.offset = readOffset;
                    k.valid = true;
                    k.period = std::clamp (sr / fLast[c] - static_cast<float> (readOffset), minimumRead, 4.0f * sr);
                    k.cubic = DelayLine::cubicTap (k.period);
                    k.lagValid = false;
                }
                if (p.hq)
                {
                    if (!k.lagValid || k.lagDivision != divisionWeights)
                    {
                        k.lag = DelayLine::lagrange8Tap (k.period, divisionWeights);
                        k.lagDivision = divisionWeights;
                        k.lagValid = true;
                    }
                    rd[c] = line[c].readLagrange8At (k.lag);
                }
                else
                    rd[c] = line[c].readCubicAt (k.cubic);
            }
            const float xl = l[i], xr = r[i];
            const float gl = xl * echoGain, gr = xr * echoGain; // what feeds the delay lines (the dry path keeps xl, xr)
            const float fbNow = rampFb ? fbRamp.at (t0, i, invP) : fb;
            const float dryG = rampMix ? mixDryRamp.at (t0, i, invP) : mg.dry;
            const float wetG = rampMix ? mixWetRamp.at (t0, i, invP) : mg.wet;
            float wl = 0.0f, wr = 0.0f, outL = 0.0f, outR = 0.0f;
            const auto prior = previousRead;
            previousRead = { rd[0], rd[1] };
            switch (p.style)
            {
                case 4: // tap -> delay: the left side is a tap of the mono input, the right side is a delay fed by the tap and by itself
                {
                    const float mono = 0.70710678f * (gl + gr);
                    wl = mono;
                    wr = loopLimit (rd[0] + fbNow * rd[1]);
                    outL = outR = rd[0] + rd[1];
                    line[0].push (band[0].process (wl));
                    line[1].push (band[1].process (wr));
                    l[i] = xl * dryG + outL * wetG;
                    r[i] = xr * dryG + outR * wetG;
                    continue;
                }
                case 2: // ping pong: classic mode mono-sums input (0.5*(L+R)) -> L -> R with feedback on R->L only
                    if (p.classicMix)
                    {
                        wl = loopLimit (0.5f * (gl + gr) + (rampFb ? scaleFb (fbNow, fbExpL) : fbLStatic) * rd[1]);
                        line[0].push (band[0].process (wl));
                        line[1].push (loopLimit (rd[0]));
                    }
                    else
                    {
                        wl = loopLimit (gl + fbNow * rd[0]);
                        wr = loopLimit (gr + rd[1]);
                        line[0].push (band[0].process (wr));
                        line[1].push (band[1].process (wl));
                    }
                    break;
                case 3: // mid ping pong; classic Tap->Delay series chains mono sum through tL into feedback loop tR and outputs tR only
                    if (p.classicMix)
                    {
                        wl = loopLimit (gl + gr);
                        wr = loopLimit (rd[0] + fbNow * rd[1]);
                        outL = outR = rd[1];
                        line[0].push (wl);
                        line[1].push (band[1].process (wr));
                        l[i] = xl * dryG + outL * wetG;
                        r[i] = xr * dryG + outR * wetG;
                        continue;
                    }
                    wl = loopLimit (0.70710678f * (gl + gr) + fbNow * rd[0]);
                    wr = loopLimit (rd[1]);
                    line[0].push (band[0].process (wr));
                    line[1].push (band[1].process (wl));
                    break;
                default: // mono, stereo
                {
                    const float fbL = rampFb ? scaleFb (fbNow, fbExpL) : fbLStatic;
                    const float fbR = rampFb ? scaleFb (fbNow, fbExpR) : fbRStatic;
                    wl = loopLimit (gl + fbL * (importedStereo ? prior[0] : rd[0]));
                    wr = loopLimit (gr + fbR * (importedStereo ? prior[1] : rd[1]));
                    line[0].push (band[0].process (wl));
                    line[1].push (band[1].process (wr));
                    break;
                }
            }
            l[i] = xl * dryG + rd[0] * wetG;
            r[i] = xr * dryG + rd[1] * wetG;
        }
    }

private:
    /** The read position of one side for the fLast it was made for (bits), so a settled glide costs nothing per sample. */
    struct TapCache
    {
        uint32_t fBits = 0;
        int offset = 0;
        bool valid = false, lagValid = false, lagDivision = false;
        float period = 0.0f;
        DelayLine::CubicTap cubic;
        DelayLine::Lagrange8Tap lag;
    };
    Params p;
    double sampleRate = 48000.0;
    std::array<DelayLine, 2> line;
    LoopBand band[2];
    std::array<float, 2> previousRead {};
    float fLast[2] = {};
    bool primed = false;
    TapCache tapCache[2];
    float glide = 0.0f, glideSr = 0.0f, bandCutoff = 0.0f, bandSpread = 0.0f, bandSr = 0.0f;
    bool glideValid = false, bandValid = false, bandClassic = false;
    ControlRamp mixDryRamp, mixWetRamp, fbRamp;
    static bool sameBits (float a, float b) noexcept { return std::memcmp (&a, &b, 4) == 0; }

public:
    /** Tests only: the 8 point Lagrange weights in the division form of the first version (bit identical to it), not the products (rounding level, CPU review item 3). */
    bool divisionWeights = false;
};

class Chorus
{
public:
    bool fast = false; // tier low: tanh, sin, exp, exp2 and pow by the cheaper forms of dsp/fastmath.h
    bool scalarLoops = false; // measurements (setSavingsOff, kSavingVectorFilters): the LFO refresh of the taps one by one also where the four lane form exists
    int rackAwakeSamples = 0; // the imported rack clock (FxModule::rackAwakeSamples): the sweep also runs for this many samples of the block, set by the module before every block
    struct Params { float mix = 0.5f, rate = 0.4f, depth = 0.5f, feedback = 0.4f, delay1 = 0.002f, delay2 = 0.008f, cutoff = 260.0f, spread = 1.0f; int voices = 4; bool classic = false; };
    static constexpr int kMaxPairs = 4;
    /** Imported sweep extent per unit of depth (seconds): the two taps sweep over 0.07708 s at depth 1, the slope per tap is 2 * extent * Rate Hz = 4.8177 ms/s per knob unit and Hz. */
    static constexpr float kClassicSweepPerDepth = 0.07708f;
    /** The imported sweep advances only while the unit is awake (the source LFO pauses on silence): the input or one of the taps is above `kRackRestLevel` (within `kRackHoldSec` after the
     *  last sample above it), or the rack is awake behind this unit (rackAwakeSamples). The level is `kRackRestLevel` from the depth `kClassicIdleDepthHigh` up and `kClassicIdleLevelLow` up to `kClassicIdleDepthLow`, linear between,
     *  fitted without a mechanism: at the depth fraction 0.1875 (knob 6, Feedback 3 .. 60 percent, click pairs) the tap delays follow the source up to 4.8e-7 and the error grows from 5.5e-7 on; at 0.479 (the
     *  h-pad Chorus, click pairs over gaps of 0.2 .. 8 s) from 7.0e-7 to 5e-6; at 0.8125 (the ladder Chorus, identical input stages of the takes with a lead-in note and 3 s of silence) from 6.5e-7 to 8e-7. */
    static constexpr float kClassicIdleLevelLow = 4.77e-7f;
    static constexpr float kClassicIdleDepthLow = 0.1875f, kClassicIdleDepthHigh = 0.4787f;
    /** The hold after the end of the first burst of signal after a fresh state is this much shorter: the sweep position of every later click then matches the source, a continuous series is unchanged. */
    static constexpr float kClassicFirstBurstTrimSec = 0.029f;
    /** The sweep of the source starts this much behind the stored phase: at the first signal after a fresh state the phase is set back by `rate * this` (the tap delays of every later click
        match to 0.2 / 0.25 / 0.4 ms rms at depth knob 6 / 12 / 20 with a start phase set back by 0.0175 cycles at 0.8 Hz, and the lead is a time: at 0.05 / 0.2 / 0.8 / 2 Hz 0.17 / 0.19 / 0.24 / 0.46 ms). */
    static constexpr float kClassicStartLeadSec = 0.022f;
    /** Base delay added to both taps, in seconds: the tap centroids of the source sit 0.255 ms above the Delay knob value on both taps. */
    static constexpr float kClassicTapBaseSec = 0.000114f;
    void prepare (double sr)
    {
        sampleRate = sr;
        int size = 16; // the length of a delay line: a power of two (the same rule as DelayLine::prepare)
        while (size < static_cast<int> (sr * 0.085) + 4)
            size <<= 1;
        lineSize = size;
        lineMask = size - 1;
        store.assign (static_cast<size_t> (kMaxPairs * 4) * static_cast<size_t> (size), 0.0f);
        coefValid = false;
        classicCutoff = -1.0f;
        reset();
    }
    void reset() noexcept
    {
        std::fill (store.begin(), store.end(), 0.0f);
        linePos = 0;
        idleHold = 0;
        firstBurst = false;
        for (int k = 0; k < kMaxPairs * 4; ++k)
            hiY[k] = loY[k] = 0.0f;
        for (auto& f : classicFilter) f.reset();
        classicStarted = false;
        phase = 0.0f;
        mixDryRamp.reset();
        mixWetRamp.reset();
        fbRamp.reset();
        depthRamp.reset();
        d1Ramp.reset();
        d2Ramp.reset();
    }
    /** The native LFO runs on while the module is skipped on silence (FxChain, tier low): the same per sample steps as process (); the imported sweep pauses on silence. */
    void idle (int n) noexcept
    {
        const float sr = static_cast<float> (sampleRate);
        if (p.classic) return;
        const float inc = (p.classic ? classicRate : p.rate) / sr;
        for (int s = 0; s < n; ++s)
        {
            phase += inc;
            phase -= ffloor (phase);
        }
    }
    void set (const Params& np) noexcept
    {
        p = np;
        if (p.classic)
        {
            // The native controls cover 1..20 ms; imported delays span 0..20 ms. Depth clamps at knob 26.0 (p.depth = 0.8125).
            p.delay1 = std::max (0.0f, (p.delay1 - 0.001f) / 0.95f);
            p.delay2 = std::max (0.0f, (p.delay2 - 0.001f) / 0.95f);
            classicRate = p.rate;   // the sweep runs at the Rate knob in Hz; its slope per tap is 2 * extent * rate
            if (p.cutoff != classicCutoff)
            {
                classicCutoff = p.cutoff;
                // Two-pole fit to isolated wet responses (five cutoffs).
                const float f = p.cutoff / static_cast<float> (sampleRate);
                const float correction = 0.85f + 0.95f * f * f;
                classicFilter[0].design (Biquad::lowpass, p.cutoff * correction, 1.4f - 0.33f * f, 0.0f, sampleRate);
                classicFilter[1].copyCoefficients (classicFilter[0]);
            }
        }
        const MixGains mg (p.mix, p.classic ? 1.0f : -1.0f);
        mixDryRamp.set (mg.dry);
        mixWetRamp.set (mg.wet);
        fbRamp.set (std::clamp (p.feedback, -0.95f, 0.95f));
        depthRamp.set (p.depth);
        d1Ramp.set (p.delay1);
        d2Ramp.set (p.delay2);
    }
    void setPhase (float ph) noexcept { phase = ph - ffloor (ph); }
    /** `voices` pairs of two delay lines (A with delay 1, B with delay 2), each with a left and a right side. */
    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        if (p.classic)
        {
            processClassic (l, r, n, t0, period);
            return;
        }
        const bool rampMix = mixDryRamp.active (period) || mixWetRamp.active (period);
        const bool rampFb = fbRamp.active (period);
        const bool rampDepth = depthRamp.active (period);
        const bool rampDel = d1Ramp.active (period) || d2Ramp.active (period);
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        const MixGains mg (p.mix);
        const float sr = static_cast<float> (sampleRate);
        const int V = std::clamp (p.voices, 1, kMaxPairs);
        const float fb = std::clamp (p.feedback, -0.95f, 0.95f);
        const float avg = 0.5f * (p.delay1 + p.delay2);
        // the band filter of every tap has the same coefficients (they come from the same parameters): computed once
        if (!coefValid || !sameBits (p.cutoff, coefCutoff) || !sameBits (p.spread, coefSpread) || !sameBits (sr, coefSr))
        {
            coefBand.set (p.cutoff, p.spread, sampleRate); // (4 exp2 / exp: made again only when the settings or the rate changed, the exact bits)
            coefCutoff = p.cutoff;
            coefSpread = p.spread;
            coefSr = sr;
            coefValid = true;
        }
        [[maybe_unused]] const LoopBand coef = coefBand; // (a local copy: the coefficients stay in registers across the stores to the output)
        // what does not change from sample to sample is computed once: the spread of the voices over the unison (a division each) and the phase offset of every tap
        float tOf[kMaxPairs], phOff[kMaxPairs], baseOf[2];
        for (int i = 0; i < V; ++i)
        {
            tOf[i] = (i > 0 && V > 1) ? static_cast<float> (i) / static_cast<float> (V - 1) : 0.0f;
            phOff[i] = 0.25f * static_cast<float> (i) / static_cast<float> (V);
        }
        baseOf[0] = p.delay1;
        baseOf[1] = p.delay2;
        float periodBuf[kMaxPairs * 4] = {}; // the delay of every tap in samples; tier low holds it for four samples (the LFO moves it by a few thousandths of a sample in that time)
        // the phase step: the same quotient every sample (p is a member: written through l and r as far as the compiler knows, so it divided every sample)
        const float inc = p.rate / sr;
        const float depth = p.depth;
#if SB_NEON
        const bool laneRefresh = fast && !scalarLoops; // tier low: the four taps of a voice pair in one register (refreshFour)
        const float32x4_t vFb = vdupq_n_f32 (fb), vAHi = vdupq_n_f32 (coef.aHi), vALo = vdupq_n_f32 (coef.aLo), vBGain = vdupq_n_f32 (coef.gain);
#endif
        for (int s = 0; s < n; ++s)
        {
            phase += inc;
            phase -= ffloor (phase);
            const float in[2] = { l[s], r[s] };
            float acc[2] = { 0.0f, 0.0f };
            const bool refresh = !fast || (s & 3) == 0;
            const float depthNow = rampDepth ? depthRamp.at (t0, s, invP) : depth;
            if (rampDel)
            {
                baseOf[0] = d1Ramp.at (t0, s, invP);
                baseOf[1] = d2Ramp.at (t0, s, invP);
            }
            const float avgNow = rampDel ? 0.5f * (baseOf[0] + baseOf[1]) : avg;
#if SB_NEON
            if (refresh && laneRefresh)
                for (int i = 0; i < V; ++i)
                    refreshFour (periodBuf + i * 4, phase, phOff[i], baseOf, avgNow, tOf[i], depthNow, sr);
            else
#endif
            if (refresh)
                for (int i = 0; i < V; ++i)
                    for (int vi = 0; vi < 2; ++vi)
                        for (int c = 0; c < 2; ++c)
                        {
                            float ph = phase + (c == 1 ? 0.25f : 0.0f) + (vi == 1 ? 0.5f : 0.0f) + phOff[i];
                            ph -= ffloor (ph);
                            const float mod = 1.0f + 0.5f * (fast ? fastmath::sinCycles (ph) : std::sin (kTwoPif * ph));
                            const float delay = mod * 0.03f * depthNow + lerp (baseOf[vi], avgNow, tOf[i]);
                            periodBuf[((i * 2 + vi) * 2) + c] = std::clamp (delay * sr, 3.0f, 0.08f * sr);
                        }
            // the four taps of a voice pair (left / right of delay 1, left / right of delay 2) are one group: read the cubic, add the feedback, limit, band pass, write.
            // A tap only touches its own delay line and its own filter state, so the groups (and the lanes of the NEON version) are independent; acc is summed in the order of
            // the scalar loop (voice pair, delay, channel).
            const float fbNow = rampFb ? fbRamp.at (t0, s, invP) : fb;
#if SB_NEON
            const float32x2_t vIn2 = vld1_f32 (in);
            const float32x4_t vIn = vcombine_f32 (vIn2, vIn2);
            const float32x4_t vFbNow = rampFb ? vdupq_n_f32 (fbNow) : vFb;
#endif
            for (int i = 0; i < V; ++i)
            {
                const int k0 = i * 4;
                float rd[4];
#if SB_NEON
                tapGroupNeon (k0, periodBuf + k0, vIn, vFbNow, vAHi, vALo, vBGain, rd);
#else
                readGroup (k0, periodBuf + k0, rd);
                float x[4];
                for (int j = 0; j < 4; ++j)
                    x[j] = loopLimit (in[j & 1] + fbNow * rd[j]);
                bandGroup (k0, x, coef);
                pushGroup (k0, x);
#endif
                acc[0] += rd[0];
                acc[1] += rd[1];
                acc[0] += rd[2];
                acc[1] += rd[3];
            }
            linePos = (linePos + 1) & lineMask;
            const float wetScale = 0.53f / std::sqrt (static_cast<float> (V));
            const float dryG = rampMix ? mixDryRamp.at (t0, s, invP) : mg.dry;
            const float wetG = rampMix ? mixWetRamp.at (t0, s, invP) : mg.wet;
            l[s] = in[0] * dryG + (wetScale * acc[0]) * wetG;
            r[s] = in[1] * dryG + (wetScale * acc[1]) * wetG;
        }
    }

#if SB_NEON
    // (public for core/tests/test_chorus_lanes.cpp)
    /** ffloor () (dsp/util.h) of four values: truncation and the correction of a negative fraction, with the integer compare of dsp/neon_cmp.h. A lane that ffloor ()
        sends to std::floor (|x| not below 2^22, NaN, a zero) or that is subnormal (where a flush-to-zero compare could differ from the IEEE one) makes the four go
        through ffloor () itself: the same value for every input. */
    static float32x4_t ffloorFour (float32x4_t x) noexcept
    {
        const uint32x4_t mag = vandq_u32 (vreinterpretq_u32_f32 (x), vdupq_n_u32 (neoncmp::kAbsMask));
        const uint32x4_t plain = vandq_u32 (neoncmp::absLt (x, 4194304.0f), vcgeq_u32 (mag, vdupq_n_u32 (0x00800000u))); // normal and below 2^22
        const uint32x2_t both = vand_u32 (vget_low_u32 (plain), vget_high_u32 (plain));
        if ((vget_lane_u32 (both, 0) & vget_lane_u32 (both, 1)) == 0u)
        {
            float t[4];
            vst1q_f32 (t, x);
            for (float& v : t)
                v = ffloor (v);
            return vld1q_f32 (t);
        }
        const int32x4_t i = vcvtq_s32_f32 (x);
        const uint32x4_t less = neoncmp::lt (x, vcvtq_f32_s32 (i));
        return vcvtq_f32_s32 (vaddq_s32 (i, vreinterpretq_s32_u32 (less))); // a true lane is all ones: -1
    }
    /** fastmath::sinCycles () of four phases: the same truncation, wrap, table position and interpolation (the wrap test w < 0 as the integer compare). A subnormal
        phase sends the four through sinCycles () itself: NEON on 32 bit ARM flushes it to zero, the VFP code does so only in flush-to-zero mode. For a normal
        phase no step makes a subnormal (w is the phase itself or a multiple of its ulp), so the lanes compute what the scalar code computes in either mode. */
    static float32x4_t sinCyclesFour (float32x4_t c) noexcept
    {
        const uint32x4_t mag = vandq_u32 (vreinterpretq_u32_f32 (c), vdupq_n_u32 (neoncmp::kAbsMask));
        const uint32x4_t sub = vcltq_u32 (vsubq_u32 (mag, vdupq_n_u32 (1u)), vdupq_n_u32 (0x007fffffu)); // 0 < magnitude < the smallest normal
        // Integral phases at or above 2^23 and non-finite lanes need the scalar
        // guard before conversion to a signed table index.
        const uint32x4_t large = vcgeq_u32 (mag, vdupq_n_u32 (0x4b000000u));
        const uint32x4_t special = vorrq_u32 (sub, large);
        const uint32x2_t anySpecial = vorr_u32 (vget_low_u32 (special), vget_high_u32 (special));
        if ((vget_lane_u32 (anySpecial, 0) | vget_lane_u32 (anySpecial, 1)) != 0u)
        {
            float t[4];
            vst1q_f32 (t, c);
            for (float& v : t)
                v = fastmath::sinCycles (v);
            return vld1q_f32 (t);
        }
        float32x4_t w = vsubq_f32 (c, vcvtq_f32_s32 (vcvtq_s32_f32 (c)));
        w = vbslq_f32 (neoncmp::lt (w, vdupq_n_f32 (0.0f)), vaddq_f32 (w, vdupq_n_f32 (1.0f)), w);
        const float32x4_t pos = vmulq_f32 (w, vdupq_n_f32 (1024.0f));
        const int32x4_t i = vminq_s32 (vcvtq_s32_f32 (pos), vdupq_n_s32 (1023));
        const float32x4_t fr = vsubq_f32 (pos, vcvtq_f32_s32 (i));
        const float* const tab = fastmath::kSine.v;
        const int32_t i0 = vgetq_lane_s32 (i, 0), i1 = vgetq_lane_s32 (i, 1), i2 = vgetq_lane_s32 (i, 2), i3 = vgetq_lane_s32 (i, 3);
        float32x4_t lo = vdupq_n_f32 (0.0f), hi = lo;
        lo = vld1q_lane_f32 (tab + i0, lo, 0);
        lo = vld1q_lane_f32 (tab + i1, lo, 1);
        lo = vld1q_lane_f32 (tab + i2, lo, 2);
        lo = vld1q_lane_f32 (tab + i3, lo, 3);
        hi = vld1q_lane_f32 (tab + i0 + 1, hi, 0);
        hi = vld1q_lane_f32 (tab + i1 + 1, hi, 1);
        hi = vld1q_lane_f32 (tab + i2 + 1, hi, 2);
        hi = vld1q_lane_f32 (tab + i3 + 1, hi, 3);
        return vaddq_f32 (lo, vmulq_f32 (vsubq_f32 (hi, lo), fr));
    }
    /** The LFO refresh of the four taps of voice pair i (tier low, the table sine) in one register: lane j is tap (vi, c) = (j / 2, j % 2), and every lane does the
        operations of the scalar loop in its order: ph = phase + c offset + vi offset + phOff, ph -= ffloor (ph), mod = 1 + 0.5 sinCycles (ph),
        delay = mod * 0.03 * depth + lerp (base of vi, avg, t), period = clamp (delay * sr, 3, 0.08 sr) (the clamp with the integer compares: std::clamp's result
        for every value, NaN included). */
    static void refreshFour (float* period, float phase, float phOff, const float* baseOf, float avg, float t, float depth, float sr) noexcept
    {
        static const float kCOff[4] = { 0.0f, 0.25f, 0.0f, 0.25f }, kViOff[4] = { 0.0f, 0.0f, 0.5f, 0.5f };
        float32x4_t ph = vaddq_f32 (vaddq_f32 (vaddq_f32 (vdupq_n_f32 (phase), vld1q_f32 (kCOff)), vld1q_f32 (kViOff)), vdupq_n_f32 (phOff));
        ph = vsubq_f32 (ph, ffloorFour (ph));
        const float32x4_t mod = vaddq_f32 (vdupq_n_f32 (1.0f), vmulq_f32 (vdupq_n_f32 (0.5f), sinCyclesFour (ph)));
        const float base[4] = { baseOf[0], baseOf[0], baseOf[1], baseOf[1] };
        const float32x4_t a = vld1q_f32 (base);
        const float32x4_t lerpV = vaddq_f32 (a, vmulq_f32 (vsubq_f32 (vdupq_n_f32 (avg), a), vdupq_n_f32 (t)));
        const float32x4_t delay = vaddq_f32 (vmulq_f32 (vmulq_f32 (mod, vdupq_n_f32 (0.03f)), vdupq_n_f32 (depth)), lerpV);
        const float32x4_t v = vmulq_f32 (delay, vdupq_n_f32 (sr));
        const float32x4_t lo = vdupq_n_f32 (3.0f), hi = vdupq_n_f32 (0.08f * sr);
        // std::clamp (v, lo, hi): v < lo ? lo : (hi < v ? hi : v)
        const float32x4_t upper = vbslq_f32 (neoncmp::lt (hi, v), hi, v);
        vst1q_f32 (period, vbslq_f32 (neoncmp::lt (v, lo), lo, upper));
    }
#endif

private:
    /** The cubic (Catmull-Rom) read of four taps, `d` samples back from the newest sample (the arithmetic of DelayLine::readCubic, lane by lane). */
    void readGroup (int k0, const float* d, float* out) const noexcept
    {
        int idx[4][4];
        float t[4];
        for (int j = 0; j < 4; ++j)
        {
            const float dd = std::max (d[j], 1.0f);
            const int i = static_cast<int> (dd);
            t[j] = dd - static_cast<float> (i);
            idx[j][0] = (linePos - i + 1) & lineMask;
            idx[j][1] = (linePos - i) & lineMask;
            idx[j][2] = (linePos - i - 1) & lineMask;
            idx[j][3] = (linePos - i - 2) & lineMask;
        }
#if SB_NEON
        float32x4_t y0 = vdupq_n_f32 (0.0f), y1 = y0, y2 = y0, y3 = y0;
        const float* b0 = store.data() + static_cast<size_t> (k0) * lineSize;
        const size_t ls = static_cast<size_t> (lineSize);
        y0 = vld1q_lane_f32 (b0 + idx[0][0], y0, 0);
        y0 = vld1q_lane_f32 (b0 + ls + idx[1][0], y0, 1);
        y0 = vld1q_lane_f32 (b0 + 2 * ls + idx[2][0], y0, 2);
        y0 = vld1q_lane_f32 (b0 + 3 * ls + idx[3][0], y0, 3);
        y1 = vld1q_lane_f32 (b0 + idx[0][1], y1, 0);
        y1 = vld1q_lane_f32 (b0 + ls + idx[1][1], y1, 1);
        y1 = vld1q_lane_f32 (b0 + 2 * ls + idx[2][1], y1, 2);
        y1 = vld1q_lane_f32 (b0 + 3 * ls + idx[3][1], y1, 3);
        y2 = vld1q_lane_f32 (b0 + idx[0][2], y2, 0);
        y2 = vld1q_lane_f32 (b0 + ls + idx[1][2], y2, 1);
        y2 = vld1q_lane_f32 (b0 + 2 * ls + idx[2][2], y2, 2);
        y2 = vld1q_lane_f32 (b0 + 3 * ls + idx[3][2], y2, 3);
        y3 = vld1q_lane_f32 (b0 + idx[0][3], y3, 0);
        y3 = vld1q_lane_f32 (b0 + ls + idx[1][3], y3, 1);
        y3 = vld1q_lane_f32 (b0 + 2 * ls + idx[2][3], y3, 2);
        y3 = vld1q_lane_f32 (b0 + 3 * ls + idx[3][3], y3, 3);
        const float32x4_t tv = vld1q_f32 (t), half = vdupq_n_f32 (0.5f);
        const float32x4_t c1 = vmulq_f32 (half, vsubq_f32 (y2, y0));
        float32x4_t c2 = vsubq_f32 (y0, vmulq_f32 (vdupq_n_f32 (2.5f), y1));
        c2 = vaddq_f32 (c2, vmulq_f32 (vdupq_n_f32 (2.0f), y2));
        c2 = vsubq_f32 (c2, vmulq_f32 (half, y3));
        const float32x4_t c3 = vaddq_f32 (vmulq_f32 (half, vsubq_f32 (y3, y0)), vmulq_f32 (vdupq_n_f32 (1.5f), vsubq_f32 (y1, y2)));
        vst1q_f32 (out, vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (c3, tv), c2), tv), c1), tv), y1));
#else
        for (int j = 0; j < 4; ++j)
        {
            const float* b = store.data() + static_cast<size_t> (k0 + j) * lineSize;
            const float y0 = b[idx[j][0]], y1 = b[idx[j][1]], y2 = b[idx[j][2]], y3 = b[idx[j][3]];
            const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            out[j] = ((c3 * t[j] + c2) * t[j] + c1) * t[j] + y1;
        }
#endif
    }
#if SB_NEON
    /** The whole work of four taps in vector registers: the cubic read (four values gathered per tap), the feedback, the limiter, the band pass and the write. */
    void tapGroupNeon (int k0, const float* d, float32x4_t vIn, float32x4_t vFb, float32x4_t aHi, float32x4_t aLo, float32x4_t gain, float* rdOut) noexcept
    {
        const float32x4_t one = vdupq_n_f32 (1.0f);
        const float32x4_t dd = vmaxq_f32 (vld1q_f32 (d), one);
        const int32x4_t iv = vcvtq_s32_f32 (dd);
        const float32x4_t tv = vsubq_f32 (dd, vcvtq_f32_s32 (iv));
        const int32x4_t base = vsubq_s32 (vdupq_n_s32 (linePos), iv), mask = vdupq_n_s32 (lineMask);
        const int32x4_t ix0 = vandq_s32 (vaddq_s32 (base, vdupq_n_s32 (1)), mask), ix1 = vandq_s32 (base, mask), ix2 = vandq_s32 (vsubq_s32 (base, vdupq_n_s32 (1)), mask),
                        ix3 = vandq_s32 (vsubq_s32 (base, vdupq_n_s32 (2)), mask);
        const float* b0 = store.data() + static_cast<size_t> (k0) * lineSize;
        const size_t ls = static_cast<size_t> (lineSize);
        float32x4_t y0 = vdupq_n_f32 (0.0f), y1 = y0, y2 = y0, y3 = y0;
        y0 = vld1q_lane_f32 (b0 + vgetq_lane_s32 (ix0, 0), y0, 0);
        y0 = vld1q_lane_f32 (b0 + ls + vgetq_lane_s32 (ix0, 1), y0, 1);
        y0 = vld1q_lane_f32 (b0 + 2 * ls + vgetq_lane_s32 (ix0, 2), y0, 2);
        y0 = vld1q_lane_f32 (b0 + 3 * ls + vgetq_lane_s32 (ix0, 3), y0, 3);
        y1 = vld1q_lane_f32 (b0 + vgetq_lane_s32 (ix1, 0), y1, 0);
        y1 = vld1q_lane_f32 (b0 + ls + vgetq_lane_s32 (ix1, 1), y1, 1);
        y1 = vld1q_lane_f32 (b0 + 2 * ls + vgetq_lane_s32 (ix1, 2), y1, 2);
        y1 = vld1q_lane_f32 (b0 + 3 * ls + vgetq_lane_s32 (ix1, 3), y1, 3);
        y2 = vld1q_lane_f32 (b0 + vgetq_lane_s32 (ix2, 0), y2, 0);
        y2 = vld1q_lane_f32 (b0 + ls + vgetq_lane_s32 (ix2, 1), y2, 1);
        y2 = vld1q_lane_f32 (b0 + 2 * ls + vgetq_lane_s32 (ix2, 2), y2, 2);
        y2 = vld1q_lane_f32 (b0 + 3 * ls + vgetq_lane_s32 (ix2, 3), y2, 3);
        y3 = vld1q_lane_f32 (b0 + vgetq_lane_s32 (ix3, 0), y3, 0);
        y3 = vld1q_lane_f32 (b0 + ls + vgetq_lane_s32 (ix3, 1), y3, 1);
        y3 = vld1q_lane_f32 (b0 + 2 * ls + vgetq_lane_s32 (ix3, 2), y3, 2);
        y3 = vld1q_lane_f32 (b0 + 3 * ls + vgetq_lane_s32 (ix3, 3), y3, 3);
        const float32x4_t half = vdupq_n_f32 (0.5f);
        const float32x4_t c1 = vmulq_f32 (half, vsubq_f32 (y2, y0));
        float32x4_t c2 = vsubq_f32 (y0, vmulq_f32 (vdupq_n_f32 (2.5f), y1));
        c2 = vaddq_f32 (c2, vmulq_f32 (vdupq_n_f32 (2.0f), y2));
        c2 = vsubq_f32 (c2, vmulq_f32 (half, y3));
        const float32x4_t c3 = vaddq_f32 (vmulq_f32 (half, vsubq_f32 (y3, y0)), vmulq_f32 (vdupq_n_f32 (1.5f), vsubq_f32 (y1, y2)));
        const float32x4_t rd = vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (vaddq_f32 (vmulq_f32 (c3, tv), c2), tv), c1), tv), y1);
        vst1q_f32 (rdOut, rd);
        // the feedback and the limiter: x = 8 * clamp ((in + fb * rd) / 8, -1, 1)
        float32x4_t x = vaddq_f32 (vIn, vmulq_f32 (vFb, rd));
        x = vmulq_f32 (vminq_f32 (vmaxq_f32 (vmulq_f32 (x, vdupq_n_f32 (0.125f)), vdupq_n_f32 (-1.0f)), one), vdupq_n_f32 (8.0f));
        // the band pass (coefficients hoisted out of the sample loop)
        float32x4_t hi = vld1q_f32 (hiY + k0), lo = vld1q_f32 (loY + k0);
        hi = vaddq_f32 (hi, vmulq_f32 (aHi, vsubq_f32 (vmulq_f32 (x, gain), hi)));
        hi = neoncmp::flushTiny (hi); // flushDenormal () on the bit patterns (dsp/neon_cmp.h: a float compare is made lane by lane through the VFP flags on 32 bit ARM)
        lo = vaddq_f32 (lo, vmulq_f32 (aLo, vsubq_f32 (hi, lo)));
        lo = neoncmp::flushTiny (lo);
        vst1q_f32 (hiY + k0, hi);
        vst1q_f32 (loY + k0, lo);
        // the write: lane j into the line of tap k0 + j at the next position
        const int at = (linePos + 1) & lineMask;
        const float32x4_t y = vsubq_f32 (hi, lo);
        float* w = store.data() + static_cast<size_t> (k0) * ls + static_cast<size_t> (at);
        vst1q_lane_f32 (w, y, 0);
        vst1q_lane_f32 (w + ls, y, 1);
        vst1q_lane_f32 (w + 2 * ls, y, 2);
        vst1q_lane_f32 (w + 3 * ls, y, 3);
    }
#endif
    /** The loop band pass (LoopBand::process: two one pole low passes subtracted) of four taps, in place on x. */
    void bandGroup (int k0, float* x, const LoopBand& cf) noexcept
    {
#if SB_NEON
        const float32x4_t aHi = vdupq_n_f32 (cf.aHi), aLo = vdupq_n_f32 (cf.aLo), gain = vdupq_n_f32 (cf.gain);
        float32x4_t hi = vld1q_f32 (hiY + k0), lo = vld1q_f32 (loY + k0);
        const float32x4_t xg = vmulq_f32 (vld1q_f32 (x), gain);
        hi = vaddq_f32 (hi, vmulq_f32 (aHi, vsubq_f32 (xg, hi)));
        hi = neoncmp::flushTiny (hi); // flushDenormal (dsp/neon_cmp.h)
        lo = vaddq_f32 (lo, vmulq_f32 (aLo, vsubq_f32 (hi, lo)));
        lo = neoncmp::flushTiny (lo);
        vst1q_f32 (hiY + k0, hi);
        vst1q_f32 (loY + k0, lo);
        vst1q_f32 (x, vsubq_f32 (hi, lo));
#else
        for (int j = 0; j < 4; ++j)
        {
            float& hy = hiY[k0 + j];
            float& ly = loY[k0 + j];
            const float xg = x[j] * cf.gain; // (a separate statement, as the argument of LoopBand::process was: the compiler may not fuse it with the subtraction)
            hy += cf.aHi * (xg - hy);
            hy = flushDenormal (hy);
            ly += cf.aLo * (hy - ly);
            ly = flushDenormal (ly);
            x[j] = hy - ly;
        }
#endif
    }
    void pushGroup (int k0, const float* x) noexcept
    {
        const int at = (linePos + 1) & lineMask;
        for (int j = 0; j < 4; ++j)
            store[static_cast<size_t> (k0 + j) * lineSize + static_cast<size_t> (at)] = x[j];
    }

    // Two opposite triangular tap sweeps, a quarter cycle apart in stereo.
    void processClassic (float* l, float* r, int n, int t0, int period) noexcept
    {
        const float sr = static_cast<float> (sampleRate);
        const float inc = classicRate / sr;
        const float inv = 1.0f / static_cast<float> (std::max (period, 1));
        const float idleLevel = kClassicIdleLevelLow + (kRackRestLevel - kClassicIdleLevelLow) * std::min (std::max ((p.depth - kClassicIdleDepthLow) * (1.0f / (kClassicIdleDepthHigh - kClassicIdleDepthLow)), 0.0f), 1.0f);
        const auto value = [&] (const ControlRamp& ramp, int i) { return ramp.active (period) ? ramp.at (t0, i, inv) : ramp.cur; };
        for (int i = 0; i < n; ++i)
        {
            if (!classicStarted)
            {
                if (l[i] == 0.0f && r[i] == 0.0f) continue;
                classicStarted = true;
                phase -= classicRate * kClassicStartLeadSec;
                phase -= ffloor (phase);
                firstBurst = true;
            }
            const float extent = std::min (value (depthRamp, i), 0.8125f) * kClassicSweepPerDepth;
            const float d1 = value (d1Ramp, i), d2 = value (d2Ramp, i);
            float delays[4];
            for (int c = 0; c < 2; ++c)
            {
                float ph = phase + 0.25f * c;
                ph -= ffloor (ph);
                const float tri = 1.0f - std::fabs (2.0f * ph - 1.0f);
                const float limit = static_cast<float> (lineSize - 3);
                delays[c] = std::min (limit, (kClassicTapBaseSec + d1 + extent * tri) * sr - 1.0f);
                delays[2 + c] = std::min (limit, (kClassicTapBaseSec + d2 + extent * (1.0f - tri)) * sr - 1.0f);
            }
            float taps[4], writes[4];
            readGroup (0, delays, taps);
            if (std::max (std::fabs (l[i]), std::fabs (r[i])) > idleLevel || std::max (std::max (std::fabs (taps[0]), std::fabs (taps[1])), std::max (std::fabs (taps[2]), std::fabs (taps[3]))) > idleLevel)
                idleHold = static_cast<int> ((kRackHoldSec - (firstBurst ? kClassicFirstBurstTrimSec : 0.0f)) * sr);
            const bool active = idleHold > 0 || i < rackAwakeSamples;
            if (! active) firstBurst = false;
            if (idleHold > 0) --idleHold;
            const float fb = value (fbRamp, i);
            // the band limit acts on the input only: the recirculated echoes are not filtered again (the loop gain of the source is the feedback knob, flat from 40 Hz to 9 kHz)
            const float filtered[2] = { classicFilter[0].process (l[i]), classicFilter[1].process (r[i]) };
            for (int j = 0; j < 4; ++j)
                writes[j] = loopLimit (filtered[j & 1] + fb * taps[j]);
            pushGroup (0, writes);
            linePos = (linePos + 1) & lineMask;
            const float dry = value (mixDryRamp, i), wet = 0.5f * value (mixWetRamp, i);
            l[i] = dry * l[i] + wet * (taps[0] + taps[2]);
            r[i] = dry * r[i] + wet * (taps[1] + taps[3]);
            if (active)
            {
                phase += inc;
                phase -= ffloor (phase);
            }
        }
    }

    Biquad classicFilter[2];
    float classicCutoff = -1.0f, classicRate = 0.0f;
    int idleHold = 0;
    bool firstBurst = false;
    bool classicStarted = false;
    Params p;
    double sampleRate = 48000.0;
    std::vector<float> store;         // the delay lines of the 16 taps, one after the other (all with the same length and the same write position)
    LoopBand coefBand;                // the coefficients of the band filters of this block
    float coefCutoff = 0.0f, coefSpread = 0.0f, coefSr = 0.0f;
    bool coefValid = false;
    ControlRamp mixDryRamp, mixWetRamp, fbRamp, depthRamp, d1Ramp, d2Ramp;
    static bool sameBits (float a, float b) noexcept { return std::memcmp (&a, &b, 4) == 0; }
    int lineSize = 16, lineMask = 15, linePos = 0;
    float hiY[kMaxPairs * 4] = {}, loY[kMaxPairs * 4] = {}; // the state of the band filters
    float phase = 0.0f;
};

/** The flanger (the intended design): a stereo feedback delay whose time follows a triangle LFO around the note `center`. */
class Flanger
{
public:
    struct Params { float mix = 0.5f, feedback = 0.5f, rate = 0.25f, depth = 0.5f, centerHz = 330.0f, phaseOffset = 120.0f / 360.0f; bool classicMode = false; };
    void prepare (double sr)
    {
        sampleRate = sr;
        for (auto& d : line)
            d.prepare (static_cast<int> (sr * 0.105));
        reset();
    }
    void reset() noexcept
    {
        for (auto& d : line) d.reset();
        classicStarted = false;
        phase = 0.0f;
        mixDryRamp.reset();
        mixWetRamp.reset();
        fbRamp.reset();
        depthRamp.reset();
        dcRamp.reset();
    }
    /** The LFO runs on while the module is skipped on silence (FxChain, tier low): the same per sample steps as process (). */
    void idle (int n) noexcept
    {
        if (p.classicMode) return; // the imported sweep stands still while the unit sleeps (processClassic)
        const float sr = static_cast<float> (sampleRate);
        const float inc = p.rate / sr;
        for (int s = 0; s < n; ++s)
        {
            phase += inc;
            phase -= ffloor (phase);
        }
    }
    void set (const Params& np) noexcept
    {
        const bool modeChanged = mixValid && p.classicMode != np.classicMode;
        p = np;
        if (!mixValid || modeChanged || std::memcmp (&p.mix, &mixKey, 4) != 0)
            updateMixGains();
        mixDryRamp.set (dryGain);
        mixWetRamp.set (wetGain);
        fbRamp.set (p.classicMode ? clamp01 (p.feedback) : std::clamp (p.feedback, -1.0f, 1.0f));
        depthRamp.set (p.depth);
        dcRamp.set (1.0f / std::clamp (p.centerHz, 20.0f, 16000.0f));
    }
    void setPhase (float ph) noexcept { phase = ph - ffloor (ph); }
    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        const float sr = static_cast<float> (sampleRate);
        const float inc = p.rate / sr;
        const float f = p.classicMode ? clamp01 (p.feedback) : std::clamp (p.feedback, -1.0f, 1.0f);
        const float dc = 1.0f / std::clamp (p.centerHz, 20.0f, 16000.0f);
        if (!mixValid || std::memcmp (&p.mix, &mixKey, 4) != 0)
            updateMixGains();
        const bool rampMix = mixDryRamp.active (period) || mixWetRamp.active (period);
        const bool rampFb = fbRamp.active (period);
        const bool rampDepth = depthRamp.active (period);
        const bool rampDc = dcRamp.active (period);
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        const float wetG = wetGain, dryG = dryGain;
        const float phaseOff = p.phaseOffset, halfOff = 0.5f * phaseOff, depth = p.depth;
        const float dcSpan = dc - 0.0005f, maxPeriod = 0.1f * sr;
        const bool classic = p.classicMode;
        float* io[2] = { l, r };
        for (int i = 0; i < n; ++i)
        {
            if (classic && !classicStarted)
            {
                if (l[i] == 0.0f && r[i] == 0.0f) continue;
                classicStarted = true;
            }
            if (!classic)
            {
                phase += inc;
                phase -= ffloor (phase);
            }
            const float fNow = rampFb ? fbRamp.at (t0, i, invP) : f;
            const float depthNow = rampDepth ? depthRamp.at (t0, i, invP) : depth;
            const float dcSpanNow = rampDc ? (dcRamp.at (t0, i, invP) - 0.0005f) : dcSpan;
            const float dryNow = rampMix ? mixDryRamp.at (t0, i, invP) : dryG;
            const float wetNow = rampMix ? mixWetRamp.at (t0, i, invP) : wetG;
            for (int c = 0; c < 2; ++c)
            {
                const float ph = classic
                                 ? phase + (c == 1 ? phaseOff : 0.0f)
                                 : phase - halfOff + (c == 1 ? phaseOff : 0.0f);
                const float x = ph + 0.75f;
                const float tri = std::fabs (2.0f * (x - ffloor (x)) - 1.0f);
                const float phFrac = ph - ffloor (ph);
                const float classicLfo = 1.0f - std::fabs (2.0f * phFrac - 1.0f);
                const float delay = classic
                                    ? (0.000120f + 0.00350f * depthNow * classicLfo)
                                    : std::max (dcSpanNow * (depthNow * (2.0f * tri - 1.0f) + 1.0f) + 0.0005f, 1.0f / 20000.0f);
                const float rdPeriod = std::clamp (delay * sr, 2.0f, maxPeriod);
                const float rd = line[c].readCubic (rdPeriod);
                const float in = io[c][i];
                line[c].push (loopLimit (in + fNow * rd));
                io[c][i] = dryNow * in + wetNow * rd;
            }
            if (classic)
            {
                phase += inc;
                phase -= ffloor (phase);
            }
        }
    }

private:
    void updateMixGains () noexcept
    {
        if (p.classicMode)
        {
            static constexpr float kDryTable[21] = {
                1.0000f, 0.9977f, 0.9907f, 0.9791f, 0.9627f, 0.9415f, 0.9153f,
                0.8841f, 0.8477f, 0.8060f, 0.7589f, 0.7064f, 0.6484f, 0.5849f,
                0.5160f, 0.4418f, 0.3624f, 0.2782f, 0.1894f, 0.0965f, 0.0000f
            };
            const float m = clamp01 (p.mix);
            const float pos = m * 20.0f;
            const int idx = std::min (static_cast<int> (pos), 19);
            const float frac = pos - static_cast<float> (idx);
            const float dOut = kDryTable[idx] + (kDryTable[idx + 1] - kDryTable[idx]) * frac;
            const float wOut = 1.0f - std::cos (0.5f * kPif * m);
            wetGain = 0.50f * wOut;
            dryGain = dOut + 0.75f * wOut;
        }
        else
        {
            const float m = 0.5f * clamp01 (p.mix); // the mix knob runs over half of the equal power law
            wetGain = std::sin (m * kPif * 0.5f);
            dryGain = std::cos (m * kPif * 0.5f);
        }
        mixKey = p.mix;
        mixValid = true;
    }

    Params p;
    double sampleRate = 48000.0;
    std::array<DelayLine, 2> line;
    float phase = 0.0f;
    float mixKey = 0.0f, wetGain = 0.0f, dryGain = 1.0f; // sin and cos of the mix law for the mix they were made for (the exact bits)
    bool mixValid = false;
    bool classicStarted = false;
    ControlRamp mixDryRamp, mixWetRamp, fbRamp, depthRamp, dcRamp;
};

class Phaser
{
public:
    bool fast = false; // tier low: tanh, sin, exp, exp2 and pow by the cheaper forms of dsp/fastmath.h
    static constexpr int kStages = 12;
    struct Params { float mix = 0.5f, feedback = 0.5f, rate = 0.12f, depthSemis = 24.0f, centerHz = 2000.0f, blend = 0.5f, phaseOffset = 120.0f / 360.0f, depth2 = 0.0f; bool classicResponse = false; int classicPoles = 4; float classicSpread = 0.5f; };   // classic: the pole count (1 .. kPhaserMaxPoles) and the Depth 2 knob (0 .. 1) of the source phaser
    void prepare (double sr) { sampleRate = sr; refresh[0].valid = refresh[1].valid = false; centreValid = false; reset(); }
    void reset() noexcept
    {
        for (auto& c : z) for (auto& x : c) x = 0.0f;
        for (auto& c : classicZ) for (auto& x : c) x = 0.0f;
        phase = 0.0f;
        classicPhase = 0.0;
        classicRefresh = true;
        fb[0] = fb[1] = 0.0f;
        for (auto& x : bpA) x = 0.0f;
        for (auto& x : bpB) x = 0.0f;
        mixRamp.reset();
        fbkRamp.reset();
        blendRamp.reset();
        depthRamp.reset();
    }
    /** The LFO runs on while the module is skipped on silence (FxChain, tier low): the same per sample steps as process (). */
    void idle (int n) noexcept
    {
        if (p.classicResponse)
        {
            classicPhase += n * (static_cast<double> (p.rate) / sampleRate);
            classicPhase -= std::floor (classicPhase);
            classicRefresh = true;
            return;
        }
        const float sr = static_cast<float> (sampleRate);
        const float inc = p.rate / sr;
        for (int s = 0; s < n; ++s)
        {
            phase += inc;
            phase -= ffloor (phase);
        }
    }
    void set (const Params& np) noexcept
    {
        if (p.classicResponse != np.classicResponse)
        {
            for (auto& channel : z)
                std::fill_n (channel, kStages, 0.0f);
            for (auto& channel : classicZ)
                std::fill_n (channel, 2 * kPhaserMaxPoles, 0.0f);
            fb[0] = fb[1] = bpA[0] = bpA[1] = bpB[0] = bpB[1] = 0.0f;
            refresh[0].valid = refresh[1].valid = false;
            classicRefresh = true;
        }
        if (np.classicPoles != p.classicPoles || np.classicSpread != p.classicSpread)
            classicRefresh = true;
        p = np;
        mixRamp.set (p.mix);
        fbkRamp.set (clamp01 (p.feedback));
        blendRamp.set (clamp01 (p.blend) * 2.0f);
        depthRamp.set (p.depthSemis);
    }
    void setPhase (float ph) noexcept
    {
        phase = ph - ffloor (ph);
        classicPhase = phase;
        classicRefresh = true;
    }
    /** The phaser: the twelve stage all-pass filter (taps after 4, 8 and 12 stages by the blend), fed with a cutoff that follows a
        triangle LFO (the right channel offset by the phase offset), a band passed feedback with tanh, output (x + all-pass) / 2, linear dry / wet. */
    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        if (p.classicResponse)
        {
            processClassic (l, r, n, t0, period);
            return;
        }
        const float sr = static_cast<float> (sampleRate);
        const float inc = p.rate / sr;
        const float fbk = clamp01 (p.feedback);
        const float braw = clamp01 (p.blend) * 2.0f;
        const float p1 = clamp01 (1.0f - braw), p5 = clamp01 (braw - 1.0f), p3 = 1.0f - p1 - p5;
        const bool rampMix = mixRamp.active (period);
        const bool rampFbk = fbkRamp.active (period);
        const bool rampBlend = blendRamp.active (period);
        const bool rampDepth = depthRamp.active (period);
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        if (!centreValid || std::memcmp (&p.centerHz, &centreHzKey, 4) != 0)
        {
            centreNoteCached = 12.0f * std::log2 (std::max (p.centerHz, 1.0f) / 8.1757989f);
            centreHzKey = p.centerHz;
            centreValid = true;
        }
        const float centreNote = centreNoteCached;
        const bool spread = std::fabs (p.depth2) > 1.0e-4f;
        const float depthSemis = p.depthSemis, phaseOff = p.phaseOffset, depth2 = p.depth2;
        const float mixV = p.mix;
        const bool fastMode = fast;
        float* io[2] = { l, r };
        float hc1[2] = {}, hc2[2] = {}, hS[2][kStages] = {};
        for (int i = 0; i < n; ++i)
        {
            // the 24 stage states are guarded against the decay into denormals once per control period (every kControlPeriod samples of a call, and at its start) instead of every stage and
            // sample (CPU review item 8): the output differs from the per sample guard only by what a state below 1e-18 contributes in the rest of its period (3.1e-17 absolute at
            // most, measured, docs/MPC.md); the filters of the feedback path keep their guard
            if ((i & (kControlPeriod - 1)) == 0)
                for (int c = 0; c < 2; ++c)
                    for (int s = 0; s < kStages; ++s)
                        z[c][s] = flushDenormal (z[c][s]);
            phase += inc;
            phase -= ffloor (phase);
            const float fbkNow = rampFbk ? fbkRamp.at (t0, i, invP) : fbk;
            const float inDriveNow = 1.0f + 0.5f * fbkNow;
            const float mixNow = rampMix ? mixRamp.at (t0, i, invP) : mixV;
            const float dryNow = 1.0f - mixNow;
            const float depthNow = rampDepth ? depthRamp.at (t0, i, invP) : depthSemis;
            float p1Now = p1, p3Now = p3, p5Now = p5;
            if (rampBlend)
            {
                const float br = blendRamp.at (t0, i, invP);
                p1Now = clamp01 (1.0f - br);
                p5Now = clamp01 (br - 1.0f);
                p3Now = 1.0f - p1Now - p5Now;
            }
            for (int c = 0; c < 2; ++c)
            {
                // the cutoff of the stages, and the coefficients of the feedback band pass, follow the LFO: every sample, at tier low every eighth (the LFO moves the
                // cutoff by a few thousandths of an octave in that time)
                if (!fastMode || (i & 7) == 0)
                {
                    const float ph = phase + (c == 1 ? phaseOff : -phaseOff) * 0.5f;
                    const float x01 = ph - ffloor (ph);
                    const float v = 2.0f * std::fabs (2.0f * x01 - 1.0f) - 1.0f; // triangle -1 .. 1
                    const float e2 = (centreNote + depthNow * v) * (1.0f / 12.0f);
                    const float hz = std::clamp (8.1757989f * (fastMode ? fastmath::exp2 (e2) : std::exp2 (e2)), 20.0f, 0.45f * sr);
                    // the coefficients are a function of the cutoff, the depth 2 and the rate alone: the ones of the last refresh of this channel are kept while those are the same (the exact
                    // bits: a static LFO, a cutoff at a clamp, and the refresh that every call starts with)
                    Refresh& rc = refresh[c];
                    if (rc.valid && rc.hz == hz && std::memcmp (&rc.depth2, &depth2, 4) == 0)
                    {
                        hc1[c] = rc.hc1;
                        hc2[c] = rc.hc2;
                        if (spread)
                            for (int s = 0; s < kStages; ++s)
                                hS[c][s] = rc.stage[s];
                        else
                            hS[c][0] = rc.stage[0];
                    }
                    else
                    {
                        hc1[c] = OnePole::coefficient (hz / 20.0f, sampleRate);
                        hc2[c] = OnePole::coefficient (hz * 20.0f, sampleRate);
                        if (spread)
                        {
                            // depth 2: the stage cutoffs spread linearly in semitones over [-depth2 / 2, +depth2 / 2] around the centre (stage 0 lowest for a positive value)
                            for (int s = 0; s < kStages; ++s)
                            {
                                const float hs = std::max (hz * std::exp2 (depth2 * (static_cast<float> (s) / 11.0f - 0.5f) * (1.0f / 12.0f)), 5.0f);
                                const float g = phaserStageG (hs, sampleRate);
                                hS[c][s] = g / (1.0f + g);
                                rc.stage[s] = hS[c][s];
                            }
                        }
                        else
                        {
                            const float g = phaserStageG (hz, sampleRate);
                            const float a0 = g / (1.0f + g);
                            hS[c][0] = rc.stage[0] = a0;
                        }
                        rc.valid = !std::isnan (hz); // (a NaN cutoff never compares equal: nothing to keep)
                        rc.hz = hz;
                        rc.depth2 = depth2;
                        rc.hc1 = hc1[c];
                        rc.hc2 = hc2[c];
                    }
                }
                const float c1 = hc1[c], c2 = hc2[c];
                float* const zc = z[c];
                const float dry = io[c][i];
                float x = dry * inDriveNow + fb[c];
                float tap0, tap1, tap2;
                if (!spread)
                {
                    const float a0 = hS[c][0];
                    auto run4 = [&] (int base) noexcept
                    {
                        for (int s = base; s < base + 4; ++s)
                        {
                            const float vv = (x - zc[s]) * a0;
                            const float lp = vv + zc[s];
                            zc[s] = lp + vv;
                            x = x - 2.0f * lp;
                        }
                        return x;
                    };
                    tap0 = run4 (0);
                    tap1 = run4 (4);
                    tap2 = run4 (8);
                }
                else
                {
                    const float* const aS = hS[c];
                    auto run4 = [&] (int base) noexcept
                    {
                        for (int s = base; s < base + 4; ++s)
                        {
                            const float vv = (x - zc[s]) * aS[s];
                            const float lp = vv + zc[s];
                            zc[s] = lp + vv;
                            x = x - 2.0f * lp;
                        }
                        return x;
                    };
                    tap0 = run4 (0);
                    tap1 = run4 (4);
                    tap2 = run4 (8);
                }
                const float ap = p1Now * tap0 + p3Now * tap1 + p5Now * tap2;
                bpA[c] = flushDenormal (bpA[c] + c2 * (ap - bpA[c]));
                bpB[c] = flushDenormal (bpB[c] + c1 * (bpA[c] - bpB[c]));
                fb[c] = flushDenormal (fastMode ? fastmath::tanh (fbkNow * (bpA[c] - bpB[c])) : std::tanh (fbkNow * (bpA[c] - bpB[c])));
                const float wet = 0.5f * (dry + ap);
                io[c][i] = dry * dryNow + wet * mixNow; // linear crossfade
            }
        }
    }

private:
    static float classicWet (float mix) noexcept
    {
        const float s = std::sin (static_cast<float> (kTwoPi * 0.125) * mix);
        return 2.0f * s * s;
    }

    // The imported response is the chain of 2 N dispersive all-pass sections (N = the pole count, default 4) in a one-sample feedback loop; section j sits at s0 (1 + Depth 2 K_j) (fx_phaser_spread.h).
    void processClassic (float* l, float* r, int n, int t0, int period) noexcept
    {
        const int sections = 2 * std::clamp (p.classicPoles, 1, kPhaserMaxPoles);
        const float* const spread = kPhaserSpread[sections / 2 - 1];
        const float depth2 = clamp01 (p.classicSpread);
        const double inc = static_cast<double> (p.rate) / sampleRate;
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        const bool slewMix = mixRamp.active (period), slewFeedback = fbkRamp.active (period), slewDepth = depthRamp.active (period);
        // The modulation scales the stage integrator gains, including when a sweep
        // reaches gains above unity. The center control sets the unmodulated gain.
        const float center = std::clamp (p.centerHz, 20.0f, static_cast<float> (0.45 * sampleRate));
        const float base = static_cast<float> ((kTwoPi * 0.5) / sampleRate) * center * (1.21518f - 0.0176f * std::log2 (center * (1.0f / 600.0f)));
        const float storedWet = classicWet (p.mix);
        float* output[] = { l, r };
        for (int i = 0; i < n; ++i)
        {
            if (((t0 + i) & 7) == 0 || classicRefresh)
            {
                const float depth = clamp01 ((slewDepth ? depthRamp.at (t0, i, invP) : p.depthSemis) * (1.0f / 48.0f));
                const float span = 25.1f * depth * depth * depth;
                for (int c = 0; c < 2; ++c)
                {
                    const float ph = static_cast<float> (classicPhase) + c * p.phaseOffset;
                    const float triangle = 1.0f - std::fabs (2.0f * (ph - ffloor (ph)) - 1.0f);
                    const float g = base * (1.0f + span * triangle);
                    for (int j = 0; j < sections; ++j)
                    {
                        const float stage = g * kPhaserStageScale * std::max (1.0f + depth2 * spread[j], 0.01f);
                        classicCoeff[c][j] = stage / (1.0f + stage);
                        classicZ[c][j] = flushDenormal (classicZ[c][j]);
                    }
                }
                classicRefresh = false;
            }
            const float wet = slewMix ? classicWet (mixRamp.at (t0, i, invP)) : storedWet;
            // The full-wet signal includes 0.75 of the dry input.
            const float direct = 1.0f - 0.25f * wet * wet;
            const float feedback = 0.99f * (slewFeedback ? fbkRamp.at (t0, i, invP) : clamp01 (p.feedback));
            for (int c = 0; c < 2; ++c)
            {
                const float dry = output[c][i];
                float ap = dry + fb[c];
                for (int j = 0; j < sections; ++j)
                {
                    const float v = (ap - classicZ[c][j]) * classicCoeff[c][j];
                    const float low = v + classicZ[c][j];
                    classicZ[c][j] = low + v;
                    ap -= 2.0f * low;
                }
                fb[c] = flushDenormal (feedback * ap);
                output[c][i] = direct * dry + 0.5f * wet * ap;
            }
            classicPhase += inc;
            if (classicPhase >= 1.0)
                classicPhase -= 1.0;
        }
    }

    double classicPhase = 0.0;
    float classicCoeff[2][2 * kPhaserMaxPoles] = {};
    float classicZ[2][2 * kPhaserMaxPoles] = {};
    bool classicRefresh = true;
    /** The coefficients of the last refresh of one channel and what they were made for. */
    struct Refresh { bool valid = false; float hz = 0.0f, depth2 = 0.0f, hc1 = 0.0f, hc2 = 0.0f, stage[kStages] = {}; };
    Params p;
    double sampleRate = 48000.0;
    float z[2][kStages] = {};
    float phase = 0.0f, fb[2] = {}, bpA[2] = {}, bpB[2] = {};
    float centreHzKey = 0.0f, centreNoteCached = 0.0f;
    bool centreValid = false;
    Refresh refresh[2];
    ControlRamp mixRamp, fbkRamp, blendRamp, depthRamp;
};

class Distortion
{
public:
    // Kept outside the serialized type list: pool slots store their type normalized to the old list.
    static constexpr int kTape = 14;
    /** The measured limiter and saturator of the imported Overdrive / Soft Saturation modes (fx_classic_curve.h): Params::curve picks it, the drive fraction is (driveDb + 30) / 60 as for the tape. */
    static constexpr int kCurve = 15;
    static constexpr int kLatency = HalfBand2x::kLatency;
    bool fast = false; // tier low: tanh, sin, exp, exp2 and pow by the cheaper forms of dsp/fastmath.h
    struct Params { int type = 0; float driveDb = 0.0f, mix = 1.0f, cutoff = 4000.0f, resonance = 0.5f, blend = 0.0f; int order = 0; bool os2 = false, classicMix = false; float classicWetDb = 0.0f; int curve = 0; };
    int latencySamples() const noexcept { return p.classicMix && classicDistortionHasTransport (p.type, p.curve) ? ClassicSoftSaturation4x::kLatency : p.os2 ? kLatency : 0; }
    void prepare (double sr) { sampleRate = sr; dcValid = false; filtKeyValid = false; driveLawValid = false; wetTrimValid = false; reset(); }
    void reset() noexcept
    {
        for (auto& s : svf) s.reset();
        held[0] = held[1] = 0.0f;
        holdPhase[0] = holdPhase[1] = 0.0f;
        curveEnv[0] = curveEnv[1] = 0.0f;
        dc[0] = dc[1] = 0.0f;
        adaaState[0] = adaaState[1] = adaa::State();
        for (auto& o : oversampler) o.reset();
        for (auto& o : softSaturation) o = {};
        for (auto& d : dryDelay) d.reset();
        for (auto& d : lofiDelay) d.reset();
        primed = false;
        mixRamp.reset();
    }
    /** The drive of the new control period: it is reached at the end of the period (process (): linear across it, nothing is stepped), the
        period before it is where the ramp starts. The first set () after a reset () has no period before: no ramp. */
    void set (const Params& given) noexcept
    {
        Params np = given;
        if (np.classicMix && classicDistortionHasTransport (np.type, np.curve))
            np.os2 = false; // Both measured paths have the same transport at every tier.
        if (np.curve > 0)
            np.type = kCurve;
        if (np.type != p.type)
        {
            adaaState[0] = adaaState[1] = adaa::State();
            if (np.type == kTape || p.type == kTape || np.type == kCurve || p.type == kCurve)
            {
                // A tape drive coefficient and a clip gain have different units.
                primed = false;
                mixRamp.reset();
            }
        }
        if ((np.classicMix && np.curve == kClassicSoftSaturation) != (p.classicMix && p.curve == kClassicSoftSaturation))
        {
            for (auto& o : softSaturation) o = {};
            for (auto& d : dryDelay) d.reset();
        }
        if (np.classicMix != p.classicMix || np.type != p.type)
            for (auto& d : lofiDelay) d.reset();
        if (np.os2 != p.os2)
        {
            adaaState[0] = adaaState[1] = adaa::State();
            for (auto& o : oversampler) o.reset();
            for (auto& d : dryDelay) d.reset();
            for (auto& d : lofiDelay) d.reset();
        }
        if (np.curve != p.curve)
            curveEnv[0] = curveEnv[1] = 0.0f;
        p = np;
        DriveLaw now;
        if (p.type == kTape || p.type == kCurve)
        {
            // The source drive and mix operate on knob positions, including modulation.
            now.u = clamp01 ((p.driveDb + 30.0f) / 60.0f);
            now.g = p.curve == kClassicSoftSaturation ? classicSoftGain (now.u) : 0.5f + 1.5f * now.u;
            now.d = 3.025f / (1.0f + 9.0f * now.u);
        }
        else now = driveLaw (p.driveDb);
        if (p.type == kTape || p.classicMix)
        {
            const float m = std::sin (clamp01 (p.mix) * 0.5f * kPif);
            p.mix = m * m;
        }
        if (p.classicMix && p.classicWetDb != 0.0f)
        {
            if (!wetTrimValid || std::memcmp (&p.classicWetDb, &wetTrimDbKey, 4) != 0)
            {
                wetTrimGain = std::pow (10.0f, p.classicWetDb * 0.05f);
                wetTrimDbKey = p.classicWetDb;
                wetTrimValid = true;
            }
        }
        else wetTrimGain = 1.0f;
        prevLaw = primed ? curLaw : now;
        curLaw = now;
        mixRamp.set (p.mix);
        primed = true;
    }
    void setShaper (const float* yA, const float* IA, const float* yB, const float* IB) noexcept
    {
        shaperA = yA;
        shaperIntA = IA;
        shaperB = yB;
        shaperIntB = IB;
    }
    /** t0 / period: the position of the call in the control period (the gain, the morph and the divisor of the drive are interpolated across it from the period before to this one,
        like the classic wavetable synth law of the EQ); period 0 (a caller without periods): the drive of the last set () at once. */
    void process (float* l, float* r, int n, int t0 = 0, int period = 0) noexcept
    {
        periodNow = period;
        aaOn = (synthyboy::aa::off() & synthyboy::aa::kDistortion) == 0; // the test and benchmark switch, read once per call
        // what a call needs that does not change from sample to sample: the filter coefficients (the cutoff's tan and the reciprocal of the section, only when the filter is in the chain), the
        // blend, the ramp, the DC blocker coefficient (only the types that have one)
        const float rq = clamp01 (p.resonance); // Q = 0.5 + 15.5 r^3, the SVF damping k = R = 1 / Q
        const float k = 1.0f / (0.5f + 15.5f * rq * rq * rq);
        Svf::Coef co = { 0.0f, 0.0f, 0.0f };
        if (p.order != 0)
        {
            if (!filtKeyValid || std::memcmp (&p.cutoff, &filtCutKey, 4) != 0 || std::memcmp (&k, &filtKKey, 4) != 0)
            {
                filtCo = Svf::coefficients (Svf::coefficient (p.cutoff, sampleRate), k);
                filtCutKey = p.cutoff;
                filtKKey = k;
                filtKeyValid = true;
            }
            co = filtCo;
        }
        const float blend = std::clamp (p.blend, 0.0f, 2.0f);
        const bool ramp = period > 0 && (prevLaw.g != curLaw.g || prevLaw.u != curLaw.u || prevLaw.d != curLaw.d); // a still drive: the same values as without the ramp, bit for bit
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        const bool asym = p.type == 6 || p.type == 7 || p.type == 10 || p.type == 11 || p.type == 13;
        float dcA = 0.0f;
        if (asym)
        {
            if (!dcValid || dcFast != fast)
            {
                dcCoef = 1.0f - (fast ? fastmath::exp (-kTwoPif * 10.0f / static_cast<float> (sampleRate)) : std::exp (-kTwoPif * 10.0f / static_cast<float> (sampleRate)));
                dcFast = fast;
                dcValid = true;
            }
            dcA = dcCoef;
        }
        if (p.type == kCurve && p.curve != kClassicSoftSaturation)
            curveDecay = std::pow (10.0f, -kClassicLimiterReleaseDb * 0.05f / (static_cast<float> (sampleRate) * (p.os2 ? 2.0f : 1.0f)));
        float* io[2] = { l, r };
        // the type is a template argument: its law is compiled into the loop (no switch per sample inside the shaper, the ADAA step and the antiderivative)
        switch (p.type)
        {
            case 0: run<0> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 1: run<1> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 2: run<2> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 3: run<3> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 4: run<4> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 5: run<5> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 6: run<6> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 7: run<7> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 8: run<8> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 9: run<9> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 10: run<10> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 11: run<11> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 12: run<12> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case 13: run<13> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case kTape: run<kTape> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            case kCurve: run<kCurve> (io, n, t0, co, k, blend, dcA, ramp, invP); break;
            default: run<-1> (io, n, t0, co, k, blend, dcA, ramp, invP); break; // a type outside 0 .. 13 (the clamp of the drive), as it was
        }
    }

private:
    /** The body of process () for the law T (T < 0: the type of the parameters, looked at per sample). */
    template <int T>
    void run (float* const* io, int n, int t0, const Svf::Coef& co, float k, float blend, float dcA, bool ramp, float invP) noexcept
    {
        const int order = p.order;
        const float mixV = p.mix; // (members: copied, the stores to the output may alias them as far as the compiler knows)
        const bool quadMix = T == kTape || p.classicMix;
        const float wetScale = p.classicMix ? wetTrimGain : 1.0f;
        const bool rampMix = mixRamp.active (periodNow);
        if constexpr (T == kCurve)
        {
            if (p.classicMix && p.curve == kClassicSoftSaturation)
            {
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < n; ++i)
                    {
                        const float x = io[c][i];
                        const float dry = dryDelay[c].pushPop (x, ClassicSoftSaturation4x::kLatency);
                        const float gain = ramp ? lerp (prevLaw.g, curLaw.g, std::min (1.0f, (t0 + i + 1) * invP)) : curLaw.g;
                        const float input = order == 1 ? filt (c, x, co, k, blend) : x;
                        float wet = softSaturation[c].process (input, gain);
                        if (order == 2) wet = filt (c, wet, co, k, blend);
                        const float mix = rampMix ? mixRamp.at (t0, i, invP) : mixV;
                        io[c][i] = dry * (1.0f - mix * mix) + wet * (mix * wetScale);
                    }
                return;
            }
        }
        if (!p.os2)
        {
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < n; ++i)
                {
                    const float dry = io[c][i];
                    float x = dry;
                    float g = curLaw.g, u = curLaw.u, d = curLaw.d;
                    if (ramp)
                    {
                        const float t = std::min (static_cast<float> (t0 + i + 1) * invP, 1.0f);
                        g = prevLaw.g + (curLaw.g - prevLaw.g) * t;
                        u = prevLaw.u + (curLaw.u - prevLaw.u) * t;
                        d = prevLaw.d + (curLaw.d - prevLaw.d) * t;
                    }
                    if (order == 1) x = filt (c, x, co, k, blend);
                    x = applyDc<T> (c, shape<T> (c, x, g, u, d), dcA);
                    if (order == 2) x = filt (c, x, co, k, blend);
                    const float mNow = rampMix ? mixRamp.at (t0, i, invP) : mixV;
                    const float mixed = dry * (1.0f - (quadMix ? mNow * mNow : mNow)) + (p.classicMix ? x * (mNow * wetScale) : x * mNow);
                    if constexpr (T == kDownsampleType)
                        io[c][i] = p.classicMix ? lofiDelay[c].pushPop (mixed, ClassicSoftSaturation4x::kLatency) : mixed;
                    else
                        io[c][i] = mixed;
                }
            return;
        }
        const int type = T >= 0 ? T : p.type;
        const bool lofi = type == 4 || type == 5; // Bit Crush and Down Sample are lo-fi effects on purpose and are delayed without oversampling
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i)
            {
                const float dry = io[c][i];
                const float dryDelayed = dryDelay[c].pushPop (dry);
                float x = dry;
                if (order == 1) x = filt (c, x, co, k, blend);
                if (lofi)
                {
                    float g = curLaw.g, u = curLaw.u, d = curLaw.d;
                    if (ramp)
                    {
                        const float t = std::min (static_cast<float> (t0 + i + 1) * invP, 1.0f);
                        g = prevLaw.g + (curLaw.g - prevLaw.g) * t;
                        u = prevLaw.u + (curLaw.u - prevLaw.u) * t;
                        d = prevLaw.d + (curLaw.d - prevLaw.d) * t;
                    }
                    x = lofiDelay[c].pushPop (shape<T> (c, x, g, u, d));
                }
                else
                {
                    const auto up2 = oversampler[c].up (x);
                    float g0 = curLaw.g, u0 = curLaw.u, d0 = curLaw.d;
                    float g1 = curLaw.g, u1 = curLaw.u, d1 = curLaw.d;
                    if (ramp)
                    {
                        const float t05 = std::min ((static_cast<float> (t0 + i) + 0.5f) * invP, 1.0f);
                        const float t1 = std::min (static_cast<float> (t0 + i + 1) * invP, 1.0f);
                        g0 = prevLaw.g + (curLaw.g - prevLaw.g) * t05;
                        u0 = prevLaw.u + (curLaw.u - prevLaw.u) * t05;
                        d0 = prevLaw.d + (curLaw.d - prevLaw.d) * t05;
                        g1 = prevLaw.g + (curLaw.g - prevLaw.g) * t1;
                        u1 = prevLaw.u + (curLaw.u - prevLaw.u) * t1;
                        d1 = prevLaw.d + (curLaw.d - prevLaw.d) * t1;
                    }
                    const float y0 = shape<T> (c, up2[0], g0, u0, d0);
                    const float y1 = shape<T> (c, up2[1], g1, u1, d1);
                    x = applyDc<T> (c, oversampler[c].down (y0, y1), dcA);
                }
                if (order == 2) x = filt (c, x, co, k, blend);
                const float mNow = rampMix ? mixRamp.at (t0, i, invP) : mixV;
                io[c][i] = dryDelayed * (1.0f - (quadMix ? mNow * mNow : mNow)) + (p.classicMix ? x * (mNow * wetScale) : x * mNow);
            }
    }

    struct Delay15
    {
        std::array<float, 16> buf {};
        int pos = 0;
        void reset() noexcept { buf.fill (0.0f); pos = 0; }
        float pushPop (float x, int latency = kLatency) noexcept
        {
            buf[static_cast<size_t> (pos)] = x;
            const float out = buf[static_cast<size_t> ((pos - latency) & 15)];
            pos = (pos + 1) & 15;
            return out;
        }
    };
    /** What the drive in dB makes of the shaper: the gain, the morph / bit depth position and the divisor of the sample rate and bit laws. */
    struct DriveLaw { float g = 1.0f, u = 0.5f, d = 1.0f; };
    DriveLaw driveLaw (float driveDb) noexcept
    {
        if (driveLawValid && driveLawFast == fast && std::memcmp (&driveDb, &driveLawDbKey, 4) == 0)
            return driveLawCached;
        DriveLaw w;
        w.g = driveDb == 0.0f ? 1.0f : std::pow (10.0f, driveDb * 0.05f);
        w.u = clamp01 ((driveDb + 30.0f) / 60.0f);
        const float dClamped = std::clamp (driveDb, -30.0f, 30.0f);
        if (!fast && dClamped == driveDb)
            w.d = w.g;
        else
            w.d = dClamped == 0.0f ? 1.0f : (fast ? fastmath::pow10 (dClamped * 0.05f) : std::pow (10.0f, dClamped * 0.05f));
        driveLawDbKey = driveDb;
        driveLawFast = fast;
        driveLawCached = w;
        driveLawValid = true;
        return w;
    }
    /** The state variable filter of the effect, with the coefficients of the call (Svf::step is Svf::process with them made once: the same arithmetic). */
    float filt (int c, float x, const Svf::Coef& co, float k, float b) noexcept
    {
        svf[c].step (x, co, k);
        // blend 0 .. 2 : low pass, band pass, high pass (b is the clamped blend)
        return b < 1.0f ? lerp (svf[c].lp, svf[c].bp * k, b) : lerp (svf[c].bp * k, svf[c].hp, b - 1.0f);
    }
    /** The imported Overdrive / Soft Saturation: the peak limiter and the soft saturator of fx_classic_curve.h at the drive fraction u. */
    float curveShape (int c, float x, float u) noexcept
    {
        if (!curveLawValid || std::memcmp (&u, &curveLawU, 4) != 0 || curveLawIndex != p.curve)
        {
            curveLaw = classicCurveLaw (p.curve, u);
            curveLawU = u;
            curveLawIndex = p.curve;
            curveLawValid = true;
        }
        const ClassicCurveLaw& w = curveLaw;
        if (p.curve == kClassicSoftSaturation)
            return classicSoftSaturate (w.S * x);
        float& e = curveEnv[c];
        const float a = std::fabs (x);
        e = flushDenormal (std::max (a, e * curveDecay));
        const float z = w.S * (e > w.T ? w.T / e : 1.0f) * x;
        if (w.N >= kClassicHardN)
            return std::clamp (z, -w.L, w.L);
        const float q = std::fabs (z) / w.L;
        if (q < 1.0e-6f)
            return z;
        const float qn = fast ? fastmath::pow (q, w.N) : std::pow (q, w.N);
        const float den = fast ? fastmath::pow (1.0f + qn, w.invN) : std::pow (1.0f + qn, w.invN);
        return z / den;
    }
    template <int T>
    float shape (int c, float x, float g, float u, float d) noexcept
    {
        if constexpr (T == kCurve)
            return curveShape (c, x, u);
        // v = x * drive
        const int type = T >= 0 ? T : p.type;
        const float v = x * g;
        auto th = [this] (float a) { return fast ? fastmath::tanh (a) : std::tanh (a); };
        auto ex = [this] (float a) { return fast ? fastmath::exp (a) : std::exp (a); };
        float y = std::clamp (v, -1.0f, 1.0f);
        if (aaOn && type >= 0 && type < 32 && ((adaa::kConverted >> type) & 1u) != 0u)
            y = adaa::step (type, adaaState[c], x, g, fast); // first-order ADAA (fx_adaa.h)
        else
        switch (type)
        {
            case 0: y = th (v); break;
            case 1: y = std::clamp (v, -1.0f, 1.0f); break;
            case 2: { const float t = 0.25f * v + 0.75f; y = std::fabs (-4.0f * (t - ffloor (t)) + 2.0f) - 1.0f; break; }
            case 3: { const float t = 0.5f - 0.25f * v; y = fast ? fastmath::sinCycles (t) : std::sin (kTwoPif * (t - ffloor (t))); break; }
            case 4:
            {
                const float qx = d != 0.0f ? v / d : v;
                const float q = std::clamp (u * u, 1.5e-8f, 1.0f);
                y = std::round (qx / q) * q;
                break;
            }
            case 5:
            {
                const float dx = d != 0.0f ? v / d : v;
                const float period = std::max (static_cast<float> (sampleRate) * std::max (0.99f / std::max ((1.0f - u) * (1.0f - u), 1.0e-4f), 1.0f) / 88200.0f, 1.0f);
                holdPhase[c] += 1.0f;
                if (holdPhase[c] >= period) { holdPhase[c] -= period; held[c] = dx; }
                y = held[c];
                break;
            }
            case 6: { const float t = v + 0.3f, a = th (t); y = t == 0.3f ? 0.0f : a - th (0.3f); break; } // exactly 0 at v = 0 (see adaa::naive: a folded th (0.3f) is one ulp off the runtime th (t))
            case 7: { const float vp = std::max (v, 0.0f), vn = std::min (v, 0.0f); y = (1.0f - ex (-vp)) - 0.5f * (1.0f - ex (2.0f * vn)); break; }
            case 8: y = ex (std::min (v, 0.0f)) - ex (-std::max (v, 0.0f)); break;
            case 9: y = th (32.0f * v); break;
            case 10: y = th (std::max (v, 0.0f)) + std::max (std::min (v, 0.0f), -0.5f); break;
            case 11: y = std::fabs (std::clamp (v, -1.0f, 1.0f)); break;
            case kTape:
            {
                // In the native rack's amplitude units the linear section ends at 0.556.
                // Beyond it the measured response folds, including a change of sign on loud chords.
                const float amplitude = std::fabs (v);
                if (u == 0.0f || amplitude <= 0.556f) return v;
                const float phase = 0.733f + (amplitude - 0.556f) * d;
                const float folded = fast ? fastmath::sinCycles (phase / kTwoPif) : std::sin (phase);
                return std::copysign (0.831f, v) * folded;
            }
            case 12:
            case 13:
                y = aaOn ? adaa::stepShaper (type, adaaState[c], x, u, shaperA, shaperIntA, shaperB, shaperIntB) : std::clamp (v, -1.0f, 1.0f);
                break;
            default:
                break; // keep the clamped input for an unknown shaper
        }
        return y;
    }
    template <int T>
    float applyDc (int c, float y, float dcA) noexcept
    {
        const int type = T >= 0 ? T : p.type;
        const bool asym = type == 6 || type == 7 || type == 10 || type == 11 || type == 13;
        if (asym) // 10 Hz DC blocker
        {
            dc[c] += dcA * (y - dc[c]);
            dc[c] = flushDenormal (dc[c]);
            y -= dc[c];
        }
        return y;
    }
    Params p;
    DriveLaw prevLaw, curLaw;
    bool primed = false;
    double sampleRate = 48000.0;
    Svf svf[2];
    HalfBand2x oversampler[2];
    ClassicSoftSaturation4x softSaturation[2];
    Delay15 dryDelay[2];
    Delay15 lofiDelay[2];
    float held[2] = {}, holdPhase[2] = {}, dc[2] = {};
    adaa::State adaaState[2];
    const float* shaperA = nullptr;
    const float* shaperIntA = nullptr;
    const float* shaperB = nullptr;
    const float* shaperIntB = nullptr;
    bool aaOn = true;
    float dcCoef = 0.0f;   // the DC blocker coefficient of the asymmetric laws for the rate and the math form it was made for
    bool dcValid = false, dcFast = false;
    Svf::Coef filtCo { 0.0f, 0.0f, 0.0f };
    float filtCutKey = 0.0f, filtKKey = 0.0f;
    bool filtKeyValid = false;
    DriveLaw driveLawCached;
    float driveLawDbKey = 0.0f;
    bool driveLawValid = false, driveLawFast = false;
    float wetTrimDbKey = 0.0f, wetTrimGain = 1.0f;
    bool wetTrimValid = false;
    int periodNow = 0;
    float curveEnv[2] = {};
    float curveDecay = 0.99f;
    ClassicCurveLaw curveLaw;
    float curveLawU = 0.0f;
    int curveLawIndex = 0;
    bool curveLawValid = false;
    ControlRamp mixRamp;
};

/** A high pass biquad with double precision coefficients and state: the classic Utility high pass reaches down to 1 Hz, where the float coefficients of Biquad (and its 10 Hz floor)
    put the poles on the wrong radius. */
struct BiquadD
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void reset() noexcept { z1 = z2 = 0.0; }
    void copyCoefficients (const BiquadD& o) noexcept { b0 = o.b0; b1 = o.b1; b2 = o.b2; a1 = o.a1; a2 = o.a2; }
    void designHighpass (double hz, double q, double sr) noexcept
    {
        const double w0 = 6.283185307179586 * std::clamp (hz, 0.1, sr * 0.45) / sr;
        const double cs = std::cos (w0), alpha = std::sin (w0) / (2.0 * std::max (q, 0.05));
        const double na0 = 1.0 + alpha;
        b0 = (1.0 + cs) * 0.5 / na0;
        b1 = -(1.0 + cs) / na0;
        b2 = b0;
        a1 = -2.0 * cs / na0;
        a2 = (1.0 - alpha) / na0;
    }
    float process (float x) noexcept
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        if (std::fabs (z1) < 1.0e-30) z1 = 0.0;
        if (std::fabs (z2) < 1.0e-30) z2 = 0.0;
        return static_cast<float> (y);
    }
};

/** Classic Utility signal path: 24 dB/oct Butterworth HPF, 12 dB/oct
    Butterworth LPF, LR4 mono bass crossover, pre-Width Balance, Polarity, and 0..500% Width. */
class ClassicUtility
{
public:
    struct Params
    {
        bool invertL = false, invertR = false;
        bool hpfEnabled = false, lpfEnabled = false, monoBassEnabled = false;
        float hpfFreq = 20.0f, lpfFreq = 20000.0f, monoBassFreq = 120.0f;
        float width = 1.0f, pan = 0.0f, mix = 1.0f;
    };

    void prepare (double sr)
    {
        sampleRate = sr > 8000.0 ? sr : 44100.0;
        reset();
    }

    void reset() noexcept
    {
        for (int c = 0; c < 2; ++c)
        {
            hpf[c][0].reset(); hpf[c][1].reset();
            lpf[c].reset();
        }
        mbHp[0].reset(); mbHp[1].reset();
        lastHpf = lastLpf = lastMb = -1.0f;
        primed = false;
    }

    void set (const Params& np) noexcept
    {
        p = np;
        if (!primed)
        {
            curWidth = std::clamp (p.width, 0.0f, 5.0f);
            curPan = std::clamp (p.pan, -1.0f, 1.0f);
            curMix = clamp01 (p.mix);
            primed = true;
        }
        constexpr float kButterQ = 0.70710678f;
        if (p.hpfEnabled && p.hpfFreq != lastHpf)
        {
            lastHpf = p.hpfFreq;
            hpf[0][0].designHighpass (lastHpf, kButterQ, sampleRate);
            hpf[0][1].copyCoefficients (hpf[0][0]);
            hpf[1][0].copyCoefficients (hpf[0][0]);
            hpf[1][1].copyCoefficients (hpf[0][0]);
        }
        if (p.lpfEnabled && p.lpfFreq != lastLpf)
        {
            lastLpf = p.lpfFreq;
            lpf[0].design (Biquad::lowpass, lastLpf, kButterQ, 0.0f, sampleRate);
            lpf[1].copyCoefficients (lpf[0]);
        }
        if (p.monoBassEnabled && p.monoBassFreq != lastMb)
        {
            lastMb = p.monoBassFreq;
            mbHp[0].design (Biquad::highpass, lastMb, kButterQ, 0.0f, sampleRate);
            mbHp[1].copyCoefficients (mbHp[0]);
        }
    }

    void process (float* l, float* r, int n) noexcept
    {
        if (n <= 0) return;
        const float targetW = std::clamp (p.width, 0.0f, 5.0f);
        const float targetP = std::clamp (p.pan, -1.0f, 1.0f);
        const float targetM = clamp01 (p.mix);
        const float invN = 1.0f / static_cast<float> (n);
        const float stepW = (targetW - curWidth) * invN;
        const float stepP = (targetP - curPan) * invN;
        const float stepM = (targetM - curMix) * invN;

        for (int i = 0; i < n; ++i)
        {
            curWidth += stepW;
            curPan += stepP;
            curMix += stepM;
            const float inL = l[i], inR = r[i];
            float sL = inL, sR = inR;

            if (p.hpfEnabled)
            {
                sL = hpf[0][1].process (hpf[0][0].process (sL));
                sR = hpf[1][1].process (hpf[1][0].process (sR));
            }
            if (p.lpfEnabled)
            {
                sL = lpf[0].process (sL);
                sR = lpf[1].process (sR);
            }
            if (p.monoBassEnabled)
            {
                // the source leaves the mid signal alone and high-passes the side signal (a split into low and high band would rotate the phase of the mid around the crossover, 360 degrees)
                const float mid = 0.5f * (sL + sR);
                const float hiSide = mbHp[1].process (mbHp[0].process (0.5f * (sL - sR)));
                sL = mid + hiSide;
                sR = mid - hiSide;
            }
            // Pan/Balance runs before Polarity and Width in the classic Utility path.
            if (curPan < 0.0f)      sR *= 1.0f + curPan;
            else if (curPan > 0.0f) sL *= 1.0f - curPan;
            if (p.invertL) sL = -sL;
            if (p.invertR) sR = -sR;
            if (curWidth != 1.0f)
            {
                const float mid = 0.5f * (sL + sR);
                const float side = 0.5f * (sL - sR) * curWidth;
                sL = mid + side;
                sR = mid - side;
            }
            l[i] = flushDenormal (inL + (sL - inL) * curMix);
            r[i] = flushDenormal (inR + (sR - inR) * curMix);
        }
        curWidth = targetW; curPan = targetP; curMix = targetM;
    }

private:
    Params p;
    double sampleRate = 44100.0;
    BiquadD hpf[2][2];
    Biquad lpf[2], mbHp[2];
    float lastHpf = -1.0f, lastLpf = -1.0f, lastMb = -1.0f;
    float curWidth = 1.0f, curPan = 0.0f, curMix = 1.0f;
    bool primed = false;
};

} // namespace synth
} // namespace synthyboy

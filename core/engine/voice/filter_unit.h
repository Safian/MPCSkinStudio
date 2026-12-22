// SynthyBoy - engine: a stereo voice filter on top of the classic wavetable synth filter collection (core/filters-extra).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include "../dsp/util.h"
#include "../dsp/simd.h"
#include "classic_filters.h"
#include "classic_filter_drive.h"
#include "synthyboy/filters/filter.h"

namespace synthyboy
{
namespace synth
{
/** The all-pass cutoff of the source phaser over its Freq knob, measured as the cutoff of eight (two, four, six) bilinear one pole all-pass sections at the double rate that
    fits the phase response of the reference (rms 0.1 to 0.5 degrees at every knob value): log2 of the cutoff in Hz at the knob 0, 0.05, .. 1.0. The slope is
    about 136.5 semitones per knob unit up to the knob 0.5 and grows above it. `baseHz` is the generic voice law cutoff of the knob (9.177 Hz .. 22.35 kHz
    over 135 semitones), `hz` the cutoff after key tracking and the voice pan (a shift of the pitch of the knob position by 1 / 136.7655 per semitone, measured at the keys 36 .. 84); the knob position is recovered
    from `baseHz`, shifted, and the table is read with a cubic Hermite interpolation in the logarithm. */
inline float classicPhaserCutoffHz (float baseHz, float hz) noexcept
{
    static constexpr float kLog2Hz[21] = { 2.0561f, 2.6187f, 3.1823f, 3.7489f, 4.3164f, 4.8841f, 5.4548f, 6.0258f, 6.5969f, 7.1689f, 7.7420f,
                                           8.3169f, 8.8944f, 9.4756f, 10.0626f, 10.6595f, 11.2716f, 11.9095f, 12.5938f, 13.3667f, 14.3181f };
    const float knob = std::clamp (12.0f * std::log2 (std::max (baseHz, 1.0e-3f) / 9.177406f) / 135.0f + 12.0f * std::log2 (std::max (hz, 1.0e-3f) / std::max (baseHz, 1.0e-3f)) / 136.7655f, 0.0f, 1.0f) * 20.0f;
    const int i = std::min (19, static_cast<int> (knob));
    const float t = knob - static_cast<float> (i);
    const float p0 = kLog2Hz[std::max (0, i - 1)], p1 = kLog2Hz[i], p2 = kLog2Hz[i + 1], p3 = kLog2Hz[std::min (20, i + 2)];
    const float m1 = i > 0 ? 0.5f * (p2 - p0) : p2 - p1, m2 = i < 19 ? 0.5f * (p3 - p1) : p2 - p1;
    const float t2 = t * t, t3 = t2 * t;
    const float l = (2.0f * t3 - 3.0f * t2 + 1.0f) * p1 + (t3 - 2.0f * t2 + t) * m1 + (-2.0f * t3 + 3.0f * t2) * p2 + (t3 - t2) * m2;
    return std::exp2 (l);
}

/** The FlangeHL delay frequency (1/D) follows MIDI 0 (8.1758 Hz) .. 22050 Hz across knob 0..1 while imported filter#.cutoff uses the 135-semitone + 2 note law. */
inline float classicFlangeCutoffHz (float importedHz) noexcept
{
    const float oct = std::log2 (std::max (1.0f, importedHz) / 9.177406f) * (136.7655f / 135.0f);
    return 8.175799f * std::exp2 (oct);
}

struct FilterSettings
{
    int model = 3, style = 0;
    float cutoffHz = 12000.0f, resonance = 0.2f, drive = 0.0f, blend = 0.0f, mix = 1.0f, var = 0.5f;
    float inputHeadroomDb = 0.0f;          // input trim with reciprocal gain after the wet filter
    float inputDriveScale = 1.0f, inputDriveKnee = 0.0f; // optional input stage before the wet filter
    bool phaserLoopSat = false;           // imported phaser of the voice path: the cubic stage saturates the loop sum (input and feedback), see kClassicPhaserLoopKneeScale
    bool clean = false;
    bool classicImported = false;
    int phaserStages = 0;                 // imported phaser: all-pass sections (2, 4, 6, 8), 0 = the native phaser
    bool phaserNegative = false;
    bool phaserVar = false;               // imported L6 / H6 / HL6 phaser: Var sets the corner of the all-pass branch (the plain Phase types ignore Var)
    bool noSmoothing = false;             // quality.no_smoothing: the classic wavetable synth models' cutoff / resonance smoothing is skipped
    bool fast = false;                    // tier low: cheaper tanh in the classic models
    bool scalarOnly = false;              // measurements (setSavingsOff): the two sides of a classic wavetable synth model run one after the other also where a pair kernel exists
    float cutoffHzR = -1.0f, phaserBaseCutoffHz = -1.0f, level = 1.0f, driveDb = 0.0f, combOffset = 42.0f, formantX = 0.5f, formantY = 0.5f, formantRes = 0.85f, formantSpread = 0.0f, formantTranspose = 0.0f;
};

class FilterUnit
{
public:
    void prepare (double sampleRate, bool allocClassicComb = true, bool allocExtra = true, bool allocExtraDelays = true)
    {
        sr_ = sampleRate;
        if (allocExtra)
            ensureExtra (sampleRate, allocExtraDelays);
        else
        {
            left.reset();
            right.reset();
        }
        cl[0].prepare (sampleRate, allocClassicComb);
        cl[1].prepare (sampleRate, allocClassicComb);
    }

    static bool modelUsesClassicComb (int model) noexcept { return model == 6; }
    static bool modelUsesExtra (int model) noexcept { return model >= filters::kFirstExtraModel; }
    static bool modelStyleUsesExtraDelays (int model, int style) noexcept
    {
        if (model < filters::kFirstExtraModel)
            return false;
        float morph = -1.0f;
        return filters::Filter::needsDelays (typeFor (model, style, 0.0f, morph));
    }

    bool hasClassicComb() const noexcept { return cl[0].hasComb() && cl[1].hasComb(); }
    bool hasExtra() const noexcept { return left != nullptr && right != nullptr; }
    bool hasExtraDelays() const noexcept { return left != nullptr && right != nullptr && left->hasDelays() && right->hasDelays(); }

    void ensureClassicComb()
    {
        cl[0].ensureComb();
        cl[1].ensureComb();
    }
    void adoptClassicComb (int ch, std::vector<float>&& buf) noexcept
    {
        if (ch >= 0 && ch < 2)
            cl[ch].adoptCombStorage (std::move (buf));
    }
    void ensureExtra (double sampleRate, bool allocDelays)
    {
        sr_ = sampleRate;
        if (!left)
        {
            left = std::make_unique<filters::Filter>();
            left->prepare (sampleRate, allocDelays);
        }
        else if (allocDelays)
            left->prepareDelays();
        if (!right)
        {
            right = std::make_unique<filters::Filter>();
            right->prepare (sampleRate, allocDelays);
        }
        else if (allocDelays)
            right->prepareDelays();
    }
    void adoptExtraFilters (std::unique_ptr<filters::Filter>&& l, std::unique_ptr<filters::Filter>&& r) noexcept
    {
        if (!left && !right)
        {
            left = std::move (l);
            right = std::move (r);
        }
    }
    void adoptExtraDelays (int ch, filters::DelayArenaData&& d) noexcept
    {
        if (ch == 0 && left)
            left->adoptDelayArena (std::move (d));
        else if (ch == 1 && right)
            right->adoptDelayArena (std::move (d));
    }

    void reset() noexcept
    {
        if (left)
            left->reset();
        if (right)
            right->reset();
        cl[0].reset();
        cl[1].reset();
        prevP = curP;
        prevPR = curPR;
        sameStartLR = sameEndLR;
        steadyL = steadyR = true; // (a set compared with itself)
        prevMix = curMix;
        prevClean = curClean;
        prevDriveScale = curDriveScale;
        prevDriveKnee = curDriveKnee;
    }

    /** The FilterType of a (model, style) pair; the classic models 0 .. 7 map onto the closest types of the collection. */
    static int typeFor (int model, int style, float blend, float& morph) noexcept
    {
        using filters::FilterType;
        morph = -1.0f;
        if (model >= filters::kFirstExtraModel)
            return filters::extraFilterTypeOf (model, style);
        auto morphing = [&] (FilterType plain12, FilterType plain24)
        {
            if (style == 1)
                return static_cast<int> (plain24);
            if (style <= 0 && blend < 0.01f)
                return static_cast<int> (plain12);
            morph = blend;
            switch (style)
            {
                case 2: return static_cast<int> (FilterType::LNH);
                case 3: return static_cast<int> (FilterType::LPH);
                case 4: return static_cast<int> (FilterType::BPN);
                default: return static_cast<int> (FilterType::LBH);
            }
        };
        switch (model)
        {
            case 0: return morphing (FilterType::MGLow12, FilterType::MGLow24);    // Analog
            case 1: return static_cast<int> (FilterType::MGDirty);                 // Dirty
            case 2: return static_cast<int> (style == 1 ? FilterType::MGLow24 : FilterType::MGLadder); // Ladder
            case 3: return morphing (FilterType::Low12, FilterType::Low24);        // Digital
            case 4: return static_cast<int> (FilterType::AcidLadder);              // Diode
            case 5: return static_cast<int> (style <= 0 ? FilterType::FormantI : (style == 1 ? FilterType::FormantII : FilterType::FormantIII));
            case 6: return static_cast<int> (style <= 0 ? FilterType::CmbL : (style == 1 ? FilterType::CmbH : FilterType::CmbHL));
            case 7: return static_cast<int> (style <= 0 ? FilterType::PhsL : (style == 1 ? FilterType::PhsH : FilterType::PhsHL));
            default: return static_cast<int> (FilterType::Low12);
        }
    }

    void set (const FilterSettings& s, bool fastCutoff = false) noexcept
    {
        prevP = curP;
        prevPR = curPR;
        curP.model = s.model;
        curP.style = s.style;
        curP.cutoffHz = s.cutoffHz;
        curP.res = s.resonance;
        curP.driveDb = s.driveDb;
        curP.blendRaw = s.blend * 2.0f;
        curP.combOffset = s.combOffset;
        curP.fx = s.formantX;
        curP.fy = s.formantY;
        curP.fres = s.formantRes;
        curP.fspread = s.formantSpread;
        curP.ftranspose = s.formantTranspose;
        curP.fast = s.fast;
        curPR = curP;
        if (s.cutoffHzR > 0.0f)
            curPR.cutoffHz = s.cutoffHzR;
        // what process () asks of the parameter sets, decided once here (the comparison is 13 fields; it was made 6 to 8 times per voice, filter and control tick)
        sameStartLR = sameEndLR; // the previous set's two channels: prevP = the old curP, prevPR = the old curPR
        sameEndLR = ClassicFilter::sameParams (curP, curPR);
        steadyL = ClassicFilter::sameParams (prevP, curP);
        steadyR = sameEndLR && sameStartLR ? steadyL : ClassicFilter::sameParams (prevPR, curPR); // (equal sets on both sides: the same answer for both channels)
        classic = s.model < filters::kFirstExtraModel;
        scalarOnly = s.scalarOnly;
        cl[0].scalarLoops = cl[1].scalarLoops = s.scalarOnly;
        prevMix = curMix;
        curMix = clamp01 (s.mix);
        prevClean = curClean;
        const bool fullClean = s.clean && s.model != 5 && s.model != 6; // no clean mode for classic Formant and Comb
        curClean = fullClean ? 1.0f : clamp01 (s.inputHeadroomDb * (1.0f / 24.0f));
        prevDriveScale = curDriveScale;
        prevDriveKnee = curDriveKnee;
        const bool phaserStage = s.classicImported && s.phaserStages > 0;   // the cubic input stage of the imported phaser is inside the filter (at the double rate), not in front of it
        curDriveScale = phaserStage ? 1.0f : s.inputDriveScale;
        curDriveKnee = phaserStage ? 0.0f : s.inputDriveKnee;
        phaserLatency = phaserStage && s.model >= filters::kFirstExtraModel;
        if (classic)
            return;
        if (!left || !right)
            return;
        float morph = -1.0f;
        const int type = typeFor (s.model, s.style, s.blend, morph);
        if (type != left->getType())
        {
            left->setType (type);
            right->setType (type);
        }
        filters::FilterParams p;
        const bool isImportedEms = s.classicImported && type == static_cast<int> (filters::FilterType::EMSLadder);
        const bool isImportedMgLadder = s.classicImported && type == static_cast<int> (filters::FilterType::MGLadder);
        const bool isImportedDirtyMg = s.classicImported && type == static_cast<int> (filters::FilterType::MGDirty);
        const bool isImportedPhaser = s.classicImported && s.phaserStages > 0
                                      && (type == static_cast<int> (filters::FilterType::PhsL)
                                          || type == static_cast<int> (filters::FilterType::PhsH)
                                          || type == static_cast<int> (filters::FilterType::PhsHL));
        const bool isImportedFlgHL = s.classicImported && type == static_cast<int> (filters::FilterType::FlgHL);
        const bool isImportedCombP = s.classicImported && type == static_cast<int> (filters::FilterType::CmbL);
        const float cutoffFloor = isImportedEms ? filters::kMGLow12MinCutoffHz
            : isImportedMgLadder ? 30.0f : (isImportedPhaser || isImportedFlgHL || isImportedCombP) ? 4.0f : filters::minCutoffHz (static_cast<filters::FilterType> (type));
        // the all-pass cutoff of the source phaser is a table over its knob position (the base cutoff before keytrack, then shifted by the keytrack and pan semitones)
        const float warpRefHz = s.phaserBaseCutoffHz > 0.0f ? s.phaserBaseCutoffHz : s.cutoffHz;
        const float cutoffScale = isImportedDirtyMg ? 0.835f : 1.0f;
        auto scaleCutoff = [&] (float hz) noexcept -> float
        {
            const float scaled = isImportedPhaser ? classicPhaserCutoffHz (warpRefHz, hz) : hz * cutoffScale;
            return std::clamp (scaled, cutoffFloor, 20000.0f);
        };
        p.cutoff = scaleCutoff (s.cutoffHz);
        const float res01 = clamp01 (s.resonance);
        p.resonance = isImportedDirtyMg ? res01 * res01 : res01;
        p.drive = clamp01 (s.drive);
        const float var01 = clamp01 (morph >= 0.0f ? morph : s.var);
        p.var = isImportedDirtyMg ? std::max (0.0f, (var01 - 0.5f) * 2.0f) : var01;
        p.blend = clamp01 (s.blend);
        p.mix = clamp01 (s.mix);
        p.jump = s.noSmoothing;
        p.linearLadderFeedback = s.inputDriveKnee > 0.0f && type == static_cast<int> (filters::FilterType::MGLow12);
        p.fastCutoff = fastCutoff || p.linearLadderFeedback;
        p.classicImported = s.classicImported;
        p.phaserStages = isImportedPhaser ? s.phaserStages : 0;
        p.phaserNegative = (isImportedPhaser || isImportedFlgHL || isImportedCombP) && s.phaserNegative;
        p.phaserVar = isImportedPhaser && s.phaserVar;
        p.classicDriveGain = (isImportedEms || isImportedMgLadder || isImportedDirtyMg) ? s.inputDriveScale : 1.0f;
        p.classicDriveKnee = 0.0f;
        p.classicDriveLoopKnee = 0.0f;
        if (isImportedPhaser && s.inputDriveKnee > 0.0f)
        {
            p.classicDriveGain = s.inputDriveScale;
            p.classicDriveKnee = s.inputDriveKnee;
            p.classicDriveLoopKnee = s.phaserLoopSat ? kClassicPhaserLoopKneeScale : 0.0f;
        }
        p.coefHold = s.fast ? 4 : 1; // tier low: the coefficients follow the smoothed cutoff every fourth sample (the memo of the transcendental functions then hits)
        auto continuousRampFrom = [&] (float prevHz, float curHz) noexcept -> float
        {
            if (!p.linearLadderFeedback || s.noSmoothing || prevHz <= 0.0f || curHz <= 0.0f || prevHz == curHz)
                return 0.0f;
            if (std::fabs (std::log2 (curHz / prevHz)) > 1.0f)
                return 0.0f;
            return scaleCutoff (prevHz);
        };
        p.cutoffRampFrom = continuousRampFrom (prevP.cutoffHz, curP.cutoffHz);
        left->setParams (p);
        if (s.cutoffHzR > 0.0f)
        {
            p.cutoff = scaleCutoff (s.cutoffHzR);
            p.cutoffRampFrom = continuousRampFrom (prevPR.cutoffHz, curPR.cutoffHz);
        }
        right->setParams (p);
        trim = 1.0f;
    }

    /** The imported phaser runs its chain at the double rate and so delays its signal by the round trip of the half-band pair; the source phaser has no such latency relative to the dry
        signal. A branch that sums with the output of this filter (its own dry branch, `slot` 0; the output of the filter beside it in the parallel routing, `slot` 1) goes through
        the same round trip, in place. False when this filter is not an imported phaser (then nothing is to be matched). */
    bool hasPhaserLatency() const noexcept { return phaserLatency && left != nullptr && right != nullptr; }
    void matchPhaserLatency (const float* inL, const float* inR, float* outL, float* outR, int n, int slot) noexcept
    {
        left->matchPhaserLatency (inL, outL, n, slot);
        right->matchPhaserLatency (inR, outR, n, slot);
    }

    /** Sets the drawn PZ SVF frequency-response curve on both channels (empty/flat = identity). */
    void setPZCurve (const filters::PZCurvePoint* points, int count) noexcept
    {
        if (left)
            left->setPZCurve (points, count);
        if (right)
            right->setPZCurve (points, count);
    }

    /** Filters a stereo block. Some of the collection's types can run away at extreme settings (resonance and drive at the maximum on loud input): a
        runaway (non finite, or beyond 200) resets the filter and plays silence for that block, everything else is limited to +-16 (+24 dB). */
    void process (const float* inL, const float* inR, float* outL, float* outR, int n, int t0 = 0) noexcept
    {
        processImpl (inL, inR, outL, outR, n, t0, nullptr, nullptr);
    }

    /** Filters a stereo block with instantaneous per-sample cutoff frequencies (Hz) for audio-rate cutoff modulation. */
    void processWithCutoffs (const float* inL, const float* inR, float* outL, float* outR, const float* cutL, const float* cutR, int n, int t0 = 0) noexcept
    {
        processImpl (inL, inR, outL, outR, n, t0, cutL, cutR);
    }

private:
    void processImpl (const float* inL, const float* inR, float* outL, float* outR, int n, int t0, const float* cutL, const float* cutR) noexcept
    {
        if (classic)
        {
            if (cutL != nullptr && cutR != nullptr)
            {
                for (int k = 0; k < n; ++k)
                {
                    ClassicParams pL = curP;
                    ClassicParams pR = curPR;
                    pL.cutoffHz = cutL[k];
                    pR.cutoffHz = cutR[k];
                    cl[0].process (inL + k, outL + k, 1, pL, pL, t0 + k);
                    cl[1].process (inR + k, outR + k, 1, pR, pR, t0 + k);
                }
                simd::clampTo (outL, -16.0f, 16.0f, n);
                simd::clampTo (outR, -16.0f, 16.0f, n);
                return;
            }
            // clean mode: the model sees its input at -24 dB and the +24 dB follow it (the drive saturates less), ramped across the block
            const float invP = 1.0f / static_cast<float> (kControlPeriod);
            float tmpL[kControlPeriod], tmpR[kControlPeriod];
            const bool cleaning = curClean > 0.0f || prevClean > 0.0f;
            const bool steadyClean = (prevClean == curClean);
            const float* srcL = inL;
            const float* srcR = inR;
            if (cleaning)
            {
                if (steadyClean)
                {
                    const float g = cleanIn.get (-24.0f * curClean);
                    for (int k = 0; k < n; ++k)
                    {
                        tmpL[k] = inL[k] * g;
                        tmpR[k] = inR[k] * g;
                    }
                }
                else
                {
                    for (int k = 0; k < n; ++k)
                    {
                        const float c = lerp (prevClean, curClean, static_cast<float> (t0 + k + 1) * invP);
                        const float g = cleanIn.get (-24.0f * c);
                        tmpL[k] = inL[k] * g;
                        tmpR[k] = inR[k] * g;
                    }
                }
                srcL = tmpL;
                srcR = tmpR;
            }
            if (!(steadyL && steadyR && prevP.cutoffHz >= 1.0f && prevPR.cutoffHz >= 1.0f && ClassicFilter::processPairSteady (cl[0], cl[1], srcL, outL, srcR, outR, n, curP, curPR)))
            {
                const bool sameLR = sameStartLR && sameEndLR;
                if (sameLR && ClassicFilter::processRampPair (cl[0], cl[1], srcL, outL, srcR, outR, n, prevP, curP, t0))
                {
                    // done: the two channels ran in one loop with one setup
                }
                else if (sameLR && !scalarOnly)
                {
                    // both channels with the same parameters: one setup per piece for the two (scalarOnly keeps the separate passes below, for the measurements and the tests)
                    ClassicFilter::processTwin (cl[0], cl[1], srcL, outL, srcR, outR, n, prevP, curP, t0, steadyL);
                }
                else
                {
                cl[0].process (srcL, outL, n, prevP, curP, t0);
                // both channels with the same parameters (the pan of the filter is 0): the right one finds the setup the left one just computed (tier low ramps)
                if (sameLR)
                    cl[1].adoptRamp (cl[0]);
                cl[1].process (srcR, outR, n, prevPR, curPR, t0);
                }
            }
            if (!cleaning && prevMix == 1.0f && curMix == 1.0f)
            {
                // no clean gain, no dry mix: the output is only limited (x * 1 = x; lerp (1, 1, t) = 1 so the mix branch is not taken)
                simd::clampTo (outL, -16.0f, 16.0f, n);
                simd::clampTo (outR, -16.0f, 16.0f, n);
                return;
            }
            const float steadyC = (cleaning && steadyClean) ? cleanOut.get (24.0f * curClean) : 1.0f;
            const bool steadyMix = (prevMix == curMix);
            for (int k = 0; k < n; ++k)
            {
                const float t = static_cast<float> (t0 + k + 1) * invP;
                const float c = cleaning ? (steadyClean ? steadyC : cleanOut.get (24.0f * lerp (prevClean, curClean, t))) : 1.0f;
                const float m = steadyMix ? curMix : lerp (prevMix, curMix, t);
                outL[k] = std::clamp (outL[k] * c, -16.0f, 16.0f);
                outR[k] = std::clamp (outR[k] * c, -16.0f, 16.0f);
                if (m < 1.0f)
                {
                    outL[k] = inL[k] + (outL[k] - inL[k]) * m;
                    outR[k] = inR[k] + (outR[k] - inR[k]) * m;
                }
            }
            return;
        }
        if (!left || !right)
        {
            std::fill (outL, outL + n, 0.0f);
            std::fill (outR, outR + n, 0.0f);
            return;
        }
        {
            const bool cleaning = curClean > 0.0f || prevClean > 0.0f;
            const bool steadyClean = (prevClean == curClean);
            const float invP = 1.0f / static_cast<float> (kControlPeriod);
            float tmpL[kControlPeriod], tmpR[kControlPeriod];
            if (cleaning)
            {
                if (curDriveKnee > 0.0f)
                {
                    const float oldScale = prevDriveKnee > 0.0f ? prevDriveScale : curDriveScale;
                    const float oldKnee = prevDriveKnee > 0.0f ? prevDriveKnee : curDriveKnee;
                    if (steadyClean && oldScale == curDriveScale && oldKnee == curDriveKnee)
                    {
                        const float g = cleanIn.get (-24.0f * curClean) * curDriveScale;
                        for (int k = 0; k < n; ++k)
                        {
                            tmpL[k] = g * classicFilterDriveSample (inL[k], curDriveKnee);
                            tmpR[k] = g * classicFilterDriveSample (inR[k], curDriveKnee);
                        }
                    }
                    else
                    {
                        for (int k = 0; k < n; ++k)
                        {
                            const float t = static_cast<float> (t0 + k + 1) * invP;
                            const float g = cleanIn.get (-24.0f * lerp (prevClean, curClean, t)) * lerp (oldScale, curDriveScale, t);
                            const float knee = lerp (oldKnee, curDriveKnee, t);
                            tmpL[k] = g * classicFilterDriveSample (inL[k], knee);
                            tmpR[k] = g * classicFilterDriveSample (inR[k], knee);
                        }
                    }
                }
                else if (steadyClean)
                {
                    const float g = cleanIn.get (-24.0f * curClean);
                    for (int k = 0; k < n; ++k)
                    {
                        tmpL[k] = inL[k] * g;
                        tmpR[k] = inR[k] * g;
                    }
                }
                else
                {
                    for (int k = 0; k < n; ++k)
                    {
                        const float g = cleanIn.get (-24.0f * lerp (prevClean, curClean, static_cast<float> (t0 + k + 1) * invP));
                        tmpL[k] = inL[k] * g;
                        tmpR[k] = inR[k] * g;
                    }
                }
                if (cutL != nullptr && cutR != nullptr)
                {
                    if (scalarOnly)
                    {
                        left->processWithCutoffs (tmpL, outL, cutL, n);
                        right->processWithCutoffs (tmpR, outR, cutR, n);
                    }
                    else
                        filters::Filter::processBothWithCutoffs (*left, *right, tmpL, outL, cutL, tmpR, outR, cutR, n);
                }
                else if (scalarOnly || !filters::Filter::processPair (*left, *right, tmpL, outL, tmpR, outR, n))
                {
                    if (scalarOnly)
                    {
                        left->process (tmpL, outL, n);
                        right->process (tmpR, outR, n);
                    }
                    else
                        filters::Filter::processBoth (*left, *right, tmpL, outL, tmpR, outR, n); // the right side finds the left one's tangents in the shared cache
                }
                if (steadyClean)
                {
                    const float g = cleanOut.get (24.0f * curClean);
                    for (int k = 0; k < n; ++k)
                    {
                        outL[k] *= g;
                        outR[k] *= g;
                    }
                }
                else
                {
                    for (int k = 0; k < n; ++k)
                    {
                        const float g = cleanOut.get (24.0f * lerp (prevClean, curClean, static_cast<float> (t0 + k + 1) * invP));
                        outL[k] *= g;
                        outR[k] *= g;
                    }
                }
            }
            else
            {
                // the two sides in one pass where the collection has a pair kernel for the type (the same samples), else one after the other
                if (cutL != nullptr && cutR != nullptr)
                {
                    if (scalarOnly)
                    {
                        left->processWithCutoffs (inL, outL, cutL, n);
                        right->processWithCutoffs (inR, outR, cutR, n);
                    }
                    else
                        filters::Filter::processBothWithCutoffs (*left, *right, inL, outL, cutL, inR, outR, cutR, n);
                }
                else if (scalarOnly || !filters::Filter::processPair (*left, *right, inL, outL, inR, outR, n))
                {
                    if (scalarOnly)
                    {
                        left->process (inL, outL, n);
                        right->process (inR, outR, n);
                    }
                    else
                        filters::Filter::processBoth (*left, *right, inL, outL, inR, outR, n);
                }
            }
        }
        if (scalarOnly || trim != 1.0f)
        {
            // the loops as they were (measurements: setSavingsOff, kSavingVectorFilters), and the general form for a trim other than 1
            bool runaway = false;
            for (int k = 0; k < n; ++k)
                runaway = runaway || !(std::fabs (outL[k]) < 200.0f) || !(std::fabs (outR[k]) < 200.0f);
            if (runaway)
            {
                runaway_ (outL, outR, n);
                return;
            }
            for (int k = 0; k < n; ++k)
            {
                outL[k] = std::clamp (outL[k] * trim, -16.0f, 16.0f);
                outR[k] = std::clamp (outR[k] * trim, -16.0f, 16.0f);
            }
            return;
        }
        // the same in vector form: the runaway test on the bit patterns (the decision of the loop above for every input), then the limit. After the
        // test every value is finite and below 200 in magnitude, where vmax / vmin give what std::clamp gives (signed zero included), and x * 1 is x.
        if (!simd::allAbsBelow (outL, outR, n, 200.0f))
        {
            runaway_ (outL, outR, n);
            return;
        }
        simd::clampTo (outL, -16.0f, 16.0f, n);
        simd::clampTo (outR, -16.0f, 16.0f, n);
    }

private:
    /** A runaway (a value not finite or beyond 200): the filters are reset and the block is silence. */
    void runaway_ (float* outL, float* outR, int n) noexcept
    {
        if (left)
            left->reset();
        if (right)
            right->reset();
        std::fill (outL, outL + n, 0.0f);
        std::fill (outR, outR + n, 0.0f);
    }

    double sr_ = 48000.0;
    std::unique_ptr<filters::Filter> left, right;
    ClassicFilter cl[2];
    ClassicParams prevP, curP, prevPR, curPR;
    /** dbToGain of the clean mode's gains, remembered for the last argument: the clean setting is 0 or 1, so the argument is the same for every sample of a block that has no switch in it
        (lerp (x, x, t) is x exactly) and the pow runs once for the block instead of once per sample. The same value for the same argument: the output does not change. */
    struct GainMemo
    {
        float arg = std::numeric_limits<float>::quiet_NaN(), gain = 1.0f; // (a NaN is equal to nothing: the first call computes)
        float get (float db) noexcept
        {
            if (!(db == arg))
            {
                arg = db;
                gain = dbToGain (db);
            }
            return gain;
        }
    };
    GainMemo cleanIn, cleanOut;
    bool classic = false, scalarOnly = false, phaserLatency = false;
    bool sameStartLR = true, sameEndLR = true, steadyL = true, steadyR = true; // sameParams of (prevP, prevPR), (curP, curPR), (prevP, curP), (prevPR, curPR): set () decides them once
    float trim = 1.0f;
    float prevDriveScale = 1.0f, curDriveScale = 1.0f, prevDriveKnee = 0.0f, curDriveKnee = 0.0f;
    float prevMix = 1.0f, curMix = 1.0f, prevClean = 0.0f, curClean = 0.0f;
};
} // namespace synth
} // namespace synthyboy

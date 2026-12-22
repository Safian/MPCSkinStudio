// SynthyBoy - core: waveform cycle, sample overview, magnitude spectrum and display data of the engine (see osc_cycle.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "synthyboy/osc_cycle.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "synthyboy/content_state.h"
#include "synthyboy/multisample/multisample.h"
#include "synthyboy/params.h"
#include "synthyboy/sampleosc/sample_data.h"
#include "synthyboy/sampleosc/sample_types.h"
#include "synthyboy/spectral/spectral.h"
#include "dsp/util.h"
#include "osc/content_set.h"
#include "osc/lib_osc.h"
#include "osc/wt_osc.h"
#include "voice/param_index.h"

namespace synthyboy
{
namespace
{
constexpr double kRate = 48000.0;        // the rate the oscillator is run at; one cycle is kSamples samples of it
constexpr int kWarmCycles = 2;           // cycles run before the one that is kept (the oversampling filter, the morph cross-fade)
constexpr int kMaxDisplayPoints = 4096;

float divisionBeats (int idx) noexcept
{
    idx = std::clamp (idx, 0, 23);
    const float whole = 4.0f / static_cast<float> (1 << (idx / 3));
    const int m = idx % 3;
    return whole * (m == 1 ? 2.0f / 3.0f : (m == 2 ? 1.5f : 1.0f));
}

void computeSampleOverview (const sampleosc::SampleView& view, int numPoints, float* outMin, float* outMax) noexcept
{
    const int64_t numFrames = view.numFrames;
    const float* buf = view.channelData != nullptr ? view.channelData[0] : nullptr;
    if (numFrames <= 0 || buf == nullptr || numPoints < 2)
        return;

    for (int px = 0; px < numPoints; ++px)
    {
        const int64_t f0 = (static_cast<int64_t> (px) * numFrames) / numPoints;
        int64_t f1 = (static_cast<int64_t> (px + 1) * numFrames) / numPoints;
        if (f1 <= f0)
            f1 = f0 + 1;
        f1 = std::min (f1, numFrames);

        float minV = buf[f0];
        float maxV = minV;
        for (int64_t i = f0 + 1; i < f1; ++i)
        {
            const float s = buf[i];
            if (s < minV) minV = s;
            if (s > maxV) maxV = s;
        }
        if (!std::isfinite (minV)) minV = 0.0f;
        if (!std::isfinite (maxV)) maxV = 0.0f;

        if (outMax != nullptr)
        {
            outMin[px] = minV;
            outMax[px] = maxV;
        }
        else
        {
            outMin[2 * px] = minV;
            outMin[2 * px + 1] = maxV;
        }
    }
}
} // namespace

struct OscCycle::Impl
{
    Impl()
    {
        osc.prepareMorph();
        L.assign (static_cast<size_t> ((kWarmCycles + 1) * kMaxDisplayPoints + 256 + synth::kControlPeriod), 0.0f);
        R = L;
        specBins.assign (spectral::kBins, 0.0f);
        specFilterGain.assign (spectral::kBins, 1.0f);
        fltX.assign (257, 0.0f);
        fltY.assign (257, 0.0f);
    }

    synth::WtOsc osc;
    synth::Rng rng;
    std::shared_ptr<const synth::ContentSet> set;
    std::vector<float> L, R;

    spectral::Scratch specScratch;
    std::vector<float> specBins;
    std::vector<float> specFilterGain;
    std::vector<float> fltX, fltY;
};

OscCycle::OscCycle() : impl (new Impl) {}
OscCycle::~OscCycle() = default;

void OscCycle::setPreparedContent (std::shared_ptr<const synth::ContentSet> prepared)
{
    impl->set = std::move (prepared);
}

void OscCycle::setContent (const StateContent& content, const IContentStore* store)
{
    impl->set = synth::ContentSet::build (content, store);
}

void OscCycle::readoutIndices (int osc, int out[4]) noexcept
{
    if (out == nullptr)
        return;
    out[0] = out[1] = out[2] = out[3] = -1;
    if (osc < 1 || osc > 4)
        return;
    const synth::OscIdx& oi = synth::paramIndex().osc[osc - 1];
    out[0] = oi.frame;
    out[1] = oi.warpAmount;
    out[2] = oi.warp2Amount;
    out[3] = synth::libKeys (osc - 1).idx[synth::lk_morphAmount];
}

OscCycle::Result OscCycle::computeDisplay (const ParamValues& values, const Request& r,
                                          float* outMin, float* outMax, int numPoints) noexcept
{
    Result res;
    if (outMin == nullptr || numPoints < 2)
    {
        res.kind = Kind::other;
        return res;
    }

    numPoints = std::min (numPoints, kMaxDisplayPoints);
    std::fill (outMin, outMin + numPoints, 0.0f);
    if (outMax != nullptr)
        std::fill (outMax, outMax + numPoints, 0.0f);

    const ParamInfo* table = paramTable();
    auto P = [&] (int i)
    {
        if (i < 0)
            return 0.0f;
        const float x = values.plain[i];
        return std::isfinite (x) ? std::clamp (x, table[i].min, table[i].max) : table[i].def;
    };

    Impl& m = *impl;
    const synth::ContentSet* cs = m.set.get();

    // Noise source (osc 5 = kNoiseSampleOsc)
    if (r.osc == kNoiseSampleOsc)
    {
        const synth::NoiseIdx& ni = synth::paramIndex().noise;
        if (P (ni.on) < 0.5f)
        {
            res.kind = Kind::off;
            return res;
        }
        const int noiseType = std::clamp (static_cast<int> (P (ni.type) + 0.5f), 0, 1);
        const int noiseColour = std::clamp (static_cast<int> (P (ni.sample) + 0.5f), 0, 8);
        res.isNoise = true;
        res.noiseType = noiseType;
        res.noiseColour = noiseColour;

        if (noiseType == 1) // Sample
        {
            const synth::ContentSet::Sample* smp = cs != nullptr ? &cs->sample[4] : nullptr;
            if (smp == nullptr || !smp->valid || !smp->view.isValid())
            {
                res.kind = Kind::noSample;
                return res;
            }
            computeSampleOverview (smp->view, numPoints, outMin, outMax);
            res.start = 0.0f;
            res.end = 1.0f;
            res.loopStart = 0.0f;
            res.loopEnd = 1.0f;
            res.loopOn = P (ni.loop) >= 0.5f;
            res.kind = Kind::sample;
            return res;
        }
        else // Generator ("Noise")
        {
            res.kind = Kind::noise;
            return res;
        }
    }

    if (r.osc < 1 || r.osc > 4)
    {
        res.kind = Kind::other;
        return res;
    }

    const int o = r.osc - 1;
    const synth::OscIdx& oi = synth::paramIndex().osc[o];
    const synth::LibKeys& lk = synth::libKeys (o);

    if (P (oi.on) < 0.5f)
    {
        res.kind = Kind::off;
        return res;
    }

    const int oscType = static_cast<int> (P (oi.type) + 0.5f);

    // 1. Wavetable / Sub oscillator
    if (oscType == kOscTypeWavetable || oscType == kOscTypeSub)
    {
        synth::OscTick t;
        t.active = true;
        const bool isSub = (oscType == kOscTypeSub);
        const int wtChoice = isSub ? kWavetableSub : std::clamp (static_cast<int> (P (oi.wavetable) + 0.5f), 0, kNumWavetableChoices - 1);
        t.wt = wtChoice == kWavetablePresetTable ? (cs != nullptr ? cs->userTable[o].get() : nullptr) : synth::builtinWavetable (wtChoice);
        if (t.wt == nullptr)
            t.wt = synth::builtinWavetable (kWavetableSaw);
        t.morphType = isSub ? synth::kMorphNone : static_cast<int> (P (lk.idx[synth::lk_morphType]) + 0.5f);
        if (t.morphType != synth::kMorphNone && t.wt != nullptr && ! t.wt->spectrumReady())
            t.wt->buildSpectrum();
        const double f0 = kRate / static_cast<double> (numPoints);
        t.semis = static_cast<float> (69.0 + 12.0 * std::log2 (f0 / 440.0));
        auto optPct01 = [&] (const std::optional<float>& opt, int paramIdx) noexcept -> float
        {
            const float raw = (opt && std::isfinite (*opt)) ? *opt : P (paramIdx);
            return synth::clamp01 (raw * 0.01f);
        };
        float frame = optPct01 (r.framePercent, oi.frame);
        if (isSub)
            frame = static_cast<float> (std::clamp (static_cast<int> (std::round (frame * 5.0f)), 0, 5)) * 0.2f;
        t.frameSpread = 0.0f;
        t.level = 1.0f;
        t.pan = t.panRight = 0.0f;
        t.voices = 1;
        t.warp[0] = isSub ? 0 : static_cast<int> (P (oi.warpType) + 0.5f);
        t.warpAmount[0] = isSub ? 0.0f : optPct01 (r.warpAmountPercent[0], oi.warpAmount);
        t.warpPhase[0] = isSub ? 0.0f : P (oi.warpPhase) * (1.0f / 360.0f);
        t.warp[1] = isSub ? 0 : static_cast<int> (P (oi.warp2Type) + 0.5f);
        t.warpAmount[1] = isSub ? 0.0f : optPct01 (r.warpAmountPercent[1], oi.warp2Amount);
        t.warpPhase[1] = isSub ? 0.0f : P (oi.warp2Phase) * (1.0f / 360.0f);
        t.morphAmount = isSub ? 0.0f : optPct01 (r.morphAmountPercent, lk.idx[synth::lk_morphAmount]);
        t.morphSpread = 0.0f;
        t.smooth = ! isSub && P (lk.idx[synth::lk_smooth]) >= 0.5f;
        const int slot = std::clamp (static_cast<int> (P (lk.idx[synth::lk_remapSlot]) + 0.5f), 0, kNumRemapSlots - 1);
        if (! isSub && P (lk.idx[synth::lk_remapOn]) >= 0.5f && cs != nullptr && cs->remap[o][slot].size() == 257)
        {
            const float xx = synth::clamp01 (frame) * 256.0f;
            const int ci = std::min (static_cast<int> (xx), 255);
            frame = synth::clamp01 (synth::lerp (cs->remap[o][slot][static_cast<size_t> (ci)], cs->remap[o][slot][static_cast<size_t> (ci) + 1], xx - static_cast<float> (ci)));
        }
        t.frame = frame;
        t.oversample = false;
        t.lowWarp = false;
        t.lowMorph = false;
        t.fastMath = false;
        t.scalarWarp = false;
        t.shareMorph = false;
        t.remap = nullptr;
        if (! isSub && cs != nullptr && cs->remap[o][slot].size() == 257)
            t.remap = cs->remap[o][slot].data();

        synth::WtOsc& w = m.osc;
        w.clearState();
        w.prepareMorph();
        w.start (0.0f, 0.0f, m.rng);
        const int total = (kWarmCycles + 1) * numPoints + 256;
        bool first = true;
        for (int s = 0; s < total; s += synth::kControlPeriod)
        {
            w.update (t, kRate, m.rng);
            w.updateMorph (kRate, first, nullptr);
            first = false;
            w.render (0, synth::kControlPeriod, m.L.data() + s, m.R.data() + s, nullptr, kRate);
        }
        const bool warped = synth::warpNeedsOversampling (synth::warpFamily (t.warp[0])) || synth::warpNeedsOversampling (synth::warpFamily (t.warp[1]));
        const int delay = warped ? synth::WtOsc::kExactDelay : 0; // the tick above asks for the exact 4x form
        const float* src = m.L.data() + kWarmCycles * numPoints + delay;
        std::copy (src, src + numPoints, outMin);
        for (int i = 0; i < numPoints; ++i)
            if (!std::isfinite (outMin[i]))
                outMin[i] = 0.0f;
        if (outMax != nullptr)
            std::copy (outMin, outMin + numPoints, outMax);
        res.kind = Kind::wavetable;
        return res;
    }

    // Common sample region and loop parameters for sample and granular
    const float start = synth::clamp01 (P (lk.idx[synth::lk_sStart]) * 0.01f);
    const float end = synth::clamp01 (P (lk.idx[synth::lk_sEnd]) * 0.01f);
    float loopLo = synth::clamp01 (P (lk.idx[synth::lk_sLoopStart]) * 0.01f);
    float loopHi = synth::clamp01 (P (lk.idx[synth::lk_sLoopEnd]) * 0.01f);
    if (P (lk.idx[synth::lk_sLoopRelative]) >= 0.5f)
    {
        loopLo = start + loopLo * (end - start);
        loopHi = start + loopHi * (end - start);
    }
    const int lm = static_cast<int> (P (lk.idx[synth::lk_sLoopMode]) + 0.5f);
    const bool loopOn = lm != 0;

    // 2. Sample oscillator
    if (oscType == kOscTypeSample)
    {
        const synth::ContentSet::Sample* smp = cs != nullptr ? &cs->sample[o] : nullptr;
        if (smp == nullptr || !smp->valid || !smp->view.isValid())
        {
            res.kind = Kind::noSample;
            return res;
        }
        computeSampleOverview (smp->view, numPoints, outMin, outMax);
        res.start = start;
        res.end = end;
        res.loopStart = loopLo;
        res.loopEnd = loopHi;
        res.loopOn = loopOn;
        res.kind = Kind::sample;
        return res;
    }

    // 3. Granular oscillator
    if (oscType == kOscTypeGranular)
    {
        const synth::ContentSet::Sample* smp = cs != nullptr ? &cs->sample[o] : nullptr;
        if (smp == nullptr || !smp->valid || !smp->view.isValid())
        {
            res.kind = Kind::noSample;
            return res;
        }
        computeSampleOverview (smp->view, numPoints, outMin, outMax);
        res.start = start;
        res.end = end;
        res.loopStart = loopLo;
        res.loopEnd = loopHi;
        res.loopOn = loopOn;

        const bool manual = P (lk.idx[synth::lk_gManual]) >= 0.5f;
        const float posRel = synth::clamp01 (P (lk.idx[synth::lk_gPosition]) * 0.01f);
        res.grainPosition = manual ? (start + posRel * (end - start)) : start;

        const int lmod = static_cast<int> (P (lk.idx[synth::lk_gLengthMode]) + 0.5f);
        float lengthSec = std::max (P (lk.idx[synth::lk_gLength]), 1.0f) * 0.001f;
        const double bpm = (r.bpm && std::isfinite (*r.bpm) && *r.bpm >= 1.0) ? *r.bpm : 120.0;
        if (lmod == 1) // BPM Sync
            lengthSec = divisionBeats (static_cast<int> (P (lk.idx[synth::lk_gLengthSync]) + 0.5f)) * 60.0f / static_cast<float> (bpm);
        else if (lmod == 2) // Percent
        {
            const int dm = static_cast<int> (P (lk.idx[synth::lk_gDensityMode]) + 0.5f);
            float density = std::clamp (P (lk.idx[synth::lk_gDensity]), 0.1f, 1000.0f);
            if (dm == 1)
                density = static_cast<float> (bpm) / 60.0f / divisionBeats (static_cast<int> (P (lk.idx[synth::lk_gDensitySync]) + 0.5f));
            else if (dm == 2)
                density = std::max (1.0f, P (lk.idx[synth::lk_gDensityGrains])) / std::max (lengthSec, 1.0e-3f);
            density = std::clamp (density, 0.1f, 1000.0f);
            lengthSec = std::max (P (lk.idx[synth::lk_gLengthPercent]), 5.0f) * 0.01f / density;
        }
        lengthSec = std::clamp (lengthSec, 0.001f, 8.0f);
        const double fileSec = (smp->view.sampleRate > 0.0 && smp->view.numFrames > 0) ? static_cast<double> (smp->view.numFrames) / smp->view.sampleRate : 1.0;
        res.grainSize = std::clamp (static_cast<float> (lengthSec / fileSec), 0.0f, 1.0f);

        res.kind = Kind::granular;
        return res;
    }

    // 4. Multisample oscillator
    if (oscType == kOscTypeMultisample)
    {
        if (cs == nullptr || cs->instrument[o] == nullptr || cs->instrument[o]->numPlayable() == 0)
        {
            res.kind = Kind::noSample;
            return res;
        }
        const multisample::Instrument& inst = *cs->instrument[o];
        const int note = std::clamp (r.note, 0, 127);
        const int key = multisample::Instrument::timbreKey (note, std::clamp (P (lk.idx[synth::lk_mTimbre]) * 0.01f, -1.0f, 1.0f));
        int zoneIdx = -1;
        const int numSelected = inst.selectZones (key, 64, 0.0f, 0, inst.switchDefault(), &zoneIdx, 1);
        if (numSelected <= 0 || zoneIdx < 0)
        {
            res.kind = Kind::noSample;
            return res;
        }
        const multisample::Instrument::Zone& z = inst.zone (zoneIdx);
        if (z.sample < 0)
        {
            res.kind = Kind::noSample;
            return res;
        }
        const sampleosc::SampleView* view = inst.view (z.sample);
        if (view == nullptr || !view->isValid())
        {
            res.kind = Kind::noSample;
            return res;
        }
        computeSampleOverview (*view, numPoints, outMin, outMax);
        res.start = z.startFraction;
        res.end = z.endFraction;
        res.loopStart = z.loopStartFraction;
        res.loopEnd = z.loopEndFraction;
        res.loopOn = z.loopType != 0;
        res.kind = Kind::multisample;
        return res;
    }

    // 5. Spectral oscillator
    if (oscType == kOscTypeSpectral)
    {
        const synth::ContentSet::Sample* smp = cs != nullptr ? &cs->sample[o] : nullptr;
        if (smp == nullptr || !smp->valid || !smp->analysis.valid())
        {
            res.kind = Kind::noSample;
            return res;
        }

        const bool manual = P (lk.idx[synth::lk_pManual]) >= 0.5f;
        const float posRel = synth::clamp01 (P (lk.idx[synth::lk_pPosition]) * 0.01f);
        const float frac = manual ? (start + posRel * (end - start)) : start;
        const double frame = frac * static_cast<double> (std::max (smp->analysis.numFrames() - 1, 0));

        spectral::SpectralParams sp;
        sp.hostRate = kRate;
        sp.regionLo = start;
        sp.regionHi = end;
        sp.freqLoHz = std::clamp (P (lk.idx[synth::lk_pFreqLo]), 20.0f, 20000.0f);
        sp.freqHiHz = std::clamp (P (lk.idx[synth::lk_pFreqHi]), 20.0f, 20000.0f);
        sp.bandSmooth = P (lk.idx[synth::lk_pLohiSmooth]) >= 0.5f;
        sp.bandPostWarp = P (lk.idx[synth::lk_pLohiPost]) >= 0.5f;
        sp.freqShiftHz = P (lk.idx[synth::lk_pFreqShift]);

        const float transposeTune = P (oi.transpose) + P (oi.tune) * 0.01f;
        const float noteSemis = static_cast<float> (std::clamp (r.note, 0, 127) - 60) + transposeTune;
        sp.pitchRatio = synth::semitonesToRatio (noteSemis);

        for (int k = 0; k < 2; ++k)
        {
            const int wt = k == 0 ? static_cast<int> (P (oi.warpType) + 0.5f) : static_cast<int> (P (oi.warp2Type) + 0.5f);
            sp.warpType[k] = wt >= kFirstSpectralWarp && wt <= (kFirstSpectralWarp + spectral::kNumSpectralWarps - 1)
                                 ? wt - kFirstSpectralWarp
                                 : -1;
            const auto& optW = r.warpAmountPercent[k];
            const float rawW = (optW && std::isfinite (*optW)) ? *optW : P (k == 0 ? oi.warpAmount : oi.warp2Amount);
            sp.warpAmount[k] = synth::clamp01 (rawW * 0.01f);
            sp.warpVar[k] = synth::clamp01 ((k == 0 ? P (oi.warpPhase) : P (oi.warp2Phase)) * (1.0f / 360.0f));
        }

        // Spectral filter
        const float cut = std::clamp (P (lk.idx[synth::lk_pCut]) * 0.01f, -1.0f, 1.0f);
        const float mix = synth::clamp01 (P (lk.idx[synth::lk_pMix]) * 0.01f);
        const synth::Wavetable* fwt = nullptr;
        if (P (lk.idx[synth::lk_fltUse]) >= 0.5f)
        {
            const int fltTableChoice = std::clamp (static_cast<int> (P (lk.idx[synth::lk_fltTable]) + 0.5f), 0, kNumWavetableChoices - 1);
            fwt = fltTableChoice == kWavetablePresetTable ? (cs != nullptr ? cs->userTable[o].get() : nullptr) : synth::builtinWavetable (fltTableChoice);
        }
        if (fwt != nullptr && fwt->numKeys() > 0)
        {
            const float pos = std::round (synth::clamp01 (P (lk.idx[synth::lk_fltFrame]) * 0.01f) * static_cast<float> (std::max (fwt->numFrames() - 1, 0)) * 256.0f) / 256.0f;
            const synth::Wavetable::KeyPair kp = fwt->locate (pos);
            const float sc = fwt->scale();
            const int16_t* a = fwt->cycle (kp.a, 0);
            const int16_t* b = (fwt->numKeys() > 1 && kp.w > 0.0f) ? fwt->cycle (kp.a + 1, 0) : nullptr;
            if (a != nullptr)
            {
                for (int j = 0; j < 257; ++j)
                {
                    float sum = 0.0f;
                    for (int k = -4; k < 4; ++k)
                    {
                        const int idx = (j * 8 + k + synth::Wavetable::kCycle) % synth::Wavetable::kCycle;
                        const float va = static_cast<float> (a[idx]) * sc;
                        sum += b != nullptr ? synth::lerp (va, static_cast<float> (b[idx]) * sc, kp.w) : va;
                    }
                    m.fltX[static_cast<size_t> (j)] = static_cast<float> (j) / 256.0f;
                    m.fltY[static_cast<size_t> (j)] = synth::clamp01 ((sum * 0.125f + 1.0f) * 0.5f);
                }
                spectral::buildFilterGains (m.specFilterGain.data(), m.fltX.data(), m.fltY.data(), 257, cut, mix, smp->analysis.fileRate() / spectral::kFftSize);
                sp.filterGain = m.specFilterGain.data();
            }
        }
        else if (cs != nullptr && !cs->specFilterX[o].empty() && cs->specFilterX[o].size() == cs->specFilterY[o].size())
        {
            spectral::buildFilterGains (m.specFilterGain.data(), cs->specFilterX[o].data(), cs->specFilterY[o].data(),
                                        static_cast<int> (cs->specFilterX[o].size()), cut, mix, smp->analysis.fileRate() / spectral::kFftSize);
            sp.filterGain = m.specFilterGain.data();
        }

        spectral::computeMagnitudeSpectrum (smp->analysis, sp, frame, m.specBins.data(), m.specScratch);

        const double nyq = 0.5 * kRate;
        const double invHostBinHz = static_cast<double> (spectral::kFftSize) / kRate;
        // Geometric frequency progression (20 Hz .. 20 kHz): replaces 3 * numPoints std::pow calls per display frame with 2 pow calls total.
        const double stepRatio = std::pow (1000.0, 1.0 / static_cast<double> (std::max (numPoints - 1, 1)));
        const double halfStep = std::sqrt (stepRatio);
        const double invHalfStep = 1.0 / halfStep;
        double f = 20.0;

        for (int i = 0; i < numPoints; ++i, f *= stepRatio)
        {
            const double fc = std::min (f, nyq);
            const double fLo = f * invHalfStep;
            const double fHi = f * halfStep;

            const int kLo = std::max (1, static_cast<int> (fLo * invHostBinHz));
            const int kHi = std::min (spectral::kBins - 1, static_cast<int> (std::ceil (fHi * invHostBinHz)));

            float mag = 0.0f;
            for (int k = kLo; k <= kHi; ++k)
                mag = std::max (mag, m.specBins[static_cast<size_t> (k)]);

            if (kLo > kHi || mag == 0.0f)
            {
                const double bin = fc * invHostBinHz;
                const int k = std::clamp (static_cast<int> (bin), 0, spectral::kBins - 2);
                const float u = static_cast<float> (bin - k);
                mag = (1.0f - u) * m.specBins[static_cast<size_t> (k)] + u * m.specBins[static_cast<size_t> (k + 1)];
            }

            const float db = 20.0f * std::log10 (std::max (mag, 1.0e-6f));
            outMin[i] = std::isfinite (db) ? std::clamp (db, -120.0f, 60.0f) : -120.0f;
        }

        if (outMax != nullptr)
            std::copy (outMin, outMin + numPoints, outMax);

        res.kind = Kind::spectral;
        return res;
    }

    res.kind = Kind::other;
    return res;
}

// ---- OscDisplay sibling class implementation ---------------------------------------------------------------------------------

OscDisplay::OscDisplay() : cycle_ (std::make_unique<OscCycle>()) {}
OscDisplay::~OscDisplay() = default;

void OscDisplay::setContent (const StateContent& content, const IContentStore* store)
{
    cycle_->setContent (content, store);
}

void OscDisplay::readoutIndices (int osc, int out[4]) noexcept
{
    OscCycle::readoutIndices (osc, out);
}

OscDisplay::Result OscDisplay::compute (const ParamValues& values, const Request& request,
                                       float* outMin, float* outMax, int numPoints) noexcept
{
    return cycle_->computeDisplay (values, request, outMin, outMax, numPoints);
}

} // namespace synthyboy

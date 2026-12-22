// SynthyBoy - engine: the 13 effect modules as objects (key reading + DSP), shared by instance 0 of the chain and the slots of the instance pool.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <chrono>
#include <cstdarg>
#include <cstdio>

#include "../voice/classic_filter_drive.h"
#include "fx_distortion_table.h"
#include "fx_djmixer.h"
#include "fx_effects.h"
#include "fx_hyper.h"
#include "fx_module.h"
#include "synthyboy/fx/hyper_dimension.h"
#include "synthyboy/fx/utility.h"
#include "bode.h"
#include "convolve.h"
#include "fx_makeup.h"

namespace synthyboy
{
namespace synth
{
// ---------------------------------------------------------------------------------------------------------------------------------- worker
FxWorker& FxWorker::instance()
{
    static FxWorker w;
    return w;
}

FxWorker::FxWorker() : thread ([this] { loop(); }) {}

FxWorker::~FxWorker()
{
    stop.store (true);
    wake.notify();
    if (thread.joinable())
        thread.join();
}

bool FxWorker::submit (Fn fn, void* ctx) noexcept
{
    for (auto& j : jobs)
    {
        int expected = 0;
        if (j.state.compare_exchange_strong (expected, 1))
        {
            j.fn = fn;
            j.ctx = ctx;
            j.state.store (2, std::memory_order_release);
            wake.notify();
            return true;
        }
    }
    return false;
}

void FxWorker::loop()
{
    runHelperThreadStartHook ("sb-fx-job");   // the shell's scheduling class and cores, not those of the thread that first used a Convolve (dsp/helper_thread.h)
    while (!stop.load (std::memory_order_acquire))
    {
        // a submit () that comes while the jobs are being run sets the flag again, so the wait below returns at once: no wake-up is lost, and nothing wakes the thread when there is no work
        for (auto& j : jobs)
            if (j.state.load (std::memory_order_acquire) == 2)
            {
                try
                {
                    j.fn (j.ctx);
                }
                catch (...)
                {
                    // a job cleans up after itself (it resets its own busy flag); nothing may end the helper thread or the host process
                }
                j.state.store (0, std::memory_order_release);
            }
        if (stop.load (std::memory_order_acquire))
            break;
        wake.wait();
    }
}

namespace
{
int K (const char* key) noexcept { return findParamIndex (hashKey (key)); }

// Exact power-of-two reciprocals of { 0, 128 .. 0.0625 } (bit-identical to dividing by beats).
constexpr float kInvDivisionBeats[13] = { 0.0f, 1.0f / 128.0f, 1.0f / 64.0f, 1.0f / 32.0f, 1.0f / 16.0f, 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };
// Exact power-of-two beats for delay/bode/convolve divisions 0 .. 8 (16 / 2^i).
constexpr float kDelayDivBeats[9] = { 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 0.0625f };

inline float delayDivisionBeats (const float* base, int idx) noexcept
{
    if (idx < 0)
        return 1.0f;
    const float v = std::clamp (base[idx], 0.0f, 8.0f);
    const int iv = static_cast<int> (v);
    return (static_cast<float> (iv) == v) ? kDelayDivBeats[iv] : 16.0f / std::exp2 (v);
}

float V (const float* base, const float* delta, int idx) noexcept { return fxValue (base, delta, idx); }
float pct (const float* base, const float* delta, int idx) noexcept { return fxValue (base, delta, idx) * 0.01f; }
int choice (const float* base, int idx) noexcept { return idx >= 0 ? static_cast<int> (base[idx] + 0.5f) : 0; }

/** The loudness models of the modules (FxModule::makeupPower) are cheap but run every control period for a bypassed module: the result is kept while the keys they read are the same. */
template <int N>
struct MakeupCache
{
    float key[N] = {};
    float result = 1.0f;
    bool valid = false;
    bool same (const float (&k)[N]) const noexcept
    {
        if (!valid)
            return false;
        for (int i = 0; i < N; ++i)
            if (key[i] != k[i])
                return false;
        return true;
    }
    float store (const float (&k)[N], float r) noexcept
    {
        for (int i = 0; i < N; ++i)
            key[i] = k[i];
        result = r;
        valid = true;
        return r;
    }
};

float lfoRate (const float* base, const float* delta, int rateIdx, int syncIdx, int divIdx, double bpm) noexcept
{
    const int sync = choice (base, syncIdx);
    if (sync == 0)
        return V (base, delta, rateIdx);
    const float invBeats = kInvDivisionBeats[std::clamp (choice (base, divIdx), 0, 12)];
    const float r = invBeats > 0.0f ? static_cast<float> (bpm / 60.0) * invBeats : 0.0f;
    return sync == 2 ? r * (1.0f / 1.5f) : (sync == 3 ? r * 1.5f : r);
}

/** Aligns an LFO phase (in cycles [0, 1)) to the host song position when sync != 0 and transport/sync changed. */
struct LfoSyncAlign
{
    bool prevSync = false;
    int prevDiv = -1;
    double prevBeats = -1.0;

    void reset() noexcept { prevSync = false; prevDiv = -1; prevBeats = -1.0; }

    template <typename Fx>
    void apply (Fx& fx, const float* base, int syncIdx, int divIdx, double songBeats) noexcept
    {
        const int sync = choice (base, syncIdx);
        if (sync == 0)
        {
            prevSync = false;
            return;
        }
        const int div = std::clamp (choice (base, divIdx), 0, 12);
        if (!prevSync || div != prevDiv || songBeats != prevBeats)
        {
            const double invBeats = static_cast<double> (kInvDivisionBeats[div]);
            const double cyclesPerBeat = sync == 2 ? invBeats * (1.0 / 1.5) : (sync == 3 ? invBeats * 1.5 : invBeats);
            const double cyc = songBeats * cyclesPerBeat;
            fx.setPhase (static_cast<float> (cyc - std::floor (cyc)));
            prevSync = true;
            prevDiv = div;
            prevBeats = songBeats;
        }
    }
};

// ---------------------------------------------------------------------------------------------------------------------------------- chorus
class ChorusModule final : public FxModule
{
public:
    ChorusModule() : FxModule (K ("chorus.level"), K (kClassicMarkers[0].key), kClassicMarkers[0].atLeast)
    {
        mix = K ("chorus.mix"); rate = K ("chorus.rate"); sync = K ("chorus.sync"); division = K ("chorus.division"); depth = K ("chorus.depth");
        feedback = K ("chorus.feedback"); d1 = K ("chorus.delay1"); d2 = K ("chorus.delay2"); voices = K ("chorus.voices");
        cutoff = K ("chorus.filter_cutoff"); spread = K ("chorus.filter_spread"); classicPhase = K ("chorus.classic_phase");
    }
    int moduleIndex() const noexcept override { return 0; }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); syncAlign.reset(); lastPhase = -1.0f; }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        Chorus::Params p;
        const float initial = b[classicPhase];
        p.classic = initial >= 0.0f;
        if (p.classic && initial != lastPhase)
            fx.setPhase (initial / 360.0f);
        lastPhase = initial;
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.rate = lfoRate (b, d, rate, sync, division, f.bpm);
        syncAlign.apply (fx, b, sync, division, f.songBeats);
        p.depth = clamp01 (pct (b, d, depth));
        p.feedback = pct (b, d, feedback);
        p.delay1 = V (b, d, d1) * 0.001f;
        p.delay2 = V (b, d, d2) * 0.001f;
        p.voices = choice (b, voices);
        p.cutoff = V (b, d, cutoff);
        p.spread = clamp01 (pct (b, d, spread));
        fx.fast = f.lowCost;
        fx.scalarLoops = f.scalarLoops;
        fx.set (p);
    }
    void idleAdvance (int n) noexcept override { fx.idle (n); }
    void run (float* l, float* r, int n) noexcept override { fx.rackAwakeSamples = rackAwakeSamples; fx.process (l, r, n, callOffset(), callPeriod()); }

private:
    Chorus fx;
    LfoSyncAlign syncAlign;
    int mix, rate, sync, division, depth, feedback, d1, d2, voices, cutoff, spread, classicPhase;
    float lastPhase = -1.0f;
};

// ---------------------------------------------------------------------------------------------------------------------------------- compressor
class CompressorModule final : public FxModule
{
public:
    CompressorModule() : FxModule (K ("compressor.level"), K (kClassicMarkers[1].key), kClassicMarkers[1].atLeast)
    {
        mix = K ("compressor.mix"); attack = K ("compressor.attack"); release = K ("compressor.release"); bands = K ("compressor.bands");
        xLow = K ("compressor.crossover_low"); xHigh = K ("compressor.crossover_high"); limit = K ("compressor.limit"); limitComp = K ("compressor.limit_latency_comp");
        classicLimit = K ("compressor.classic_limit");
        static const char* names[3] = { "low", "mid", "high" };
        for (int b = 0; b < 3; ++b)
        {
            char key[64];
            const char* suffix[5] = { "lower_threshold", "upper_threshold", "lower_ratio", "upper_ratio", "gain" };
            for (int k = 0; k < 5; ++k)
            {
                std::snprintf (key, sizeof key, "compressor.%s.%s", names[b], suffix[k]);
                band[b][k] = K (key);
            }
        }
    }
    int moduleIndex() const noexcept override { return 1; }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        Compressor::Params p;
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.attack = clamp01 (pct (b, d, attack));
        p.release = clamp01 (pct (b, d, release));
        p.bands = choice (b, bands);
        p.mode = std::clamp (choice (b, limit), 0, 2);
        p.classicLimit = classicLimit >= 0 && b[classicLimit] >= 0.5f;
        p.crossLow = V (b, d, xLow);
        p.crossHigh = std::max (V (b, d, xHigh), p.crossLow * 1.25f);
        for (int i = 0; i < 3; ++i)
        {
            p.band[i].lowerDb = std::clamp (V (b, d, band[i][0]), -120.0f, 12.0f);
            p.band[i].upperDb = std::clamp (V (b, d, band[i][1]), -120.0f, 12.0f);
            p.band[i].lowerRatio = std::clamp (pct (b, d, band[i][2]), -1.0f, 1.0f);
            p.band[i].upperRatio = clamp01 (pct (b, d, band[i][3]));
            p.band[i].gainDb = V (b, d, band[i][4]);
        }
        fx.fast = f.lowCost;
        fx.set (p);
        reported = limitComp < 0 || b[limitComp] >= 0.5f;
    }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n, callOffset(), callPeriod()); }
    int latency() const noexcept override { return fx.latencySamples(); }
    bool latencyReported() const noexcept override { return reported; }

private:
    Compressor fx;
    int mix, attack, release, bands, xLow, xHigh, limit, limitComp, classicLimit, band[3][5];
    bool reported = true;
};

// ---------------------------------------------------------------------------------------------------------------------------------- delay
class DelayModule final : public FxModule
{
public:
    DelayModule() : FxModule (K ("delay.level"), K (kClassicMarkers[2].key), kClassicMarkers[2].atLeast)
    {
        classicMix = K ("delay.classic_mix"); mix = K ("delay.mix"); feedback = K ("delay.feedback"); time = K ("delay.time"); time2 = K ("delay.time2"); sync = K ("delay.sync");
        division = K ("delay.division"); division2 = K ("delay.division2"); style = K ("delay.style"); cutoff = K ("delay.filter_cutoff");
        spread = K ("delay.filter_spread"); offset = K ("delay.offset"); offsetLeft = K ("delay.offset_left"); hq = K ("delay.hq");
    }
    int moduleIndex() const noexcept override { return 2; }
    float flushSeconds() const noexcept override { return 20.0f; } // an echo may come 16 s after the one before (4 s times the offset)
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        Delay::Params p;
        p.classicMix = choice (b, classicMix) != 0;
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.feedback = pct (b, d, feedback);
        const int s = choice (b, sync);
        p.classicFreeTime = s == 0 && p.classicMix;
        if (s == 0)
        {
            p.timeL = V (b, d, time) * 0.001f;
            p.timeR = V (b, d, time2) * 0.001f;
        }
        else
        {
            // 9 divisions from 4 bars to 1/64 note: beats = 16 / 2^i
            const float sc = s == 2 ? 1.5f : (s == 3 ? 2.0f / 3.0f : 1.0f);
            const float spb = 60.0f / static_cast<float> (std::max (f.bpm, 1.0));
            p.timeL = delayDivisionBeats (b, division) * spb * sc;
            p.timeR = delayDivisionBeats (b, division2) * spb * sc;
        }
        p.cutoff = V (b, d, cutoff);
        p.spread = clamp01 (pct (b, d, spread));
        p.style = choice (b, style);
        p.offsetR = offset >= 0 ? V (b, d, offset) : 1.0f;
        p.offsetL = offsetLeft >= 0 ? V (b, d, offsetLeft) : 1.0f;
        p.hq = hq >= 0 && b[hq] >= 0.5f;
        fx.set (p);
    }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n, callOffset(), callPeriod()); }

private:
    Delay fx;
    int classicMix, mix, feedback, time, time2, sync, division, division2, style, cutoff, spread, offset, offsetLeft, hq;
};

// ---------------------------------------------------------------------------------------------------------------------------------- distortion
class DistortionModule final : public FxModule
{
public:
    DistortionModule() : FxModule (K ("distortion.level"), K (kClassicMarkers[3].key), kClassicMarkers[3].atLeast)
    {
        tape = K ("distortion.tape_mode"); type = K ("distortion.type"); drive = K ("distortion.drive"); mix = K ("distortion.mix"); order = K ("distortion.filter_order");
        cutoff = K ("distortion.filter_cutoff"); res = K ("distortion.filter_resonance"); blend = K ("distortion.filter_blend"); keytrack = K ("distortion.filter_keytrack");
        classicMix = K ("distortion.classic_mix"); classicWetTrim = K ("distortion.classic_wet_trim"); curve = K ("distortion.classic_curve");
    }
    int moduleIndex() const noexcept override { return 3; }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        Distortion::Params p;
        p.type = choice (b, type);
        if (p.type == 0 && b[tape] >= 0.5f) p.type = Distortion::kTape;
        p.driveDb = V (b, d, drive);
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.order = choice (b, order);
        const float cutRaw = V (b, d, cutoff);
        const float kt = (p.order != 0 && keytrack >= 0) ? pct (b, d, keytrack) : 0.0f;
        p.cutoff = (kt != 0.0f && f.lastNote != 60.0f) ? cutRaw * std::exp2 (kt * (f.lastNote - 60.0f) * (1.0f / 12.0f)) : cutRaw;
        p.resonance = clamp01 (pct (b, d, res));
        p.blend = clamp01 (pct (b, d, blend)) * 2.0f;
        p.classicMix = classicMix >= 0 && b[classicMix] >= 0.5f;
        p.os2 = f.distOs2; // Distortion::set selects the imported modes with tier-independent transport.
        p.classicWetDb = classicWetTrim >= 0 ? b[classicWetTrim] : 0.0f;
        p.curve = choice (b, curve);
        if (p.curve >= kDistortionTableCurveBase)
        {
            // a table mode of the imported unit: the drive is the source knob on the 60 dB range, after the route; the table gives our drive and the wet gain at that knob
            double ourDrive = 0.0, gainDb = 0.0;
            distortionTableLaw (p.curve - kDistortionTableCurveBase, (static_cast<double> (p.driveDb) + 30.0) / 0.6, ourDrive, gainDb);
            p.driveDb = static_cast<float> (ourDrive);
            p.classicWetDb = static_cast<float> (gainDb);
            p.curve = 0;
        }
        fx.fast = f.lowCost;
        if (f.content != nullptr)
        {
            const auto& c0 = f.content->shaper[0];
            const auto& i0 = f.content->shaperInt[0];
            const auto& c1 = f.content->shaper[1];
            const auto& i1 = f.content->shaperInt[1];
            fx.setShaper (c0.empty() ? nullptr : c0.data(),
                          i0.empty() ? nullptr : i0.data(),
                          c1.empty() ? nullptr : c1.data(),
                          i1.empty() ? nullptr : i1.data());
        }
        else
            fx.setShaper (nullptr, nullptr, nullptr, nullptr);
        fx.set (p);
        curveTrim = p.curve > 0;
    }
    void run (float* l, float* r, int n) noexcept override
    {
        // the measured curves are in the level of the source's rack input, which is kClassicCurveRackDb above the level of this rack's input
        if (curveTrim)
            for (int i = 0; i < n; ++i)
            {
                l[i] *= kClassicCurveRackGain;
                r[i] *= kClassicCurveRackGain;
            }
        fx.process (l, r, n, callOffset(), callPeriod());
        if (curveTrim)
            for (int i = 0; i < n; ++i)
            {
                l[i] /= kClassicCurveRackGain;
                r[i] /= kClassicCurveRackGain;
            }
    }
    int latency() const noexcept override { return fx.latencySamples(); }

private:
    Distortion fx;
    int type, tape, drive, mix, order, cutoff, res, blend, keytrack, classicMix, classicWetTrim, curve;
    bool curveTrim = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------- EQ
class EqModule final : public FxModule
{
public:
    EqModule() : FxModule (K ("eq.level"), K (kClassicMarkers[4].key), kClassicMarkers[4].atLeast)
    {
        static const char* names[3] = { "low", "mid", "high" };
        for (int b = 0; b < 3; ++b)
        {
            char key[64];
            const char* suffix[4] = { "mode", "cutoff", "gain", "resonance" };
            for (int k = 0; k < 4; ++k)
            {
                std::snprintf (key, sizeof key, "eq.%s.%s", names[b], suffix[k]);
                band[b][k] = K (key);
            }
        }
        mid2[0] = K ("eq.mid2.mode"); mid2[1] = K ("eq.mid2.cutoff"); mid2[2] = K ("eq.mid2.gain"); mid2[3] = K ("eq.mid2.resonance");
        law = K ("eq.law");
    }
    int moduleIndex() const noexcept override { return 4; }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); }
    void configure (const FxFrame&, const float* b, const float* d) noexcept override
    {
        Equalizer::Params p;
        Equalizer::Band* bands[3] = { &p.low, &p.mid, &p.high };
        for (int i = 0; i < 3; ++i)
        {
            bands[i]->mode = choice (b, band[i][0]);
            bands[i]->hz = V (b, d, band[i][1]);
            bands[i]->gainDb = V (b, d, band[i][2]);
            bands[i]->res = clamp01 (pct (b, d, band[i][3]));
        }
        p.mid2.mode = choice (b, mid2[0]);
        p.mid2.hz = V (b, d, mid2[1]);
        p.mid2.gainDb = V (b, d, mid2[2]);
        p.mid2.res = clamp01 (pct (b, d, mid2[3]));
        p.law = choice (b, law);
        fx.set (p);
    }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n, callOffset(), callPeriod()); }

private:
    Equalizer fx;
    int band[3][4], mid2[4], law;
};

// ---------------------------------------------------------------------------------------------------------------------------------- FX filter
class FilterModule final : public FxModule
{
public:
    FilterModule() : FxModule (K ("fxfilter.level"), K (kClassicMarkers[5].key), kClassicMarkers[5].atLeast)
    {
        model = K ("fxfilter.model"); style = K ("fxfilter.style"); cutoff = K ("fxfilter.cutoff"); res = K ("fxfilter.resonance"); drive = K ("fxfilter.drive");
        blend = K ("fxfilter.blend"); mix = K ("fxfilter.mix"); var = K ("fxfilter.var");
        keytrack = K ("fxfilter.keytrack"); pan = K ("fxfilter.pan"); combOffset = K ("fxfilter.comb_offset"); formantX = K ("fxfilter.formant.x");
        formantY = K ("fxfilter.formant.y"); formantRes = K ("fxfilter.formant.resonance"); formantSpread = K ("fxfilter.formant.spread");
        formantTranspose = K ("fxfilter.formant.transpose"); cleanMode = K ("fxfilter.clean_mode");
        classicMix = K ("fxfilter.classic_mix");
    }
    int moduleIndex() const noexcept override { return 5; }
    void prepare (double sr) override { fx.prepare (sr); allpasses.prepare (sr); }
    void reset() noexcept override
    {
        fx.reset();
        allpasses.reset();
        useClassicAllpasses = false;
        useClassicRingMod = false;
        ringMod = {};
        wetGainRamp.reset();
        dryGainRamp.reset();
        low6Left = {};
        low6Right = {};
        ladderLeft = {};
        ladderRight = {};
        useClassicLow6 = false;
        useClassicLadderMg = false;
        highLeft = {};
        highRight = {};
        useClassicHigh12 = false;
        useClassicDj = false;
        djLeft = {};
        djRight = {};
        djKnobRamp[0].reset();
        djKnobRamp[1].reset();
    }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        FilterSettings s;
        s.noSmoothing = f.noSmoothing;
        s.fast = f.lowCost;
        s.scalarOnly = f.scalarLoops;
        s.model = choice (b, model);
        s.style = choice (b, style);
        s.cutoffHz = V (b, d, cutoff);
        // the keys the voice filters have as well: key tracking follows the last played note (relative to 60), pan moves the two channels'
        // cutoffs in opposite directions (+-100 % = +-12 semitones), the model settings, clean mode. At their defaults (0, 0, 42, 50, 50, 85, 0, 0, off) nothing changes.
        const float kt = V (b, d, keytrack);
        if (kt != 0.0f)
            s.cutoffHz *= semitonesToRatio ((f.lastNote - 60.0f) * kt * 0.01f);
        const float centreHz = s.cutoffHz;   // the imported Ring Mod carrier ignores Pan: one carrier for both channels at the Freq knob
        const float panShift = V (b, d, pan) * 0.01f;
        if (panShift != 0.0f)
        {
            s.cutoffHzR = s.cutoffHz * std::exp2 (panShift);
            s.cutoffHz *= std::exp2 (-panShift);
        }
        s.clean = cleanMode >= 0 && b[cleanMode] >= 0.5f;
        s.combOffset = V (b, d, combOffset);
        s.formantX = pct (b, d, formantX);
        s.formantY = pct (b, d, formantY);
        s.formantRes = pct (b, d, formantRes);
        s.formantSpread = pct (b, d, formantSpread);
        s.formantTranspose = V (b, d, formantTranspose);
        s.resonance = pct (b, d, res);
        useClassicMix = classicMix >= 0 && b[classicMix] >= 0.5f;
        const float drvDb = V (b, d, drive);
        if (useClassicMix && !s.clean)
        {
            const auto classicDrive = classicFilterDryDrive (drvDb * 5.0f);
            s.drive = 0.0f;
            s.driveDb = 0.0f;
            s.inputHeadroomDb = kClassicMgLow12WetHeadroomDb;
            s.inputDriveScale = classicDrive.gain / classicDrive.knee;
            s.inputDriveKnee = classicDrive.knee;
        }
        else
        {
            s.drive = drvDb * (1.0f / 20.0f);
            s.driveDb = drvDb; // the classic models (0 .. 7) read the drive in dB (the voice filters set both)
        }
        s.blend = pct (b, d, blend);
        s.mix = 1.0f;
        s.var = pct (b, d, var);
        if (f.content != nullptr)
        {
            const auto& fc = f.content->filterCurve[2];
            fx.setPZCurve (fc.empty() ? nullptr : fc.data(), static_cast<int> (fc.size()));
        }
        else
            fx.setPZCurve (nullptr, 0);
        fx.set (s);
        wetGain = wetMix (clamp01 (pct (b, d, mix)));
        // The imported Mg Low 6 (the default FX filter) keeps more passband under resonance than the native filter: at Reso 5 / 10 / 20 / 40 / 70 / 100 percent the source passband is 0.79 / 1.52 / 2.79 / 4.89 /
        // 7.48 / 9.77 dB above ours, so the wet signal gets 1 + 0.01766 R + 3.1e-5 R^2 (R in percent; fitted, no mechanism).
        // The source passband of its 12 / 18 / 24 dB filters (not the 6 dB ones) falls by 1 / (1 + 0.04 R) with the resonance R in percent (noise probes at Reso 10 / 25 / 50 / 100: -2.93 / -6.02 / -9.55 / -13.98 dB
        // on every Low and High 12 / 18 / 24 and Mg 12 / 18 / 24 type, exact to 0.02 dB). The Mg 12 and High 12 of ours already do it; the other Low / High types of ours keep their passband, so the wet signal gets the
        // factor.
        low6ResonanceGain = 1.0f;
        if (useClassicMix && !s.clean)
        {
            const int ft = filters::extraFilterTypeOf (s.model, s.style);
            const float r = s.resonance * 100.0f;
            using FT = filters::FilterType;
            if (ft == static_cast<int> (FT::MGLow6))
                low6ResonanceGain = 1.0f + 0.01766f * r + 3.1e-5f * r * r;
            else if (ft == static_cast<int> (FT::Low12) || ft == static_cast<int> (FT::Low18) || ft == static_cast<int> (FT::Low24)
                     || ft == static_cast<int> (FT::High18) || ft == static_cast<int> (FT::High24))
                low6ResonanceGain = 1.0f / (1.0f + 0.04f * r);
        }
        const bool nextClassicLow6 = useClassicMix && s.clean && drvDb == 0.0f
            && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::Low6);
        const bool nextClassicLadderMg = useClassicMix
            && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::MGLadder);
        if (nextClassicLow6 != useClassicLow6)
        {
            low6Left = {};
            low6Right = {};
            if (!nextClassicLow6 && !nextClassicLadderMg)
                fx.reset();
            useClassicLow6 = nextClassicLow6;
        }
        const bool nextClassicHigh12 = useClassicMix && drvDb == 0.0f
            && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::High12);
        if (nextClassicHigh12 != useClassicHigh12)
        {
            highLeft = {};
            highRight = {};
            if (!nextClassicHigh12 && !useClassicLow6 && !useClassicLadderMg)
                fx.reset();
            useClassicHigh12 = nextClassicHigh12;
        }
        if (nextClassicLadderMg != useClassicLadderMg)
        {
            ladderLeft = {};
            ladderRight = {};
            if (!nextClassicLadderMg && !nextClassicLow6)
                fx.reset();
            useClassicLadderMg = nextClassicLadderMg;
        }
        const bool nextClassicAllpasses = useClassicMix
            && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::Allpasses);
        if (nextClassicAllpasses != useClassicAllpasses)
        {
            allpasses.reset();
            if (!nextClassicAllpasses && !useClassicLow6 && !useClassicLadderMg)
                fx.reset();
            useClassicAllpasses = nextClassicAllpasses;
        }
        useClassicRingMod = useClassicMix && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::RingMod);
        // The imported DJ Mixer: one measured second order section per knob position (fx_djmixer.h); recover the knob position from the stored cutoff.
        const bool nextClassicDj = useClassicMix && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::DJMixerXfer);
        if (nextClassicDj != useClassicDj)
        {
            djLeft = {};
            djRight = {};
            djKnobRamp[0].reset();
            djKnobRamp[1].reset();
            useClassicDj = nextClassicDj;
        }
        if (useClassicDj)
        {
            const auto knobOf = [] (float hz) { return std::clamp ((12.0f * std::log2 (std::max (hz, 1.0f) / 440.0f) + 69.0f) / 135.0f, 0.0f, 1.0f); };
            djRate = f.sampleRate;
            djReso = s.resonance;
            djKnobRamp[0].set (knobOf (centreHz));   // the Stereo knob does not move the two channels of the source
            djKnobRamp[1].set (knobOf (centreHz));
            djSection[0] = djMixerSection (djKnobRamp[0].cur, djReso, djRate);
            djSection[1] = djMixerSection (djKnobRamp[1].cur, djReso, djRate);
        }
        ringRate = f.sampleRate;
        ringHz = centreHz;
        ringDriveGain = ClassicRingMod::driveGain (drvDb);
        if (useClassicAllpasses)
            allpasses.set (s.cutoffHz, s.cutoffHzR > 0.0f ? s.cutoffHzR : s.cutoffHz, f.sampleRate);
        if (useClassicLow6)
        {
            low6Left.set (s.cutoffHz, f.sampleRate);
            low6Right.set (s.cutoffHzR > 0.0f ? s.cutoffHzR : s.cutoffHz, f.sampleRate);
        }
        if (useClassicHigh12)
        {
            highLeft.set (s.cutoffHz, s.resonance, f.sampleRate);
            highRight.set (s.cutoffHzR > 0.0f ? s.cutoffHzR : s.cutoffHz, s.resonance, f.sampleRate);
        }
        if (useClassicLadderMg)
        {
            ladderLeft.set (s.cutoffHz, s.resonance, drvDb, f.sampleRate, s.noSmoothing);
            ladderRight.set (s.cutoffHzR > 0.0f ? s.cutoffHzR : s.cutoffHz, s.resonance, drvDb, f.sampleRate, s.noSmoothing);
        }
        if (useClassicMix)
        {
            const float amplitude = std::sin (wetGain * 1.57079632679f);
            wetGain = amplitude * amplitude;
        }
        dryGain = 1.0f - (useClassicMix ? wetGain * wetGain : wetGain);
        wetGainRamp.set (wetGain);
        dryGainRamp.set (dryGain);
    }
    void run (float* l, float* r, int n) noexcept override
    {
        float wl[kControlPeriod], wr[kControlPeriod];
        const int t0Base = callOffset();
        const int period = callPeriod();
        const bool rampMix = wetGainRamp.active (period) || (useClassicMix && dryGainRamp.active (period));
        const float invP = 1.0f / static_cast<float> (std::max (period, 1));
        for (int pos = 0; pos < n;)
        {
            const int chunk = std::min (n - pos, kControlPeriod);
            if (useClassicDj)
            {
                const bool moving = djKnobRamp[0].active (period) || djKnobRamp[1].active (period);
                for (int i = 0; i < chunk; ++i)
                {
                    if (moving && (i & 15) == 0)
                    {
                        djSection[0] = djMixerSection (djKnobRamp[0].at (t0Base + pos, i, invP), djReso, djRate);
                        djSection[1] = djMixerSection (djKnobRamp[1].at (t0Base + pos, i, invP), djReso, djRate);
                    }
                    wl[i] = djLeft.process (l[pos + i], djSection[0]);
                    wr[i] = djRight.process (r[pos + i], djSection[1]);
                }
            }
            else if (useClassicAllpasses)
                allpasses.process (l + pos, r + pos, wl, wr, chunk, t0Base + pos, invP, period);
            else if (useClassicRingMod)
                ringMod.process (l + pos, r + pos, wl, wr, chunk, ringHz, ringDriveGain, ringRate, rackAwakeSamples - pos);
            else if (useClassicLow6)
            {
                low6Left.process (l + pos, wl, chunk, t0Base + pos, invP, period);
                low6Right.process (r + pos, wr, chunk, t0Base + pos, invP, period);
            }
            else if (useClassicHigh12)
            {
                highLeft.process (l + pos, wl, chunk, t0Base + pos, invP, period);
                highRight.process (r + pos, wr, chunk, t0Base + pos, invP, period);
            }
            else if (useClassicLadderMg)
            {
                ladderLeft.process (l + pos, wl, chunk, t0Base + pos, invP, period);
                ladderRight.process (r + pos, wr, chunk, t0Base + pos, invP, period);
            }
            else
            {
                fx.process (l + pos, r + pos, wl, wr, chunk, (t0Base + pos) % kControlPeriod);
                if (low6ResonanceGain != 1.0f)
                    for (int i = 0; i < chunk; ++i)
                    {
                        wl[i] *= low6ResonanceGain;
                        wr[i] *= low6ResonanceGain;
                    }
            }
            if (useClassicMix)
                for (int i = 0; i < chunk; ++i)
                {
                    const float w = rampMix ? wetGainRamp.at (t0Base + pos, i, invP) : wetGain;
                    const float dry = rampMix ? dryGainRamp.at (t0Base + pos, i, invP) : dryGain;
                    l[pos + i] = l[pos + i] * dry + wl[i] * w;
                    r[pos + i] = r[pos + i] * dry + wr[i] * w;
                }
            else if (!rampMix && wetGain == 1.0f)
            {
                std::copy (wl, wl + chunk, l + pos);
                std::copy (wr, wr + chunk, r + pos);
            }
            else if (!rampMix)
                for (int i = 0; i < chunk; ++i) // the filters mix linearly
                {
                    l[pos + i] = l[pos + i] + (wl[i] - l[pos + i]) * wetGain;
                    r[pos + i] = r[pos + i] + (wr[i] - r[pos + i]) * wetGain;
                }
            else
                for (int i = 0; i < chunk; ++i)
                {
                    const float w = wetGainRamp.at (t0Base + pos, i, invP);
                    l[pos + i] = l[pos + i] + (wl[i] - l[pos + i]) * w;
                    r[pos + i] = r[pos + i] + (wr[i] - r[pos + i]) * w;
                }
            pos += chunk;
        }
    }

private:
    /** Imported Ring Mod: the carrier is a sine whose amplitude grows with the accumulated carrier phase, G y / sqrt (1 + y^2) with y = y0 exp (phase / 20), and which stands still while the input is
     *  silent. The carrier starts at phase kPhase0 and the module restarts from there only with reset (). */
    struct ClassicRingMod
    {
        static constexpr float kGain = 1.0307f;       // the settled carrier amplitude
        static constexpr float kStartGrowth = 0.02663f; // y0
        static constexpr float kPhasePerE = 20.0f;      // carrier radians per e-fold of y
        static constexpr float kPhase0 = 0.82f;         // the carrier sine starts at this phase
        static constexpr float kDriveLinearDbPerPercent = 0.345f; // the carrier gain in dB against the drive in percent: 0.345 d - 0.00145 d^2
        static constexpr float kDriveQuadDb = 0.00145f;
        /** The drive knob is 0 .. 20 dB in the module (5 per cent per dB). */
        static float driveGain (float driveDbPlain) noexcept
        {
            const float percent = driveDbPlain * 5.0f;
            return std::pow (10.0f, (kDriveLinearDbPerPercent * percent - kDriveQuadDb * percent * percent) * 0.05f);
        }
        double phase = 0.0;
        int hold = 0;

        void process (const float* inL, const float* inR, float* outL, float* outR, int n, float hz, float driveGain, double rate, int rackAwakeSamples) noexcept
        {
            const double inc = 6.283185307179586 * static_cast<double> (hz) / rate;
            const int holdSamples = static_cast<int> (kRackHoldSec * static_cast<float> (rate));
            for (int i = 0; i < n; ++i)
            {
                if (std::max (std::fabs (inL[i]), std::fabs (inR[i])) > kRackRestLevel || i < rackAwakeSamples) hold = holdSamples;
                if (hold > 0)
                {
                    --hold;
                    phase += inc;
                }
                const float y = kStartGrowth * std::exp (static_cast<float> (phase) * (1.0f / kPhasePerE));
                const float carrier = driveGain * kGain * y / std::sqrt (1.0f + y * y) * std::sin (static_cast<float> (std::fmod (phase, 6.283185307179586)) + kPhase0);
                outL[i] = inL[i] * carrier;
                outR[i] = inR[i] * carrier;
            }
        }
    };

    struct ClassicLow6
    {
        float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, lastCutoff = 0.0f;
        double lastRate = 0.0;
        ControlRamp coefficient;

        void set (float hz, double rate) noexcept
        {
            float next = coefficient.cur;
            if (hz != lastCutoff || rate != lastRate)
            {
                const float sourcePosition = (12.0f * std::log2 (std::max (hz, 1.0f) / 440.0f) + 67.0f) / 135.0f;
                const float sourceHz = 440.0f * std::exp2 ((136.782f * sourcePosition - 69.0f) / 12.0f);
                next = std::min (1.0f, sourceHz * static_cast<float> (3.14159265359 / rate));
                lastCutoff = hz;
                lastRate = rate;
            }
            coefficient.set (next);
        }

        void process (const float* input, float* output, int n, int t0, float invP, int period) noexcept
        {
            const bool changing = coefficient.active (period);
            for (int i = 0; i < n; ++i)
            {
                // Measured three input taps and one feedback pole at the host rate.
                const float p = changing ? coefficient.at (t0, i, invP) : coefficient.cur;
                const float r = 1.0f - p;
                const float x = input[i];
                y1 = flushDenormal (p * 0.25f * (x + 3.0f * (1.0f + r) * x1 + r * x2) + r * r * y1);
                output[i] = y1;
                x2 = x1;
                x1 = x;
            }
        }
    };

    // 2x-oversampled 4-pole ladder for the imported LadderMg FX filter: linear drive gain (no pre-filter cubic clip),
    // source 136.782-st cutoff scale, and (1 + k) passband compensation.
    struct ClassicLadderMg
    {
        float s[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float lastCutoff = 0.0f, lastRes = -1.0f, lastDrv = -1.0f;
        double lastRate = 0.0;
        ControlRamp gRamp, kRamp, gainRamp;

        void set (float hz, float res, float drvDb, double rate, bool jump) noexcept
        {
            if (jump)
            {
                gRamp.reset();
                kRamp.reset();
                gainRamp.reset();
            }
            float nextG = gRamp.cur;
            if (hz != lastCutoff || rate != lastRate)
            {
                const float sourcePosition = std::max (0.0f, (12.0f * std::log2 (std::max (hz, 1.0f) / 440.0f) + 69.0f) / 135.0f);
                const float sourceHz = 440.0f * std::exp2 ((136.782f * sourcePosition - 69.0f) / 12.0f);
                const float overRate = 2.0f * static_cast<float> (std::max (rate, 1.0));
                nextG = std::tan (kPif * std::min (sourceHz, 0.49f * overRate) / overRate);
                lastCutoff = hz;
                lastRate = rate;
            }
            float nextK = kRamp.cur;
            if (res != lastRes)
            {
                const float r = clamp01 (res);
                nextK = 3.92f * r;
                lastRes = res;
            }
            float nextGain = gainRamp.cur;
            if (drvDb != lastDrv)
            {
                nextGain = 0.799f * classicFilterDryDrive (drvDb * 5.0f).gain;
                lastDrv = drvDb;
            }
            gRamp.set (nextG);
            kRamp.set (nextK);
            gainRamp.set (nextGain);
        }

        void process (const float* input, float* output, int n, int t0, float invP, int period) noexcept
        {
            const bool changing = gRamp.active (period) || kRamp.active (period) || gainRamp.active (period);
            for (int i = 0; i < n; ++i)
            {
                const float g = changing ? gRamp.at (t0, i, invP) : gRamp.cur;
                const float k = changing ? kRamp.at (t0, i, invP) : kRamp.cur;
                const float gain = changing ? gainRamp.at (t0, i, invP) : gainRamp.cur;
                const float G = g / (1.0f + g);
                const float G0 = 1.0f / (1.0f + g);
                const float G2 = G * G, G3 = G2 * G, G4 = G3 * G;
                const float inScaled = input[i] * gain;
                const float denom = 1.0f + k * G4;
                float y4 = 0.0f;
                for (int sub = 0; sub < 2; ++sub)
                {
                    const float S = G0 * (G3 * s[0] + G2 * s[1] + G * s[2] + s[3]);
                    const float fb = std::tanh (S * 0.1f) * 10.0f;
                    const float u = (inScaled - k * fb) / denom;
                    const float v0 = G * (u - s[0]); const float y1 = v0 + s[0]; s[0] = flushDenormal (v0 + y1);
                    const float v1 = G * (y1 - s[1]); const float y2 = v1 + s[1]; s[1] = flushDenormal (v1 + y2);
                    const float v2 = G * (y2 - s[2]); const float y3 = v2 + s[2]; s[2] = flushDenormal (v2 + y3);
                    const float v3 = G * (y3 - s[3]); y4 = v3 + s[3]; s[3] = flushDenormal (v3 + y4);
                }
                output[i] = y4 * (1.0f + k);
            }
        }
    };

    // The imported High 12 FX filter: an analogue second order high pass g s^2 / (s^2 + s / Q + 1) at the corner of the source cutoff scale (the Freq knob spans 136.782 semitones from
    // 440 Hz * 2^(-69 / 12), the stored cutoff spans 135), with the passband gain g = 1 / (1 + 4 r) and Q = 1 / (2 (1 - r^(1/4))) for the resonance r = 0 .. 1 (fit over r = 0 .. 0.85
    // on noise captures, 0.05 .. 0.15 dB rms; above r = 0.9 the Q is capped, the capture resolution stops there). A TPT state variable filter gives the prewarped corner.
    struct ClassicHigh12
    {
        static constexpr float kPassbandPerResonance = 4.0f;
        static constexpr float kMaxQ = 100.0f;   // numerical guard above the measured range (r = 0.98 already asks for Q 99)
        float ic1 = 0.0f, ic2 = 0.0f, lastCutoff = 0.0f, lastRes = -1.0f;
        double lastRate = 0.0;
        ControlRamp gRamp, kRamp, gainRamp;

        void set (float hz, float res, double rate) noexcept
        {
            float nextG = gRamp.cur;
            if (hz != lastCutoff || rate != lastRate)
            {
                const float sourcePosition = std::max (0.0f, (12.0f * std::log2 (std::max (hz, 1.0f) / 440.0f) + 69.0f) / 135.0f);
                const float sourceHz = 440.0f * std::exp2 ((136.782f * sourcePosition - 69.0f) / 12.0f);
                nextG = std::tan (kPif * std::min (sourceHz, 0.49f * static_cast<float> (rate)) / static_cast<float> (rate));
                lastCutoff = hz;
                lastRate = rate;
            }
            float nextK = kRamp.cur, nextGain = gainRamp.cur;
            if (res != lastRes)
            {
                const float r = clamp01 (res);
                nextK = std::max (2.0f * (1.0f - std::sqrt (std::sqrt (r))), 1.0f / kMaxQ);   // 1 / Q
                nextGain = 1.0f / (1.0f + kPassbandPerResonance * r);
                lastRes = res;
            }
            gRamp.set (nextG);
            kRamp.set (nextK);
            gainRamp.set (nextGain);
        }

        void process (const float* input, float* output, int n, int t0, float invP, int period) noexcept
        {
            const bool changing = gRamp.active (period) || kRamp.active (period) || gainRamp.active (period);
            for (int i = 0; i < n; ++i)
            {
                const float g = changing ? gRamp.at (t0, i, invP) : gRamp.cur;
                const float k = changing ? kRamp.at (t0, i, invP) : kRamp.cur;
                const float gain = changing ? gainRamp.at (t0, i, invP) : gainRamp.cur;
                const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
                const float x = input[i];
                const float v3 = x - ic2;
                const float v1 = a1 * ic1 + a2 * v3;
                const float v2 = ic2 + a2 * ic1 + a3 * v3;
                ic1 = flushDenormal (2.0f * v1 - ic1);
                ic2 = flushDenormal (2.0f * v2 - ic2);
                output[i] = gain * (x - k * v1 - v2);
            }
        }
    };

    // The imported Allpasses FX filter: the source renders it as a pure delay of 1.1 / cutoff seconds with a 147 Hz, Q 0.63 high pass behind it (not a dispersive allpass
    // chain): the impulse response of the Lead R0-4 Allpasses at Wet 100 % has one tap of +0.946 at an integer number of samples that follows the Freq knob (373 samples at
    // 141 Hz, 3022 at 17.8 Hz, 6 at 9.1 kHz) and a low cut of -20 dB at 50 Hz, -7.7 at 100 Hz, -3.5 at 159 Hz, -0.5 at 400 Hz, flat above.
    struct ClassicAllpasses
    {
        struct Knot { float hz, samples; };
        static constexpr Knot kKnots[13] = {
            { 17.832f, 3022.0f }, { 26.334f, 2036.0f }, { 38.891f, 1372.0f }, { 57.436f, 925.0f }, { 84.823f, 624.0f }, { 141.061f, 373.0f }, { 185.002f, 284.0f },
            { 403.497f, 129.0f }, { 880.041f, 60.0f }, { 1919.401f, 28.0f }, { 4186.284f, 14.0f }, { 6182.442f, 9.0f }, { 9130.435f, 6.0f } };
        static constexpr double kRefRate = 48000.0;
        static constexpr float kHighPassHz = 147.0f, kHighPassQ = 0.63f;

        DelayLine line[2];
        Biquad highPass[2];
        ControlRamp delayRamp[2];
        double rate = 48000.0;

        /** Delay in seconds for the stored cutoff `hz`: log-log between the measured knots, 1 / hz beyond them. */
        static float delaySeconds (float hz) noexcept
        {
            const float f = std::max (hz, 1.0f);
            float samples;
            if (f <= kKnots[0].hz)
                samples = kKnots[0].samples * kKnots[0].hz / f;
            else if (f >= kKnots[12].hz)
                samples = kKnots[12].samples * kKnots[12].hz / f;
            else
            {
                int k = 0;
                while (f > kKnots[k + 1].hz)
                    ++k;
                const float u = std::log (f / kKnots[k].hz) / std::log (kKnots[k + 1].hz / kKnots[k].hz);
                samples = std::exp (std::log (kKnots[k].samples) + u * (std::log (kKnots[k + 1].samples) - std::log (kKnots[k].samples)));
            }
            return samples / static_cast<float> (kRefRate);
        }
        void prepare (double sr)
        {
            rate = sr;
            const int cap = static_cast<int> (0.25 * sr) + 8;
            line[0].prepare (cap);
            line[1].prepare (cap);
            reset();
        }
        void reset() noexcept
        {
            line[0].reset();
            line[1].reset();
            highPass[0].reset();
            highPass[1].reset();
            delayRamp[0].reset();
            delayRamp[1].reset();
        }
        void set (float hzL, float hzR, double sr) noexcept
        {
            if (sr != rate || highPass[0].b0 == 1.0f)
            {
                rate = sr;
                highPass[0].design (Biquad::highpass, kHighPassHz, kHighPassQ, 0.0f, sr);
                highPass[1].copyCoefficients (highPass[0]);
            }
            delayRamp[0].set (delaySeconds (hzL) * static_cast<float> (sr));
            delayRamp[1].set (delaySeconds (hzR) * static_cast<float> (sr));
        }
        void process (const float* inL, const float* inR, float* outL, float* outR, int n, int t0, float invP, int period) noexcept
        {
            const bool changing = delayRamp[0].active (period) || delayRamp[1].active (period);
            for (int i = 0; i < n; ++i)
            {
                line[0].push (inL[i]);
                line[1].push (inR[i]);
                const float dl = changing ? delayRamp[0].at (t0, i, invP) : delayRamp[0].cur;
                const float dr = changing ? delayRamp[1].at (t0, i, invP) : delayRamp[1].cur;
                outL[i] = highPass[0].process (line[0].readCubic (dl));
                outR[i] = highPass[1].process (line[1].readCubic (dr));
            }
        }
    };

    FilterUnit fx;
    float wetGain = 1.0f, dryGain = 0.0f;
    float low6ResonanceGain = 1.0f;
    bool useClassicMix = false, useClassicLow6 = false, useClassicLadderMg = false, useClassicHigh12 = false, useClassicAllpasses = false, useClassicRingMod = false;
    ClassicRingMod ringMod;
    double ringRate = 48000.0;
    float ringHz = 0.0f, ringDriveGain = 1.0f;
    ClassicAllpasses allpasses;
    ClassicLow6 low6Left, low6Right;
    ClassicLadderMg ladderLeft, ladderRight;
    ClassicHigh12 highLeft, highRight;
    bool useClassicDj = false;
    DjMixerChannel djLeft, djRight;
    DjMixerSection djSection[2];
    ControlRamp djKnobRamp[2];
    double djRate = 48000.0;
    float djReso = 0.0f;
    ControlRamp wetGainRamp, dryGainRamp;
    int model, style, cutoff, res, drive, blend, mix, var, keytrack, pan, combOffset, formantX, formantY, formantRes, formantSpread, formantTranspose, cleanMode, classicMix;
};

// ---------------------------------------------------------------------------------------------------------------------------------- flanger
class FlangerModule final : public FxModule
{
public:
    FlangerModule() : FxModule (K ("flanger.level"), K (kClassicMarkers[6].key), kClassicMarkers[6].atLeast)
    {
        mix = K ("flanger.mix"); feedback = K ("flanger.feedback"); rate = K ("flanger.rate"); sync = K ("flanger.sync"); division = K ("flanger.division");
        depth = K ("flanger.depth"); center = K ("flanger.center"); phase = K ("flanger.phase_offset"); classicMode = K ("flanger.classic_mode");
        classicPhase = K ("flanger.classic_phase");
    }
    int moduleIndex() const noexcept override { return 6; }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); syncAlign.reset(); lastPhase = -1.0f; }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        Flanger::Params p;
        p.classicMode = classicMode >= 0 && choice (b, classicMode) != 0;
        const float initial = (p.classicMode && classicPhase >= 0) ? b[classicPhase] : -1.0f;
        if (initial >= 0.0f && initial != lastPhase)
            fx.setPhase (initial / 360.0f);
        lastPhase = initial;
        p.mix = p.classicMode ? clamp01 (pct (b, d, mix)) : wetMix (clamp01 (pct (b, d, mix)));
        p.feedback = pct (b, d, feedback);
        p.rate = lfoRate (b, d, rate, sync, division, f.bpm);
        syncAlign.apply (fx, b, sync, division, f.songBeats);
        p.depth = clamp01 (pct (b, d, depth));
        p.centerHz = V (b, d, center);
        p.phaseOffset = V (b, d, phase) / 360.0f;
        fx.set (p);
    }
    void idleAdvance (int n) noexcept override { fx.idle (n); }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n, callOffset(), callPeriod()); }
    bool hasMakeup() const noexcept override { return true; }
    float makeupPower (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc& program) noexcept override
    {
        const float k[2] = { V (b, d, feedback), V (b, d, center) };
        if (!cache.same (k))
        {
            gains = makeup::flangerBandGains (k[0], k[1]);
            cache.store (k, 1.0f);
        }
        return makeup::flangerPower (V (b, d, mix), gains, program);
    }
    float makeupCoherent (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc&) noexcept override { return std::cos (clamp01 (pct (b, d, mix)) * 1.5707963f); }

private:
    Flanger fx;
    LfoSyncAlign syncAlign;
    MakeupCache<2> cache;
    makeup::BandGains gains {};
    int mix, feedback, rate, sync, division, depth, center, phase, classicMode, classicPhase;
    float lastPhase = -1.0f;
};

// ---------------------------------------------------------------------------------------------------------------------------------- phaser
class PhaserModule final : public FxModule
{
public:
    PhaserModule() : FxModule (K ("phaser.level"), K (kClassicMarkers[7].key), kClassicMarkers[7].atLeast)
    {
        mix = K ("phaser.mix"); feedback = K ("phaser.feedback"); rate = K ("phaser.rate"); sync = K ("phaser.sync"); division = K ("phaser.division");
        depth = K ("phaser.depth"); center = K ("phaser.center"); blend = K ("phaser.blend"); phase = K ("phaser.phase_offset"); depth2 = K ("phaser.depth2");
        startPhase = K ("phaser.start_phase");
        classicResponse = K ("phaser.classic_response");
    }
    int moduleIndex() const noexcept override { return 7; }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); syncAlign.reset(); lastStart = -1.0f; }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        Phaser::Params p;
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.feedback = pct (b, d, feedback);
        p.rate = lfoRate (b, d, rate, sync, division, f.bpm);
        const float initial = b[startPhase];
        if (initial != lastStart)
        {
            fx.setPhase (initial / 360.0f);
            lastStart = initial;
        }
        syncAlign.apply (fx, b, sync, division, f.songBeats);
        p.depthSemis = V (b, d, depth);
        p.centerHz = V (b, d, center);
        p.blend = clamp01 (pct (b, d, blend));
        p.phaseOffset = V (b, d, phase) / 360.0f;
        p.depth2 = depth2 >= 0 ? V (b, d, depth2) : 0.0f;
        p.classicResponse = b[classicResponse] >= 0.5f;
        if (p.classicResponse)
        {
            // the imported phaser: the pole count rides on the Blend key (1 .. 18 over 0 .. 100 %), the Depth 2 knob of the source (0 .. 1) on the Depth 2 key (0 .. 48)
            p.classicPoles = 1 + static_cast<int> (std::lround (p.blend * static_cast<float> (kPhaserMaxPoles - 1)));
            p.classicSpread = p.depth2 / 48.0f;
        }
        fx.fast = f.lowCost;
        fx.set (p);
    }
    void idleAdvance (int n) noexcept override { fx.idle (n); }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n, callOffset(), callPeriod()); }

private:
    Phaser fx;
    LfoSyncAlign syncAlign;
    int mix, feedback, rate, sync, division, depth, center, blend, phase, depth2, startPhase, classicResponse;
    float lastStart = -1.0f;
};

// ---------------------------------------------------------------------------------------------------------------------------------- reverb
class ReverbModule final : public FxModule
{
public:
    ReverbModule() : FxModule (K ("reverb.level"), K (kClassicMarkers[8].key), kClassicMarkers[8].atLeast)
    {
        vintageBandwidth = K ("reverb.vintage_bandwidth"); classicMix = K ("reverb.classic_mix"); mix = K ("reverb.mix"); size = K ("reverb.size"); decay = K ("reverb.decay"); pre = K ("reverb.predelay"); lowCut = K ("reverb.pre_low_cut");
        highCut = K ("reverb.pre_high_cut"); hsCut = K ("reverb.high_shelf_cutoff"); hsGain = K ("reverb.high_shelf_gain"); lsCut = K ("reverb.low_shelf_cutoff");
        lsGain = K ("reverb.low_shelf_gain"); chAmount = K ("reverb.chorus_amount"); chRate = K ("reverb.chorus_rate"); type = K ("reverb.type");
        width = K ("reverb.width"); diffA = K ("reverb.diff_a"); diffB = K ("reverb.diff_b"); room = K ("reverb.room"); er = K ("reverb.er_size"); feedback = K ("reverb.feedback");
    }
    int moduleIndex() const noexcept override { return 8; }
    float flushSeconds() const noexcept override { return 20.0f; } // a long tail falls slowly: be sure it is gone, not between two reflections
    void idleAdvance (int n) noexcept override { fx.idle (n); }
    void prepare (double sr) override { fx.prepare (sr); }
    void reset() noexcept override { fx.reset(); }
    void configure (const FxFrame&, const float* b, const float* d) noexcept override
    {
        Reverb::Params p;
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.size = clamp01 (pct (b, d, size));
        p.decay = V (b, d, decay) * 0.001f;
        p.predelay = V (b, d, pre) * 0.001f;
        p.lowCut = V (b, d, lowCut);
        p.highCut = V (b, d, highCut);
        p.highShelfDb = V (b, d, hsGain);
        p.highShelfHz = V (b, d, hsCut);
        p.lowShelfDb = V (b, d, lsGain);
        p.lowShelfHz = V (b, d, lsCut);
        p.chorusAmount = clamp01 (pct (b, d, chAmount));
        p.chorusRate = V (b, d, chRate);
        p.type = choice (b, type);
        if (choice (b, classicMix) != 0)
        {
            // Full-wet amplitude relative to each native network at its default settings.
            static constexpr float kNetworkGain[] = { 1.0f, 1.90f, 0.98f, 1.0f, 0.2238721f, 1.6788040f };
            p.classicWetGain = kNetworkGain[std::clamp (p.type, 0, 5)];
        }
        p.vintageBandwidth = clamp01 (pct (b, d, vintageBandwidth));
        p.room = choice (b, room);
        p.width = pct (b, d, width);
        p.diffA = clamp01 (pct (b, d, diffA));
        p.diffB = clamp01 (pct (b, d, diffB));
        p.erSize = er >= 0 ? clamp01 (pct (b, d, er)) : 0.5f;
        p.feedback = feedback >= 0 ? clamp01 (pct (b, d, feedback)) : 0.5f;
        fx.set (p);
    }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n, callOffset(), callPeriod()); }
    bool hasMakeup() const noexcept override { return true; }
    float makeupPower (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc& program) noexcept override
    {
        const float k[13] = { 0.0f, V (b, d, size), V (b, d, decay), V (b, d, lowCut), V (b, d, highCut), V (b, d, hsGain), V (b, d, hsCut), V (b, d, lsGain), V (b, d, width),
                              feedback >= 0 ? V (b, d, feedback) : 50.0f, static_cast<float> (choice (b, type)), static_cast<float> (choice (b, room)), 0.0f };
        if (!cache.same (k))
        {
            makeup::ReverbIn in;
            in.mix = k[0]; in.size = k[1]; in.decayMs = k[2]; in.lowCutHz = k[3]; in.highCutHz = k[4]; in.highShelfDb = k[5]; in.highShelfHz = k[6]; in.lowShelfDb = k[7];
            in.widthPct = k[8]; in.feedbackPct = k[9]; in.type = static_cast<int> (k[10]); in.room = static_cast<int> (k[11]);
            wetDb = makeup::reverbWetDb (in);
            cache.store (k, 1.0f);
        }
        return makeup::reverbPower (V (b, d, mix), wetDb, program);
    }

private:
    Reverb fx;
    MakeupCache<13> cache;
    float wetDb = 0.0f;
    int vintageBandwidth, classicMix, mix, size, decay, pre, lowCut, highCut, hsCut, hsGain, lsCut, lsGain, chAmount, chRate, type, width, diffA, diffB, room, er, feedback;
};

// ---------------------------------------------------------------------------------------------------------------------------------- Hyper / Dimension
class HyperModule final : public FxModule
{
public:
    HyperModule() : FxModule (K ("hyperdim.level"), K (kClassicMarkers[9].key), kClassicMarkers[9].atLeast)
    {
        rate = K ("hyperdim.rate"); unison = K ("hyperdim.unison"); detune = K ("hyperdim.detune"); mix = K ("hyperdim.mix");
        dimSize = K ("hyperdim.dim_size"); dimMix = K ("hyperdim.dim_mix"); retrig = K ("hyperdim.retrig"); classicMode = K ("hyperdim.classic_mode");
        classicRate = K ("hyperdim.classic_rate");
        for (int v = 0; v < 7; ++v)
        {
            phaseL[v] = K (("hyperdim.lfo_l" + std::to_string (v)).c_str());
            phaseR[v] = K (("hyperdim.lfo_r" + std::to_string (v)).c_str());
        }
    }
    int moduleIndex() const noexcept override { return 9; }
    void prepare (double sr) override
    {
        fx.prepare (sr, kControlPeriod);
        classic.prepare (sr);
    }
    void reset() noexcept override
    {
        fx.reset();
        classic.reset();
        notesSeen = false;
        lastNoteOns = 0;
    }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        // hyperdim.retrig: every note-on restarts the hyper voices' LFO offsets; the notes before the module's first block do not count
        if (!notesSeen)
        {
            lastNoteOns = f.noteOns;
            notesSeen = true;
        }
        if (f.noteOns != lastNoteOns)
        {
            lastNoteOns = f.noteOns;
            if (retrig >= 0 && b[retrig] >= 0.5f)
            {
                fx.retrigger();
                classic.retrigger();
            }
        }
        useClassic = classicMode >= 0 && choice (b, classicMode) != 0;
        if (useClassic)
        {
            float sl[7], sr[7];
            for (int v = 0; v < 7; ++v)
            {
                sl[v] = phaseL[v] >= 0 ? b[phaseL[v]] : -1.0f;
                sr[v] = phaseR[v] >= 0 ? b[phaseR[v]] : -1.0f;
            }
            classic.setStartPhases (sl, sr);
        }
        fx::HyperDimension::Params p;
        p.enabled = true;
        p.hyperRate = V (b, d, rate);
        p.hyperUnison = choice (b, unison);
        p.hyperDetune = clamp01 (pct (b, d, detune));
        const float hm = clamp01 (pct (b, d, mix));
        p.dimSize = clamp01 (pct (b, d, dimSize));
        const float dm = clamp01 (pct (b, d, dimMix));
        const float wm = wetMix (std::max (hm, dm));
        const bool forceProbe = (wm == 1.0f && hm == 0.0f && dm == 0.0f);
        const float resolvedHm = forceProbe ? 1.0f : hm;
        const float resolvedDm = forceProbe ? 1.0f : dm;
        if (useClassic)
        {
            const float cRate = classicRate >= 0 ? V (b, d, classicRate) : -1.0f;
            const float resolvedRate = cRate >= 0.0f ? cRate : p.hyperRate;
            classic.set (resolvedHm, p.hyperUnison, p.hyperDetune, resolvedRate, resolvedDm, p.dimSize);
            p.hyperMix = 0.0f;
            p.dimMix = 0.0f;
        }
        else
        {
            p.hyperMix = resolvedHm;
            p.dimMix = resolvedDm;
        }
        p.levelDb = 0.0f; // the module applies the level
        fx.setParams (p);
    }
    void run (float* l, float* r, int n) noexcept override
    {
        if (useClassic)
            classic.process (l, r, n, callPeriod());
        else
            fx.process (l, r, n);
    }
    bool hasMakeup() const noexcept override { return true; }
    float makeupPower (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc& program) noexcept override
    {
        const float k[3] = { static_cast<float> (choice (b, unison)), V (b, d, mix), V (b, d, dimMix) };
        if (!cache.same (k))
        {
            gains = makeup::hyperBandGains (static_cast<int> (k[0]), k[1], k[2]);
            cache.store (k, 1.0f);
        }
        return makeup::hyperPower (gains, program);
    }
    float makeupCoherent (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc&) noexcept override { return 1.0f - clamp01 (pct (b, d, mix)); }

private:
    MakeupCache<3> cache;
    makeup::BandGains gains {};
    fx::HyperDimension fx;
    ClassicHyper classic;
    int rate, unison, detune, mix, dimSize, dimMix, retrig, classicMode, classicRate;
    int phaseL[7] = {}, phaseR[7] = {};
    uint32_t lastNoteOns = 0;
    bool notesSeen = false;
    bool useClassic = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------- Utility
class UtilityModule final : public FxModule
{
public:
    UtilityModule() : FxModule (K ("utility.level"), K (kClassicMarkers[10].key), kClassicMarkers[10].atLeast)
    {
        polL = K ("utility.polarity_l"); polR = K ("utility.polarity_r"); lpf = K ("utility.lpf"); hpf = K ("utility.hpf"); monoBass = K ("utility.mono_bass");
        monoFreq = K ("utility.mono_freq"); width = K ("utility.width"); pan = K ("utility.pan"); mix = K ("utility.mix");
        classicMode = K ("utility.classic_mode"); classicWidth = K ("utility.classic_width"); classicHpf = K ("utility.classic_hpf");
    }
    int moduleIndex() const noexcept override { return 10; }
    void prepare (double sr) override { fx.prepare (sr, kControlPeriod); classic.prepare (sr); }
    void reset() noexcept override { fx.reset(); classic.reset(); }
    void configure (const FxFrame&, const float* b, const float* d) noexcept override
    {
        useClassic = classicMode >= 0 && choice (b, classicMode) != 0;
        const float lpfHz = V (b, d, lpf);
        const float hpfHz = V (b, d, hpf);
        const float mbHz = V (b, d, monoFreq);
        const float cw = classicWidth >= 0 ? b[classicWidth] : -1.0f;
        const float w = (useClassic && cw >= 0.0f) ? 0.01f * cw : pct (b, d, width);
        const float pn = pct (b, d, pan);
        const float mx = wetMix (clamp01 (pct (b, d, mix)));
        if (useClassic)
        {
            ClassicUtility::Params cp;
            cp.invertL = b[polL] >= 0.5f;
            cp.invertR = b[polR] >= 0.5f;
            cp.lpfFreq = lpfHz;
            cp.lpfEnabled = true; // the source filters never leave the path, also at the ends of their knobs (20 Hz, 20 kHz)
            // the source high pass knob reaches down to 1 Hz (its default); the table knob stops at 20 Hz, utility.classic_hpf (Hz, -1 = unused) carries the corner below it
            const float ch = classicHpf >= 0 ? b[classicHpf] : -1.0f;
            cp.hpfFreq = ch > 0.0f ? ch : hpfHz;
            cp.hpfEnabled = true;
            cp.monoBassEnabled = b[monoBass] >= 0.5f;
            cp.monoBassFreq = mbHz;
            cp.width = w;
            cp.pan = pn;
            cp.mix = mx;
            classic.set (cp);
            return;
        }
        fx::Utility::Params p;
        p.enabled = true;
        p.invertL = b[polL] >= 0.5f;
        p.invertR = b[polR] >= 0.5f;
        p.lpfFreq = lpfHz;
        p.lpfEnabled = lpfHz < 19990.0f;
        p.hpfFreq = hpfHz;
        p.hpfEnabled = hpfHz > 20.5f;
        p.monoBassEnabled = b[monoBass] >= 0.5f;
        p.monoBassFreq = mbHz;
        p.width = w;
        p.pan = pn;
        p.mix = mx;
        p.levelDb = 0.0f;
        fx.setParams (p);
    }
    void run (float* l, float* r, int n) noexcept override
    {
        if (useClassic)
            classic.process (l, r, n);
        else
            fx.process (l, r, n);
    }

private:
    fx::Utility fx;
    ClassicUtility classic;
    int polL, polR, lpf, hpf, monoBass, monoFreq, width, pan, mix, classicMode, classicWidth, classicHpf;
    bool useClassic = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------- Bode
class BodeModule final : public FxModule
{
public:
    BodeModule() : FxModule (K ("bode.level"), K (kClassicMarkers[11].key), kClassicMarkers[11].atLeast)
    {
        mono = K ("bode.mono_input"); shift = K ("bode.shift"); range = K ("bode.range"); dir = K ("bode.dir"); width = K ("bode.width"); delay = K ("bode.delay");
        sync = K ("bode.sync"); division = K ("bode.division"); feed = K ("bode.feed"); balance = K ("bode.balance"); blur = K ("bode.blur"); mix = K ("bode.mix");
        retrig = K ("bode.retrig"); classicKey = K ("bode.classic"); outMix = K ("bode.classic_out_mix");
    }
    int moduleIndex() const noexcept override { return 11; }
    void prepare (double sr) override { fx.prepare (sr, kControlPeriod); }
    void reset() noexcept override { fx.reset(); notesSeen = false; lastNoteOns = 0; }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        // bode.retrig: every note-on restarts the carrier phase; the notes before the module's first block do not count
        if (!notesSeen)
        {
            lastNoteOns = f.noteOns;
            notesSeen = true;
        }
        if (f.noteOns != lastNoteOns)
        {
            lastNoteOns = f.noteOns;
            if (retrig >= 0 && b[retrig] >= 0.5f)
                fx.retrig();
        }
        fx::Bode::Params p;
        p.monoInput = b[mono] >= 0.5f;
        p.shift = pct (b, d, shift);
        p.range = V (b, d, range);
        p.dir = pct (b, d, dir);
        p.width = clamp01 (pct (b, d, width));
        p.outMix = outMix >= 0 ? 0.01f * b[outMix] : 0.0f;
        const int s = choice (b, sync);
        p.bpm = s != 0;
        p.tempoBpm = f.bpm;
        p.delay = V (b, d, delay) * 0.001f;
        p.delayBeats = static_cast<double> (delayDivisionBeats (b, division)) * (s == 2 ? 1.5 : (s == 3 ? 2.0 / 3.0 : 1.0));
        p.feedback = clamp01 (pct (b, d, feed)) * 0.95f;
        p.balance = std::clamp (pct (b, d, balance), -1.0f, 1.0f);
        p.blur = clamp01 (pct (b, d, blur));
        p.mix = wetMix (clamp01 (pct (b, d, mix)));
        p.level = 0.0f;
        p.classic = classicKey >= 0 && b[classicKey] >= 0.5f;
        fx.params = p;
    }
    void run (float* l, float* r, int n) noexcept override { fx.process (l, r, n); }
    int latency() const noexcept override { return fx.latency(); }
    bool hasMakeup() const noexcept override { return true; }
    float makeupPower (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc& program) noexcept override
    {
        // the shift in Hz is the shift (percent) of the range: Bode::process, deltaFreq = shift x range
        const float shiftHz = std::fabs (std::clamp (pct (b, d, shift), -1.0f, 1.0f) * std::clamp (V (b, d, range), 0.0f, 5000.0f));
        const float k[3] = { V (b, d, mix), V (b, d, feed), shiftHz };
        if (!cache.same (k))
        {
            gains = makeup::bodeBandGains (k[0], k[1], k[2]);
            cache.store (k, 1.0f);
        }
        return makeup::bodePower (gains, b[mono] >= 0.5f, program);
    }
    float makeupCoherent (const FxFrame&, const float* b, const float* d, const makeup::ProgramDesc&) noexcept override { return 1.0f - clamp01 (pct (b, d, mix)); }

private:
    MakeupCache<3> cache;
    makeup::BandGains gains {};
    fx::Bode fx;
    int mono, shift, range, dir, width, delay, sync, division, feed, balance, blur, mix, retrig, classicKey;
    int outMix;
    uint32_t lastNoteOns = 0;
    bool notesSeen = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------- Convolve
/** The impulse response convolution (the modern wavetable synth-free partitioned convolver of core/fx-extra-b). A change of the impulse or of a parameter that shapes
    it is built on the helper thread (never on the audio thread); the audio thread takes the new convolver over when it is ready, or, when `Quality::realtime` is off,
    waits for it so that an offline render does not depend on the thread timing. */
class ConvolveModule final : public FxModule
{
public:
    ConvolveModule() : FxModule (K ("convolve.level"), K (kClassicMarkers[12].key), kClassicMarkers[12].atLeast)
    {
        ir = K ("convolve.ir"); size = K ("convolve.size"); tone = K ("convolve.tone"); phiMin = K ("convolve.phi_min"); predelay = K ("convolve.predelay");
        sync = K ("convolve.sync"); division = K ("convolve.division"); attack = K ("convolve.attack"); decay = K ("convolve.decay"); damp = K ("convolve.damp");
        irGain = K ("convolve.ir_gain"); mix = K ("convolve.mix"); law = K ("convolve.law"); classicMix = K ("convolve.classic_mix");
    }
    ~ConvolveModule() override
    {
        while (jobBusy.load (std::memory_order_acquire) != 0 || specBusy.load (std::memory_order_acquire) != 0)
            std::this_thread::sleep_for (std::chrono::microseconds (200));
        delete ready.exchange (nullptr);
        delete retired.exchange (nullptr);
        delete retiredLate.exchange (nullptr);
        delete active;
    }
    int moduleIndex() const noexcept override { return 12; }
    void prepare (double sr) override
    {
        while (jobBusy.load (std::memory_order_acquire) != 0 || specBusy.load (std::memory_order_acquire) != 0)
            std::this_thread::sleep_for (std::chrono::microseconds (200));
        sampleRate = sr;
        block = kControlPeriod;
        specReady.store (false);
        specLive = makeup::BandSpectrum();
        specBuiltKey = Key();
        specCache = SpecCache();
        weights = makeup::BandWeights();
        keyCache = KeyCache();
        delete ready.exchange (nullptr);
        delete retired.exchange (nullptr);
        delete retiredLate.exchange (nullptr);
        delete active;
        active = nullptr;
        builtKey = Key();
        FxWorker::instance(); // starts the thread here, not in process ()
    }
    void reset() noexcept override
    {
        if (active != nullptr)
            active->reset();
    }
    void configure (const FxFrame& f, const float* b, const float* d) noexcept override
    {
        const bool haveIr = ir >= 0 && b[ir] >= 0.5f && f.content != nullptr && f.content->impulse != nullptr;
        present = haveIr;
        if (!haveIr)
        {
            wetMix (0.0f);
            return;
        }
        Key k;
        makeKey (f, b, d, k);
        // live parameters
        live.tone = std::clamp (pct (b, d, tone), -1.0f, 1.0f);
        live.mix = wetMix (clamp01 (pct (b, d, mix)));
        liveClassicMix = classicMix >= 0 && b[classicMix] >= 0.5f;
        const int s = choice (b, sync);
        live.bpm = s != 0;
        live.tempoBpm = f.bpm;
        live.preDelay = V (b, d, predelay) * 0.001f;
        live.preDelayBeats = static_cast<double> (delayDivisionBeats (b, division)) * (s == 2 ? 1.5 : (s == 3 ? 2.0 / 3.0 : 1.0));
        if (jobBusy.load (std::memory_order_acquire) == 0)
        {
            // Consume the completed job before reusing its key. A refused submission has no ready result
            // and leaves builtKey unchanged, so the same impulse is retried on the next control period.
            takeOver();
            if (!(k == builtKey))
                startBuild (f, k);
        }
        if (active != nullptr)
        {
            active->params.tone = live.tone;
            active->params.mix = 1.0f; // the module mixes itself (equal power)
            active->params.bpm = live.bpm;
            active->params.tempoBpm = live.tempoBpm;
            active->params.preDelay = live.preDelay;
            active->params.preDelayBeats = live.preDelayBeats;
            active->params.level = 0.0f;
        }
        if (!f.realtime)
        {
            // offline: wait for the build so that the output never depends on the thread timing
            for (int guard = 0; guard < 200000 && jobBusy.load (std::memory_order_acquire) != 0; ++guard)
                std::this_thread::yield();
            takeOver();
        }
    }
    bool hasMakeup() const noexcept override { return true; }
    /** The loudness of the module for a tier that bypasses it: the program power of dry x cos + wet x sin with the wet path of the impulse as it would be built (its spectrum, computed
        on the helper thread from the same key as the real build, so a bypassed module never builds a convolver), the tone and the pre delay on it (fx_makeup.h convolvePower). Until
        the spectrum of the first key is there (a live render) the module counts as 1. */
    float makeupPower (const FxFrame& f, const float* b, const float* d, const makeup::ProgramDesc& program) noexcept override
    {
        if (!(ir >= 0 && b[ir] >= 0.5f && f.content != nullptr && f.content->impulse != nullptr))
            return 1.0f; // no impulse: the active module does nothing either
        Key k;
        makeKey (f, b, d, k);
        takeOverSpectrum();
        if (!(k == specBuiltKey) && !(k == specPendingKey && specBusy.load (std::memory_order_acquire) != 0) && specBusy.load (std::memory_order_acquire) == 0)
        {
            specJob.self = this;
            specJob.impulse = f.content->impulse;
            specJob.key = k;
            specPendingKey = k;
            specBusy.store (1, std::memory_order_release);
            if (!FxWorker::instance().submit (&ConvolveModule::runSpectrumJob, &specJob))
            {
                specJob.impulse.reset(); // refused: the block's content set still holds the impulse (never the last reference on the audio thread)
                specBusy.store (0, std::memory_order_release);
            }
        }
        if (!f.realtime)
        {
            // offline: wait for the spectrum so that the output never depends on the thread timing
            for (int guard = 0; guard < 400000 && specBusy.load (std::memory_order_acquire) != 0; ++guard)
                std::this_thread::yield();
            takeOverSpectrum();
        }
        if (!specLive.valid)
            return 1.0f;
        makeup::WetShaping sh;
        sh.tone = std::clamp (pct (b, d, tone), -1.0f, 1.0f);
        sh.classicLaw = choice (b, law) == 1;
        sh.classicMix = classicMix >= 0 && b[classicMix] >= 0.5f;
        sh.makeupCornerHz = sh.classicLaw && sh.tone != 0.0f ? static_cast<float> (fx::Convolve::toneCornerHz (static_cast<double> (sh.tone) * 100.0)) : 0.0f;
        const int s = choice (b, sync);
        double delay = V (b, d, predelay) * 0.001;
        if (s != 0 && f.bpm > 10.0)
            delay = static_cast<double> (delayDivisionBeats (b, division)) * (s == 2 ? 1.5 : (s == 3 ? 2.0 / 3.0 : 1.0)) * (60.0 / f.bpm);
        sh.delaySeconds = static_cast<float> (std::clamp (delay, 0.0, 2.0));
        const float mixNow = clamp01 (pct (b, d, mix));
        SpecCache& c = specCache;
        if (!(c.valid && c.generation == specGeneration && c.mix == mixNow && c.tone == sh.tone && c.delay == sh.delaySeconds && c.corner == sh.makeupCornerHz && c.classic == sh.classicLaw && c.classicMix == sh.classicMix && c.rate == sampleRate))
        {
            makeup::convolveBandPowers (specLive, sh, mixNow, sampleRate, c.bands, c.coherent);
            c.valid = true;
            c.generation = specGeneration;
            c.mix = mixNow;
            c.tone = sh.tone;
            c.delay = sh.delaySeconds;
            c.corner = sh.makeupCornerHz;
            c.classicMix = sh.classicMix;
            c.classic = sh.classicLaw;
            c.rate = sampleRate;
        }
        makeup::updateWeights (weights, program);   // (the weights of the program are made again only when its shares change)
        return makeup::convolvePower (c.bands, weights);
    }
    float makeupCoherent (const FxFrame&, const float*, const float*, const makeup::ProgramDesc& program) noexcept override
    {
        if (!(specLive.valid && specCache.valid))
            return 1.0f;
        makeup::updateWeights (weights, program);
        return makeup::convolveCoherent (specCache.coherent, weights);
    }
    void run (float* l, float* r, int n) noexcept override
    {
        if (!present || active == nullptr)
            return;
        const MixGains mg (live.mix, liveClassicMix ? 1.0f : -1.0f);
        float wl[kControlPeriod], wr[kControlPeriod];
        for (int pos = 0; pos < n;)
        {
            const int chunk = std::min (n - pos, kControlPeriod);
            std::copy (l + pos, l + pos + chunk, wl);
            std::copy (r + pos, r + pos + chunk, wr);
            active->process (wl, wr, chunk);
            for (int i = 0; i < chunk; ++i)
            {
                l[pos + i] = mg.apply (l[pos + i], wl[i]);
                r[pos + i] = mg.apply (r[pos + i], wr[i]);
            }
            pos += chunk;
        }
    }

private:
    struct Key
    {
        const ContentSet::Impulse* impulse = nullptr;
        bool classic = false, phiMin = false;
        float size = 1.0f, attack = 0.0f, decay = 0.0f, damp = 0.0f, irGain = 0.0f;
        bool operator== (const Key& o) const noexcept
        {
            return impulse == o.impulse && classic == o.classic && phiMin == o.phiMin && size == o.size && attack == o.attack && decay == o.decay && damp == o.damp && irGain == o.irGain;
        }
    };
    /** The key of the impulse the parameters ask for (configure () and the loudness model of a bypassed module build the same one). */
    void makeKey (const FxFrame& f, const float* b, const float* d, Key& k) const noexcept
    {
        // the key is a function of these values: while they are the same as at the last call the key is too (two powf and five roundf less per call)
        KeyInputs in;
        in.impulse = f.content->impulse.get();
        in.law = choice (b, law);
        in.phiMin = phiMin >= 0 && b[phiMin] >= 0.5f;
        in.size = V (b, d, size);
        in.attack = V (b, d, attack);
        in.decay = V (b, d, decay);
        in.damp = pct (b, d, damp);
        in.irGain = V (b, d, irGain);
        in.length = static_cast<float> (f.content->impulse->frames / f.content->impulse->rate);
        if (keyCache.valid && keyCache.in == in)
        {
            k = keyCache.key;
            return;
        }
        makeKeyUncached (f, b, d, k);
        keyCache.in = in;
        keyCache.key = k;
        keyCache.valid = true;
    }
    void makeKeyUncached (const FxFrame& f, const float* b, const float* d, Key& k) const noexcept
    {
        const bool classic = choice (b, law) == 1;
        k.impulse = f.content->impulse.get();
        k.classic = classic;
        k.phiMin = phiMin >= 0 && b[phiMin] >= 0.5f;
        // Share the impulse-shaping law and its cache-key quantisation with the display.
        const auto shape = fx::convolveShape (V (b, d, size) * 0.01f, V (b, d, attack), V (b, d, decay) * 0.01f,
                                              static_cast<float> (f.content->impulse->frames / f.content->impulse->rate), classic);
        k.size = shape.size;
        k.attack = shape.attack;
        k.decay = shape.decay;
        k.damp = clamp01 (pct (b, d, damp));
        k.irGain = V (b, d, irGain);
        k.damp = std::round (k.damp * 100.0f) / 100.0f;
        k.irGain = std::round (k.irGain * 10.0f) / 10.0f;
    }
    struct KeyInputs
    {
        const ContentSet::Impulse* impulse = nullptr;
        int law = 0;
        bool phiMin = false;
        float size = 0, attack = 0, decay = 0, damp = 0, irGain = 0, length = 0;
        bool operator== (const KeyInputs& o) const noexcept
        {
            return impulse == o.impulse && law == o.law && phiMin == o.phiMin && size == o.size && attack == o.attack && decay == o.decay && damp == o.damp && irGain == o.irGain && length == o.length;
        }
    };
    struct KeyCache
    {
        bool valid = false;
        KeyInputs in;
        Key key;
    };
    mutable KeyCache keyCache;
    makeup::BandWeights weights;   // the weights of the program of the bypassed module's loudness model
    struct Job
    {
        ConvolveModule* self = nullptr;
        std::shared_ptr<const ContentSet::Impulse> impulse;
        Key key;
        float tone = 0.0f; // the tone of live at the time of the submit: the helper thread must not read live.tone, which configure () writes
    };

    void takeOver() noexcept
    {
        fx::Convolve* fresh = ready.exchange (nullptr, std::memory_order_acq_rel);
        if (fresh == nullptr)
            return;
        fx::Convolve* old = active;
        active = fresh;
        builtKey = job.key;
        // the old convolver is freed by the next build job (on the helper thread)
        if (old != nullptr)
        {
            fx::Convolve* prev = retired.exchange (old, std::memory_order_acq_rel);
            if (prev != nullptr)
                retiredLate.store (prev, std::memory_order_release);
        }
    }
    void startBuild (const FxFrame& f, const Key& k) noexcept
    {
        job.self = this;
        job.impulse = f.content->impulse;
        job.key = k;
        job.tone = live.tone;
        jobBusy.store (1, std::memory_order_release);
        if (!FxWorker::instance().submit (&ConvolveModule::runJob, &job))
        {
            job.impulse.reset(); // refused: the content set of the block still holds the impulse, so this is never the last reference (nothing is freed on the audio thread)
            jobBusy.store (0, std::memory_order_release);
        }
    }
    static void runJob (void* ctx)
    {
        Job* j = static_cast<Job*> (ctx);
        ConvolveModule* m = j->self;
        fx::Convolve* c = nullptr;
        try
        {
            buildConvolver (j, m, c);
        }
        catch (...)
        {
            delete c;   // the half-built convolver; no new one is handed over, the old one stays active
            j->impulse.reset();
            m->jobBusy.store (0, std::memory_order_release);
            return;
        }
        delete m->retired.exchange (nullptr);
        delete m->retiredLate.exchange (nullptr);
        delete m->ready.exchange (c, std::memory_order_acq_rel);
        j->impulse.reset();
        m->jobBusy.store (0, std::memory_order_release);
    }
    static void buildConvolver (Job* j, ConvolveModule* m, fx::Convolve*& c)
    {
        c = new fx::Convolve();
        c->prepare (m->sampleRate, m->block);
        fx::Convolve::Params p;
        p.size = j->key.size;
        p.minimumPhase = j->key.phiMin;
        p.attack = j->key.attack;
        p.decay = j->key.decay;
        p.damp = j->key.damp;
        p.irGain = j->key.irGain;
        p.mix = 1.0f;
        p.classicLaw = j->key.classic;
        p.hostRate = m->sampleRate;
        c->params = p;
        c->loadIr (j->impulse->data.data(), j->impulse->frames, 2, j->impulse->rate);
        c->params.tone = j->tone;
        c->params.mix = 1.0f;
    }

    void takeOverSpectrum() noexcept
    {
        if (specReady.exchange (false, std::memory_order_acq_rel))
        {
            specLive = specPending;
            specBuiltKey = specPendingKey;
            ++specGeneration;
        }
    }
    /** The spectrum of the impulse of a key, on the helper thread (the impulse shaped as the real build does it, then its FFT): the data of the loudness model. */
    static void runSpectrumJob (void* ctx)
    {
        SpecJob* j = static_cast<SpecJob*> (ctx);
        ConvolveModule* m = j->self;
        makeup::BandSpectrum spec;
        bool ok = true;
        try
        {
            fx::Convolve c;
            c.prepare (m->sampleRate, m->block);
            fx::Convolve::Params p;
            p.size = j->key.size;
            p.minimumPhase = j->key.phiMin;
            p.attack = j->key.attack;
            p.decay = j->key.decay;
            p.damp = j->key.damp;
            p.irGain = j->key.irGain;
            p.mix = 1.0f;
            p.classicLaw = j->key.classic;
            p.hostRate = m->sampleRate;
            c.params = p;
            std::vector<float> irL, irR;
            const int frames = c.shapedIr (j->impulse->data.data(), j->impulse->frames, 2, j->impulse->rate, irL, irR);
            if (frames > 0)
                makeup::irBandSpectrum (irL.data(), irR.data(), frames, m->sampleRate, spec);
        }
        catch (...)
        {
            ok = false;   // no spectrum is published; the busy flag is still released
        }
        j->impulse.reset();
        if (ok)
        {
            m->specPending = spec;
            m->specReady.store (true, std::memory_order_release);
        }
        m->specBusy.store (0, std::memory_order_release);
    }

    struct SpecJob
    {
        ConvolveModule* self = nullptr;
        std::shared_ptr<const ContentSet::Impulse> impulse;
        Key key;
    };
    struct SpecCache
    {
        bool valid = false, classic = false, classicMix = false;
        unsigned generation = 0;
        float mix = 0, tone = 0, delay = 0, corner = 0;
        float bands[makeup::kBands] = {}, coherent[makeup::kBands] = {};
        double rate = 0;
    };
    // the loudness model of a bypassed module (makeupPower)
    std::atomic<int> specBusy { 0 };
    std::atomic<bool> specReady { false };
    SpecJob specJob;
    makeup::BandSpectrum specPending, specLive;
    Key specBuiltKey, specPendingKey;
    SpecCache specCache;
    unsigned specGeneration = 0;

    int ir, size, tone, phiMin, predelay, sync, division, attack, decay, damp, irGain, mix, law, classicMix;
    double sampleRate = 48000.0;
    int block = 512;
    bool present = false;
    fx::Convolve* active = nullptr;
    std::atomic<fx::Convolve*> ready { nullptr }, retired { nullptr }, retiredLate { nullptr };
    std::atomic<int> jobBusy { 0 };
    Job job;
    Key builtKey;
    struct { float tone = 0.0f, mix = 0.3f, preDelay = 0.0f; bool bpm = false; double tempoBpm = 120.0, preDelayBeats = 0.25; } live;
    bool liveClassicMix = false;   // convolve.classic_mix: the imported Wet law (dry 1 - sin^4, wet sin^2 of the Wet knob after modulation)
};
} // namespace

int fxModuleKeyIndex (const char* key) noexcept { return K (key); }

std::unique_ptr<FxModule> makeFxModule (int module)
{
    switch (module)
    {
        case 0: return std::make_unique<ChorusModule>();
        case 1: return std::make_unique<CompressorModule>();
        case 2: return std::make_unique<DelayModule>();
        case 3: return std::make_unique<DistortionModule>();
        case 4: return std::make_unique<EqModule>();
        case 5: return std::make_unique<FilterModule>();
        case 6: return std::make_unique<FlangerModule>();
        case 7: return std::make_unique<PhaserModule>();
        case 8: return std::make_unique<ReverbModule>();
        case 9: return std::make_unique<HyperModule>();
        case 10: return std::make_unique<UtilityModule>();
        case 11: return std::make_unique<BodeModule>();
        case 12: return std::make_unique<ConvolveModule>();
        default: return nullptr;
    }
}
} // namespace synth
} // namespace synthyboy

// SynthyBoy - engine: one effect module as an object (instance 0 of the chain and the slots of the instance pool share it).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <limits>

#include <algorithm>
#include <cstring>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "classic_reverb_cut.h"
#include "../dsp/helper_thread.h"
#include "../dsp/util.h"
#include "../dsp/peak.h"
#include "../matrix/mod_matrix.h"
#include "../osc/content_set.h"
#include "fx_makeup.h"

namespace synthyboy
{
namespace synth
{
/** What every module needs besides its own keys: the host tempo, the length of a control period, the last played note (key tracks), the global rate. */
struct FxFrame
{
    double bpm = 120.0;
    int period = kControlPeriod;
    float lastNote = 60.0f;
    bool noSmoothing = false;            // quality.no_smoothing: the module's settings apply at once (configure () runs twice, the level trim does not ramp)
    uint32_t noteOns = 0;                // the number of notes started so far (Hyper and Bode retrigger on a change of it)
    double songBeats = 0.0;
    const ContentSet* content = nullptr; // the set this block reads (Convolve takes its impulse from it)
    bool lowCost = false;                // tier low: the cheaper forms of dsp/fastmath.h in the per sample code
    bool distOs2 = false;                // economy group Warp clear (warp=4x): distortion runs 2x oversampled (15 samples latency)
    bool realtime = false;               // Quality::realtime: the audio thread never waits for a helper thread
    bool muteSkip = false;               // economy group Control: a module whose mix is exactly 0 is not processed (FxModule::process)
    bool makeup = true;                  // Quality::fxMakeup: a bypassed effect that is on in the preset leaves its loudness as a gain (FxChain, FxModule::makeupGain)
    bool scalarLoops = false;            // measurements (setSavingsOff, kSavingVectorFilters): the scalar loops also where a vector form exists (the chorus LFO refresh)
    double sampleRate = 44100.0;
};

/** One helper thread for the slow work of the effects that must not run on the audio thread (the partitioning of a Convolve impulse). A job is a function and a
    context; the queue is a fixed array (submitting never allocates). Process wide, started on first use (never on the audio thread). */
class FxWorker
{
public:
    using Fn = void (*) (void*);
    static FxWorker& instance();
    /** false when the queue is full. */
    bool submit (Fn fn, void* ctx) noexcept;
    ~FxWorker();

private:
    FxWorker();
    void loop();
    struct Job { std::atomic<int> state { 0 }; Fn fn = nullptr; void* ctx = nullptr; };
    static constexpr int kJobs = 64;
    Job jobs[kJobs];
    WakeSignal wake;   // no timeout: submit () and the destructor notify (dsp/helper_thread.h)
    std::atomic<bool> stop { false };
    std::thread thread;
};

/** The modules of the fx.order choices 0 .. 12 (instance 0) and the types of the pool (type - 1). */
constexpr int kNumFxModules = 13;

/** The key that says a module (index 0 .. 12 = FxInstanceType - 1) is an imported unit, and the value from which it is: the Level key of such a unit follows classicLevelDb (). */
struct ClassicMarker
{
    const char* key;
    float atLeast;
};
inline constexpr ClassicMarker kClassicMarkers[kNumFxModules] = {
    { "chorus.classic_phase", 0.0f }, { "compressor.limit", 0.5f }, { "delay.classic_mix", 0.5f }, { "distortion.classic_mix", 0.5f }, { "eq.law", 0.5f },
    { "fxfilter.classic_mix", 0.5f }, { "flanger.classic_mode", 0.5f }, { "phaser.classic_response", 0.5f }, { "reverb.classic_mix", 0.5f },
    { "hyperdim.classic_mode", 0.5f }, { "utility.classic_mode", 0.5f }, { "bode.classic", 0.5f }, { "convolve.classic_mix", 0.5f } };

/** The route onto a cutoff-type destination of an imported unit moves it in log frequency, depth x octaves (measured per destination on the isolated unit against the source: an EQ band
    spans the source knob range (21.5332 Hz to 20 kHz); the Chorus Filt 8.60 (depths -0.6 .. 0.25) and the Delay band centre 8.85 (depths -0.15 .. 0.3), both fitted within 0.1 octave of the grid of static captures, no mechanism found). 0 = the
    destination follows the generic law of the pool. */
inline float classicRouteOctaves (const char* key) noexcept
{
    if (std::strncmp (key, "eq.", 3) == 0 && std::strstr (key, ".cutoff") != nullptr) return 9.8592215f;
    if (std::strcmp (key, "chorus.filter_cutoff") == 0) return 8.60f;
    if (std::strcmp (key, "delay.filter_cutoff") == 0) return 8.85f;
    return 0.0f;
}

/** The Low Cut of an imported reverb is the source position x (0 .. 1) mapped to Hz (Plate 20 + 24000 x^3, the other types 20 * 600^(x^2), both up to 12 kHz), and a route
    adds its depth to x (measured on a Hall with depths 0.1 / 0.2 / 0.4 from x = 0: the source equals the static capture at x = 0.099 / 0.198 / 0.396). `reverbType` is the value of
    reverb.type (1 = Plate), `baseHz` the stored cut, `delta` the routed depth in the knob domain. */
inline float classicReverbLowCut (float reverbType, float baseHz, float delta) noexcept
{
    const float x = std::clamp (classicReverbLowCutPosition (reverbType, baseHz) + delta, 0.0f, 1.0f);
    return classicReverbLowCutHz (reverbType, x);
}

/** The damping of an imported Hall is the shelf gain -6 x^2 dB of the source position x of FreqB (default 0.35), and a route adds its depth to x (measured on a Hall: depths +-0.2 / 0.4
    gave level differences of up to 5 dB against the source when the depth was added to the dB value). */
inline float classicReverbHallShelf (float baseDb, float delta) noexcept
{
    const float x = std::clamp (std::sqrt (std::clamp (-baseDb / 6.0f, 0.0f, 1.0f)) + delta, 0.0f, 1.0f);
    return -6.0f * x * x;
}

/** The Level knob of an imported unit is the source knob v (0 .. 1, default 0.5) with the gain (2 v)^2 = 40 log10 (2 v) dB (measured against the source on an isolated FX filter:
    knob offsets of +0.25 / +0.5 / -0.25 give +7.05 / +12.04 / -12.04 dB, -0.5 silence): a route adds its depth to the knob, not to the dB value. `baseDb` is the plain level, `knobDelta`
    the routed depth in knob units (amount x source x out). */
inline float classicLevelDb (float baseDb, float knobDelta) noexcept
{
    const float v = std::clamp (0.5f * std::pow (10.0f, baseDb * 0.025f) + knobDelta, 0.0f, 1.0f);
    return v > 0.0f ? std::max (40.0f * std::log10 (2.0f * v), -120.0f) : -120.0f;
}

/** A module reads its keys from `base` / `delta`: for instance 0 the engine's arrays, for a pool slot an array that holds the plain values of the source keys
. */
inline float fxValue (const float* base, const float* delta, int idx) noexcept
{
    if (idx < 0)
        return 0.0f;
    const float d = delta != nullptr ? delta[idx] : 0.0f;
    return d == 0.0f ? base[idx] : modulatedValue (paramTable()[static_cast<size_t> (idx)], destLawOf (static_cast<size_t> (idx)), base[idx], d);
}

class FxModule
{
public:
    /** `classicKeyIndex` is the module's imported-mode switch (`classicAtLeast` or more: the unit is imported): its Level key then follows the source law, see classicLevelDb (). */
    explicit FxModule (int levelKeyIndex, int classicKeyIndex = -1, float classicAtLeast = 0.5f) noexcept
        : levelIdx (levelKeyIndex), classicIdx (classicKeyIndex), classicAtLeast_ (classicAtLeast),
          levelRange (levelKeyIndex >= 0 ? paramTable()[static_cast<size_t> (levelKeyIndex)].max - paramTable()[static_cast<size_t> (levelKeyIndex)].min : 1.0f) {}
    /** The index of the Level key and whether the imported law applies for these keys (the chain's instance pool applies the routed depth itself, FxChain). */
    int levelKey() const noexcept { return levelIdx; }
    bool classicLevel (const float* base) const noexcept { return classicIdx >= 0 && levelIdx >= 0 && base[classicIdx] >= classicAtLeast_; }
    virtual ~FxModule() = default;
    /** The slot type key this module was made for (FxPool sets it before the module is handed to the audio thread, which reads it from the module it took: the type
        travels with the pointer, so the two can never belong to different hand-overs). */
    int typeKey = 0;

    virtual void prepare (double sampleRate)
    {
        sampleRate_ = sampleRate;
    }
    void prepare (double sampleRate, int) { prepare (sampleRate); }
    void setSampleRate (double sampleRate) noexcept { sampleRate_ = sampleRate; }
    virtual void reset() noexcept = 0;
    /** Reads the keys once per control period. */
    virtual void configure (const FxFrame& f, const float* base, const float* delta) noexcept = 0;
    virtual void run (float* l, float* r, int n) noexcept = 0;
    /** Advances what runs on its own (the LFO phase) by n samples without processing audio: the module is skipped while its input is silent and its tail is gone (tier low). */
    virtual void idleAdvance (int /*n*/) noexcept {}
    /** Latency in frames of the chain rate, a function of the configuration only. */
    virtual int latency() const noexcept { return 0; }
    /** false: the host is not told about this module's latency (limiter with limit_latency_comp off); the signal is delayed all the same. */
    virtual bool latencyReported() const noexcept { return true; }
    /** The module index 0 .. 12. */
    virtual int moduleIndex() const noexcept = 0;
    /** true: the module has a model of its loudness (makeupPower), so that a tier that bypasses it can leave that loudness behind (core/engine/fx/fx_makeup.h). */
    virtual bool hasMakeup() const noexcept { return false; }
    /** The power the module gives the program, against the bypassed module (1 = the same level), from the module's own keys (`base` / `delta` as configure () reads them) and the program the chain's meter sees at the module's place (`program`). Called by
        the chain for a module that is on in the preset but bypassed by the quality mask, once per control period, on the audio thread: it must be cheap (the models cache their result
        while the keys are the same) and may start work on the helper thread but never wait for it. The level trim of the module is not in it (makeupGain). */
    virtual float makeupPower (const FxFrame& /*f*/, const float* /*base*/, const float* /*delta*/, const makeup::ProgramDesc& /*program*/) noexcept { return 1.0f; }
    /** The amplitude with which a copy of the input of the module on another path adds up with the module's output (the part of the output that is coherent with the input, per unit of
        input): the dry part of the mix by default of the models; Convolve adds the real part of its impulse response. Used where a bypassed effect sits on a bus (FxChain::busMakeup). */
    virtual float makeupCoherent (const FxFrame& /*f*/, const float* /*base*/, const float* /*delta*/, const makeup::ProgramDesc& /*program*/) noexcept { return 0.0f; }
    /** The gain at the place of the bypassed module, its power (with the level trim) and its coherent amplitude (with the level trim). */
    void makeup (const FxFrame& f, const float* base, const float* delta, const makeup::ProgramDesc& program, float& gain, float& power, float& coherent) noexcept
    {
        const float level = levelGainOf (base, delta);
        const float p = std::max (makeupPower (f, base, delta, program), 1.0e-4f);
        gain = level * std::sqrt (p);
        power = level * level * p;
        coherent = level * makeupCoherent (f, base, delta, program);
    }
    /** The gain at the place of the bypassed module: the trim of its Level key and the square root of makeupPower (). */
    float makeupGain (const FxFrame& f, const float* base, const float* delta, const makeup::ProgramDesc& program) noexcept
    {
        const float level = levelGainOf (base, delta);
        return level * std::sqrt (std::max (makeupPower (f, base, delta, program), 1.0e-4f));
    }
    /** The imported rack clock (FxChain::runRack): the units behind this module in the main rack had signal above kRackRestLevel at their output within the hold time kRackHoldSec before the
     *  start of this block, and this many samples of the block are still inside that time. The modulated units of the imported mode (Chorus, Ring Mod) run their sweep or carrier while it lasts,
     *  as the source rack stays awake for the tails behind a unit (set by the chain before every block). */
    int rackAwakeSamples = 0;
    /** Position of the current call inside the control period (set by process ()). */
    int callOffset() const noexcept { return t0Now; }
    int callPeriod() const noexcept { return periodNow; }

    void update (const FxFrame& f, const float* base, const float* delta) noexcept
    {
        if (f.sampleRate > 0.0)
            sampleRate_ = f.sampleRate;
        levelPrev = levelGain;
        levelGain = levelGainOf (base, delta);
        if (!levelSeen)
        {
            levelPrev = levelGain;
            levelSeen = true;
        }
        float mixBefore = mixNow;
        mixNow = -1.0f;
        probing = false;
        configure (f, base, delta);
        if (f.noSmoothing)
        {
            configure (f, base, delta); // the same settings twice: a module that ramps from its previous to its new settings finds them equal
            levelPrev = levelGain;
        }
        if (!mixSeen)
        {
            mixBefore = mixNow; // the first period of the module's life: there was no mix before it
            mixSeen = true;
        }
        // Muted: the mix (after its modulation) is exactly 0 in this control period and was in the one before, so nothing of the module reaches its output in this period
        // (every module that reports its mix applies it as one value per period, dry * 1 + wet * 0). Only for a module without latency (a skipped lookahead would move the dry signal).
        muted = (f.muteSkip || f.lowCost) && mixNow == 0.0f && mixBefore == 0.0f && latency() == 0;
        if (muted && !clean)
        {
            // its state still holds a tail: it is flushed, run on silence with the mix opened so that the tail can be watched (process ()); the keys are read once more for that
            probing = true;
            configure (f, base, delta);
            mixNow = 0.0f;
            if (quietRate_ != sampleRate_)
            {
                quietNeeded = static_cast<int> (flushSeconds() * static_cast<float> (sampleRate_));
                quietRate_ = sampleRate_;
            }
        }
    }
    /** The module and its output trim (ramped across the period); t0 = position of this call in the period, period = its length.
        A muted module (update ()) is not run: its output is its input. While its state is clean (never fed since it was made, or flushed) that costs nothing but the
        advance of its free running phase. A muted module with a tail in its state is flushed first: it runs on silence, mix opened, into a scratch buffer, until what
        comes out has stayed below -120 dBFS for flushSeconds (); the signal passes untouched meanwhile. So when the mix is opened again the module starts from silence:
        it plays what is fed from then on, without the tail of the notes before (the unmuted engine would have had it), and without a click. */
    void process (float* l, float* r, int n, int t0, int period) noexcept
    {
        t0Now = t0;
        periodNow = period;
        if (muted && n <= kControlPeriod)
        {
            if (clean)
                idleAdvance (n);
            else
            {
                float zl[kControlPeriod] = {}, zr[kControlPeriod] = {};
                run (zl, zr, n);
                const float zp = synth::peak::peakAbsPair (zl, zr, n);
                quietRun = zp < 1.0e-6f ? quietRun + n : 0; // (a non finite sample is not below the threshold: the module stays in the flush)
                if (quietRun >= quietNeeded)
                    clean = true;
            }
        }
        else
        {
            run (l, r, n);
            clean = false;
            quietRun = 0;
        }
        if (levelGain != 1.0f || levelPrev != 1.0f)
        {
            if (levelPrev == levelGain)
            {
                const float g = levelGain;
                for (int i = 0; i < n; ++i)
                {
                    l[i] *= g;
                    r[i] *= g;
                }
            }
            else
            {
                const float invP = 1.0f / static_cast<float> (std::max (period, 1));
                for (int i = 0; i < n; ++i)
                {
                    const float g = lerp (levelPrev, levelGain, static_cast<float> (t0 + i + 1) * invP);
                    l[i] *= g;
                    r[i] *= g;
                }
            }
        }
    }
    void clearLevel() noexcept { levelSeen = false; clean = true; quietRun = 0; }
    /** The module is muted and skipped in this control period (tests, statistics). */
    bool skippedNow() const noexcept { return muted && clean; }

protected:
    /** A module that can be muted passes its mix (0 .. 1, after modulation) through this in configure (): the value is noted, and while the module is flushed the
        mix it runs with is 1. A module that never calls it is never muted. */
    float wetMix (float configured) noexcept
    {
        mixNow = configured;
        return probing ? 1.0f : configured;
    }
    /** How long the flushed output has to stay below -120 dBFS before the state counts as silent: longer than the longest gap between two echoes of the module. */
    virtual float flushSeconds() const noexcept { return 1.0f; }

private:
    /** dbToGain of the Level key, computed again only when the key's value changes (a bit identical cache of a pow). */
    float levelGainOf (const float* base, const float* delta) const noexcept
    {
        if (levelIdx < 0)
            return 1.0f;
        const float db = (delta != nullptr && delta[levelIdx] != 0.0f && classicLevel (base)) ? classicLevelDb (base[levelIdx], delta[levelIdx] / levelRange) : fxValue (base, delta, levelIdx);
        if (!(db == levelDbCached))
        {
            levelGainCached = dbToGain (db);
            levelDbCached = db;
        }
        return levelGainCached;
    }
    mutable float levelDbCached = std::numeric_limits<float>::quiet_NaN(), levelGainCached = 1.0f;
    int levelIdx, classicIdx;
    float classicAtLeast_, levelRange;
    float mixNow = -1.0f;     // the mix of this period as the module reported it (-1: not reported)
    bool muted = false, probing = false, mixSeen = false;
    bool clean = true;        // nothing was fed since the module was made, or it was flushed
    int quietRun = 0, quietNeeded = 44100;
    double sampleRate_ = 44100.0, quietRate_ = -1.0;
    int t0Now = 0, periodNow = kControlPeriod;
    float levelGain = 1.0f, levelPrev = 1.0f;
    bool levelSeen = false;
};

/** A module of the chain, by index 0 .. 12 (nullptr beyond). The memory is allocated here (prepare thread). */
std::unique_ptr<FxModule> makeFxModule (int module);

/** The table indices of the keys a module needs (built once). */
int fxModuleKeyIndex (const char* key) noexcept;
} // namespace synth
} // namespace synthyboy

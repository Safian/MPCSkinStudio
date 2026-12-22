// SynthyBoy - engine: engine glue (events, note start, control grid, master).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/midi_events.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <type_traits>
#include "synth_engine.h"
#include "synthyboy/state.h"
#include "synthyboy/mixer_routing.h"
#include "osc/lib_osc.h"
#include "synthyboy/spectral/start_cache.h"

#include <chrono>
#include "dsp/section_timing.h"
#include "dsp/peak.h"
#include "dsp/master_stage.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "engine_support.h"
#include "synthyboy/fx_rack.h"
#include "osc/wavetable_bank.h"
#include "osc/wavetable_registry.h"

namespace synthyboy
{
static_assert (std::atomic<float>::is_always_lock_free, "parameter atomics must be lock free (audio thread)");

std::unique_ptr<IEngine> createEngine()
{
    return std::make_unique<synth::SynthEngine>();
}

void setLowTierKillFade (IEngine& engine, float seconds) noexcept
{
    static_cast<synth::SynthEngine&> (engine).setLowTierKillFade (seconds);
}

void setSavingsOff (IEngine& engine, uint32_t off) noexcept
{
    static_cast<synth::SynthEngine&> (engine).setSavingsOff (off);
}

void setVoiceCountAlpha (IEngine& engine, float alpha) noexcept
{
    static_cast<synth::SynthEngine&> (engine).setVoiceCountAlpha (alpha);
}

float voiceCountGain (const IEngine& engine) noexcept
{
    return static_cast<const synth::SynthEngine&> (engine).voiceCountGain();
}

void setLowTierMorphSpread (IEngine& engine, bool keep) noexcept
{
    static_cast<synth::SynthEngine&> (engine).setLowTierMorphSpread (keep);
}

void setLowTierUnisonCap (IEngine& engine, int voices) noexcept
{
    static_cast<synth::SynthEngine&> (engine).setLowTierUnisonCap (voices);
}

void setPadPressureToCutoff (IEngine& engine, float amount01) noexcept
{
    static_cast<synth::SynthEngine&> (engine).setPadPressureToCutoff (amount01);
}

namespace synth
{
namespace
{
/** The consumers of the block snapshot `base` that a changed parameter can reach. A bit is set for a parameter that may change what the consumer derives from it; a consumer is rebuilt only when
    one of its bits changed (SynthEngine::process, "block snapshot"). The classes only ever over-approximate: when in doubt a parameter carries the bit. */
enum ParamClassBit : uint8_t
{
    kParamSlot = 1,   // ModMatrix::compile () reads it (every field of ModSlotParams of every slot)
    kParamTuning = 2, // NoteTuning::compute () reads it (the scale, A4 and the MTS-ESP switch)
    kParamVoice = 4,  // a voice (or the voice side of the engine) may read it: everything except the effect parameters
};

bool hasPrefix (const char* key, const char* prefix) noexcept
{
    return std::strncmp (key, prefix, std::strlen (prefix)) == 0;
}

/** The prefixes of the keys that the effect racks own (fx/fx_chain.cpp, fx_modules.cpp, fx_budget.cpp, the same groups as the effect chain of engine_support.cpp): the effect instances, the modules and
    the order of the racks. A key with such a prefix is effect only unless a voice reads it (voiceReadSet). */
bool hasEffectPrefix (const char* key) noexcept
{
    static const char* const prefixes[] = { "fxi", "fx.", "fxfilter.", "compressor.", "reverb.", "eq.", "delay.", "bode.", "convolve.", "chorus.", "phaser.", "utility.", "distortion.",
                                            "hyperdim.", "flanger.", "splitter_lmh.", "splitter_lh.", "splitter_ms." };
    for (const char* p : prefixes)
        if (hasPrefix (key, p))
            return true;
    return false;
}

/** Table positions a voice (or the voice side of the engine) can read, taken from the tables the voices read them through, not from a list of names: every position of ParamIndex (the table of every key the
    voice code, the matrix and the engine resolve by name once; all its fields are ints, the positions or -1), the keys of the library oscillators (libKeys) and the noise filter. A key that a voice reads
    through one of these is voice visible whatever its name says, so a later voice parameter with an effect looking prefix cannot be classified effect only. A key that a voice reads by a lookup outside
    these tables is covered by the source scan of test_param_snapshot.cpp. */
const std::vector<bool>& voiceReadSet()
{
    static const std::vector<bool> set = []
    {
        static_assert (std::is_standard_layout<ParamIndex>::value && sizeof (ParamIndex) % sizeof (int) == 0, "ParamIndex is read as an array of table positions");
        static_assert (std::is_standard_layout<ModSlotParams>::value && sizeof (ModSlotParams) % sizeof (int) == 0, "ModSlotParams is read as an array of table positions");
        std::vector<bool> v (paramCount(), false);
        auto add = [&v] (int idx)
        {
            if (idx >= 0 && static_cast<size_t> (idx) < v.size())
                v[static_cast<size_t> (idx)] = true;
        };
        const ParamIndex& pi = paramIndex();
        int fields[sizeof (ParamIndex) / sizeof (int)];
        std::memcpy (fields, &pi, sizeof fields);
        for (const int f : fields)
            add (f);
        for (int o = 0; o < 4; ++o)
            for (const int idx : libKeys (o).idx)
                add (idx);
        add (findParamIndex (hashKey ("noise.filter")));
        return v;
    }();
    return set;
}

/** Keys that only the effect racks read and never a voice. Everything else (the oscillators, filters, envelopes, LFOs, matrix, master, buses, quality ...) is voice visible. Pinned by the bit identity
    test (test_param_snapshot.cpp), which moves the parameters against the full rebuild. */
bool isEffectOnlyIndex (size_t index) noexcept
{
    return index < paramCount() && hasEffectPrefix (paramTable()[index].key) && !voiceReadSet()[index];
}

void classifyParams (std::vector<uint8_t>& out)
{
    const size_t n = paramCount();
    out.assign (n, static_cast<uint8_t> (0));
    for (size_t i = 0; i < n; ++i)
        if (! isEffectOnlyIndex (i))
            out[i] |= kParamVoice;
    const ParamIndex& pi = paramIndex();
    auto mark = [&] (int idx, uint8_t bit)
    {
        if (idx >= 0 && static_cast<size_t> (idx) < n)
            out[static_cast<size_t> (idx)] |= bit;
    };
    for (const ModSlotParams& sp : pi.slot)
        for (const int idx : { sp.source, sp.destination, sp.amount, sp.power, sp.bipolar, sp.stereo, sp.bypass, sp.auxSource, sp.auxInv, sp.auxPower, sp.auxOutput, sp.rise, sp.fall, sp.delay,
                               sp.delayBeats, sp.delaySync })
            mark (idx, kParamSlot);
    mark (pi.classicCutoffDepth, kParamSlot);
    mark (pi.classicMatrixTransfer, kParamSlot);
    for (const auto& filter : pi.filter)
        mark (filter.sourceDrive, kParamSlot);
    mark (pi.master.tuningScale, kParamTuning);
    mark (pi.master.tuningA4, kParamTuning);
    mark (pi.master.tuningMts, kParamTuning);
}
} // namespace

bool paramIsEffectOnly (size_t index) noexcept
{
    return isEffectOnlyIndex (index);
}

bool paramHasEffectPrefix (size_t index) noexcept
{
    return index < paramCount() && hasEffectPrefix (paramTable()[index].key);
}

SynthEngine::SynthEngine() : fxReverbForceIndex (findParamIndex (hashKey ("reverb.force_enable"))), fxOversampleIndex (findParamIndex (hashKey ("quality.oversample_4x"))), noSmoothingIndex (findParamIndex (hashKey ("quality.no_smoothing"))), convolveOnIndex (findParamIndex (hashKey ("convolve.on")))
{
    (void) MixerRouteParams::get(); // resolve the routing keys before the audio thread starts
    for (int k = 0; k < 128; ++k)
        tunedNotes[k] = static_cast<float> (k);
    const auto* table = paramTable();
    for (size_t i = 0; i < kMaxParams; ++i)
        params[i].store (i < paramCount() ? table[i].def : 0.0f, std::memory_order_relaxed);
    for (int i = 0; i < kNumFxInstances; ++i)
    {
        fxiTypeIndex[i] = fxInstanceKeys (i).type;
        if (fxiTypeIndex[i] >= 0 && fxiTypeIndex[i] < static_cast<int> (kMaxParams))
            paramHook[static_cast<size_t> (fxiTypeIndex[i])] |= kHookFxType;
    }
    {
        static const char* const kWtKeys[8] = { "osc1.wavetable", "osc2.wavetable", "osc3.wavetable", "osc4.wavetable",
                                                "osc1.spec.flt_table", "osc2.spec.flt_table", "osc3.spec.flt_table", "osc4.spec.flt_table" };
        for (int i = 0; i < 8; ++i)
        {
            const ParamInfo* info = findParamByKey (kWtKeys[i]);
            wtParamIdx[i] = info != nullptr ? findParamIndex (info->id) : -1;
            if (wtParamIdx[i] >= 0 && wtParamIdx[i] < static_cast<int> (kMaxParams))
                paramHook[static_cast<size_t> (wtParamIdx[i])] |= kHookWt;
        }
        static const char* const kOscTypeKeys[4] = { "osc1.type", "osc2.type", "osc3.type", "osc4.type" };
        for (int i = 0; i < 4; ++i)
        {
            const ParamInfo* info = findParamByKey (kOscTypeKeys[i]);
            oscTypeParamIdx[i] = info != nullptr ? findParamIndex (info->id) : -1;
            if (oscTypeParamIdx[i] >= 0 && oscTypeParamIdx[i] < static_cast<int> (kMaxParams))
                paramHook[static_cast<size_t> (oscTypeParamIdx[i])] |= kHookOscType;
        }
        static const char* const kMorphKeys[4] = { "osc1.morph.type", "osc2.morph.type", "osc3.morph.type", "osc4.morph.type" };
        for (int i = 0; i < 4; ++i)
        {
            const ParamInfo* info = findParamByKey (kMorphKeys[i]);
            morphTypeParamIdx[i] = info != nullptr ? findParamIndex (info->id) : -1;
            if (morphTypeParamIdx[i] >= 0 && morphTypeParamIdx[i] < static_cast<int> (kMaxParams))
                paramHook[static_cast<size_t> (morphTypeParamIdx[i])] |= kHookMorphType;
            userSpecSlot[i] = registerUserWavetableSlot();
        }
        static const char* const kUniLawKeys[4] = { "osc1.unison.law", "osc2.unison.law", "osc3.unison.law", "osc4.unison.law" };
        for (int i = 0; i < 4; ++i)
        {
            const ParamInfo* info = findParamByKey (kUniLawKeys[i]);
            uniLawParamIdx[i] = info != nullptr ? findParamIndex (info->id) : -1;
            if (uniLawParamIdx[i] >= 0 && uniLawParamIdx[i] < static_cast<int> (kMaxParams))
                paramHook[static_cast<size_t> (uniLawParamIdx[i])] |= kHookOscType;
        }
        const ParamIndex& pIdx = paramIndex();
        for (int f = 0; f < 2; ++f)
        {
            filterModelParamIdx[f] = pIdx.filter[f].model;
            filterStyleParamIdx[f] = pIdx.filter[f].style;
            if (filterModelParamIdx[f] >= 0 && filterModelParamIdx[f] < static_cast<int> (kMaxParams))
                paramHook[static_cast<size_t> (filterModelParamIdx[f])] |= kHookFilterModel;
            if (filterStyleParamIdx[f] >= 0 && filterStyleParamIdx[f] < static_cast<int> (kMaxParams))
                paramHook[static_cast<size_t> (filterStyleParamIdx[f])] |= kHookFilterStyle;
        }
    }
    for (auto& k : switchKeyAtomic)
        k.store (-1, std::memory_order_relaxed);
    for (int o = 0; o < 4; ++o)
    {
        multiZone[o].store (-1, std::memory_order_relaxed);
        liveSampleHead[o].store (-1.0f, std::memory_order_relaxed);
        liveNumGrains[o].store (0, std::memory_order_relaxed);
        for (int v = 0; v < LiveValues::kReadVoices; ++v)
            liveVoicePos[o][v].store (-1.0f, std::memory_order_relaxed);
        for (int g = 0; g < LiveValues::kReadGrains; ++g)
        {
            liveGrainPos[o][g].store (0.0f, std::memory_order_relaxed);
            liveGrainLife[o][g].store (0.0f, std::memory_order_relaxed);
        }
        multiKey[o].store (-1, std::memory_order_relaxed);
    }
    for (int v = 0; v < LiveValues::kReadVoices; ++v)
    {
        liveVoiceStep[v].store (-1.0f, std::memory_order_relaxed);
        for (auto& f : liveFilterVoiceCutoff)
            f[v].store (0.0f, std::memory_order_relaxed);
    }
    for (int e = 0; e < LiveValues::kNumEnvs; ++e)
        for (int v = 0; v < LiveValues::kReadVoices; ++v)
        {
            liveEnvVoiceStage[e][v].store (0.0f, std::memory_order_relaxed);
            liveEnvVoiceFrac[e][v].store (0.0f, std::memory_order_relaxed);
        }
    for (int l = 0; l < LiveValues::kNumLfos; ++l)
        for (int v = 0; v < LiveValues::kReadVoices; ++v)
            liveLfoVoicePhase[l][v].store (-1.0f, std::memory_order_relaxed);
    liveNoisePos.store (-1.0f, std::memory_order_relaxed);
    for (int s = 0; s < LiveValues::kMaxStrips; ++s)
    {
        liveStripPeak[s].store (0.0f, std::memory_order_relaxed);
        for (int field = 0; field < 6; ++field) liveStereoMeter[field][s].store (0.0f, std::memory_order_relaxed);
    }
    spectralScratch = std::make_unique<spectral::Scratch>();
    publishContent (ContentSet::build (StateContent {}, nullptr));
    contentHeld = contentCurrent.load();   // the first set is pinned from the start: the audio thread always has a valid set to fall back to
    contentHeldSlot = 0;
    contentHold[0].store (contentHeld);
}

SynthEngine::~SynthEngine()
{
    stopFxWorker();
    clearVoiceResourceBatches();
    if (lazyBank)
        stopBuiltinBankBackground();   // gives the share back; the last one stops and joins the builder thread (bound: one frame of a table and its 10 ms sleep). The thread holds no pointer to this engine.
    for (int i = 0; i < 4; ++i)
        releaseUserWavetableSlot (userSpecSlot[i]);
}

void SynthEngine::startFxWorker()
{
    if (fxWorker.joinable())
        return;
    for (auto& w : fxWant)
        w.store (-1, std::memory_order_relaxed);
    fxWorkDue.store (false, std::memory_order_relaxed);
    fxWorkerStop.store (false, std::memory_order_relaxed);
    fxWorker = std::thread ([this]
    {
        runHelperThreadStartHook ("sb-fx-build");   // the shell's scheduling class and cores, not those of the thread that started this one (dsp/helper_thread.h)
        for (;;)
        {
            fxWake.wait();   // no timeout: a set type key notifies (SynthEngine::setParam), stopFxWorker notifies
            if (fxWorkerStop.load (std::memory_order_acquire))
                break;
            if (! fxWorkDue.exchange (false, std::memory_order_acq_rel))
                continue;
            for (int s = 0; s < kNumFxInstances; ++s)
            {
                const int want = fxWant[s].exchange (-1, std::memory_order_acq_rel);
                if (want < 0)
                    continue;
                try { fxPool.typeChanged (s, want); }
                catch (...) {}
            }
            serviceVoiceResourceRequests();
        }
    });
}

void SynthEngine::stopFxWorker() noexcept
{
    if (! fxWorker.joinable())
        return;
    fxWorkerStop.store (true, std::memory_order_release);
    fxWake.notify();
    fxWorker.join();
}

void SynthEngine::setQuality (const Quality& q) noexcept
{
    voiceCap.store (std::clamp (q.maxVoices, 1, kMaxVoices), std::memory_order_relaxed);
    unisonCap.store (std::clamp (q.maxUnison, 1, kMaxUnisonVoices), std::memory_order_relaxed);
    qualityTier.store (q.oversampling <= 1 ? 0 : (q.interpolation == Interpolation::spectral ? 2 : 1), std::memory_order_relaxed);
    economyMask.store (economyOf (q), std::memory_order_relaxed);
    spectralStartOn.store (spectralStartOf (q), std::memory_order_relaxed);
    spectralStartBudget.store (q.spectralStartBudgetUs, std::memory_order_relaxed);
    if (spectralStartCacheOf (q))
        spectral::StartCache::instance().prepare();   // allocates the table once, here and not on the audio thread
    spectralStartCacheOn.store (spectralStartCacheOf (q), std::memory_order_relaxed);
    tierLowCap.store (q.economy < 0 && q.oversampling <= 1, std::memory_order_relaxed);
    fxMask.store (q.fxMask, std::memory_order_relaxed);
    fxMakeup.store (q.fxMakeup, std::memory_order_relaxed);
    fxBudgetPct.store (std::max (q.fxBudgetPct, 0), std::memory_order_relaxed);
}

bool SynthEngine::fxBudgetStatus (FxBudgetStatus& out) const noexcept
{
    out.budgetCenti = fxBudgetPct.load (std::memory_order_relaxed) * 100;
    out.admittedCenti = budgetStatus[0].load (std::memory_order_relaxed);
    out.requestedCenti = budgetStatus[1].load (std::memory_order_relaxed);
    out.overModules = static_cast<uint32_t> (budgetStatus[2].load (std::memory_order_relaxed));
    out.overSlots = static_cast<uint32_t> (budgetStatus[3].load (std::memory_order_relaxed));
    return true;
}

/** The gain of the bypassed effects of bus `b` for this block (`prev` -> `now`, 1 when the bus rack bypasses nothing that has a model). With nothing shared between Main and the bus it is the product
    of the gains of the effects, as inside any rack. A bus whose input is a copy of what Main carries (a source with a send to the bus and its own way to Main) adds up with Main in amplitude when
    its effects are bypassed, but not (or less) when they are active: the gain G then solves  Pm + G^2 Pb + 2 G C = Pm + Pb Pmod + 2 A C  for the powers of Main (Pm), the bus input (Pb), their
    cross term (C, all measured before the racks, smoothed over 100 ms) and the power gain Pmod and coherent amplitude A of the bypassed effects. */
void SynthEngine::makeupOfBus (int b, int n, float& prev, float& now) noexcept
{
    float pw, co, amp;
    prev = now = 1.0f;
    if (!fx[b].busMakeup (pw, co, amp))
    {
        busMkSeen[b] = false;
        busMkPrev[b] = busMkNow[b] = 1.0f;
        return;
    }
    double sm = 0.0, sb = 0.0, sc = 0.0;
    for (int i = 0; i < n; ++i)
    {
        sm += static_cast<double> (mixL[0][i]) * mixL[0][i] + static_cast<double> (mixR[0][i]) * mixR[0][i];
        sb += static_cast<double> (mixL[b][i]) * mixL[b][i] + static_cast<double> (mixR[b][i]) * mixR[b][i];
        sc += static_cast<double> (mixL[0][i]) * mixL[b][i] + static_cast<double> (mixR[0][i]) * mixR[b][i];
    }
    double* st = busStat[b];
    if (sm + sb > 1.0e-12 * static_cast<double> (n))
    {
        const double k = busMkSeen[b] ? (n == kControlPeriod ? busMkAlpha32 : 1.0 - std::exp (-static_cast<double> (n) / (0.1 * sampleRate))) : 1.0;
        st[0] += (sm / n - st[0]) * k;
        st[1] += (sb / n - st[1]) * k;
        st[2] += (sc / n - st[2]) * k;
    }
    float target = amp;
    const double pm = st[0], pb = st[1], c = st[2];
    if (fxMakeup.load (std::memory_order_relaxed) && pb > 1.0e-12 && pm > 1.0e-12)
    {
        const double disc = c * c + pb * (pb * pw + 2.0 * co * c);
        if (disc > 0.0)
        {
            const double g = (-c + std::sqrt (disc)) / pb;
            if (g > 0.0)
                target = static_cast<float> (g);
        }
    }
    target = std::clamp (target, 0.03f, 16.0f);
    if (!busMkSeen[b])
    {
        busMkPrev[b] = 1.0f;
        busMkNow[b] = target;
        busMkSeen[b] = true;
    }
    else
    {
        busMkPrev[b] = busMkNow[b];
        busMkNow[b] += (target - busMkNow[b]) * (n == kControlPeriod ? busMkSmooth32 : (1.0f - std::exp (-static_cast<float> (n) / (0.02f * static_cast<float> (sampleRate)))));
    }
    prev = busMkPrev[b];
    now = busMkNow[b];
}

void SynthEngine::setTransport (const TransportInfo& t) noexcept
{
    tpBpm.store (t.bpm > 0.0 ? t.bpm : 120.0, std::memory_order_relaxed);
    tpPos.store (t.songPosBeats, std::memory_order_relaxed);
    tpPlaying.store (t.playing, std::memory_order_relaxed);
}

void SynthEngine::prepare (double newSampleRate, int maxBlockFrames, const Quality& quality)
{
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
    busMkAlpha32 = 1.0 - std::exp (-static_cast<double> (kControlPeriod) / (0.1 * sampleRate));
    busMkSmooth32 = 1.0f - std::exp (-static_cast<float> (kControlPeriod) / (0.02f * static_cast<float> (sampleRate)));
    cachedReadoutFrames = -1;
    setQuality (quality);
    realtimeFlag = quality.realtime;
    // The built-in tables (allocates, FFTs: not on the audio thread). Offline (tests, renders) and every shell that does not ask for lazyTables: all of them here, as always. Lazy (the MPC shell): the one cycle
    // tables (a few ms) and the tables the current parameters name are built here; any other table is built when it is first chosen, by a low priority thread that takes the latest request of each
    // oscillator. Until it is ready the oscillator keeps playing the table it had (see wtHeld, below).
    if (quality.realtime && quality.lazyTables)
    {
        ensureBuiltinSingleCycleTables();
        ensureBuiltinWavetables (wavetableMaskOfParams());
        ensureBuiltinWavetableSpectra (morphSpectrumMaskOfParams());
        if (! lazyBank)
        {
            startBuiltinBankBackground();
            lazyBank = true;
        }
    }
    else
    {
        ensureAllBuiltinWavetables();
        ensureBuiltinWavetableSpectra (morphSpectrumMaskOfParams());
    }
    if (auto cs = preparedOscContent())
        for (int o = 0; o < 4; ++o)
            if (cs->userTable[o] && ! cs->userTable[o]->spectrumReady() && morphTypeParamIdx[o] >= 0
                && static_cast<int> (params[static_cast<size_t> (morphTypeParamIdx[o])].load (std::memory_order_relaxed) + 0.5f) != 0)
                cs->userTable[o]->buildSpectrum();
    for (int o = 0; o < 4; ++o)   // the tables the oscillators play when the first block comes: the ones the parameters name (built just now)
    {
        const int idx = wtParamIdx[o];
        const int choice = idx >= 0 ? std::clamp (static_cast<int> (params[static_cast<size_t> (idx)].load (std::memory_order_relaxed) + 0.5f), 0, kNumWavetableChoices - 1) : kWavetableSaw;
        wtHeld[o] = choice == kWavetablePresetTable ? nullptr : builtinWavetableIfReady (choice);
    }
    // the lazily built tables of the keys (they allocate on first use): build them here
    (void) paramIndex();
    (void) fxIndex();
    (void) libKeys (0);   // the library oscillator key table (snprintf, hashing on its first call): not on the audio thread
    (void) destLawOf (0);
    (void) WtOsc::decimatorTaps();
    (void) isImplemented (0);

    const auto tVoices0 = std::chrono::steady_clock::now();
    stopFxWorker();   // stop before resetting voices/resource queues
    clearVoiceResourceBatches();
    voices.clear();
    activeMask = 0;
    heldSrcValid = false;
    voiceResWantMask.store (0, std::memory_order_relaxed);
    voiceResBuiltMask.store (0, std::memory_order_relaxed);
    voiceResWorkerMask = 0;
    // Economy control retires stolen voices immediately and carries their fades in ghosts[]. Full control keeps
    // the original pool so bursts can use every free slot for the 50 ms tails. Live-switchable callers also need all slots.
    const bool fixedGhostPool = quality.fixedVoiceProfile && (economyOf (quality) & kEconomyControl) != 0;
    const int preparedCap = fixedGhostPool ? std::clamp (quality.maxVoices, 1, kMaxVoices) : kMaxVoices;
    preparedMaxUnison = quality.fixedVoiceProfile ? std::clamp (quality.maxUnison, 1, kMaxUnisonVoices) : kMaxUnisonVoices;
    if (!engineMorphScratch)
        engineMorphScratch = std::make_unique<MorphScratch>();
    const int poolSize = preparedCap + kSpareVoices;
    for (int i = 0; i < poolSize; ++i)
    {
        voices.push_back (std::make_unique<Voice>());
        voices.back()->prepare (sampleRate, preparedMaxUnison, engineMorphScratch.get(), true);
        voices.back()->attachPool (&activeMask, i);
    }
    ensureVoiceResourcesSync (computeVoiceResourceMask());
    sustainPendingMask = 0;
    base.assign (paramCount(), 0.0f);
    for (IntDelay* d : { &dlVoices, &dlBusOut[0], &dlBusOut[1], &dlBusIn[0], &dlBusIn[1], &dlMainOut, &dlDirect })
        d->prepare();   // the latency delays get their buffers here: set () on the audio thread must not allocate (test_rt_alloc)
    classifyParams (paramClass);
    gdelta.assign (paramCount(), 0.0f);
    gdeltaR.assign (paramCount(), 0.0f);
    gtouched.assign (static_cast<size_t> (kNumModSlots), 0);
    pdelta.assign (paramCount(), 0.0f);
    ptouched.assign (static_cast<size_t> (kNumModSlots), 0);
    pnumTouched = 0;
    const auto tFx0 = std::chrono::steady_clock::now();
    prepareVoicesMs.store (std::chrono::duration<double, std::milli> (tFx0 - tVoices0).count(), std::memory_order_relaxed);
    {
        int types[kNumFxInstances];
        for (int s = 0; s < kNumFxInstances; ++s) // the types set before prepare ()
            types[s] = static_cast<int> (params[static_cast<size_t> (fxiTypeIndex[s])].load (std::memory_order_relaxed) + 0.5f);
        fxPool.prepare (sampleRate, types);
    }
    if (realtimeFlag)
        startFxWorker();
    budgetEpoch = 0xFFFFFFFFu; // the FX budget is admitted again with the first block
    lastFxBudgetPct = -1;
    fxBudget = synth::FxBudgetResult {};
    for (int s = 0; s < 4; ++s)
        budgetStatus[s].store (0, std::memory_order_relaxed);
    for (int i = 0; i < 3; ++i)
    {
        fx[i].setOverBudget (0u, 0u);
        fx[i].setRack (i);
        fx[i].setPool (&fxPool);
        fx[i].setBusDeferred (i != 0);
        fx[i].prepare (sampleRate, maxBlockFrames);
    }
    prepareFxMs.store (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - tFx0).count(), std::memory_order_relaxed);
    smoothedGain.reset (sampleRate, 0.02);
    presetFadeTotal = std::max (1, static_cast<int> (std::lround (sampleRate * kPresetFadeSeconds)));
    presetFading = false;
    presetFadeLeft = 0;
    presetDeferredCount = 0;
    morphCache.prepare();
    snapValid = false;
    mixCached = latCached = false;
    lastControlSnapEpoch = 0xFFFFFFFFu;
    prevGTouched = false;
    prepared = true;
    reset();
}

void SynthEngine::silence() noexcept
{
    liveMixerRoute.store (0u, std::memory_order_relaxed);
    voiceCountGainCur = voiceCountGainPrev = 1.0f;
    voiceCountGainDb = 0.0f;
    vcgRampStart = 0;
    vcgRampLen = kControlPeriod;
    lastVoiceCountGain.store (1.0f, std::memory_order_relaxed);
    for (auto& g : ghosts)
        g.used = false;
    // the host transport stopped: notes and effect tails end at once, parameters, controllers and content stay
    for (auto& v : voices)
        v->kill();
    for (auto& f : fx)
        f.reset();
    clearLatencyDelays();
    sustainPendingMask = 0;
    numPressed = 0;
    resetSequencers();
}

void SynthEngine::clearLatencyDelays() noexcept
{
    dlVoices.clear();
    dlMainOut.clear();
    dlDirect.clear();
    for (int b = 0; b < 2; ++b)
    {
        dlBusOut[b].clear();
        dlBusIn[b].clear();
    }
}

void SynthEngine::reset()
{
    readoutDemand.store (kReadoutDemandBlocks, std::memory_order_relaxed);
    liveNewestVoiceAge.store (-1.0f, std::memory_order_relaxed);
    fxAsleepShown = 0;
    liveFxAsleep.store (0u, std::memory_order_relaxed);
    liveMixerRoute.store (0u, std::memory_order_relaxed);
    readoutIdle = false;
    for (int ch = 0; ch < 2; ++ch)
        for (int s = 0; s < LiveValues::kMaxStrips; ++s)
        {
            stereoBlock[ch][s] = stereoShown[ch][s] = stereoHold[ch][s] = 0.0f;
            stereoHoldFrames[ch][s] = stereoClipFrames[ch][s] = 0;
            for (int field = 0; field < 6; ++field) liveStereoMeter[field][s].store (0.0f, std::memory_order_relaxed);
        }
    voiceCountGainCur = voiceCountGainPrev = 1.0f;
    voiceCountGainDb = 0.0f;
    vcgRampStart = 0;
    vcgRampLen = kControlPeriod;
    lastVoiceCountGain.store (1.0f, std::memory_order_relaxed);
    for (auto& g : ghosts)
        g.used = false;
    for (auto& v : voices)
        v->kill();
    for (auto& f : fx)
        f.reset();
    clearLatencyDelays();
    mixCached = latCached = false;
    lastControlSnapEpoch = 0xFFFFFFFFu;
    prevGTouched = false;
    heldSrcValid = false;
    for (int c = 0; c < numChannels; ++c)
    {
        bendSemis[c] = modWheel[c] = cc1ModWheel[c] = aftertouch[c] = 0.0f;
        sustainDown[c] = false;
    }
    sustainPendingMask = 0;
    noteCounter = 0;
    numClipHeld = numClipPlaying = 0;
    resetSequencers();
    classicOpening = {};
    classicHistory = classicwt::kHistoryStart;
    voiceCtlCounter = 0;
    spectralScratch->start.reset();
    for (auto& row : chokeLatest)
        for (auto& x : row)
            x = 0;
    for (auto& x : chokeCounter)
        x = 0;
    controlPos = 0;
    tableSwitchHold = 0;
    numPressed = 0;
    haveLastNote = false;
    for (int m = 0; m < kNumMacros; ++m)
        macroOverridden[m] = false;
    for (auto& p : lfoPhase)
        p = 0.0f;
    for (int i = 0; i < 4; ++i)
    {
        rlfo[i].seed (static_cast<uint32_t> (i) * 4093u + 1u);
        rlfoSh[i] = ClassicSampleHoldState{};
        rlfoValue[i] = 0.0f;
        rlfoValueY[i] = -1.0f;
        rlfoUnits[i] = 0.0f;
    }
    for (int i = 0; i < gnumTouched; ++i)
    {
        gdelta[static_cast<size_t> (gtouched[static_cast<size_t> (i)])] = 0.0f;
        gdeltaR[static_cast<size_t> (gtouched[static_cast<size_t> (i)])] = 0.0f;
    }
    gnumTouched = 0;
    for (int i = 0; i < pnumTouched; ++i)
        pdelta[static_cast<size_t> (ptouched[static_cast<size_t> (i)])] = 0.0f;
    pnumTouched = 0;
    classicMasterGain.reset();
    smoothedGain.setCurrentAndTarget (dbToGain (readParam (kParamMasterVolume)) * (readParam (kParamMasterVolume) > -60.0f ? 1.0f : 0.0f));
    activeCount.store (0, std::memory_order_relaxed);
    cntNoteOns = cntNoteOffs = cntUnmatched = cntStolen = 0;
}

float SynthEngine::modVelocity() const noexcept
{
    int latest = -1;
    for (int i = 0; i < numPressed; ++i)
        if (latest < 0 || pressed[i].order > pressed[latest].order)
            latest = i;
    const float velocity = latest >= 0 ? pressed[latest].velocity : lastVelocity;
    if (velocity > 0.0f && base[static_cast<size_t> (paramIndex().classicMatrixTransfer)] >= 0.5f)
        return classicVelocity (velocity, globals.lfoContent != nullptr ? &globals.lfoContent->velocityCurve : nullptr);
    return velocity;
}

bool SynthEngine::hasVoice (const Pressed& n) const noexcept
{
    for (const auto& v : voices)
        if (v->isActive() && !v->isReleased() && !v->killing() && v->playedKey() == n.playedKey && v->channel() == n.channel)
            return true;
    return false;
}

/** Every LFO the modulation matrix routes moves the shared start cursor of the source instrument before the first note, whatever its type, amount or destination (measured):
    the number of routed LFOs picks the start draws of a monophonic note. A free-running LFO does not move it, nor does an LFO that is routed twice count twice. */
classicwt::PrngProfile SynthEngine::noiseGenProfileOf (const Voice* starting) const noexcept
{
    // the draw of a note depends on the number of keys held when it starts (a note whose key is up draws as a detached one, even while its release sounds)
    int held = 0;
    for (const auto& v : voices)
        if (v.get() != starting && v->isActive() && ! v->isReleased() && ! v->killing())
            ++held;
    return held <= 0 ? classicwt::PrngProfile::noiseGen : held == 1 ? classicwt::PrngProfile::noiseGenHeld1 : held == 2 ? classicwt::PrngProfile::noiseGenHeld2 : classicwt::PrngProfile::noiseGenHeld3;
}

int SynthEngine::routedLfoCount() const noexcept
{
    const ParamIndex& pi = paramIndex();
    const SourceMask routed = matrix.sourceMask();
    int count = 0;
    for (int l = 0; l < 10; ++l)
        if (routed.test (srcLfo (l)) && static_cast<int> (base[static_cast<size_t> (pi.lfo[l].syncType)] + 0.5f) != 1)
            ++count;
    for (int r = 0; r < 4; ++r)
        if ((routed.test (srcRlfo (r)) || routed.test (srcRlfoY (r))) && static_cast<int> (base[static_cast<size_t> (pi.rlfo[r].syncType)] + 0.5f) != 1)
            ++count;
    return count;
}

void SynthEngine::startNote (const Pressed& n, bool fromRecall, const Voice* releasing) noexcept
{
    const auto& indices = paramIndex();
    const MasterIdx& mi = indices.master;
    const bool legato = base[static_cast<size_t> (mi.legato)] >= 0.5f;
    const bool glideAlways = base[static_cast<size_t> (mi.portAlways)] >= 0.5f;
    NoteStart ns;
    ns.key = n.key;
    ns.playedKey = n.playedKey;
    ns.channel = n.channel;
    ns.noteId = n.noteId;
    ns.velocity = n.velocity;
    ns.tunedNote = tunedNotes[n.key & 127];
    ns.serial = noteCounter++;
    ns.sequence = ++voiceCtlCounter;
    const int others = fromRecall ? 1 : std::max (0, numPressed - 1); // the pressed notes besides this one
    if (!fromRecall && base[static_cast<size_t> (indices.classicMatrixTransfer)] >= 0.5f)
    {
        // The mono sample and hold LFO of the source restarts its clock (and takes the next measured row of values) at a note on while no voice sounds.
        bool anySounding = false;
        for (const auto& v : voices)
            if (v->isActive() && v->ampEnvelopeSounding())
            {
                anySounding = true;
                break;
            }
        if (!anySounding)
            for (int r = 0; r < 4; ++r)
            {
                const RlfoIdx& ri = indices.rlfo[r];
                if (ri.style >= 0 && static_cast<int> (base[static_cast<size_t> (ri.style)] + 0.5f) == 1 && static_cast<int> (base[static_cast<size_t> (ri.syncType)] + 0.5f) == 1)
                {
                    rlfoSh[r].source = static_cast<int> (base[static_cast<size_t> (ri.sourceLfo)] + 0.5f);
                    rlfo[r].restartClassic (rlfoSh[r]);
                }
            }
    }
    if (legato)
    {
        // legato: a held note is taken over without retriggering the envelopes (pitch glides if the portamento time is set)
        Voice* held = nullptr;
        for (auto& v : voices)
            if (v->isActive() && !v->isReleased() && !v->killing() && (held == nullptr || v->serial() > held->serial()))
                held = v.get();
        if (releasing != nullptr)
            held = const_cast<Voice*> (releasing);
        if (held != nullptr)
        {
            classicOpening.legato (fromRecall ? 0u : ns.serial);
            ns.glide = true;
            held->legatoTo (ns);
            lastNoteSemis = ns.tunedNote;
            haveLastNote = true;
            lastVelocity = n.velocity;
            return;
        }
    }
    ns.glide = haveLastNote && (glideAlways || others > 0);
    ns.glideFromSemis = releasing != nullptr ? releasing->currentSemitones() : lastNoteSemis;
    // Read the imported monophonic sources before allocation can put the old voice into a steal fade.
    uint32_t prevPhase[4][Voice::kPhaseCount];
    const bool mono = base[mi.polyphony] < 1.5f;
    const bool carryNoise = mono && base[indices.noise.on] >= 0.5f && base[indices.noise.classicPlayback] >= 0.5f;
    Voice::NoisePlayback prevNoise;
    bool havePrev = false, prevHeld = false, prevSounding = false;
    int heldBeforeStart = 0;
    const auto readPreviousPhases = [&]
    {
        const Voice* prev = nullptr;
        for (const auto& v : voices)
            if (v->isActive() && !v->killing())
            {
                if (!v->isReleased())
                    ++heldBeforeStart;
                if (prev == nullptr || v->serial() > prev->serial())
                    prev = v.get();
            }
        havePrev = prev != nullptr;
        prevHeld = havePrev && !prev->isReleased();
        prevSounding = havePrev && prev->ampEnvelopeSounding();
        if (carryNoise && havePrev)
            prev->captureNoisePlayback (prevNoise);
        for (int o = 0; havePrev && o < 4; ++o)
            prev->oscPhases (o, prevPhase[o]);
    };
    bool classicMono = carryNoise;
    if (mono)
        for (const auto& osc : indices.osc)
            classicMono = classicMono || (base[osc.type] < 0.5f && base[osc.uniLaw] >= 0.5f);
    if (classicMono)
        readPreviousPhases();

    Voice* chosen = fromRecall && releasing != nullptr && base[static_cast<size_t> (mi.voiceOverride)] >= 0.5f
                        ? const_cast<Voice*> (releasing) // Steal mode: the same voice is retaken
                        : allocateVoice (legato);
    if (chosen == nullptr)
        return;
    for (size_t i = 0; i < voices.size(); ++i)
        if (voices[i].get() == chosen)
            sustainPendingMask &= ~(uint64_t (1) << i); // a pedal hold that belonged to the voice's previous note does not carry over to the new one
    // poly legato: a note played while another is held continues that voice's envelopes instead of attacking again
    const Voice* heldVoice = nullptr;
    if (base[static_cast<size_t> (mi.polyLegato)] >= 0.5f && !legato)
        for (const auto& v : voices)
            if (v.get() != chosen && v->envelopeHeld() && !v->killing())
            {
                heldVoice = v.get();
                break;
            }
    if (!classicMono)
        readPreviousPhases();
    const bool classicMode = base[static_cast<size_t> (indices.classicMatrixTransfer)] >= 0.5f;
    // A voice whose amplitude envelope has ended is gone for the source instrument, however long the engine keeps it (the next note on it draws a fresh start phase)
    const bool stolen = chosen->isActive() && chosen->ampEnvelopeSounding();
    ns.envFromCurrent = classicMode && mono && stolen && !legato; // the imported mono voice retaken by a new note attacks from the envelope values it had
    uint32_t stolenPhase[4][Voice::kPhaseCount] = {};
    if (stolen && classicMode)
        for (int o = 0; o < 4; ++o)
            chosen->oscPhases (o, stolenPhase[o]);
    ns.classicOpening = classicOpening.start (ns.serial, mono, prevSounding, fromRecall);
    ns.classicPrngProfile = !classicMode ? classicwt::PrngProfile::standard
        : (classicPrngProfile == 1 && !mono && prevHeld && ns.serial >= 1 && ns.serial < 5) ? classicwt::PrngProfile::hyperFreePolyHeld
        : (classicPrngProfile == 1 && !mono && prevSounding && ns.serial >= 1) ? classicwt::PrngProfile::hyperFreePolyOverlap
        : (classicPrngProfile == 2 && !mono && (prevSounding || classicOpening.sequence == classicwt::Opening::polyOverlap) && ns.serial >= 1 && ns.serial < 5)
            ? classicwt::PrngProfile::hyperRandomShPolyOverlap
        : (classicPrngProfile == 0 && mono) ? static_cast<classicwt::PrngProfile> (static_cast<int> (classicwt::PrngProfile::monoLfo0) + std::min (routedLfoCount(), classicwt::kMonoLfoProfiles - 1))
        : (classicPrngProfile == 0 && !mono && classicNoiseGenContext) ? noiseGenProfileOf (chosen)
        : static_cast<classicwt::PrngProfile> (classicPrngProfile);
    ns.classicHistory = fromRecall ? 0u : classicwt::historyAppend (classicHistory, prevHeld ? classicwt::kStartHeld : prevSounding ? classicwt::kStartTail : classicwt::kStartDetached);
    classicHistory = ns.classicHistory;
    globals.startHeldKeys = !mono && !fromRecall && (!chosen->isActive() || chosen->isReleased()) ? heldBeforeStart : -1;
    chosen->start (ns, chosen->lastL(), chosen->lastR());
    if (heldVoice != nullptr)
        chosen->inheritEnvelopes (*heldVoice);
    updateLowestNote();
    globals.freeLfoAhead = classicMode ? static_cast<float> (blockFramesLeft / sampleRate) : 0.0f; // the free LFOs of the imported mode read the clock of the end of the block of the note on
    globals.startLfos = classicMode ? routedLfoCount() : -1;
    for (int i = 0; i < forcedDrawCount; ++i)
        if (forcedDrawSerial[i] == ns.serial)
            globals.forcedStartDraw = forcedDrawValue[i];
    chosen->tick (globals, static_cast<int> (std::find_if (voices.begin(), voices.end(), [&] (const auto& p) { return p.get() == chosen; }) - voices.begin()), controlPos);
    globals.freeLfoAhead = 0.0f;
    globals.forcedStartDraw = -1;
    globals.startHeldKeys = -1;
    globals.startLfos = -1;
    applyPhaseOptions (*chosen, havePrev ? prevPhase : nullptr, prevHeld);
    if (stolen && classicMode)
        for (int o = 0; o < 4; ++o)
            chosen->setOscPhases (o, stolenPhase[o]);
    if (prevNoise.loop.sample != nullptr)
        chosen->continueNoisePlayback (prevNoise);
    for (int o = 0; o < 4; ++o)
        if (chosen->multisampleZone (o) >= 0)
        {
            multiZone[o].store (chosen->multisampleZone (o), std::memory_order_relaxed);
            multiKey[o].store (chosen->multisampleKey (o), std::memory_order_relaxed);
        }
    lastNoteSemis = ns.tunedNote;
    haveLastNote = true;
    lastVelocity = n.velocity;
}

/** Phase Memory and Phase Legato of the wavetable oscillators, after the note started (classic wavetable synth manual p.43 and 44). Memory All Voices: the note starts with PHASE and RAND (nothing here). Contiguous: it
    continues with the phase the previous note has now. Per Voice: it starts with the same phase every time, the one captured from the previous note when this mode was entered (the first note after it, with no previous
    note, captures its own). Phase Legato (the oscillator's switch or the global voice.phase_legato, memory on All Voices): a note that starts while the key of the previous note is still held takes that note's phases instead of PHASE and RAND. Arrays: [oscillator][unison voice] or null. */
void SynthEngine::applyPhaseOptions (Voice& v, const uint32_t (*prev)[Voice::kPhaseCount], bool prevHeld) noexcept
{
    for (int o = 0; o < 4; ++o)
    {
        const OscIdx& oi = paramIndex().osc[o];
        const int mode = static_cast<int> (base[static_cast<size_t> (oi.phaseMemory)] + 0.5f);
        const bool wavetable = base[static_cast<size_t> (oi.type)] < 0.5f;
        if (mode != 2)
            memValid[o] = false;   // leaving Per Voice forgets the captured phases: entering it captures again
        if (!wavetable)
            continue;
        if (mode == 1 && prev != nullptr)
            v.setOscPhases (o, prev[o]);
        else if (mode == 2 && base[static_cast<size_t> (paramIndex().classicMatrixTransfer)] < 0.5f)
        {
            if (!memValid[o])
            {
                if (prev != nullptr)
                    std::copy (prev[o], prev[o] + Voice::kPhaseCount, memPhase[o]);
                else
                    v.oscPhases (o, memPhase[o]);
                memValid[o] = true;
            }
            v.setOscPhases (o, memPhase[o]);
        }
        else if (mode == 0 && prev != nullptr)
        {
            const auto& master = paramIndex().master;
            const bool phaseLegato = prevHeld && (base[oi.phaseLegato] >= 0.5f || base[master.voicePhaseLegato] >= 0.5f);
            // The imported mono oscillator keeps its phase and RAND draw until the previous voice falls silent.
            const bool classicMono = base[oi.uniLaw] >= 0.5f && base[master.polyphony] < 1.5f;
            if (phaseLegato || classicMono)
                v.setOscPhases (o, prev[o]);
        }
    }
}

void SynthEngine::noteOn (const Event& e) noexcept
{
    if (e.key < 0 || e.key > 127)
        return;
    const MasterIdx& mi = paramIndex().master;
    ++cntNoteOns;
    Pressed n;
    n.channel = std::clamp<int> (e.channel, 0, numChannels - 1);
    n.velocity = std::isnan (e.value) ? 0.0f : std::clamp (e.value, 0.0f, 1.0f);
    n.noteId = e.noteId;
    n.playedKey = e.key;
    const int scaleType = static_cast<int> (base[static_cast<size_t> (mi.scaleType)] + 0.5f);
    n.key = base[static_cast<size_t> (mi.scaleMode)] < 0.5f ? conformKey (e.key, static_cast<int> (base[static_cast<size_t> (mi.scaleKey)] + 0.5f), scaleType) : e.key;
    if (!(tunedNotes[n.key & 127] == tunedNotes[n.key & 127]))
        return; // the tuning does not map this key
    const int sameNote = static_cast<int> (base[static_cast<size_t> (mi.sameNote)] + 0.5f);
    {
        // a note on while no key and no pedal is down starts a new group: the mono LFOs restart
        bool anyDown = numPressed > 0;
        for (int c = 0; c < numChannels && !anyDown; ++c)
            anyDown = sustainDown[c];
        if (!anyDown)
            for (int l = 0; l < 10; ++l)
                monoCore[l].restart();
    }
    // a key switch of a multisample instrument selects the articulation of the zones that follow
    if (globals.content != nullptr)
        for (int o = 0; o < 4; ++o)
            if (globals.content->instrument[o] != nullptr && globals.content->instrument[o]->isKeySwitchKey (e.key))
            {
                switchKeyAtomic[o].store (e.key, std::memory_order_relaxed);
                switchKeySnap[o] = e.key;
            }

    // a key that is already held
    for (size_t i = 0; i < voices.size(); ++i)
    {
        auto& v = voices[i];
        if (v->isActive() && !v->isReleased() && !v->killing() && v->playedKey() == e.key && v->channel() == n.channel)
        {
            if (sameNote == 2) // Ignore
                return;
            if (sameNote == 0) // Steal: the old note fades out before the new one starts
            {
                sustainPendingMask &= ~(1ull << i);
                v->release (0.0f);
            }
        }
    }
    removePressed (e.key, n.channel);
    n.order = noteCounter;
    if (numPressed < 64)
        pressed[numPressed++] = n;
    else
    {
        for (int j = 0; j + 1 < 64; ++j)
            pressed[j] = pressed[j + 1];
        pressed[63] = n;
    }
    startNote (n, false, nullptr);
}

void SynthEngine::noteOff (const Event& e) noexcept
{
    const int channel = std::clamp<int> (e.channel, 0, numChannels - 1);
    ++cntNoteOffs;
    bool matched = false;
    removePressed (e.key, channel);
    const float relVel = std::isnan (e.value) ? 0.0f : std::clamp (e.value, 0.0f, 1.0f);
    bool recalled = false;
    // imported mode with the same-note limit off (Stack): a note off ends every voice of the key, however many were stacked
    const bool releaseAllOfKey = base[static_cast<size_t> (paramIndex().classicMatrixTransfer)] >= 0.5f
                                 && static_cast<int> (base[static_cast<size_t> (paramIndex().master.sameNote)] + 0.5f) == 1;
    for (size_t i = 0; i < voices.size(); ++i)
    {
        Voice& v = *voices[i];
        if (!v.isActive() || v.isReleased() || v.killing() || v.playedKey() != e.key || v.channel() != channel)
            continue;
        if (!releaseAllOfKey && e.noteId >= 0 && v.noteId() >= 0 && v.noteId() != e.noteId)
            continue;
        matched = true;
        if (sustainDown[channel])
        {
            sustainPendingMask |= (uint64_t (1) << i);
            continue;
        }
        // all voices were busy and a pressed note has none: the releasing voice plays it
        if (!recalled && numPressed >= polyphonyLimit())
        {
            const MasterIdx& mi = paramIndex().master;
            const int priority = static_cast<int> (base[static_cast<size_t> (mi.stealPriority)] + 0.5f);
            int pick = -1;
            for (int k = 0; k < numPressed; ++k)
            {
                if (hasVoice (pressed[k]))
                    continue;
                if (pick < 0)
                    pick = k;
                else if (priority == 0 ? pressed[k].order > pressed[pick].order
                         : priority == 2 ? pressed[k].key > pressed[pick].key
                         : priority == 3 ? pressed[k].key < pressed[pick].key
                         : false)
                    pick = k;
            }
            if (pick >= 0)
            {
                Pressed n = pressed[pick];
                n.velocity = v.velocity();
                const bool killRecall = base[static_cast<size_t> (mi.voiceOverride)] < 0.5f && base[static_cast<size_t> (mi.legato)] < 0.5f;
                if (killRecall)
                {
                    // Kill mode: kill the released voice BEFORE allocateVoice() so it neither double-kills v nor steals another held voice.
                    lastNoteSemis = v.currentSemitones();
                    haveLastNote = true;
                    killOverflowVoice (v);
                    startNote (n, true, nullptr);
                }
                else
                    startNote (n, true, &v);
                recalled = true;
                continue;
            }
        }
        v.release (relVel);
    }
    if (!matched)
        ++cntUnmatched;
}

void SynthEngine::setSustain (int channel, bool down) noexcept
{
    const int first = channel < 0 ? 0 : channel;
    const int last = channel < 0 ? numChannels - 1 : channel;
    for (int c = first; c <= last; ++c)
        sustainDown[c] = down;
    if (down)
        return;
    uint64_t pending = sustainPendingMask;
    while (pending != 0)
    {
        const int i = __builtin_ctzll (pending);
        pending &= pending - 1;
        if (channel < 0 || voices[static_cast<size_t> (i)]->channel() == channel)
        {
            sustainPendingMask &= ~(uint64_t (1) << i);
            voices[static_cast<size_t> (i)]->release (0.0f);
        }
    }
}

/** The MPE axes: axis 0 = X (pan), 1 = Y (slide), 2 = Z (pressure); value 0 .. 1. */
void SynthEngine::applyAxes (int channel, int axis, float value) noexcept
{
    const MasterIdx& mi = paramIndex().master;
    if (base[static_cast<size_t> (mi.mpeOn)] < 0.5f)
        return;
    const int mode = static_cast<int> (base[static_cast<size_t> (mi.mpeXyz)] + 0.5f);
    const bool bipolarY = base[static_cast<size_t> (mi.mpeYBipolar)] >= 0.5f;
    const float y = bipolarY ? std::fabs (2.0f * value - 1.0f) : value;
    if (mode != 0)
    {
        int macro = -1;
        if (mode == 1)
            macro = axis; // X, Y, Z -> macro 1, 2, 3
        else if (axis >= 1)
            macro = axis - 1; // Y, Z -> macro 1, 2
        if (macro >= 0)
        {
            macroOverride[macro] = axis == 1 ? y : value;
            macroOverridden[macro] = true;
        }
    }
    if (axis == 1 && base[static_cast<size_t> (mi.mpeYModwheel)] >= 0.5f)
        modWheel[channel] = y;
}

void SynthEngine::handleEvent (const Event& e) noexcept
{
    const MasterIdx& mi = paramIndex().master;
    const bool mpe = base[static_cast<size_t> (mi.mpeOn)] >= 0.5f;
    switch (e.type)
    {
        case Event::NoteOn:
            if (arpActive())
                arpKeyOn (e);
            else if (extClipActive())
                extClipKeyOn (e);
            else if (clipActive())
                clipKeyOn (e);
            else
                noteOn (e);
            break;
        case Event::NoteOff:
            if (arpActive() || numArpHeld > 0)
                arpKeyOff (e);
            else if (extClipActive() || numExtHeld > 0)
                extClipKeyOff (e);
            else if (clipActive() || numClipHeld > 0 || numClipPlaying > 0)
                clipKeyOff (e);
            else
                noteOff (e);
            break;
        case Event::PitchBend:
        {
            const int channel = std::clamp<int> (e.channel, 0, numChannels - 1);
            const float v = std::isnan (e.value) ? 0.0f : std::clamp (e.value, -1.0f, 1.0f);
            const float up = mpe && channel > 0 ? base[static_cast<size_t> (mi.mpeBendRange)] : base[static_cast<size_t> (mi.bendRange)];
            const float down = mpe && channel > 0 ? up : (base[static_cast<size_t> (mi.bendDownLink)] >= 0.5f ? up : base[static_cast<size_t> (mi.bendDownRange)]);
            bendSemis[channel] = v * (v >= 0.0f ? up : down);
            if (mpe && channel > 0 && base[static_cast<size_t> (mi.mpeBendToX)] >= 0.5f)
            {
                for (auto& vc : voices)
                    if (vc->isActive() && vc->channel() == channel)
                        vc->setExpressionXRaw (v);
                applyAxes (channel, 0, 0.5f + 0.5f * v);
            }
            break;
        }
        case Event::AllNotesOff:
            for (size_t i = 0; i < voices.size(); ++i)
                if (e.channel < 0 || voices[i]->channel() == e.channel)
                {
                    if (e.value >= 0.5f && voices[i]->isActive() && !voices[i]->killing())
                    {
                        // All Sound Off (CC 120, the shell's stop and mains off): the voices stop at once with the short ramp, not through their release stages
                        if ((economyMask.load (std::memory_order_relaxed) & kEconomyControl) != 0)
                            ghostKill (*voices[i]);
                        else
                            voices[i]->startKill();
                    }
                    else if (voices[i]->isActive())
                        voices[i]->release (0.0f);
                    sustainPendingMask &= ~(1ull << i);
                }
            if (e.channel < 0)
            {
                if (e.value >= 0.5f)
                    std::fill (std::begin (sustainDown), std::end (sustainDown), false);
                sustainPendingMask = 0;
                numPressed = 0;
                numClipHeld = numClipPlaying = 0;
                resetSequencers();
            }
            else
            {
                const int ch = std::clamp<int> (e.channel, 0, numChannels - 1);
                if (e.value >= 0.5f)
                    sustainDown[ch] = false;
                int out = 0;
                for (int k = 0; k < numPressed; ++k)
                    if (pressed[k].channel != ch)
                        pressed[out++] = pressed[k];
                numPressed = out;
                stopChannelSequencers (ch);
            }
            break;
        case Event::SustainPedal:
            setSustain (e.channel < 0 ? -1 : std::clamp<int> (e.channel, 0, numChannels - 1), e.value >= 0.5f);
            break;
        case Event::NoteExpression:
            if (std::isfinite (e.value))
            {
                const int channel = std::clamp<int> (e.channel, 0, numChannels - 1);
                for (auto& v : voices)
                    if (v->isActive() && v->channel() == channel && (e.key < 0 || v->playedKey() == e.key))
                        switch (e.expression)
                        {
                            case Event::Tuning: v->setTuningExpression (std::clamp (e.value, -96.0f, 96.0f)); break;
                            case Event::Pressure: v->setPressure (clamp01 (e.value)); break;
                            case Event::Brightness: v->setSlide (clamp01 (e.value)); break;
                            case Event::Pan: v->setExpressionX (std::clamp (e.value * 2.0f - 1.0f, -1.0f, 1.0f)); break;
                        }
                if (e.expression == Event::Pan)
                    applyAxes (channel, 0, clamp01 (e.value));
                else if (e.expression == Event::Brightness)
                    applyAxes (channel, 1, clamp01 (e.value));
                else if (e.expression == Event::Pressure)
                    applyAxes (channel, 2, clamp01 (e.value));
            }
            break;
        case Event::ModWheel:
        {
            const int channel = std::clamp<int> (e.channel, 0, numChannels - 1);
            cc1ModWheel[channel] = modWheel[channel] = std::isfinite (e.value) ? clamp01 (e.value) : 0.0f;
            break;
        }
        case Event::Aftertouch:
        {
            const int channel = std::clamp<int> (e.channel, 0, numChannels - 1);
            aftertouch[channel] = std::isfinite (e.value) ? clamp01 (e.value) : 0.0f;
            if (mpe && channel > 0) // the pressure of a member channel is the Z axis; the pad pressure layer reacts strictly to poly aftertouch (0xA0)
            {
                applyAxes (channel, 2, aftertouch[channel]);
            }
            break;
        }
    }
}

/** Imported mode: the rate of a free running LFO moves with the slots that modulate it (the source clock is global: every voice reads it), by the fourth-root dial law of
    lfoRateHzClassic. A slot reads the sources that have a value without a voice (macros, wheels, aftertouch, the last velocity and note, fixed); the voice sources a slot on
    the rate would read are not available to a clock that no voice owns. Native presets (no classic transfer) and presets without such a slot keep lfoRateMod at 0. */
void SynthEngine::updateFreeRunRateMod() noexcept
{
    const ParamIndex& pi = paramIndex();
    bool any = false;
    if (base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f && matrix.size() > 0)
        for (int l = 0; l < 10 && !any; ++l)
            any = pi.lfo[l].rate >= 0 && matrix.targets (pi.lfo[l].rate);
    if (!any)
    {
        for (float& m : lfoRateMod)
            m = 0.0f;
        return;
    }
    for (int i = 0; i < pnumTouched; ++i)
        pdelta[static_cast<size_t> (ptouched[static_cast<size_t> (i)])] = 0.0f;
    pnumTouched = 0;
    float psrc[kNumSourceIds] = {};
    float mw = 0.0f, at = 0.0f;
    for (int c = 0; c < numChannels; ++c)
    {
        mw = std::max (mw, modWheel[c]);
        at = std::max (at, aftertouch[c]);
    }
    for (int m = 0; m < kNumMacros; ++m)
        psrc[srcMacro (m)] = globals.macro[m];
    psrc[kSrcVelocity] = modVelocity();
    psrc[kSrcNote] = lastNoteSemis * (1.0f / 127.0f);
    psrc[kSrcAftertouch] = at;
    psrc[kSrcModWheel] = mw;
    psrc[kSrcFixed] = 1.0f;
    SourceMask mask = (uint64_t (1) << kSrcVelocity) | (uint64_t (1) << kSrcNote) | (uint64_t (1) << kSrcAftertouch) | (uint64_t (1) << kSrcModWheel) | (uint64_t (1) << kSrcFixed);
    for (int m = 0; m < kNumMacros; ++m)
        mask.set (srcMacro (m));
    EvalContext pc;
    pc.src = psrc;
    pc.global = false;
    pc.delta = pdelta.data();
    pc.touched = ptouched.data();
    pc.numTouched = &pnumTouched;
    pc.maxTouched = kNumModSlots;
    pc.dt = static_cast<float> (kControlPeriod / sampleRate);
    pc.bpm = globals.bpm;
    pc.sourceMask = mask;
    pc.reference = globals.referenceControl;
    matrix.evaluate (pc);
    for (int l = 0; l < 10; ++l)
    {
        const int r = pi.lfo[l].rate;
        const float width = r >= 0 ? destLawOf (static_cast<size_t> (r)).width : 0.0f;
        lfoRateMod[l] = (r >= 0 && width > 0.0f) ? pdelta[static_cast<size_t> (r)] / width : 0.0f;
    }
}

void SynthEngine::advanceFreeRunLfos (int frames) noexcept
{
    const ParamIndex& pi = paramIndex();
    const float seconds = static_cast<float> (frames / sampleRate);
    const float voiceLfoFactor = pi.vctl.lfoFactor (base.data());
    for (int l = 0; l < 10; ++l)
    {
        const LfoIdx& li = pi.lfo[l];
        const int sync = static_cast<int> (base[static_cast<size_t> (li.sync)] + 0.5f);
        const float rate = voiceLfoFactor * lfoRateHzClassic (sync, base[static_cast<size_t> (li.rate)], static_cast<int> (base[static_cast<size_t> (li.division)] + 0.5f), base[static_cast<size_t> (li.rate)], lfoRateMod[l], globals.bpm, 440.0f, lastNoteSemis,
                                                       base[static_cast<size_t> (li.keyTranspose)], base[static_cast<size_t> (li.keyTune)]);
        lfoPhase[l] += rate * seconds;
        lfoPhase[l] -= ffloor (lfoPhase[l]);
    }
}

void SynthEngine::controlTick() noexcept
{
    const double dt = kControlPeriod / sampleRate;
    const float fdt = static_cast<float> (dt);
    const ParamIndex& pi = paramIndex();
    globals.songBeats += globals.playing ? dt * globals.bpm / 60.0 : 0.0;
    globals.songSeconds = globals.songBeats * 60.0 / std::max (globals.bpm, 1.0);
    // global LFO phases (free running; the voices read them for the free-run LFOs) and the shared instance of the mono LFOs
    // Voice scaling belongs to the owning shared clock, once; local/host
    // clocks apply the same factor in Voice::lfoValue.
    const float voiceLfoFactor = pi.vctl.lfoFactor (base.data());
    bool anyDown = numPressed > 0;
    for (int c = 0; c < numChannels && !anyDown; ++c)
        anyDown = sustainDown[c];
    updateFreeRunRateMod();
    for (int l = 0; l < 10; ++l)
    {
        const LfoIdx& li = pi.lfo[l];
        const int sync = static_cast<int> (base[static_cast<size_t> (li.sync)] + 0.5f);
        const float rate = voiceLfoFactor * lfoRateHzClassic (sync, base[static_cast<size_t> (li.rate)], static_cast<int> (base[static_cast<size_t> (li.division)] + 0.5f), base[static_cast<size_t> (li.rate)], lfoRateMod[l], globals.bpm, 440.0f, lastNoteSemis,
                                      base[static_cast<size_t> (li.keyTranspose)], base[static_cast<size_t> (li.keyTune)]);
        lfoPhase[l] += rate * fdt;
        lfoPhase[l] -= ffloor (lfoPhase[l]);   // (ffloor: std::floor for every float, without the libm call)
        const int syncType = static_cast<int> (base[static_cast<size_t> (li.syncType)] + 0.5f);
        if (syncType >= 2 && li.mono >= 0 && base[static_cast<size_t> (li.mono)] >= 0.5f)
            monoCore[l].advance (syncType, base[static_cast<size_t> (li.phase)] * (1.0f / 360.0f), rate, base[static_cast<size_t> (li.delay)] * 0.001f, fdt, anyDown,
                                 lfoDelayClockScale (base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f, sync, globals.bpm));
    }
    for (int r = 0; r < 4; ++r)
    {
        const RlfoIdx& ri = pi.rlfo[r];
        const int sync = static_cast<int> (base[static_cast<size_t> (ri.sync)] + 0.5f);
        const float rate = voiceLfoFactor * lfoRateHz (sync, base[static_cast<size_t> (ri.rate)], static_cast<int> (base[static_cast<size_t> (ri.division)] + 0.5f), globals.bpm, 440.0f, lastNoteSemis,
                                      base[static_cast<size_t> (ri.keyTranspose)], base[static_cast<size_t> (ri.keyTune)]);
        rlfoSh[r].source = static_cast<int> (base[static_cast<size_t> (ri.sourceLfo)] + 0.5f);
        const int rlfoStyle = static_cast<int> (base[static_cast<size_t> (ri.style)] + 0.5f);
        const bool classicRlfo = base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f;
        if (classicRlfo && (rlfoStyle == 3 || rlfoStyle == 4)) // the free running Lorenz / Rossler LFO of the imported mode: 0.08 s of head start at the start of the render, no run beyond 0.1875 / 0.582 units before the first note
            rlfo[r].classicClock (freeAttractorHead (rlfoStyle, rate), noteCounter == 0 ? freeAttractorStart (rlfoStyle) : 0.0f);
        rlfo[r].setSmooth (ri.smooth >= 0 ? 0.01f * base[static_cast<size_t> (ri.smooth)] : 0.0f);
        rlfoValue[r] = rlfo[r].advance (rlfoStyle, rate * fdt, classicRlfo, &rlfoSh[r]);
        rlfoValueY[r] = rlfo[r].yOutput();
        rlfoUnits[r] = rlfo[r].unitsRun();
    }
    // the macros are destinations too: the modulation of the last period moves their control (an MPE axis that drives a macro wins)
    for (int m = 0; m < kNumMacros; ++m)
    {
        const int idx = pi.macro[m];
        if (idx < 0 || macroOverridden[m])
            continue;
        const float knob = clamp01 (base[static_cast<size_t> (idx)] * 0.01f);
        globals.macro[m] = gdelta[static_cast<size_t> (idx)] != 0.0f
            ? clamp01 (modulatedValue (paramTable()[static_cast<size_t> (idx)], destLawOf (static_cast<size_t> (idx)), base[static_cast<size_t> (idx)], gdelta[static_cast<size_t> (idx)]) * 0.01f)
            : knob;
    }
    sustainPendingMask &= activeMask;
    for (uint64_t m = sustainPendingMask; m != 0;)
    {
        const int i = __builtin_ctzll (m);
        m &= m - 1;
        if (voices[static_cast<size_t> (i)]->killing())
            sustainPendingMask &= ~(uint64_t (1) << i); // a voice that was stolen or killed keeps no pending pedal release
    }
    const int liveActive = killExcess();
    {
        const bool mpe = base[static_cast<size_t> (pi.master.mpeOn)] >= 0.5f;
        for (int c = 0; c < numChannels; ++c)
            effBend[c] = bendSemis[c] + (mpe && c > 0 ? bendSemis[0] : 0.0f);
    }
    globals.activeVoices = liveActive;
    // the voice the display reads (the newest, as writeReadout and the global modulation find it): the other voices skip what only the display of an unused LFO needs
    globals.lfoDisplaySkip = !globals.referenceControl && (savingsOff.load (std::memory_order_relaxed) & kSavingLfoDisplay) == 0;
    globals.zeroVoiceSkip = !globals.referenceControl && (savingsOff.load (std::memory_order_relaxed) & kSavingZeroVoice) == 0;
    float lowest = 1000.0f;
    uint32_t newestSerial = 0;
    forEachActive ([&] (int i)
    {
        const Voice& v = *voices[static_cast<size_t> (i)];
        if (!v.killing())
            lowest = std::min (lowest, v.tunedKeyNote());
        newestSerial = std::max (newestSerial, v.serial());
    });
    globals.lowestNote = lowest;
    globals.newestSerial = newestSerial;
    forEachActive ([&] (int i) { voices[static_cast<size_t> (i)]->tick (globals, i); });
    // the global modulation (sources that do not belong to a voice) of the global parameters
    for (int i = 0; i < gnumTouched; ++i)
    {
        gdelta[static_cast<size_t> (gtouched[static_cast<size_t> (i)])] = 0.0f;
        gdeltaR[static_cast<size_t> (gtouched[static_cast<size_t> (i)])] = 0.0f;
    }
    gnumTouched = 0;
    globalModActivity = 0;
    float gsrc[kNumSourceIds] = {};
    const Voice* newest = nullptr; // a voice source on a global destination reads the most recently started active voice
    forEachActive ([&] (int i)
    {
        const Voice* v = voices[static_cast<size_t> (i)].get();
        if (newest == nullptr || v->serial() > newest->serial())
            newest = v;
    });
    for (int m = 0; m < kNumMacros; ++m)
        gsrc[srcMacro (m)] = globals.macro[m];
    for (int l = 0; l < 10; ++l)
    {
        if (!matrix.globalSourceMask().test (srcLfo (l))) // only a global slot reads these values
            continue;
        const LfoIdx& li = pi.lfo[l];
        gsrc[srcLfo (l)] = 0.5f + 0.5f * lfoShape (static_cast<int> (base[static_cast<size_t> (li.shape)] + 0.5f), lfoPhase[l], 1u);
    }
    for (int r = 0; r < 4; ++r)
        gsrc[srcRlfo (r)] = 0.5f + 0.5f * rlfoValue[r];
    for (int r = 0; r < 4; ++r)
        gsrc[srcRlfoY (r)] = 0.5f + 0.5f * rlfoValueY[r];
    float mw = 0.0f, at = 0.0f, pb = 0.0f;
    for (int c = 0; c < numChannels; ++c)
    {
        mw = std::max (mw, modWheel[c]);
        at = std::max (at, aftertouch[c]);
        if (std::fabs (bendSemis[c]) > std::fabs (pb))
            pb = bendSemis[c];
    }
    const float bendRange = base[static_cast<size_t> (pi.master.bendRange)];
    gsrc[kSrcModWheel] = mw;
    gsrc[kSrcAftertouch] = at;
    gsrc[kSrcPitchWheel] = 0.5f + 0.5f * (bendRange > 0.0f ? std::clamp (pb / bendRange, -1.0f, 1.0f) : 0.0f);
    gsrc[kSrcVelocity] = modVelocity();
    gsrc[kSrcNote] = lastNoteSemis * (1.0f / 127.0f);
    gsrc[kSrcActiveVoices] = static_cast<float> (liveActive) * (1.0f / 32.0f);
    gsrc[kSrcFixed] = 1.0f;
    {
        EvalContext ctx;
        // A voice source on a global destination reads the most recently started active voice (a released voice that still sounds counts); with no active voice the voice
        // sources keep the values of the last voice (the connection keeps its last value until the next note), while the sources that have a value without a
        // voice (macros, wheels, aftertouch, velocity, note, active voices, fixed, the random LFOs and the free running LFOs a global slot reads) are the current ones.
        float held[kNumSourceIds];
        if (newest != nullptr)
        {
            std::copy (newest->sourceValues(), newest->sourceValues() + kNumSourceIds, heldSrc);
            heldSrcValid = true;
            ctx.src = newest->sourceValues();
        }
        else if (heldSrcValid)
        {
            std::copy (heldSrc, heldSrc + kNumSourceIds, held);
            for (int m = 0; m < kNumMacros; ++m)
                held[srcMacro (m)] = gsrc[srcMacro (m)];
            for (int l = 0; l < 10; ++l)
                if (matrix.globalSourceMask().test (srcLfo (l)))
                    held[srcLfo (l)] = gsrc[srcLfo (l)];
            for (int r = 0; r < 4; ++r)
                held[srcRlfo (r)] = gsrc[srcRlfo (r)];
            for (int r = 0; r < 4; ++r)
                held[srcRlfoY (r)] = gsrc[srcRlfoY (r)];
            for (int id : { static_cast<int> (kSrcModWheel), static_cast<int> (kSrcAftertouch), static_cast<int> (kSrcPitchWheel), static_cast<int> (kSrcVelocity), static_cast<int> (kSrcNote),
                            static_cast<int> (kSrcActiveVoices), static_cast<int> (kSrcFixed) })
                held[id] = gsrc[id];
            ctx.src = held;
        }
        else
            ctx.src = gsrc;
        ctx.global = true;
        if (! pi.vctl.enabled (base.data())) ctx.sourceMask = voiceControlBypassMask();
        ctx.activeSlots = &globalModActivity;
        ctx.delta = gdelta.data();
        ctx.deltaRight = gdeltaR.data();
        ctx.touched = gtouched.data();
        ctx.numTouched = &gnumTouched;
        ctx.maxTouched = kNumModSlots;
        ctx.dt = fdt;
        ctx.bpm = globals.bpm;
        ctx.reference = globals.referenceControl;
        matrix.evaluate (ctx);
    }
    // The readout without a sounding voice: the voice parameters (filter, oscillators ...) that the sources an idle engine has (macros, mod wheel, aftertouch, pitch
    // wheel, the last velocity / note, fixed) modulate, evaluated once per block like a voice would (audio output unchanged: only writeReadout reads pdelta).
    for (int i = 0; i < pnumTouched; ++i)
        pdelta[static_cast<size_t> (ptouched[static_cast<size_t> (i)])] = 0.0f;
    pnumTouched = 0;
    idleModActivity = 0;
    if (newest == nullptr && (activeTargetCount > 0 || readoutDemand.load (std::memory_order_relaxed) > 0) && matrix.size() > 0)
    {
        float psrc[kNumSourceIds] = {};
        for (int m = 0; m < kNumMacros; ++m)
            psrc[srcMacro (m)] = globals.macro[m];
        psrc[kSrcVelocity] = modVelocity();
        psrc[kSrcNote] = lastNoteSemis * (1.0f / 127.0f);
        psrc[kSrcAftertouch] = at;
        psrc[kSrcPitchWheel] = gsrc[kSrcPitchWheel];
        psrc[kSrcModWheel] = mw;
        psrc[kSrcFixed] = 1.0f;
        SourceMask mask = (uint64_t (1) << kSrcVelocity) | (uint64_t (1) << kSrcNote) | (uint64_t (1) << kSrcAftertouch) | (uint64_t (1) << kSrcPitchWheel)
                        | (uint64_t (1) << kSrcModWheel) | (uint64_t (1) << kSrcFixed);
        for (int m = 0; m < kNumMacros; ++m)
            mask.set (srcMacro (m));
        EvalContext pc;
        pc.src = psrc;
        pc.global = false;
        pc.delta = pdelta.data();
        pc.touched = ptouched.data();
        pc.numTouched = &pnumTouched;
        pc.maxTouched = kNumModSlots;
        pc.dt = fdt;
        pc.bpm = globals.bpm;
        pc.sourceMask = mask;
        pc.idleReadout = true;
        pc.activeSlots = &idleModActivity;
        pc.reference = globals.referenceControl;
        matrix.evaluate (pc);
    }
}

static inline uint32_t computeEffectiveSoloMask (uint32_t rawSoloMask, const float* base, const ParamIndex& pi) noexcept
{
    if (rawSoloMask == 0 || base == nullptr)
        return 0;
    uint32_t eff = 0;
    // Strips 0..3: Osc 1..4 (generators)
    for (int o = 0; o < 4; ++o)
        if ((rawSoloMask & (1u << o)) && (pi.osc[o].on < 0 || base[static_cast<size_t> (pi.osc[o].on)] >= 0.5f))
            eff |= (1u << o);
    // Strip 4: Noise (generator)
    if ((rawSoloMask & (1u << 4)) && (pi.noise.on < 0 || base[static_cast<size_t> (pi.noise.on)] >= 0.5f))
        eff |= (1u << 4);
    // Strips 5..6: Filter 1 and Filter 2 (always valid routing nodes/strips, filter.on is bypass not power)
    if (rawSoloMask & (1u << 5)) eff |= (1u << 5);
    if (rawSoloMask & (1u << 6)) eff |= (1u << 6);
    // Strips 7..8: Bus 1 and Bus 2 (always valid strips)
    if (rawSoloMask & (1u << 7)) eff |= (1u << 7);
    if (rawSoloMask & (1u << 8)) eff |= (1u << 8);
    return eff;
}

void SynthEngine::process (const Event* events, int numEvents, float* left, float* right, int numFrames) noexcept
{
    SB_SECTION (sections::engineRest);
    if (left == nullptr || numFrames <= 0)
        return;
    if (!prepared)
    {
        std::fill (left, left + numFrames, 0.0f);
        if (right != nullptr)
            std::fill (right, right + numFrames, 0.0f);
        return;
    }
    // (left is not cleared here: every 32 frame chunk below copies the Main mix over its frames, so a cleared output would be overwritten before anything reads it)
    // right may be null (mono output): every 32 frame chunk below renders its right channel into a small stack buffer and folds it into left (no allocation, any block size). A given right is written chunk by chunk.
    std::fill (std::begin (stripBlockPeak), std::end (stripBlockPeak), 0.0f);   // the meters of this block start from nothing
    masterBlockPeakL = masterBlockPeakR = 0.0f;
    for (auto& channel : stereoBlock) std::fill (std::begin (channel), std::end (channel), 0.0f);
    lastBlockFrames = numFrames;
    if (voicePendingHead.load (std::memory_order_acquire) != nullptr)
        drainVoicePendingBatches();
    {
        int h = meterHold.load (std::memory_order_relaxed);
        sourceMeters = h > 0;
        if (sourceMeters)
            meterHold.compare_exchange_strong (h, h - 1, std::memory_order_relaxed);   // (a request made since the load stays whole)
    }

    // ---- preset change: the order of the three loads matters (see beginPreset)
    uint32_t genSeen = paramGen.load (std::memory_order_acquire);
    const uint32_t stagedSeen = presetStaged.load (std::memory_order_acquire);
    const uint32_t requestSeen = presetRequest.load (std::memory_order_acquire);
    if (presetFading && presetFadeLeft <= 0)
    {
        applyPresetBoundary();   // the old output is gone: the swap, at the start of this block
        genSeen = paramGen.load (std::memory_order_acquire);
    }
    else if (! presetFading && requestSeen != presetSeen)
    {
        presetSeen = requestSeen;
        presetTargetSeen = presetTarget.load (std::memory_order_acquire);
        if (snapValid && lastOutputPeak > kPresetSilentPeak)
        {
            presetFading = true;
            presetFadeLeft = presetFadeTotal;
        }
        else
        {
            applyPresetBoundary();   // nothing is sounding: no ramp
            genSeen = paramGen.load (std::memory_order_acquire);
        }
    }
    // the parameters and the content of a state that is staged but not swapped yet stay out of the snapshot
    const bool holdState = snapValid && stagedSeen != presetApplied;
    const bool snapMasterMute = !snapValid || snapMasterGain;
    if (presetFading)
    {
        bool overflowed = false;
        for (int i = 0; i < numEvents; ++i)
        {
            const Event& event = events[i];
            if (event.type == Event::AllNotesOff && event.channel < 0 && event.value >= 0.5f)
                presetDeferredCount = 0;   // a host stop supersedes the older stream, even across a preset fade
            else if (presetDeferredCount == kPresetDeferredEvents)
            {
                overflowed = true;
                if (! isMidiReleaseOrStop (event))
                    continue;

                // We cannot deliver every earlier event and this release. Clear the
                // deferred stream first, so none of its older NoteOns can hang later.
                Event stop;
                stop.type = Event::AllNotesOff;
                stop.channel = -1;
                stop.value = 1.0f;
                presetDeferred[0] = stop;
                presetDeferredCount = 1;
            }
            presetDeferred[presetDeferredCount++] = event;
        }
        if (overflowed)
            presetDropped.fetch_add (1u, std::memory_order_relaxed);
        events = nullptr;
        numEvents = 0;
    }
    // ---- block snapshot
    const uint32_t gen = holdState ? snapGen : genSeen;
    const auto content = holdState ? lastContentSnap : contentHub.acquire();
    lastContentSnap = content;
    const bool contentChanged = content.generation != snapContentGen;
    blockDirty = !snapValid || gen != snapGen || contentChanged;
    // What the changed parameters can reach (kParamSlot / kParamTuning / kParamVoice, see classifyParams): the matrix is compiled again only when a slot parameter or the content changed,
    // the tuning table only when a tuning parameter or the content changed, the voices drop what they derived from the parameters only when a parameter they can read changed.
    // kSavingParamDiff off (measurements, the bit identity test): everything is rebuilt on every change, as it was before.
    bool matrixDirty = true, tuningDirty = true, voicesDirty = true, noopGeneration = false;
    if (blockDirty)
    {
        const bool full = !snapValid || (savingsOff.load (std::memory_order_relaxed) & kSavingParamDiff) != 0 || paramClass.size() != base.size();
        if (full)
        {
            for (size_t i = 0; i < base.size(); ++i)
                base[i] = params[i].load (std::memory_order_relaxed);
        }
        else
        {
            uint8_t changed = 0;
            bool anyChanged = false;
            for (size_t i = 0; i < base.size(); ++i)
            {
                const float v = params[i].load (std::memory_order_relaxed);
                uint32_t a, b;
                std::memcpy (&a, &v, sizeof a);
                std::memcpy (&b, &base[i], sizeof b);
                if (a != b) // bit pattern: a value that is only equal as a float (-0 / +0) counts as changed
                {
                    base[i] = v;
                    changed |= paramClass[i];
                    anyChanged = true;
                }
            }
            matrixDirty = contentChanged || content.content != snapContentPtr || (changed & kParamSlot) != 0;
            tuningDirty = contentChanged || (changed & kParamTuning) != 0;
            voicesDirty = contentChanged || (changed & kParamVoice) != 0;
            // a generation that moved without a value or the content changing (a write of the value a parameter already had, a tuning source that was set again): the snapshot is the one
            // of the block before, so nothing it feeds is derived again (the FX budget, the idle effect racks, the master gains and the latency plan keep their inputs)
            noopGeneration = !anyChanged && !contentChanged && content.content == snapContentPtr;
        }
        if (noopGeneration)
        {
            snapGen = gen;
            blockDirty = false;
            matrixDirty = tuningDirty = voicesDirty = false;
        }
        else
        {
            matrix.setContent (content.content);
            statSnapshots.fetch_add (1u, std::memory_order_relaxed);
            if (matrixDirty)
            {
                matrix.compile (base.data());
                statMatrixCompiles.fetch_add (1u, std::memory_order_relaxed);
            }
            if (contentChanged)
                morphCache.clear(); // setContent can also replace the user wavetables
            snapContentPtr = content.content;
            snapGen = gen;
            snapContentGen = content.generation;
            snapValid = true;
            ++snapEpoch;
            if (voicesDirty)
            {
                ++baseEpoch;
                statVoiceEpochs.fetch_add (1u, std::memory_order_relaxed);
            }
        }
    }
    const ParamIndex& pi = paramIndex();
    globals.base = base.data();
    globals.voiceReadout = voiceReadout;
    globals.voiceAudioCut = voiceAudioCut;
    globals.matrix = &matrix;
    globals.lfoContent = content.content;
    globals.monoCore = monoCore;
    globals.sampleRate = sampleRate;
    globals.bpm = tpBpm.load (std::memory_order_relaxed);
    if (tpPlaying.load (std::memory_order_relaxed))
    {
        globals.playing = true;
        globals.songBeats = tpPos.load (std::memory_order_relaxed);
    }
    else
        globals.playing = false;
    globals.songSeconds = globals.songBeats * 60.0 / std::max (globals.bpm, 1.0);
    {
        const bool mpe = base[static_cast<size_t> (pi.master.mpeOn)] >= 0.5f;
        const int xyz = mpe ? static_cast<int> (base[static_cast<size_t> (pi.master.mpeXyz)] + 0.5f) : 0;
        if (xyz != lastXyzMode) // a changed mapping gives the macros back to their knobs
        {
            for (int m = 0; m < kNumMacros; ++m)
                macroOverridden[m] = false;
            lastXyzMode = xyz;
        }
        if (blockDirty && (! mpe || base[static_cast<size_t> (pi.master.mpeYModwheel)] < 0.5f))
            std::copy_n (cc1ModWheel, numChannels, modWheel);
    }
    for (int m = 0; m < kNumMacros; ++m)
        globals.macro[m] = macroOverridden[m] ? macroOverride[m] : (pi.macro[m] >= 0 ? clamp01 (base[static_cast<size_t> (pi.macro[m])] * 0.01f) : 0.0f);
    if ((blockDirty && tuningDirty) || base[static_cast<size_t> (pi.master.tuningMts)] >= 0.5f) // a live MTS-ESP source is asked every block
    {
        statTuningComputes.fetch_add (1u, std::memory_order_relaxed);
        noteTuning.compute (tunedNotes, static_cast<int> (base[static_cast<size_t> (pi.master.tuningScale)] + 0.5f), base[static_cast<size_t> (pi.master.tuningA4)],
                            base[static_cast<size_t> (pi.master.tuningMts)] >= 0.5f);
    }
    globals.noSmoothing = noSmoothingIndex >= 0 && base[static_cast<size_t> (noSmoothingIndex)] >= 0.5f;
    globals.tunedNotes = tunedNotes;
    globals.tuningNoteOnOnly = base[static_cast<size_t> (pi.master.tuningMts)] >= 0.5f && pi.master.tuningMtsNoteOnOnly >= 0 && base[static_cast<size_t> (pi.master.tuningMtsNoteOnOnly)] >= 0.5f
                               && noteTuning.mtsConnected();
    if (blockDirty)
    {
        // Only FXHyperD (among all FX unit types, regardless of enable state or voice count) advances the shared oscillator-start PRNG cursor;
        // Chorus, Delay, Conv, Reverb, EQ, Filter, Comp, Dist, Flanger, Bode, and Utils advance by 0.
        bool hasHyper = false;
        if (base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f)
            for (int slot = 0; slot < kNumFxInstances; ++slot)
                if (fxItemType (base.data(), FxRackItem{ true, slot }) == kFxTypeHyperDimension)
                {
                    hasHyper = true;
                    break;
                }
        classicNoiseGenContext = base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f && pi.noise.classicPlayback >= 0 && pi.noise.type >= 0
                                 && base[static_cast<size_t> (pi.noise.classicPlayback)] >= 0.5f && base[static_cast<size_t> (pi.noise.type)] < 0.5f;
        if (!hasHyper)
            classicPrngProfile = 0;
        else
        {
            bool hasRandomSh = false;
            for (int r = 0; r < 4; ++r)
                if (pi.rlfo[r].style >= 0 && static_cast<int> (base[static_cast<size_t> (pi.rlfo[r].style)] + 0.5f) == 1)
                    hasRandomSh = true;
            classicPrngProfile = hasRandomSh ? 2 : 1;
        }
    }
    globals.channelBendSemis = effBend;
    globals.channelModWheel = modWheel;
    globals.channelAftertouch = aftertouch;
    globals.lfoPhase = lfoPhase;
    globals.rlfoValue = rlfoValue;
    globals.rlfoValueY = rlfoValueY;
    globals.rlfoUnits = rlfoUnits;
    {
        int mu = unisonCap.load (std::memory_order_relaxed);
        const int lowCap = lowUnisonCap.load (std::memory_order_relaxed);
        if (tierLowCap.load (std::memory_order_relaxed) && lowCap > 0)
            mu = std::min (mu, lowCap);
        globals.maxUnison = mu;
    }
    // pin the content set this block reads (hazard slots: the message thread frees a set only when it is neither current nor pinned; a fixed number of steps, see announceContent)
    // While the crossfade of a table switch may run in a voice (tableSwitchHold) the tables and the content stay as they are: the voices get the next switch when this one is over, and the
    // set the old table belongs to stays pinned until then.
    const bool switchOpen = tableSwitchHold > 0;
    globals.content = holdState || switchOpen ? contentHeld : announceContent();
    bool tablesMoved = false;
    for (int o = 0; o < 4; ++o)
        switchKeySnap[o] = switchKeyAtomic[o].load (std::memory_order_relaxed);
    globals.switchKey = switchKeySnap;
    // The table of each oscillator for this block, from the same snapshot of the parameters the voices read: the built-in table the choice names when it is built, else the one the oscillator had
    // (never a substitute; the finished table is handed over by the bank's atomic pointer, so a voice sees an index and a table that belong together or the previous pair), or the user table of
    // the content (null without one: the voice plays the saw).
    if (! switchOpen)
        for (int o = 0; o < 4; ++o)
        {
            const int idx = wtParamIdx[o];
            if (idx < 0)
                continue;
            const int choice = std::clamp (static_cast<int> (base[static_cast<size_t> (idx)] + 0.5f), 0, kNumWavetableChoices - 1);
            const Wavetable* w = wtHeld[o];
            if (choice == kWavetablePresetTable)
                w = contentHeld != nullptr ? contentHeld->userTable[o].get() : nullptr;
            else if (const Wavetable* built = builtinWavetableIfReady (choice))
                w = built;
            tablesMoved = tablesMoved || w != wtHeld[o];
            wtHeld[o] = w;
        }
    if (tablesMoved && activeMask != 0)   // (no voice: nothing crossfades, a note that starts now starts on the new table)
        tableSwitchHold = kTableSwitchFadeSamples + kControlPeriod;   // the voices take the switch at their next control period start, their crossfade ends kTableSwitchFadeSamples later
    globals.wtResolved = wtHeld;
    globals.userSpecSlot = userSpecSlot;
    globals.lazySpectra = lazyBank;
    globals.quality = qualityTier.load (std::memory_order_relaxed);
    globals.economy = economyMask.load (std::memory_order_relaxed);
    globals.scalarFilters = (savingsOff.load (std::memory_order_relaxed) & kSavingVectorFilters) != 0;
    globals.scalarWarp = (savingsOff.load (std::memory_order_relaxed) & kSavingVectorWarp) != 0;
    globals.scalarContent = (savingsOff.load (std::memory_order_relaxed) & kSavingContentKernels) != 0;
    globals.referenceControl = (savingsOff.load (std::memory_order_relaxed) & kSavingVoiceControl) != 0;
    globals.simpleOsc = (savingsOff.load (std::memory_order_relaxed) & kSavingOscSimple) == 0;
    globals.usedSources = matrix.sourceMask();
    globals.morphCache = &morphCache;
    globals.killSeconds = (globals.economy & kEconomyControl) != 0 ? lowKillSeconds.load (std::memory_order_relaxed) : 0.05f;
    globals.lowShareMorph = !lowKeepMorphSpread.load (std::memory_order_relaxed);
    globals.baseEpoch = baseEpoch;
    globals.oversample = fxOversampleIndex >= 0 && base[static_cast<size_t> (fxOversampleIndex)] >= 0.5f;
    globals.spectralScratch = spectralScratch.get();
    globals.chokeLatest = &chokeLatest[0][0];
    globals.chokeCounter = chokeCounter;
    globals.padPressureToCutoff = padPressureToCutoff.load (std::memory_order_relaxed);
    globals.shapeScratch = &engineShapeScratch;
    globals.needSourceMeters = sourceMeters;

    const MasterIdx& mi = pi.master;
    const int fxReverbForce = fxReverbForceIndex;
    int pos = 0, ei = 0;
    bool blockClipped = false;
    const bool eventGrid = (globals.economy & kEconomyControl) != 0;
    while (pos < numFrames)
    {
        if (controlPos == 0)
        {
            soundingAtPeriodStart = 0;
            forEachActive ([&] (int i)
            {
                const Voice* v = voices[static_cast<size_t> (i)].get();
                if (!v->killing() && v->countLevel() > 0.0f)
                    ++soundingAtPeriodStart;
            });
            // the start ledger: configured from the quality here (it changes only when the quality does), one tick per control period before the voices tick
            {
                const int budget = spectralStartBudget.load (std::memory_order_relaxed);
                spectralScratch->start.configure (spectralStartOn.load (std::memory_order_relaxed), budget > 0 ? budget : spectral::kStartBudgetUs);
            }
            spectralScratch->startCache = spectralStartCacheOn.load (std::memory_order_relaxed);
            spectralScratch->start.beginTick();
            controlTick();
            // contentHold[contentHeldSlot ^ 1] remains pinned across the voices' render of this control period so any table-switch crossfade
            // reading the prior ContentSet's userTable stays valid until controlPos wraps to 0.
            // everything below that reads only parameters (and the global modulation) is redone only when one of them changed since the last period
            const bool reverbForceOn = fxReverbForce >= 0 && base[static_cast<size_t> (fxReverbForce)] >= 0.5f;
            const uint32_t mask = effectiveFxMask (fxMask.load (std::memory_order_relaxed), reverbForceOn);
            // the FX budget: admitted again only when the snapshot of the parameters (the effect configuration), the mask or the budget changed; the chains see a changed result like a changed parameter
            const int budgetPct = fxBudgetPct.load (std::memory_order_relaxed);
            bool budgetChanged = false;
            if (snapEpoch != budgetEpoch || mask != lastFxMask || budgetPct != lastFxBudgetPct)
            {
                budgetEpoch = snapEpoch;
                lastFxBudgetPct = budgetPct;
                const synth::FxBudgetResult now = synth::FxBudget::evaluate (base.data(), mask, budgetPct, reverbForceOn);
                budgetChanged = now != fxBudget;
                fxBudget = now;
                if (budgetChanged)
                {
                    budgetStatus[0].store (now.admittedCenti, std::memory_order_relaxed);
                    budgetStatus[1].store (now.requestedCenti, std::memory_order_relaxed);
                    budgetStatus[2].store (static_cast<int> (now.overModules), std::memory_order_relaxed);
                    budgetStatus[3].store (static_cast<int> (now.overSlots), std::memory_order_relaxed);
                    for (auto& f : fx)
                        f.setOverBudget (now.overModules, now.overSlots);
                }
            }
            const bool snapChangedHere = (snapEpoch != lastControlSnapEpoch);
            lastControlSnapEpoch = snapEpoch;
            const bool modActiveOrEnded = (gnumTouched != 0) || prevGTouched;
            prevGTouched = (gnumTouched != 0);
            const bool inputsSame = !snapChangedHere && !modActiveOrEnded && mask == lastFxMask && !budgetChanged;
            const bool mixSame = inputsSame && mixCached;
            lastFxMask = mask;
            // master volume with the global modulation
            if (!mixSame)
            {
                const size_t vi = static_cast<size_t> (mi.volume);
                float db = base[vi];
                if (gdelta[vi] != 0.0f)
                    db = modulatedValue (paramTable()[vi], destLawOf (vi), db, gdelta[vi]);
                const float gain = db > -60.0f ? dbToGain (db) : 0.0f;
                useClassicMasterGain = base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f;
                if (useClassicMasterGain)
                    classicMasterGain.setTarget (gain);
                else if (globals.noSmoothing || snapMasterGain)
                    smoothedGain.setCurrentAndTarget (gain);
                else
                    smoothedGain.setTarget (gain);
                snapMasterGain = false;
                {
                    // master.stereo_routing: 100 % leaves the channels alone, 0 % sums them to mono at -3 dB
                    const size_t ri = static_cast<size_t> (mi.stereoRouting);
                    float r = base[ri] * 0.01f;
                    if (gdelta[ri] != 0.0f)
                        r = modulatedValue (paramTable()[ri], destLawOf (ri), base[ri], gdelta[ri]) * 0.01f;
                    const float phi = (1.0f - clamp01 (r)) * 0.78539816f;
                    routeCos = std::cos (phi);
                    routeSin = std::sin (phi);
                }
            }
            FxFrame frame;
            frame.bpm = globals.bpm;
            frame.period = kControlPeriod;
            frame.lastNote = lastNoteSemis;
            frame.noteOns = noteCounter;
            frame.noSmoothing = globals.noSmoothing;
            frame.songBeats = globals.songBeats;
            frame.content = globals.content;
            frame.realtime = realtimeFlag;
            frame.makeup = fxMakeup.load (std::memory_order_relaxed);
            frame.lowCost = (globals.economy & kEconomyMath) != 0;
            frame.distOs2 = (globals.economy & kEconomyWarp) == 0;
            frame.scalarLoops = (savingsOff.load (std::memory_order_relaxed) & kSavingVectorFilters) != 0;
            frame.muteSkip = (globals.economy & kEconomyControl) != 0 && (savingsOff.load (std::memory_order_relaxed) & kSavingFxMute) == 0;
            const bool latencyKey = (savingsOff.load (std::memory_order_relaxed) & kSavingLatencyKey) == 0;
            for (auto& f : fx)
            {
                f.setLatencyKey (latencyKey);
                f.setSilentSkip ((savingsOff.load (std::memory_order_relaxed) & kSavingFxSilentRack) == 0);
                f.update (base.data(), gdelta.data(), frame, mask, inputsSame);
            }
            // the mixer: the levels of the buses and of the Direct output, their destinations and the rack bypasses
            auto levelOf = [&] (int idx) -> float
            {
                if (idx < 0)
                    return 1.0f;
                float db = base[static_cast<size_t> (idx)];
                if (gdelta[static_cast<size_t> (idx)] != 0.0f)
                    db += gdelta[static_cast<size_t> (idx)];
                return db > -59.99f ? dbToGain (std::min (db, 6.0f)) : 0.0f;
            };
            busGainPrev[1] = busGain[1];
            busGainPrev[2] = busGain[2];
            directGainPrev = directGain;
            if (!mixSame)
            {
                busGain[1] = levelOf (pi.bus1Level);
                busGain[2] = levelOf (pi.bus2Level);
                directGain = levelOf (pi.directLevel);
                busDest[0] = pi.bus1Dest >= 0 ? static_cast<int> (base[static_cast<size_t> (pi.bus1Dest)] + 0.5f) : 0;
                busDest[1] = pi.bus2Dest >= 0 ? static_cast<int> (base[static_cast<size_t> (pi.bus2Dest)] + 0.5f) : 0;
                busBypass[0] = pi.bus1Bypass >= 0 && base[static_cast<size_t> (pi.bus1Bypass)] >= 0.5f;
                busBypass[1] = pi.bus2Bypass >= 0 && base[static_cast<size_t> (pi.bus2Bypass)] >= 0.5f;
                mainBypass = pi.mainBypass >= 0 && base[static_cast<size_t> (pi.mainBypass)] >= 0.5f;
                if (globals.noSmoothing)
                {
                    busGainPrev[1] = busGain[1];
                    busGainPrev[2] = busGain[2];
                    directGainPrev = directGain;
                }
                mixCached = gnumTouched == 0;
            }
            // the latency of the racks and the delays that line the paths up: it changes only with the mixer settings, a chain that was configured in this period, or a latency
            // that the modules of a settled chain report differently (FxChain::configuredNow compares the reported latencies of the rack)
            if (!(mixSame && latCached && !fx[0].configuredNow() && !fx[1].configuredNow() && !fx[2].configuredNow()))
            {
                statLatencyPlans.store (statLatencyPlans.load (std::memory_order_relaxed) + 1u, std::memory_order_relaxed);
                const int dest[2] = { busDest[0], busDest[0] == 2 && busDest[1] == 2 ? 0 : busDest[1] };
                const int lat[2] = { busBypass[0] ? 0 : fx[1].rackLatency (1, false), busBypass[1] ? 0 : fx[2].rackLatency (2, false) };
                const int lat0 = mainBypass ? 0 : fx[0].rackLatency (0, false);
                const LatencyPlan plan = LatencyPlan::compute (lat0, lat, dest);
                dlVoices.set (plan.voicesToMain);
                for (int b = 0; b < 2; ++b)
                {
                    dlBusOut[b].set (plan.busOut[b]);
                    dlBusIn[b].set (plan.busIn[b]);
                }
                dlMainOut.set (plan.mainOut);
                dlDirect.set (plan.direct);
                const int latR[2] = { busBypass[0] ? 0 : fx[1].rackLatency (1, true), busBypass[1] ? 0 : fx[2].rackLatency (2, true) };
                const LatencyPlan rep = LatencyPlan::compute (mainBypass ? 0 : fx[0].rackLatency (0, true), latR, dest);
                reportedLatency.store (rep.total, std::memory_order_relaxed);
                latCached = true;
            }
        }
        int end = std::min (numFrames, pos + (kControlPeriod - controlPos));
        blockFramesLeft = numFrames - pos;
        auto countSounding = [&] () -> int
        {
            int cnt = 0;
            forEachActive ([&] (int i)
            {
                const Voice* v = voices[static_cast<size_t> (i)].get();
                if (!v->killing() && v->countLevel() > 0.0f)
                    ++cnt;
            });
            return cnt;
        };
        int soundingBeforeMid = 0;
        bool midNoteOn = false;
        if (pos == 0 && ! presetFading && presetDeferredCount > 0)   // (while the old output ramps down they wait: the swap would end them)
        {
            for (int k = 0; k < presetDeferredCount; ++k)   // the events of the swap window play in the new state, before the events of this block
                handleEvent (presetDeferred[k]);
            presetDeferredCount = 0;
        }
        if (eventGrid)
        {
            // Tier low groups events on the control grid. Imported note gates
            // keep their event frames, including a pedal release and two gates
            // at the same sample.
            while (ei < numEvents && events[ei].frame < end)
            {
                const Event& event = events[ei];
                const bool timedGate = event.type == Event::NoteOn || event.type == Event::NoteOff
                    || event.type == Event::SustainPedal
                    || (event.type == Event::AllNotesOff && event.value < 0.5f);
                if (timedGate && event.frame > pos && base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f)
                {
                    end = event.frame;
                    break;
                }
                handleEvent (events[ei++]);
            }
        }
        else
        {
            if (controlPos != 0 && ei < numEvents && events[ei].frame <= pos)
                soundingBeforeMid = countSounding();
            while (ei < numEvents && events[ei].frame <= pos)
            {
                if (controlPos != 0 && events[ei].type == Event::NoteOn)
                    midNoteOn = true;
                handleEvent (events[ei++]);
            }
            if (ei < numEvents)
                end = std::min (end, std::max (events[ei].frame, pos + 1));
            end = nextSequencerFrames (pos, end);
        }
        if (arpRunning && numArpHeld > 0 && arpNextStepSample <= seqSampleClock + 1e-6)
            advanceSequencers (0);
        const int n = end - pos;
        auto updateVcg = [&] (int soundingBefore, int stepSamples)
        {
            voiceCountGainPrev = voiceCountGainCur;
            const bool importedNoVcg = !voiceCountAlphaExplicit.load (std::memory_order_relaxed)
                && base[static_cast<size_t> (pi.classicMatrixTransfer)] >= 0.5f;
            const float alpha = importedNoVcg ? 0.0f : voiceCountAlpha.load (std::memory_order_relaxed);
            if (alpha <= 0.0f)
            {
                voiceCountGainCur = 1.0f;
                voiceCountGainDb = 0.0f;
            }
            else
            {
                const MasterIdx& mIdx = paramIndex().master;
                const bool monoOrLegato = (base[static_cast<size_t> (mIdx.polyphony)] <= 1.0f) || (base[static_cast<size_t> (mIdx.legato)] >= 0.5f);
                float s1 = 0.0f, s2 = 0.0f;
                int counted = 0;
                forEachActive ([&] (int i)
                {
                    const Voice* v = voices[static_cast<size_t> (i)].get();
                    if (v->killing())
                        return;
                    const float a = v->countLevel();
                    if (a > 0.0f)
                    {
                        ++counted;
                        s1 += a;
                        s2 += a * a;
                    }
                });
                float n_eff = 1.0f;
                if (!monoOrLegato && counted > 1 && s2 >= 1e-12f)
                {
                    n_eff = (s1 * s1) / s2;
                    if (n_eff < 1.0f)
                        n_eff = 1.0f;
                }
                float T = 1.0f;
                float targetDb = 0.0f;
                const bool vcgCache = (savingsOff.load (std::memory_order_relaxed) & kSavingVcgCache) == 0;
                if (n_eff <= 1.0f)
                {
                    T = 1.0f;
                    targetDb = 0.0f;
                }
                else
                {
                    // T and targetDb are functions of n_eff and alpha alone, and those are the same period after period while the voices sound: the two libm calls are made when either changed
                    uint32_t nBits, aBits;
                    std::memcpy (&nBits, &n_eff, sizeof nBits);
                    std::memcpy (&aBits, &alpha, sizeof aBits);
                    if (vcgCache && vcgTargetOk && vcgKeyNeff == nBits && vcgKeyAlpha == aBits)
                    {
                        T = vcgT;
                        targetDb = vcgTargetDb;
                    }
                    else
                    {
                        T = std::pow (n_eff, -alpha);
                        targetDb = -alpha * (20.0f * std::log10 (n_eff));
                        vcgKeyNeff = nBits;
                        vcgKeyAlpha = aBits;
                        vcgT = T;
                        vcgTargetDb = targetDb;
                        vcgTargetOk = true;
                    }
                }
                if (soundingBefore == 0)
                {
                    voiceCountGainCur = T;
                    voiceCountGainPrev = T;
                    voiceCountGainDb = targetDb;
                }
                else
                {
                    const float dtMs = (static_cast<float> (stepSamples) / static_cast<float> (sampleRate)) * 1000.0f;
                    const float maxDownDb = 3.0f * dtMs;
                    const float maxUpDb = 0.15f * dtMs;
                    if (targetDb < voiceCountGainDb)
                        voiceCountGainDb = std::max (voiceCountGainDb - maxDownDb, targetDb);
                    else if (targetDb > voiceCountGainDb)
                        voiceCountGainDb = std::min (voiceCountGainDb + maxUpDb, targetDb);
                    // the third call: the gain of the stepped level, the same value once the level has reached its target
                    if (voiceCountGainDb == targetDb)
                        voiceCountGainCur = T;
                    else
                    {
                        uint32_t dBits;
                        std::memcpy (&dBits, &voiceCountGainDb, sizeof dBits);
                        if (vcgCache && vcgGainOk && vcgKeyDb == dBits)
                            voiceCountGainCur = vcgDbGain;
                        else
                        {
                            voiceCountGainCur = std::pow (10.0f, voiceCountGainDb * 0.05f);
                            vcgKeyDb = dBits;
                            vcgDbGain = voiceCountGainCur;
                            vcgGainOk = true;
                        }
                    }
                }
                if (std::fabs (voiceCountGainCur - T) < 1e-6f)
                {
                    voiceCountGainCur = T;
                    voiceCountGainDb = targetDb;
                }
            }
            lastVoiceCountGain.store (voiceCountGainCur, std::memory_order_relaxed);
        };
        if (controlPos == 0)
        {
            updateVcg (soundingAtPeriodStart, kControlPeriod);
            vcgRampStart = 0;
            vcgRampLen = kControlPeriod;
        }
        else if (midNoteOn)
        {
            const float curFrac = clamp01 (static_cast<float> (controlPos - vcgRampStart) / static_cast<float> (std::max (1, vcgRampLen)));
            const float curG = lerp (voiceCountGainPrev, voiceCountGainCur, curFrac);
            voiceCountGainCur = voiceCountGainPrev = curG;
            voiceCountGainDb = 20.0f * std::log10 (std::max (curG, 1.0e-6f));
            // the step and the ramp run to the end of the control period, not to the end of this segment: the segment ends at the next event or at the end of the host block, and the gain
            // must not depend on the host block size
            const int toPeriodEnd = std::max (1, kControlPeriod - controlPos);
            updateVcg (soundingBeforeMid, toPeriodEnd);
            vcgRampStart = controlPos;
            vcgRampLen = toPeriodEnd;
        }

        // Keep the sounding masks through staging and fade. A load starting mid-block
        // publishes its stage before its mask pair, so check the stage after reading the pair.
        const uint32_t masks = mixerMasks.load (std::memory_order_acquire);
        if (!holdState && !presetFading && presetStaged.load (std::memory_order_acquire) == presetApplied)
        {
            globals.mixerSoloMask = computeEffectiveSoloMask ((masks >> kMixerSoloShift) & kMixerMuteBits, base.data(), pi);
            globals.mixerMuteMask = masks & kMixerMuteBits;
        }
        // the voices add to Main, Bus 1, Bus 2 and Direct; the buses run through their racks and go to their destination, Main through the Main rack
        for (int t = 0; t < 4; ++t)
        {
            std::fill (mixL[t], mixL[t] + n, 0.0f);
            std::fill (mixR[t], mixR[t] + n, 0.0f);
        }
        MixOut mo;
        uint32_t mixerRoutes = 0;
        mo.mixerRoutes = &mixerRoutes;
        for (int t = 0; t < 4; ++t)
        {
            mo.l[t] = mixL[t];
            mo.r[t] = mixR[t];
        }
        if (sourceMeters)
        {
            for (int s = 0; s < 7; ++s)
            {
                std::fill (stripMixL[s], stripMixL[s] + n, 0.0f);
                std::fill (stripMixR[s], stripMixR[s] + n, 0.0f);
            }
            mo.meterL = stripMixL;
            mo.meterR = stripMixR;
        }
        forEachActive ([&] (int i) { voices[static_cast<size_t> (i)]->render (mo, n, controlPos); });
        addGhosts (n);
        if (voiceCountGainPrev != 1.0f || voiceCountGainCur != 1.0f)
        {
            float gRamp[kControlPeriod];
            if (vcgRampStart == 0 && vcgRampLen == kControlPeriod)
            {
                const float invPeriod = 1.0f / static_cast<float> (kControlPeriod);
                for (int i = 0; i < n; ++i)
                    gRamp[i] = lerp (voiceCountGainPrev, voiceCountGainCur, static_cast<float> (controlPos + i + 1) * invPeriod);
            }
            else
            {
                const float invLen = 1.0f / static_cast<float> (vcgRampLen);
                for (int i = 0; i < n; ++i)
                    gRamp[i] = lerp (voiceCountGainPrev, voiceCountGainCur, clamp01 (static_cast<float> (controlPos - vcgRampStart + i + 1) * invLen));
            }
            for (int t = 0; t < 4; ++t)
            {
                simd::mulRamp (mixL[t], gRamp, n);
                simd::mulRamp (mixR[t], gRamp, n);
            }
        }
        if (sourceMeters)
            for (int s = 0; s < 7; ++s)
            {
                const auto peaks = peak::stereoPeaks (stripMixL[s], stripMixR[s], n);
                stereoBlock[0][s] = std::max (stereoBlock[0][s], peaks.left);
                stereoBlock[1][s] = std::max (stereoBlock[1][s], peaks.right);
                stripBlockPeak[s] = std::max (stripBlockPeak[s], std::max (peaks.left, peaks.right));
            }
        for (int b = 1; b <= 2; ++b)   // Bus 1, Bus 2: what the voices send into them, before the rack of the bus
        {
            const float pk = peak::peakAbsPair (mixL[b], mixR[b], n);
            stripBlockPeak[6 + b] = std::max (stripBlockPeak[6 + b], pk);
        }
        dlVoices.process (mixL[0], mixR[0], n);
        dlDirect.process (mixL[3], mixR[3], n);
        dlBusIn[0].process (mixL[1], mixR[1], n); // a bus that is fed by the other waits for what the first sends into it
        dlBusIn[1].process (mixL[2], mixR[2], n);
        // Voices have already applied their per-note routing and contributed the same effective
        // closure here. Never close a bus because its unmodulated knob happens to be zero.
        const bool anySolo = globals.mixerSoloMask != 0;
        if (anySolo && mixerRoutes == 0)
        {
            // No rendered voice: continue the previous closure for release tails until the
            // parameters/masks change. On a new state use the base routing as the idle fallback.
            const uint32_t previous = mixerRouteSnapshot();
            if (mixerRouteEpoch == globals.baseEpoch && mixerRouteMatches (previous, globals.mixerSoloMask, globals.mixerMuteMask))
                mixerRoutes = previous & 0x3ffu;
            else
                mixerRoutes = computeMixerRouteState (globals.mixerSoloMask, globals.mixerMuteMask, [&] (int index) noexcept {
                    return base[static_cast<size_t> (index)];
                }).activeMask();
        }
        const uint32_t snapshot = anySolo ? packMixerRoute (mixerRoutes, globals.mixerSoloMask, globals.mixerMuteMask) : 0u;
        if (snapshot != mixerRouteSnapshot())
            liveMixerRoute.store (snapshot, std::memory_order_relaxed);
        mixerRouteEpoch = globals.baseEpoch;
        const auto busGainForSolo = [&] (int strip) noexcept {
            return (globals.mixerMuteMask & (1u << strip)) == 0 && (!anySolo || (mixerRoutes & (1u << strip)) != 0) ? 1.0f : 0.0f;
        };
        const float busSoloGains[2] = { busGainForSolo (7), busGainForSolo (8) };
        auto runBus = [&] (int b) // b = 1, 2
        {
            const int busStrip = 6 + b; // b=1 -> strip 7, b=2 -> strip 8
            const float busSoloGain = busSoloGains[b - 1];

            // the makeup of the bypassed effects of this bus (Quality::fxMakeup): the gain that makes what the bus adds to Main as loud as the active effects would have, given how much
            // of the bus input is a copy of what Main carries (a send of a source that also plays in Main): see makeupOfBus
            float mkGain = 1.0f, mkPrev = 1.0f;
            if (!busBypass[b - 1])
            {
                makeupOfBus (b, n, mkPrev, mkGain);
                fx[b].process (mixL[b], mixR[b], n, controlPos);
            }
            float outL[kControlPeriod], outR[kControlPeriod];
            if (busGainPrev[b] == busGain[b] && mkGain == 1.0f && mkPrev == 1.0f)
            {
                const float c = busGain[b] * busSoloGain;
                for (int i = 0; i < n; ++i)
                {
                    outL[i] = mixL[b][i] * c;
                    outR[i] = mixR[b][i] * c;
                }
            }
            else
            {
                for (int i = 0; i < n; ++i)
                {
                    const float g = lerp (busGainPrev[b], busGain[b], static_cast<float> (controlPos + i + 1) * (1.0f / static_cast<float> (kControlPeriod)));
                    const float mk = mkGain == 1.0f && mkPrev == 1.0f ? 1.0f : lerp (mkPrev, mkGain, static_cast<float> (i + 1) / static_cast<float> (n));
                    outL[i] = mixL[b][i] * g * mk * busSoloGain;
                    outR[i] = mixR[b][i] * g * mk * busSoloGain;
                }
            }
            const auto busPeaks = peak::stereoPeaks (outL, outR, n);
            stereoBlock[0][busStrip] = std::max (stereoBlock[0][busStrip], busPeaks.left);
            stereoBlock[1][busStrip] = std::max (stereoBlock[1][busStrip], busPeaks.right);
            dlBusOut[b - 1].process (outL, outR, n);
            const int dest = busDest[b - 1] == 2 && b == 2 && busDest[0] == 2 ? 0 : busDest[b - 1]; // both choose Other bus: bus 2 acts as Main (no feedback)
            const int to = dest == 1 ? 3 : (dest == 2 ? 3 - b : 0);
            for (int i = 0; i < n; ++i)
            {
                mixL[to][i] += outL[i];
                mixR[to][i] += outR[i];
            }
        };
        if (busDest[1] == 2 && busDest[0] != 2) // bus 2 feeds bus 1: it runs first
        {
            runBus (2);
            runBus (1);
        }
        else
        {
            runBus (1);
            runBus (2);
        }
        if (!mainBypass)
            fx[0].process (mixL[0], mixR[0], n, controlPos);
        {
            // the display's "rack asleep" bits (LiveValues::fxAsleep): a rack that was called and did not run (the silent rack rule); a bypassed rack is not called and
            // reports 0. Written only when a bit changes.
            const uint32_t asleep = (!mainBypass && fx[0].asleep() ? 1u : 0u) | (!busBypass[0] && fx[1].asleep() ? 2u : 0u) | (!busBypass[1] && fx[2].asleep() ? 4u : 0u);
            if (asleep != fxAsleepShown)
            {
                fxAsleepShown = asleep;
                liveFxAsleep.store (asleep, std::memory_order_relaxed);
            }
        }
        dlMainOut.process (mixL[0], mixR[0], n);
        float monoRight[kControlPeriod];   // n <= kControlPeriod: the right channel of a mono output, dropped after the fold below
        float* const chunkRight = right != nullptr ? right + pos : monoRight;
        std::copy (mixL[0], mixL[0] + n, left + pos);
        std::copy (mixR[0], mixR[0] + n, chunkRight);
        {
            // master volume (smoothed), stereo routing, Direct (past every rack and the routing, scaled by its own level), the master volume on everything that reaches the output, the Direct sum included
            // (it did not before: a Direct source ignored master.volume), and the safety stage: dsp/master_stage.h (the same samples as the per sample loop it replaced)
            master::Params mp;
            mp.routeCos = routeCos;
            mp.routeSin = routeSin;
            mp.directPrev = directGainPrev;
            mp.directNow = directGain;
            mp.controlPos = controlPos;
            mp.clipped = &blockClipped;
            if (useClassicMasterGain)
                master::stage (left + pos, chunkRight, mixL[3], mixR[3], end - pos, mp, classicMasterGain);
            else
                master::stage (left + pos, chunkRight, mixL[3], mixR[3], end - pos, mp, smoothedGain);
        }
        const bool masterMuted = (globals.mixerMuteMask & (1u << 9)) != 0;
        {
            // Mute an already silent output immediately. A live unmute still
            // ramps up because a held voice can be sounding behind the mute.
            const float target = masterMuted ? 0.0f : 1.0f;
            if (pos == 0 && (snapMasterMute || (masterMuted && lastOutputPeak == 0.0f)))
                masterMuteGain = target;
            if (masterMuteGain != target)
            {
                const int len = end - pos;
                const float step = (target - masterMuteGain) / static_cast<float> (len);
                float g = masterMuteGain;
                for (int i = 0; i < len; ++i)
                {
                    g += step;
                    left[pos + i] *= g;
                    chunkRight[i] *= g;
                }
                masterMuteGain = target;
            }
            else if (masterMuted)
            {
                std::fill (left + pos, left + end, 0.0f);
                std::fill (chunkRight, chunkRight + (end - pos), 0.0f);
            }
        }
        if (presetFading)
        {
            // the old preset's output goes down linearly over presetFadeTotal samples, then stays at 0 until the swap at the next block start
            const float step = 1.0f / static_cast<float> (presetFadeTotal);
            for (int i = 0; i < n; ++i)
            {
                const float g = presetFadeLeft > 0 ? static_cast<float> (presetFadeLeft) * step : 0.0f;
                if (presetFadeLeft > 0)
                    --presetFadeLeft;
                left[pos + i] *= g;
                chunkRight[i] *= g;
            }
        }
        // Master L/R in one pass over the output, before any mono fold.
        const auto outputPeak = peak::stereoPeaks (left + pos, chunkRight, n);
        masterBlockPeakL = std::max (masterBlockPeakL, outputPeak.left);
        masterBlockPeakR = std::max (masterBlockPeakR, outputPeak.right);
        stereoBlock[0][LiveValues::kMasterStrip] = masterBlockPeakL;
        stereoBlock[1][LiveValues::kMasterStrip] = masterBlockPeakR;
        if (right == nullptr)
            for (int i = 0; i < n; ++i)
                left[pos + i] = 0.5f * (left[pos + i] + monoRight[i]);
        controlPos = (controlPos + n) % kControlPeriod;
        tableSwitchHold = std::max (0, tableSwitchHold - n);
        advanceSequencers (n);
        if (controlPos == 0 && tableSwitchHold == 0)
            contentHold[contentHeldSlot ^ 1].store (nullptr, std::memory_order_release);   // no crossfade reads the set of before any more
        pos = end;
    }
    if (blockClipped)
        clipFlag.store (true, std::memory_order_relaxed);
    lastOutputPeak = std::max (masterBlockPeakL, masterBlockPeakR);
    while (ei < numEvents)
        handleEvent (events[ei++]);
    if (arpRunning && numArpHeld > 0 && arpNextStepSample <= seqSampleClock + 1e-6)
        advanceSequencers (0);

    killExcess(); // the overflow of the Kill mode is resolved before the count is reported
    int count = 0;
    forEachActive ([&] (int i) { count += voices[static_cast<size_t> (i)]->killing() ? 0 : 1; }); // a voice in its 50 ms kill fade is on its way out: the count stays within the polyphony
    activeCount.store (count, std::memory_order_relaxed);
    bool writeNow = true;
    if ((savingsOff.load (std::memory_order_relaxed) & kSavingReadoutCadence) == 0)
    {
        int d = readoutDemand.load (std::memory_order_relaxed);
        if (d > 0)
            readoutDemand.compare_exchange_strong (d, d - 1, std::memory_order_relaxed); // (a poll since the load stays whole)
        else
            writeNow = false;
    }
    if (writeNow)
    {
        if (readoutIdle)
        {
            // blocks passed without a readout: the meters start again from nothing (their memory would show a peak from before the pause)
            std::fill (std::begin (stripShown), std::end (stripShown), 0.0f);
            masterShownL = masterShownR = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int s = 0; s < LiveValues::kMaxStrips; ++s)
                {
                    stereoShown[ch][s] = stereoHold[ch][s] = 0.0f;
                    stereoHoldFrames[ch][s] = stereoClipFrames[ch][s] = 0;
                }
        }
        readoutIdle = false;
        publishStats();
        writeReadout();
    }
    else
    {
        readoutIdle = true;
        publishMissing();
    }
    blockCounter.fetch_add (1, std::memory_order_relaxed);
}

} // namespace synth
} // namespace synthyboy

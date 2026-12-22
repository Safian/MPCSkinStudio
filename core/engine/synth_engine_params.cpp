// SynthyBoy - engine: parameter storage, defaults and the preset boundary.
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
namespace synth
{
float SynthEngine::readParam (uint32_t id) const noexcept
{
    const int i = findParamIndex (id);
    return i >= 0 ? params[static_cast<size_t> (i)].load (std::memory_order_relaxed) : 0.0f;
}

void SynthEngine::setParam (uint32_t id, float plain) noexcept
{
    setParamAt (findParamIndex (id), plain);
}

void SynthEngine::setParamAt (int i, float plain) noexcept
{
    if (i < 0 || i >= static_cast<int> (paramCount()) || std::isnan (plain))
        return;
    const bool changed = storeParamAt (i, plain);
    // a write of the value the parameter already holds (the host and the display repeat values) needs no new snapshot: the generation moves only for a changed bit pattern
    // (kSavingParamDiff off: as before, every write moves it)
    if (changed || (savingsOff.load (std::memory_order_relaxed) & kSavingParamDiff) != 0)
        paramGen.fetch_add (1u, std::memory_order_release);
}

int SynthEngine::applyDefaultParams() noexcept
{
    const ParamInfo* table = paramTable();
    const int count = static_cast<int> (paramCount());
    int written = 0;
    for (int i = 0; i < count; ++i)
        if (paramHook[static_cast<size_t> (i)] != 0)   // the other defaults are in `params` already (the constructor): a write of them changes nothing
        {
            setParamAt (i, table[i].def);
            ++written;
        }
    return written;
}

void SynthEngine::setPresetParams (const ParamValues& values) noexcept
{
    presetStaged.fetch_add (1u, std::memory_order_acq_rel);   // first: from here the audio thread keeps the snapshot of the old state until beginPreset () and its swap
    const int count = static_cast<int> (paramCount());
    for (int i = 0; i < count; ++i)
        if (! std::isnan (values.plain[i]))
            storeParamAt (i, values.plain[i]);
    setMixerMasks (values.mixerMute, values.mixerSolo);   // the masks are part of the preset: ParamValues::defaults() carries none, so that clears them, as a load does
}

void SynthEngine::beginPreset() noexcept
{
    paramGen.fetch_add (1u, std::memory_order_release);        // generation first, request second: a block that sees the request sees the new generation (process loads generation, staged, request in this order,
    presetTarget.store (presetStaged.load (std::memory_order_acquire), std::memory_order_release);   // the stages this request covers: the swap marks exactly these as applied
    presetRequest.fetch_add (1u, std::memory_order_acq_rel);   // and holds the snapshot while a stage is not swapped yet, so a block that sees only the generation ignores it)
}

/** The swap of a preset change, audio thread, at a block start with the output silent: what a fresh engine starts with, except the controllers of the player (bend, mod wheel, sustain pedal state). */
void SynthEngine::applyPresetBoundary() noexcept
{
    silence();   // voices, ghosts, the effect racks (their state and LFO phases), the latency delays, the voice count gain, held keys
    for (bool& valid : memValid)
        valid = false;   // Phase Memory Per Voice captures again in the new preset
    for (auto& v : voices)
    {
        v->reset();   // kill () keeps the last bus levels a new note on the voice would declick from
    }
    noteCounter = 0;
    numClipHeld = numClipPlaying = 0;
    resetSequencers();
    classicOpening = {};
    classicHistory = classicwt::kHistoryStart;
    voiceCtlCounter = 0;
    lastNoteSemis = 60.0f;
    lastVelocity = 0.0f;
    haveLastNote = false;
    heldSrcValid = false;
    spectralScratch->start.reset();
    for (auto& row : chokeLatest)
        for (auto& x : row)
            x = 0;
    for (auto& x : chokeCounter)
        x = 0;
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
    mixCached = latCached = false;
    lastControlSnapEpoch = 0xFFFFFFFFu;
    prevGTouched = false;
    controlPos = 0;
    tableSwitchHold = 0;   // no voice is left that crossfades: the tables and the content of the new state are taken in this block
    snapMasterGain = true;
    ++baseEpoch;   // what a voice derived from the parameters (and kept after its note ended) is derived again: a note starts as on a fresh engine
    presetFading = false;
    presetFadeLeft = 0;
    presetApplied = presetTargetSeen;
    presetSwapCount.fetch_add (1u, std::memory_order_release);
}

bool SynthEngine::storeParamAt (int i, float plain) noexcept
{
    const float v = constrainValue (paramTable()[i], plain);
    const float held = params[static_cast<size_t> (i)].load (std::memory_order_relaxed);
    uint32_t newBits, heldBits;
    std::memcpy (&newBits, &v, sizeof newBits);
    std::memcpy (&heldBits, &held, sizeof heldBits);
    const bool changed = newBits != heldBits; // the bit pattern, as the snapshot compares: -0 and +0 are different values
    params[static_cast<size_t> (i)].store (v, std::memory_order_relaxed);
    const uint8_t hook = paramHook[static_cast<size_t> (i)];
    if (hook == 0)
        return changed;
    if (hook & kHookWt)
        for (int k = 0; k < 8; ++k)
            if (wtParamIdx[k] == i)
            {
            const int choice = std::clamp (static_cast<int> (v + 0.5f), 0, kNumWavetableChoices - 1);
            requestBuiltinWavetable (k, choice);   // lock free: the background builder takes the latest request of each slot; until the table is built the oscillator keeps playing the one it had
            if (k < 4 && prepared && morphTypeParamIdx[k] >= 0
                && static_cast<int> (params[static_cast<size_t> (morphTypeParamIdx[k])].load (std::memory_order_relaxed) + 0.5f) != 0)
            {
                if (! realtimeFlag)
                {
                    if (choice == kWavetablePresetTable)
                    {
                        if (auto cs = preparedOscContent())
                            if (cs->userTable[k])
                                cs->userTable[k]->buildSpectrum();
                    }
                    else
                        ensureBuiltinWavetableSpectra (1u << choice);
                }
                else if (lazyBank)
                {
                    if (choice == kWavetablePresetTable)
                        requestUserWavetableSpectrum (userSpecSlot[k]);
                    else
                        requestBuiltinWavetableSpectrum (choice);
                }
            }
            break;
        }
    if (hook & kHookOscType)
        for (int o = 0; o < 4; ++o)
            if (oscTypeParamIdx[o] == i)
            {
                if (prepared && ! realtimeFlag && static_cast<int> (v + 0.5f) == kOscTypeSpectral)
                {
                    if (auto cs = preparedOscContent())
                        if (cs->sample[o].valid && ! cs->sample[o].analysis.valid())
                        {
                            std::lock_guard<std::mutex> lock (contentWriterMutex);
                            rebuildContent();
                        }
                }
                break;
            }
    if (hook & kHookMorphType)
        for (int o = 0; o < 4; ++o)
            if (morphTypeParamIdx[o] == i)
            {
                if (prepared && static_cast<int> (v + 0.5f) != 0)
                {
                    const int choice = wtParamIdx[o] >= 0
                        ? std::clamp (static_cast<int> (params[static_cast<size_t> (wtParamIdx[o])].load (std::memory_order_relaxed) + 0.5f), 0, kNumWavetableChoices - 1)
                        : kWavetableSaw;
                    if (! realtimeFlag)
                    {
                        if (choice == kWavetablePresetTable)
                        {
                            if (auto cs = preparedOscContent())
                                if (cs->userTable[o])
                                    cs->userTable[o]->buildSpectrum();
                        }
                        else
                            ensureBuiltinWavetableSpectra (1u << choice);
                    }
                    else if (lazyBank)
                    {
                        if (choice == kWavetablePresetTable)
                            requestUserWavetableSpectrum (userSpecSlot[o]);
                        else
                            requestBuiltinWavetableSpectrum (choice);
                    }
                }
                break;
            }
    if (hook & kHookFxType)
        for (int s = 0; s < kNumFxInstances; ++s)
            if (fxiTypeIndex[s] == i)
            {
                try
                {
                    if (fxWorker.joinable())
                    {
                        // live run: no allocation on this thread (it may be the host's audio thread); the worker builds the module
                        fxWant[s].store (static_cast<int> (v + 0.5f), std::memory_order_release);
                        fxWorkDue.store (true, std::memory_order_release);
                        fxWake.notify();   // lock free (dsp/helper_thread.h)
                    }
                    else
                        fxPool.typeChanged (s, static_cast<int> (v + 0.5f)); // offline: at once
                }
                catch (...)
                {
                }
                break;
            }
    if (hook & (kHookOscType | kHookMorphType | kHookFilterModel | kHookFilterStyle))
    {
        if (prepared)
        {
            const uint32_t want = computeVoiceResourceMask();
            const uint32_t built = voiceResBuiltMask.load (std::memory_order_acquire);
            if ((want & ~built) != 0)
            {
                if (fxWorker.joinable())
                {
                    voiceResWantMask.fetch_or (want, std::memory_order_release);
                    fxWorkDue.store (true, std::memory_order_release);
                    fxWake.notify();
                }
                else
                {
                    // no worker (offline, tests): the same hand-over as the live run, built on this thread and adopted by the audio thread at the start of its next block.
                    // The voices' buffers are only ever written by the audio thread (adoption, clearState) or before the audio runs (prepare).
                    voiceResWantMask.fetch_or (want, std::memory_order_release);
                    serviceVoiceResourceRequests();
                }
            }
        }
    }
    return changed;
}

float SynthEngine::getParam (uint32_t id) const noexcept
{
    return readParam (id);
}

bool SynthEngine::supportsParam (uint32_t id) const noexcept
{
    const int i = findParamIndex (id);
    if (i < 0)
        return false;
    return isImplemented (static_cast<size_t> (i));
}
} // namespace synth
} // namespace synthyboy

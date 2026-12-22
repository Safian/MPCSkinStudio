// SynthyBoy - engine: the content sets: publishing, the tables and spectra a patch asks for, what is ready and what is missing.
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
void SynthEngine::publishContent (std::shared_ptr<const ContentSet> set)
{
    for (int o = 0; o < 4; ++o)
        setUserWavetableSlot (userSpecSlot[o], set ? set->userTable[o] : nullptr);
    ensureUserSpectraIfNeeded (set);
    std::lock_guard<std::mutex> lock (contentMutex);
    const ContentSet* raw = set.get();
    contentOwned.push_back (std::move (set));
    contentCurrent.store (raw); // seq_cst: the audio thread re-validates the pointer it pinned in contentHold after reading it (announceContent)
    const ContentSet* const pinned0 = contentHold[0].load(); // seq_cst, after the store above: a set the audio thread validated against the previous current is seen here
    const ContentSet* const pinned1 = contentHold[1].load();
    for (size_t i = 0; i < contentOwned.size();)
    {
        const ContentSet* p = contentOwned[i].get();
        if (p != raw && p != pinned0 && p != pinned1)
            contentOwned.erase (contentOwned.begin() + static_cast<std::ptrdiff_t> (i));
        else
            ++i;
    }
    for (auto& k : switchKeyAtomic)
        k.store (-1, std::memory_order_relaxed);
}

/** The audio thread's hand over (a fixed number of operations, no loop that a publisher can keep running, no free): pins the newest set and returns the set this block reads.
    The set read last stays pinned in contentHold[contentHeldSlot]; an attempt reads current, pins it in the other slot and reads current again (the publisher stores current and then reads both slots,
    so a set that is still current after it was pinned cannot be freed). An attempt that finds current changed again is repeated, at most kContentAnnounceTries times; if all of them lose, the
    block keeps the set it already pinned, which no publication can free (it is a valid, if one publication old, state: the next block tries again). */
const ContentSet* SynthEngine::announceContent() noexcept
{
    if (controlPos != 0)
        return contentHeld; // mid-control-period: keep the previous ContentSet pinned until the table-switch crossfade completes at controlPos == 0
    uint32_t tries = 0;
    bool stored = false, settled = false;
    void (*const hook) (void*) = announceHook.load (std::memory_order_acquire);
    for (int attempt = 0; attempt < kContentAnnounceTries && ! settled; ++attempt)
    {
        ++tries;
        const ContentSet* const cand = contentCurrent.load();
        if (cand == contentHeld)
        {
            settled = true;                          // the pinned set is the current one
            break;
        }
        contentHold[contentHeldSlot ^ 1].store (cand);
        stored = true;
        if (hook != nullptr)
            hook (announceHookArg.load (std::memory_order_relaxed));   // tests only
        if (cand == contentCurrent.load())
        {
            contentHeld = cand;
            contentHeldSlot ^= 1;
            statContentAdoptions.store (statContentAdoptions.load (std::memory_order_relaxed) + 1u, std::memory_order_relaxed);
            settled = true;
        }
    }
    if (! settled)
    {
        // every attempt lost against a publication: keep the set that is pinned, and do not leave the last candidate pinned
        if (stored)
            contentHold[contentHeldSlot ^ 1].store (nullptr);
        statContentFallbacks.store (statContentFallbacks.load (std::memory_order_relaxed) + 1u, std::memory_order_relaxed);
    }
    if (tries > statContentMaxTries.load (std::memory_order_relaxed))
        statContentMaxTries.store (tries, std::memory_order_relaxed);
    return contentHeld;
}

std::shared_ptr<const ContentSet> SynthEngine::preparedOscContent()
{
    std::lock_guard<std::mutex> lock (contentMutex);
    return contentOwned.empty() ? nullptr : contentOwned.back();
}

void SynthEngine::rebuildContent()
{
    publishContent (ContentSet::build (contentState, contentStore, spectralOscMask()));
}

void SynthEngine::setContent (const StateContent& content)
{
    std::lock_guard<std::mutex> lock (contentWriterMutex);
    noteTuning.setContent (content.tuning);
    contentHub.publish (content);
    contentState = content;
    rebuildContent();
}

void SynthEngine::setPreparedContent (const StateContent& state, std::shared_ptr<const ContentSet> decoded)
{
    std::lock_guard<std::mutex> lock (contentWriterMutex);
    noteTuning.setContent (state.tuning);
    contentHub.publish (state);
    contentState = state;
    publishContent (std::move (decoded));
}

void SynthEngine::setContentStore (const IContentStore* store)
{
    std::lock_guard<std::mutex> lock (contentWriterMutex);
    contentStore = store;
    rebuildContent();
}

unsigned SynthEngine::wavetableMaskOfParams() const noexcept
{
    unsigned mask = 0;
    for (int k = 0; k < 8; ++k)
        if (wtParamIdx[k] >= 0)
            mask |= 1u << std::clamp (static_cast<int> (params[static_cast<size_t> (wtParamIdx[k])].load (std::memory_order_relaxed) + 0.5f), 0, kNumWavetableChoices - 1);
    return mask;
}

unsigned SynthEngine::spectralOscMask() const noexcept
{
    unsigned mask = 0;
    for (int o = 0; o < 4; ++o)
        if (oscTypeParamIdx[o] >= 0 && static_cast<int> (params[static_cast<size_t> (oscTypeParamIdx[o])].load (std::memory_order_relaxed) + 0.5f) == kOscTypeSpectral)
            mask |= 1u << o;
    return mask;
}

unsigned SynthEngine::morphSpectrumMaskOfParams (const float* plain, size_t count) const noexcept
{
    unsigned mask = 0;
    for (int o = 0; o < 4; ++o)
    {
        const int mi = morphTypeParamIdx[o];
        if (mi < 0)
            continue;
        const int mtype = plain != nullptr
            ? (static_cast<size_t> (mi) < count ? static_cast<int> (plain[mi] + 0.5f) : 0)
            : static_cast<int> (params[static_cast<size_t> (mi)].load (std::memory_order_relaxed) + 0.5f);
        if (mtype == 0)
            continue;
        const int wi = wtParamIdx[o];
        const int choice = wi >= 0
            ? (plain != nullptr
                ? (static_cast<size_t> (wi) < count ? std::clamp (static_cast<int> (plain[wi] + 0.5f), 0, kNumWavetableChoices - 1) : kWavetableSaw)
                : std::clamp (static_cast<int> (params[static_cast<size_t> (wi)].load (std::memory_order_relaxed) + 0.5f), 0, kNumWavetableChoices - 1))
            : kWavetableSaw;
        if (choice != kWavetablePresetTable)
            mask |= 1u << choice;
    }
    return mask;
}

void SynthEngine::ensureUserSpectraIfNeeded (const std::shared_ptr<const ContentSet>& set) const noexcept
{
    if (! set)
        return;
    for (int o = 0; o < 4; ++o)
    {
        if (! set->userTable[o] || set->userTable[o]->spectrumReady())
            continue;
        const int mi = morphTypeParamIdx[o];
        if (mi >= 0 && static_cast<int> (params[static_cast<size_t> (mi)].load (std::memory_order_relaxed) + 0.5f) != 0)
        {
            if (realtimeFlag && lazyBank)
                requestUserWavetableSpectrum (userSpecSlot[o]);
            else
                set->userTable[o]->buildSpectrum();
        }
    }
}

void SynthEngine::readyContentFor (const float* plain, size_t count) noexcept
{
    if (plain == nullptr)
        return;
    unsigned mask = 0;
    for (int k = 0; k < 8; ++k)
        if (wtParamIdx[k] >= 0 && static_cast<size_t> (wtParamIdx[k]) < count)
            mask |= 1u << std::clamp (static_cast<int> (plain[wtParamIdx[k]] + 0.5f), 0, kNumWavetableChoices - 1);
    ensureBuiltinWavetables (mask);
    ensureBuiltinWavetableSpectra (morphSpectrumMaskOfParams (plain, count));
    if (auto cs = preparedOscContent())
        for (int o = 0; o < 4; ++o)
            if (cs->userTable[o] && ! cs->userTable[o]->spectrumReady() && morphTypeParamIdx[o] >= 0
                && static_cast<size_t> (morphTypeParamIdx[o]) < count && static_cast<int> (plain[morphTypeParamIdx[o]] + 0.5f) != 0)
                cs->userTable[o]->buildSpectrum();
}

unsigned SynthEngine::spectralOscMaskOf (const float* plain, size_t count) const noexcept
{
    unsigned mask = 0;
    for (int o = 0; o < 4; ++o)
        if (oscTypeParamIdx[o] >= 0 && static_cast<size_t> (oscTypeParamIdx[o]) < count
            && static_cast<int> (plain[oscTypeParamIdx[o]] + 0.5f) == kOscTypeSpectral)
            mask |= 1u << o;
    return mask;
}

bool SynthEngine::contentReadyFor (const StateContent& content, const float* plain, size_t count) const noexcept
{
    if (plain == nullptr)
        return false;
    for (int k = 0; k < 8; ++k)   // a built-in table the values name that is not built: the host thread would build it
        if (wtParamIdx[k] >= 0 && static_cast<size_t> (wtParamIdx[k]) < count
            && ! builtinWavetableSettled (std::clamp (static_cast<int> (plain[wtParamIdx[k]] + 0.5f), 0, kNumWavetableChoices - 1)))
            return false;
    const unsigned spectra = morphSpectrumMaskOfParams (plain, count);
    for (int c = 0; c < kNumWavetableChoices; ++c)
        if (((spectra >> c) & 1u) != 0)
        {
            const Wavetable* t = builtinWavetableIfReady (c);
            if (t != nullptr && ! t->spectrumReady())
                return false;
        }
    if (! content.samples.empty() || ! content.instruments.empty() || ! content.impulses.empty())
        return false;   // decoded (and analysed) from files on every set: never cheap
    for (const ContentWavetable& w : content.wavetables)
    {
        if (w.osc < 1 || w.osc > 4)
            continue;
        const std::string key = WavetableRegistry::keyForContentRef (w.ref.sha256);
        const std::shared_ptr<const Wavetable> resident = key.empty() ? nullptr : WavetableRegistry::instance().find (key);
        if (! resident)
            return false;   // a file table that is not in memory: read, decoded, FFT'd and its cache written
        const int mi = morphTypeParamIdx[w.osc - 1];
        if (mi >= 0 && static_cast<size_t> (mi) < count && static_cast<int> (plain[mi] + 0.5f) != 0 && ! resident->spectrumReady())
            return false;
    }
    return true;
}

std::shared_ptr<const ContentSet> SynthEngine::prepareStateContent (const StateContent& content, const float* plain, size_t count, const IContentStore* store)
{
    if (plain == nullptr)
        return {};
    readyContentFor (plain, count);   // the built-in tables and spectra, as the synchronous load does before it sets the parameters
    std::shared_ptr<const ContentSet> set = ContentSet::build (content, store, spectralOscMaskOf (plain, count));
    if (set)
        for (int o = 0; o < 4; ++o)
            if (set->userTable[o] && ! set->userTable[o]->spectrumReady() && morphTypeParamIdx[o] >= 0
                && static_cast<size_t> (morphTypeParamIdx[o]) < count && static_cast<int> (plain[morphTypeParamIdx[o]] + 0.5f) != 0)
                set->userTable[o]->buildSpectrum();   // what readyContent () does after the synchronous load, before the set is published
    return set;
}

bool SynthEngine::contentPending() const noexcept
{
    for (int k = 0; k < 8; ++k)
        if (wtParamIdx[k] >= 0 && ! builtinWavetableSettled (std::clamp (static_cast<int> (params[static_cast<size_t> (wtParamIdx[k])].load (std::memory_order_relaxed) + 0.5f), 0, kNumWavetableChoices - 1)))
            return true;
    return false;
}

void SynthEngine::readyContent() noexcept
{
    ensureBuiltinWavetables (wavetableMaskOfParams());
    ensureBuiltinWavetableSpectra (morphSpectrumMaskOfParams());
    if (auto cs = preparedOscContent())
        for (int o = 0; o < 4; ++o)
            if (cs->userTable[o] && ! cs->userTable[o]->spectrumReady() && morphTypeParamIdx[o] >= 0
                && static_cast<int> (params[static_cast<size_t> (morphTypeParamIdx[o])].load (std::memory_order_relaxed) + 0.5f) != 0)
                cs->userTable[o]->buildSpectrum();
}

double SynthEngine::wavetableBuildMs() const noexcept
{
    return builtinBankBuildMs();
}

/** The content that no voice needs yet but the patch asks for, as the bits of missingContent (): a user table that is not there, the impulse of Convolve, the sample of the noise source. */
unsigned SynthEngine::contentAskedFor() const noexcept
{
    unsigned miss = 0;
    const ParamIndex& pi = paramIndex();
    const ContentSet* cs = globals.content;
    for (int o = 0; o < 4; ++o)
        if (base[static_cast<size_t> (pi.osc[o].on)] >= 0.5f && base[static_cast<size_t> (pi.osc[o].type)] < 0.5f
            && static_cast<int> (base[static_cast<size_t> (pi.osc[o].wavetable)] + 0.5f) == kWavetablePresetTable && (cs == nullptr || cs->userTable[o] == nullptr))
            miss |= o < 3 ? (8u << o) : (1u << 9);
    if (convolveOnIndex >= 0 && base[static_cast<size_t> (convolveOnIndex)] >= 0.5f && (cs == nullptr || cs->impulse == nullptr))
        miss |= 64u;
    return miss;
}

/** missingContent () for the blocks that do not publish the statistics: it is a state of the engine that any caller may read at any time, not a display value. */
void SynthEngine::publishMissing() noexcept
{
    unsigned miss = contentAskedFor();
    forEachActive ([&] (int i) { miss |= voices[static_cast<size_t> (i)]->missingMask(); });
    missingMask.store (miss, std::memory_order_relaxed);
}
} // namespace synth
} // namespace synthyboy

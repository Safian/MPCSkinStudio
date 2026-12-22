// SynthyBoy - engine: the per-voice resources (library oscillators, morph buffers, filter arenas): built off the audio thread, adopted on it.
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
namespace
{
inline constexpr uint32_t voiceResLibBit (int oscIdx, int type) noexcept
{
    return (type >= kOscTypeSample && type <= kOscTypeMultisample) ? (uint32_t (1) << (oscIdx * 4 + (type - kOscTypeSample))) : 0u;
}
inline constexpr uint32_t voiceResOscLibMask (int oscIdx) noexcept { return 0xFu << (oscIdx * 4); }
inline constexpr uint32_t voiceResMorphBit (int oscIdx) noexcept { return uint32_t (1) << (16 + oscIdx); }
inline constexpr uint32_t voiceResFiltCombBit (int f) noexcept { return uint32_t (1) << (20 + f); }
inline constexpr uint32_t voiceResFiltExtraBit (int f) noexcept { return uint32_t (1) << (22 + f); }
inline constexpr uint32_t voiceResFiltDelayBit (int f) noexcept { return uint32_t (1) << (24 + f); }
} // namespace

struct SynthEngine::PendingVoiceBatch
{
    struct VoiceSlot
    {
        std::unique_ptr<LibOsc> libNew[4];
        std::unique_ptr<LibOsc::TypePayload> libPayload[4];
        std::vector<float> morphBuf[4];
        std::vector<float> combL[2], combR[2];
        std::unique_ptr<filters::Filter> extraL[2], extraR[2];
        filters::DelayArenaData delayL[2], delayR[2];
    };
    std::vector<VoiceSlot> slots;
    uint32_t builtMask = 0;
    PendingVoiceBatch* next = nullptr;
};

uint32_t SynthEngine::computeVoiceResourceMask() const noexcept
{
    uint32_t mask = 0;
    for (int o = 0; o < 4; ++o)
    {
        if (oscTypeParamIdx[o] >= 0)
        {
            const int type = static_cast<int> (params[static_cast<size_t> (oscTypeParamIdx[o])].load (std::memory_order_relaxed) + 0.5f);
            mask |= voiceResLibBit (o, type);
            if (type == kOscTypeWavetable && uniLawParamIdx[o] >= 0 && static_cast<int> (params[static_cast<size_t> (uniLawParamIdx[o])].load (std::memory_order_relaxed) + 0.5f) == 1)
                mask |= voiceResMorphBit (o); // the imported plain table reads cycles built to the exact harmonic count (WtOsc exactBand)
        }
        if (morphTypeParamIdx[o] >= 0)
        {
            const int m = static_cast<int> (params[static_cast<size_t> (morphTypeParamIdx[o])].load (std::memory_order_relaxed) + 0.5f);
            if (m != 0)
                mask |= voiceResMorphBit (o);
        }
    }
    for (int f = 0; f < 2; ++f)
    {
        const int model = filterModelParamIdx[f] >= 0 ? static_cast<int> (params[static_cast<size_t> (filterModelParamIdx[f])].load (std::memory_order_relaxed) + 0.5f) : 0;
        const int style = filterStyleParamIdx[f] >= 0 ? static_cast<int> (params[static_cast<size_t> (filterStyleParamIdx[f])].load (std::memory_order_relaxed) + 0.5f) : 0;
        if (FilterUnit::modelUsesClassicComb (model))
            mask |= voiceResFiltCombBit (f);
        if (FilterUnit::modelUsesExtra (model))
        {
            mask |= voiceResFiltExtraBit (f);
            if (FilterUnit::modelStyleUsesExtraDelays (model, style))
                mask |= voiceResFiltDelayBit (f);
        }
    }
    return mask;
}

void SynthEngine::ensureVoiceResourcesSync (uint32_t mask)
{
    const uint32_t missing = mask & ~voiceResBuiltMask.load (std::memory_order_acquire);
    if (missing == 0)
        return;
    for (auto& vp : voices)
    {
        for (int o = 0; o < 4; ++o)
        {
            for (int t = kOscTypeSample; t <= kOscTypeMultisample; ++t)
                if ((missing & voiceResLibBit (o, t)) != 0)
                    vp->ensureLibType (o, t, sampleRate, preparedMaxUnison);
            if ((missing & voiceResMorphBit (o)) != 0)
                vp->ensureOscMorphBuf (o);
        }
        for (int f = 0; f < 2; ++f)
        {
            const bool needComb = (missing & voiceResFiltCombBit (f)) != 0;
            const bool needExtra = (missing & voiceResFiltExtraBit (f)) != 0;
            const bool needDelays = (missing & voiceResFiltDelayBit (f)) != 0;
            if (needComb || needExtra || needDelays)
                vp->ensureFilterResources (f, needComb, needExtra, needDelays);
        }
    }
    voiceResBuiltMask.fetch_or (missing, std::memory_order_release);
    voiceResWorkerMask |= missing;
}

SynthEngine::PendingVoiceBatch* SynthEngine::buildVoiceResourceBatch (uint32_t mask)
{
    const uint32_t missing = mask & ~voiceResWorkerMask;
    if (missing == 0 || voices.empty())
        return nullptr;
    auto batch = std::make_unique<PendingVoiceBatch>();
    batch->slots.resize (voices.size());
    uint32_t builtNow = 0;
    for (size_t vi = 0; vi < voices.size(); ++vi)
    {
        auto& slot = batch->slots[vi];
        for (int o = 0; o < 4; ++o)
        {
            const uint32_t oscMissing = missing & voiceResOscLibMask (o);
            if (oscMissing != 0)
            {
                const bool hasExistingLib = (voiceResWorkerMask & voiceResOscLibMask (o)) != 0;
                if (!hasExistingLib)
                {
                    uint8_t typesMask = 0;
                    for (int t = kOscTypeSample; t <= kOscTypeMultisample; ++t)
                        if ((oscMissing & voiceResLibBit (o, t)) != 0)
                            typesMask = static_cast<uint8_t> (typesMask | LibOsc::typeBit (t));
                    slot.libNew[o] = std::make_unique<LibOsc>();
                    slot.libNew[o]->prepare (sampleRate, preparedMaxUnison, typesMask);
                    builtNow |= oscMissing;
                }
                else
                {
                    for (int t = kOscTypeSample; t <= kOscTypeMultisample; ++t)
                    {
                        if ((oscMissing & voiceResLibBit (o, t)) != 0)
                        {
                            slot.libPayload[o] = std::make_unique<LibOsc::TypePayload> (LibOsc::makeTypePayload (sampleRate, preparedMaxUnison, t));
                            builtNow |= voiceResLibBit (o, t);
                            break;
                        }
                    }
                }
            }
            if ((missing & voiceResMorphBit (o)) != 0)
            {
                slot.morphBuf[o] = WtOsc::makeMorphBuf();
                builtNow |= voiceResMorphBit (o);
            }
        }
        for (int f = 0; f < 2; ++f)
        {
            if ((missing & voiceResFiltCombBit (f)) != 0)
            {
                slot.combL[f] = ClassicFilter::makeCombStorage (sampleRate);
                slot.combR[f] = ClassicFilter::makeCombStorage (sampleRate);
                builtNow |= voiceResFiltCombBit (f);
            }
            const bool needExtra = (missing & voiceResFiltExtraBit (f)) != 0;
            const bool needDelays = (missing & voiceResFiltDelayBit (f)) != 0;
            if (needExtra)
            {
                slot.extraL[f] = std::make_unique<filters::Filter>();
                slot.extraL[f]->prepare (sampleRate, needDelays);
                slot.extraR[f] = std::make_unique<filters::Filter>();
                slot.extraR[f]->prepare (sampleRate, needDelays);
                builtNow |= voiceResFiltExtraBit (f);
                if (needDelays)
                    builtNow |= voiceResFiltDelayBit (f);
            }
            else if (needDelays)
            {
                slot.delayL[f] = filters::Filter::makeDelayArena (sampleRate);
                slot.delayR[f] = filters::Filter::makeDelayArena (sampleRate);
                builtNow |= voiceResFiltDelayBit (f);
            }
        }
    }
    batch->builtMask = builtNow;
    voiceResWorkerMask |= builtNow;
    return batch.release();
}

void SynthEngine::adoptVoiceBatch (PendingVoiceBatch& batch) noexcept
{
    const size_t n = std::min (voices.size(), batch.slots.size());
    for (size_t vi = 0; vi < n; ++vi)
    {
        Voice& v = *voices[vi];
        auto& s = batch.slots[vi];
        for (int o = 0; o < 4; ++o)
        {
            if (s.libNew[o])
                v.adoptLib (o, std::move (s.libNew[o]));
            if (s.libPayload[o])
                v.adoptLibPayload (o, std::move (*s.libPayload[o]));
            if (!s.morphBuf[o].empty())
                v.adoptOscMorphBuf (o, std::move (s.morphBuf[o]));
        }
        for (int f = 0; f < 2; ++f)
        {
            if (!s.combL[f].empty() && !s.combR[f].empty())
                v.adoptFilterClassicComb (f, std::move (s.combL[f]), std::move (s.combR[f]));
            if (s.extraL[f] && s.extraR[f])
                v.adoptFilterExtraFilters (f, std::move (s.extraL[f]), std::move (s.extraR[f]));
            if (!s.delayL[f].buf.empty() || !s.delayR[f].buf.empty())
                v.adoptFilterExtraDelays (f, std::move (s.delayL[f]), std::move (s.delayR[f]));
        }
    }
    voiceResBuiltMask.fetch_or (batch.builtMask, std::memory_order_release);
}

void SynthEngine::drainVoicePendingBatches() noexcept
{
    PendingVoiceBatch* raw = voicePendingHead.exchange (nullptr, std::memory_order_acquire);
    // Reverse the LIFO Treiber stack so dependent batches (e.g. filter/lib before delays/payload) adopt in FIFO order.
    PendingVoiceBatch* list = nullptr;
    while (raw != nullptr)
    {
        PendingVoiceBatch* next = raw->next;
        raw->next = list;
        list = raw;
        raw = next;
    }
    while (list != nullptr)
    {
        PendingVoiceBatch* next = list->next;
        adoptVoiceBatch (*list);
        list->next = voiceRetiredHead.load (std::memory_order_relaxed);
        while (!voiceRetiredHead.compare_exchange_weak (list->next, list, std::memory_order_release, std::memory_order_relaxed)) {}
        list = next;
    }
}

void SynthEngine::clearVoiceResourceBatches() noexcept
{
    auto freeList = [] (std::atomic<PendingVoiceBatch*>& head) noexcept
    {
        PendingVoiceBatch* node = head.exchange (nullptr, std::memory_order_acquire);
        while (node != nullptr)
        {
            PendingVoiceBatch* next = node->next;
            delete node;
            node = next;
        }
    };
    freeList (voicePendingHead);
    freeList (voiceRetiredHead);
}

void SynthEngine::serviceVoiceResourceRequests() noexcept
{
    PendingVoiceBatch* retired = voiceRetiredHead.exchange (nullptr, std::memory_order_acquire);
    while (retired != nullptr)
    {
        PendingVoiceBatch* next = retired->next;
        delete retired;
        retired = next;
    }
    for (;;)
    {
        const uint32_t want = voiceResWantMask.load (std::memory_order_acquire);
        if ((want & ~voiceResWorkerMask) == 0)
            break;
        try
        {
            PendingVoiceBatch* batch = buildVoiceResourceBatch (want);
            if (batch == nullptr)
                break;
            batch->next = voicePendingHead.load (std::memory_order_relaxed);
            while (!voicePendingHead.compare_exchange_weak (batch->next, batch, std::memory_order_release, std::memory_order_relaxed)) {}
        }
        catch (...) { break; }
    }
}
} // namespace synth
} // namespace synthyboy

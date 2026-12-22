// SynthyBoy - engine: the statistics and the readout the display reads.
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
/** The snapshot of voiceStats (): the voices, the keys the events say are held, and the bug state: a voice that is not released while its key is not held and the pedal is up. */
void SynthEngine::publishStats() noexcept
{
    int active = 0, released = 0, sustaining = 0, orphans = 0;
    unsigned miss = 0;
    forEachActive ([&] (int i)
    {
        const Voice* v = voices[static_cast<size_t> (i)].get();
        miss |= v->missingMask();
        ++active;
        if (v->isReleased() || v->killing())
        {
            ++released;
            return;
        }
        ++sustaining;
        bool held = sustainDown[std::clamp (v->channel(), 0, numChannels - 1)];
        for (int k = 0; k < numPressed && !held; ++k)
            held = pressed[k].playedKey == v->playedKey() && pressed[k].channel == v->channel();
        if (!held)
            ++orphans;
    });
    miss |= contentAskedFor();
    missingMask.store (miss, std::memory_order_relaxed);
    int lo = -1, hi = -1;
    for (int i = 0; i < numPressed; ++i)
    {
        lo = lo < 0 ? pressed[i].playedKey : std::min (lo, pressed[i].playedKey);
        hi = std::max (hi, pressed[i].playedKey);
    }
    bool pedal = false;
    for (int c = 0; c < numChannels; ++c)
        pedal = pedal || sustainDown[c];
    const int ints[8] = { active, released, sustaining, numPressed, lo, hi, orphans, pedal ? 1 : 0 };
    for (int i = 0; i < 8; ++i)
        stIntegers[i].store (ints[i], std::memory_order_relaxed);
    stCounters[0].store (cntNoteOns, std::memory_order_relaxed);
    stCounters[1].store (cntNoteOffs, std::memory_order_relaxed);
    stCounters[2].store (cntUnmatched, std::memory_order_relaxed);
    stCounters[3].store (cntStolen, std::memory_order_relaxed);
}

bool SynthEngine::voiceStats (VoiceStats& out) const noexcept
{
    if (readoutDemand.load (std::memory_order_relaxed) < kReadoutDemandBlocks / 2)
        readoutDemand.store (kReadoutDemandBlocks, std::memory_order_relaxed);
    out.active = stIntegers[0].load (std::memory_order_relaxed);
    out.released = stIntegers[1].load (std::memory_order_relaxed);
    out.sustaining = stIntegers[2].load (std::memory_order_relaxed);
    out.heldKeys = stIntegers[3].load (std::memory_order_relaxed);
    out.lowestHeld = stIntegers[4].load (std::memory_order_relaxed);
    out.highestHeld = stIntegers[5].load (std::memory_order_relaxed);
    out.orphans = stIntegers[6].load (std::memory_order_relaxed);
    out.sustainPedal = stIntegers[7].load (std::memory_order_relaxed) != 0;
    out.noteOns = stCounters[0].load (std::memory_order_relaxed);
    out.noteOffs = stCounters[1].load (std::memory_order_relaxed);
    out.unmatchedNoteOffs = stCounters[2].load (std::memory_order_relaxed);
    out.stolen = stCounters[3].load (std::memory_order_relaxed);
    return true;
}

void SynthEngine::setReadoutTargets (const int* idx, int count) noexcept
{
    const int n = std::clamp (count, 0, LiveValues::kMaxTargets);
    for (int i = 0; i < n; ++i)
        pendingTargets[i].store (idx[i], std::memory_order_relaxed);
    pendingCount.store (n, std::memory_order_release);
    readoutDemand.store (kReadoutDemandBlocks, std::memory_order_relaxed);
}

bool SynthEngine::copyReadout (LiveValues& out) const noexcept
{
    if (readoutDemand.load (std::memory_order_relaxed) < kReadoutDemandBlocks / 2)
        readoutDemand.store (kReadoutDemandBlocks, std::memory_order_relaxed);
    out.block = blockCounter.load (std::memory_order_relaxed);
    out.activeVoices = activeCount.load (std::memory_order_relaxed);
    out.setActiveModSlots (liveModActivity.load (std::memory_order_relaxed));
    out.newestVoiceAgeSeconds = liveNewestVoiceAge.load (std::memory_order_relaxed);
    for (int i = 0; i < LiveValues::kMaxSources; ++i)
        out.source[i] = liveSource[i].load (std::memory_order_relaxed);
    for (int i = 0; i < LiveValues::kNumLfos; ++i)
        out.lfoPhase[i] = liveLfo[i].load (std::memory_order_relaxed);
    for (int i = 0; i < LiveValues::kNumEnvs; ++i)
    {
        out.envStage[i] = liveEnvStage[i].load (std::memory_order_relaxed);
        out.envPosition[i] = liveEnvPos[i].load (std::memory_order_relaxed);
        out.envFineStage[i] = liveEnvFine[i].load (std::memory_order_relaxed);
        out.envFineFraction[i] = liveEnvFineFrac[i].load (std::memory_order_relaxed);
    }
    out.numTargets = std::clamp (liveNumTargets.load (std::memory_order_acquire), 0, static_cast<int> (LiveValues::kMaxTargets));
    for (int i = 0; i < out.numTargets; ++i)
        out.target[i] = liveTarget[i].load (std::memory_order_relaxed);
    for (int v = 0; v < LiveValues::kReadVoices; ++v)
    {
        out.voiceStep[v] = liveVoiceStep[v].load (std::memory_order_relaxed);
        for (int f = 0; f < 2; ++f)
            out.filterVoiceCutoff[f][v] = liveFilterVoiceCutoff[f][v].load (std::memory_order_relaxed);
    }
    out.noisePos = liveNoisePos.load (std::memory_order_relaxed);
    out.numLfoVoices = std::clamp (liveNumLfoVoices.load (std::memory_order_acquire), 0, static_cast<int> (LiveValues::kReadVoices));
    for (int l = 0; l < LiveValues::kNumLfos; ++l)
        for (int v = 0; v < LiveValues::kReadVoices; ++v)
            out.lfoVoicePhase[l][v] = liveLfoVoicePhase[l][v].load (std::memory_order_relaxed);
    for (int e = 0; e < LiveValues::kNumEnvs; ++e)
        for (int v = 0; v < LiveValues::kReadVoices; ++v)
        {
            out.envVoiceStage[e][v] = liveEnvVoiceStage[e][v].load (std::memory_order_relaxed);
            out.envVoiceFraction[e][v] = liveEnvVoiceFrac[e][v].load (std::memory_order_relaxed);
        }
    for (int o = 0; o < 4; ++o)
    {
        out.sampleHead[o] = liveSampleHead[o].load (std::memory_order_relaxed);
        for (int v = 0; v < LiveValues::kReadVoices; ++v)
            out.voicePos[o][v] = liveVoicePos[o][v].load (std::memory_order_relaxed);
        out.numGrains[o] = std::clamp (liveNumGrains[o].load (std::memory_order_acquire), 0, static_cast<int> (LiveValues::kReadGrains));
        for (int g = 0; g < out.numGrains[o]; ++g)
        {
            out.grainPos[o][g] = liveGrainPos[o][g].load (std::memory_order_relaxed);
            out.grainLife[o][g] = liveGrainLife[o][g].load (std::memory_order_relaxed);
        }
        out.multisampleZone[o] = multiZone[o].load (std::memory_order_relaxed);
        out.multisampleKey[o] = multiKey[o].load (std::memory_order_relaxed);
    }
    for (int s = 0; s < LiveValues::kMaxStrips; ++s)
        out.stripPeak[s] = liveStripPeak[s].load (std::memory_order_relaxed);
    for (int s = 0; s < LiveValues::kMaxStrips; ++s)
    {
        out.stripPeakL[s] = liveStereoMeter[0][s].load (std::memory_order_relaxed);
        out.stripPeakR[s] = liveStereoMeter[1][s].load (std::memory_order_relaxed);
        out.stripHoldL[s] = liveStereoMeter[2][s].load (std::memory_order_relaxed);
        out.stripHoldR[s] = liveStereoMeter[3][s].load (std::memory_order_relaxed);
        out.stripClipL[s] = liveStereoMeter[4][s].load (std::memory_order_relaxed);
        out.stripClipR[s] = liveStereoMeter[5][s].load (std::memory_order_relaxed);
    }
    out.masterPeakL = liveMasterPeakL.load (std::memory_order_relaxed);
    out.masterPeakR = liveMasterPeakR.load (std::memory_order_relaxed);
    out.fxAsleep = liveFxAsleep.load (std::memory_order_relaxed);
    return true;
}

/** End of a block: the display gets the sources of the voice played last (the global sources when none sounds), the LFO cycle positions, the envelope stages and the modulated knobs. */
void SynthEngine::writeReadout() noexcept
{
    const ParamIndex& pi = paramIndex();
    // the meters of the mixer: the peak of the block on a scale of 60 dB (0 = -60 dBFS, 1 = full scale), a fast attack and a release of about 300 ms; published to the display thread through atomics (no lock)
    {
        const int frames = std::max (lastBlockFrames, 1);
        if (frames != cachedReadoutFrames)
        {
            cachedReadoutFrames = frames;
            cachedReadoutRelease = std::exp (-static_cast<float> (frames) / static_cast<float> (std::max (sampleRate, 1.0) * 0.3));
        }
        const float release = cachedReadoutRelease;
        auto toNorm = [] (float pk) noexcept
        {
            return pk > 1.0e-3f ? std::clamp (1.0f + 20.0f * std::log10 (pk) / 60.0f, 0.0f, 1.0f) : 0.0f;
        };
        auto decayNorm = [release] (float level, float previous) noexcept
        {
            const float shown = std::max (level, previous * release);
            return shown < 0.002f ? 0.0f : shown;
        };
        auto shownPeak = [&toNorm, &decayNorm] (float pk, float previous) noexcept
        {
            return decayNorm (toNorm (pk), previous);
        };
        for (int s = 0; s < LiveValues::kMasterStrip; ++s)
        {
            if (s < 7 && ! sourceMeters)   // not measured this block: nothing to show (the memory of the release starts again at the next measured block)
            {
                stripShown[s] = 0.0f;
                liveStripPeak[s].store (0.0f, std::memory_order_relaxed);
                continue;
            }
            stripShown[s] = shownPeak (stripBlockPeak[s], stripShown[s]);
            liveStripPeak[s].store (stripShown[s], std::memory_order_relaxed);
        }
        for (int ch = 0; ch < 2; ++ch)
            for (int s = 0; s < LiveValues::kMaxStrips; ++s)
            {
                const float raw = s < 7 && ! sourceMeters ? 0.0f : stereoBlock[ch][s];
                const float norm = toNorm (raw);
                stereoShown[ch][s] = s < 7 && ! sourceMeters ? 0.0f : decayNorm (norm, stereoShown[ch][s]);
                if (norm >= stereoHold[ch][s])
                {
                    stereoHold[ch][s] = norm;
                    stereoHoldFrames[ch][s] = static_cast<int> (sampleRate);
                }
                else
                {
                    stereoHoldFrames[ch][s] = std::max (0, stereoHoldFrames[ch][s] - lastBlockFrames);
                    if (stereoHoldFrames[ch][s] == 0) stereoHold[ch][s] = decayNorm (norm, stereoHold[ch][s]);
                }
                if (raw >= 1.0f) stereoClipFrames[ch][s] = static_cast<int> (2.0 * sampleRate);
                else stereoClipFrames[ch][s] = std::max (0, stereoClipFrames[ch][s] - lastBlockFrames);
                liveStereoMeter[ch][s].store (stereoShown[ch][s], std::memory_order_relaxed);
                liveStereoMeter[2 + ch][s].store (stereoHold[ch][s], std::memory_order_relaxed);
                liveStereoMeter[4 + ch][s].store (stereoClipFrames[ch][s] > 0 ? 1.0f : 0.0f, std::memory_order_relaxed);
            }
        masterShownL = shownPeak (masterBlockPeakL, masterShownL);
        masterShownR = shownPeak (masterBlockPeakR, masterShownR);
        liveMasterPeakL.store (masterShownL, std::memory_order_relaxed);
        liveMasterPeakR.store (masterShownR, std::memory_order_relaxed);
        liveStripPeak[LiveValues::kMasterStrip].store (std::max (masterShownL, masterShownR), std::memory_order_relaxed);
    }
    const Voice* newest = nullptr;
    forEachActive ([&] (int i)
    {
        const Voice* v = voices[static_cast<size_t> (i)].get();
        if (newest == nullptr || v->serial() > newest->serial())
            newest = v;
    });
    liveModActivity.store (globalModActivity | (newest != nullptr ? newest->activeModSlots() : idleModActivity), std::memory_order_relaxed);
    liveNewestVoiceAge.store (newest != nullptr ? newest->ageSeconds() : -1.0f, std::memory_order_relaxed);
    const int tc = pendingCount.load (std::memory_order_acquire);
    if (tc != activeTargetCount)
        activeTargetCount = tc;
    for (int i = 0; i < activeTargetCount; ++i)
        activeTargets[i] = pendingTargets[i].load (std::memory_order_relaxed);
    const ModSourceInfo* sourceInfo = modSourceTable();
    for (int i = 0; i < LiveValues::kMaxSources; ++i)
    {
        const int id = i + 1; // index k = choice value k + 1
        float v = 0.0f;
        if (newest != nullptr && id < kNumSourceIds)
            v = newest->sourceValues()[id];
        else if (id >= kSrcMacro1 && id < kSrcMacro1 + 4)
            v = globals.macro[id - kSrcMacro1];
        else if (id >= kSrcMacro5 && id < kSrcMacro5 + 4)
            v = globals.macro[4 + id - kSrcMacro5];
        else if (id >= kSrcMacro9 && id < kNumSourceIds)
            v = globals.macro[8 + id - kSrcMacro9];
        else if (id == kSrcPitchWheel)
            v = 0.5f;
        const bool signedReadout = i < kNumModSources && sourceInfo[i].signedReadout;
        liveSource[i].store (signedReadout ? 2.0f * v - 1.0f : v, std::memory_order_relaxed);
    }
    for (int o = 0; o < 4; ++o)
        liveSampleHead[o].store (newest != nullptr ? newest->sampleHead (o) : -1.0f, std::memory_order_relaxed);
    // the newest active voices (newest first, at most kReadVoices): the read positions of the sample based oscillators, the phase of the sub; the grains of the voice that is heard
    {
        // the newest kReadVoices serials, newest first: one pass over the active voices. A serial the voices share is taken once, by the first voice of the pool that has it (what the passes
        // for the largest serial below the last one gave).
        const Voice* order[LiveValues::kReadVoices] = {};
        int found = 0;
        if ((savingsOff.load (std::memory_order_relaxed) & kSavingReadoutCadence) != 0)
        {
            // the reference (the test of the one pass): one pass over the voices for each of the voices, the largest serial below the last one
            uint32_t bound = 0xffffffffu;
            for (; found < LiveValues::kReadVoices; ++found)
            {
                const Voice* best = nullptr;
                forEachActive ([&] (int i)
                {
                    const Voice* v = voices[static_cast<size_t> (i)].get();
                    if (v->serial() < bound && (best == nullptr || v->serial() > best->serial()))
                        best = v;
                });
                if (best == nullptr)
                    break;
                order[found] = best;
                bound = best->serial();
            }
        }
        else
        {
        forEachActive ([&] (int i)
        {
            const Voice* v = voices[static_cast<size_t> (i)].get();
            const uint32_t sv = v->serial();
            if (sv >= 0xffffffffu)
                return;
            int at = 0;
            while (at < found && order[at]->serial() > sv)
                ++at;
            if (at < found && order[at]->serial() == sv)
                return; // the serial is taken
            if (at >= LiveValues::kReadVoices)
                return;
            const int last = std::min (found, LiveValues::kReadVoices - 1);
            for (int k = last; k > at; --k)
                order[k] = order[k - 1];
            order[at] = v;
            found = std::min (found + 1, static_cast<int> (LiveValues::kReadVoices));
        });
        }
        for (int i = 0; i < LiveValues::kReadVoices; ++i)
        {
            for (int o = 0; o < 4; ++o)
                liveVoicePos[o][i].store (i < found ? order[i]->readPosition (o) : -1.0f, std::memory_order_relaxed);
            for (int f = 0; f < 2; ++f)
                liveFilterVoiceCutoff[f][i].store (i < found ? order[i]->filterReadoutCutoff (f) : 0.0f, std::memory_order_relaxed);
            liveVoiceStep[i].store (i < found ? static_cast<float> (order[i]->voiceControlStep()) : -1.0f, std::memory_order_relaxed);
            for (int l = 0; l < LiveValues::kNumLfos; ++l)
                liveLfoVoicePhase[l][i].store (i < found ? order[i]->lfoReadout (l) : -1.0f, std::memory_order_relaxed);
            for (int e = 0; e < LiveValues::kNumEnvs; ++e)
            {
                float fs = 0.0f, ff = 0.0f;
                if (i < found)
                    order[i]->envReadoutFine (e, fs, ff);
                liveEnvVoiceStage[e][i].store (fs, std::memory_order_relaxed);
                liveEnvVoiceFrac[e][i].store (ff, std::memory_order_relaxed);
            }
        }
        liveNumLfoVoices.store (found, std::memory_order_release);
        float gp[LiveValues::kReadGrains], gl[LiveValues::kReadGrains];
        for (int o = 0; o < 4; ++o)
        {
            const int n = newest != nullptr ? newest->readGrains (o, gp, gl, LiveValues::kReadGrains) : 0;
            for (int g = 0; g < n; ++g)
            {
                liveGrainPos[o][g].store (gp[g], std::memory_order_relaxed);
                liveGrainLife[o][g].store (gl[g], std::memory_order_relaxed);
            }
            liveNumGrains[o].store (n, std::memory_order_release);
        }
        liveNoisePos.store (newest != nullptr ? newest->noisePosition() : -1.0f, std::memory_order_relaxed);
    }
    for (int l = 0; l < LiveValues::kNumLfos; ++l)
        liveLfo[l].store (newest != nullptr ? newest->lfoReadout (l) : -1.0f, std::memory_order_relaxed);
    for (int e = 0; e < LiveValues::kNumEnvs; ++e)
    {
        float st = 0.0f, ps = 0.0f;
        if (newest != nullptr)
            newest->envReadout (e, st, ps);
        liveEnvStage[e].store (st, std::memory_order_relaxed);
        liveEnvPos[e].store (ps, std::memory_order_relaxed);
        float fs = 0.0f, ff = 0.0f;
        if (newest != nullptr)
            newest->envReadoutFine (e, fs, ff);
        liveEnvFine[e].store (fs, std::memory_order_relaxed);
        liveEnvFineFrac[e].store (ff, std::memory_order_relaxed);
    }
    for (int i = 0; i < activeTargetCount; ++i)
    {
        const int idx = activeTargets[i];
        float v = idx >= 0 && static_cast<size_t> (idx) < base.size() ? base[static_cast<size_t> (idx)] : 0.0f;
        if (idx >= 0 && static_cast<size_t> (idx) < base.size())
        {
            if (gdelta[static_cast<size_t> (idx)] != 0.0f)
                v = modulatedValue (paramTable()[idx], destLawOf (static_cast<size_t> (idx)), v, gdelta[static_cast<size_t> (idx)]);
            else if (newest != nullptr)
                v = newest->modulatedParam (idx);
            else if (pdelta[static_cast<size_t> (idx)] != 0.0f)
                v = modulatedValue (paramTable()[idx], destLawOf (static_cast<size_t> (idx)), v, pdelta[static_cast<size_t> (idx)]);
        }
        liveTarget[i].store (v, std::memory_order_relaxed);
    }
    liveNumTargets.store (activeTargetCount, std::memory_order_release);
    (void) pi;
}
} // namespace synth
} // namespace synthyboy

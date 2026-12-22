// SynthyBoy - engine: voice allocation: polyphony limit, free and stolen voices, ghosts, the held keys.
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
int SynthEngine::polyphonyLimit() const noexcept
{
    const MasterIdx& mi = paramIndex().master;
    const int preparedCap = static_cast<int> (voices.size()) - kSpareVoices;
    return std::clamp (std::min (voiceCap.load (std::memory_order_relaxed), static_cast<int> (base[static_cast<size_t> (mi.polyphony)] + 0.5f)), 1, preparedCap);
}

Voice* SynthEngine::freeVoice() noexcept
{
    for (auto& v : voices)
        if (!v->isActive())
            return v.get();
    return nullptr;
}

/** The voice to give up: released voices first (the quietest, then the oldest), then the sustained ones, then by the priority of the parameter. */
Voice* SynthEngine::pickVictim (bool includeKilling) noexcept
{
    const MasterIdx& mi = paramIndex().master;
    const int priority = static_cast<int> (base[static_cast<size_t> (mi.stealPriority)] + 0.5f);
    Voice* best = nullptr;
    int bestRank = 0;
    for (size_t i = 0; i < voices.size(); ++i)
    {
        Voice* v = voices[i].get();
        if (!v->isActive() || (v->killing() && !includeKilling))
            continue;
        const int rank = v->killing() ? 0 : (v->isReleased() ? 1 : ((sustainPendingMask & (uint64_t (1) << i)) != 0 ? 2 : 3));
        bool better = best == nullptr || rank < bestRank;
        if (!better && rank == bestRank)
        {
            if (rank <= 1)
                better = v->level() < best->level() || (v->level() == best->level() && v->serial() < best->serial());
            else
                switch (priority)
                {
                    case 1: better = v->serial() > best->serial(); break;      // Oldest: the newest goes
                    case 2: better = v->key() < best->key(); break;            // Highest: the lowest goes
                    case 3: better = v->key() > best->key(); break;            // Lowest: the highest goes
                    case 4: better = v->velocity() < best->velocity(); break;  // Velocity: the softest goes
                    default: better = v->serial() < best->serial(); break;     // Newest: the earliest goes
                }
        }
        if (better)
        {
            best = v;
            bestRank = rank;
        }
    }
    return best;
}

Voice* SynthEngine::allocateVoice (bool legato) noexcept
{
    const MasterIdx& mi = paramIndex().master;
    const int P = polyphonyLimit();
    int n = 0;
    for (const auto& v : voices)
        n += (v->isActive() && !v->killing()) ? 1 : 0;
    const bool killMode = base[static_cast<size_t> (mi.voiceOverride)] < 0.5f && !legato;
    Voice* free = freeVoice();
    if (free != nullptr && killMode && n >= P)
    {
        // Kill mode, the limit is reached: the voice killExcess () would pick (the same rule) is given up now, at this note-on, so that no more than the limit sound from the first sample of
        // the block (a strike of many notes used to start and render all of them for one control period before killExcess () ran at the next tick). killExcess () stays as the safety net.
        if (Voice* victim = pickVictim (false))
        {
            ++cntStolen;
            killOverflowVoice (*victim);
        }
        return free;
    }
    if (free != nullptr && (killMode || n < P))
        return free;
    Voice* victim = pickVictim (false);
    if (victim != nullptr)
    {
        ++cntStolen;
        spectralScratch->start.cancelSerial (victim->serial());   // the stolen voice starts a new note: its old note's waiting Spectral voices are gone
    }
    return victim != nullptr ? victim : (free != nullptr ? free : pickVictim (true));
}

void SynthEngine::ghostKill (Voice& v) noexcept
{
    spectralScratch->start.cancelSerial (v.serial());   // a Spectral voice of the note that has not started yet never will; the work booked for the ones that did is given back
    Ghost* slot = nullptr;
    for (auto& g : ghosts)
        if (!g.used)
        {
            slot = &g;
            break;
        }
    if (slot == nullptr)
        slot = &ghosts[0]; // all busy (more than 16 steals within a few ms): the oldest ramp is replaced
    for (int t = 0; t < 4; ++t)
    {
        slot->v[t][0] = v.lastBusLeft (t);
        slot->v[t][1] = v.lastBusRight (t);
    }
    slot->age = 0;
    slot->total = std::max (1, static_cast<int> (lowKillSeconds.load (std::memory_order_relaxed) * static_cast<float> (sampleRate)));
    slot->used = true;
    v.kill();
}

/** Adds the declick ramps of the stolen voices to the buses for n samples of the period; the ramp is linear in the sample count, so it does not depend on the block size. */
void SynthEngine::addGhosts (int n) noexcept
{
    for (auto& g : ghosts)
    {
        if (!g.used)
            continue;
        const float inv = 1.0f / static_cast<float> (g.total);
        // the gain of each sample is the same for the four buses: made once (the same expression of the same values), not once per bus (the reference, kSavingVoiceControl, makes it per bus)
        float gains[kControlPeriod];
        bool gainsMade = false;
        for (int t = 0; t < 4; ++t)
        {
            const float l = g.v[t][0], r = g.v[t][1];
            if (l == 0.0f && r == 0.0f)
                continue;
            if (globals.referenceControl)
            {
                for (int k = 0; k < n; ++k)
                {
                    const float gain = std::max (0.0f, 1.0f - static_cast<float> (g.age + k + 1) * inv);
                    mixL[t][k] += l * gain;
                    mixR[t][k] += r * gain;
                }
                continue;
            }
            if (!gainsMade)
            {
                for (int k = 0; k < n; ++k)
                    gains[k] = std::max (0.0f, 1.0f - static_cast<float> (g.age + k + 1) * inv);
                gainsMade = true;
            }
            for (int k = 0; k < n; ++k)
            {
                mixL[t][k] += l * gains[k];
                mixR[t][k] += r * gains[k];
            }
        }
        g.age += n;
        if (g.age >= g.total)
            g.used = false;
    }
}

void SynthEngine::updateLowestNote() noexcept
{
    float lowest = 1000.0f;
    forEachActive ([&] (int i)
    {
        const Voice& v = *voices[static_cast<size_t> (i)];
        if (!v.killing())
            lowest = std::min (lowest, v.tunedKeyNote());
    });
    globals.lowestNote = lowest;
}

int SynthEngine::killExcess() noexcept
{
    const int P = polyphonyLimit();
    int n = 0;
    forEachActive ([&] (int i) { n += voices[static_cast<size_t> (i)]->killing() ? 0 : 1; });
    while (n > P)
    {
        Voice* v = pickVictim (false);
        if (v == nullptr)
            break;
        ++cntStolen;
        killOverflowVoice (*v);
        --n;
    }
    return n;
}

void SynthEngine::killOverflowVoice (Voice& v) noexcept
{
    spectralScratch->start.cancelSerial (v.serial());
    if ((economyMask.load (std::memory_order_relaxed) & kEconomyControl) != 0)
        ghostKill (v); // tier low: the voice stops, a ramp of its last output fades on the buses
    else
        v.startKill(); // the envelopes fade to zero in 50 ms
}

void SynthEngine::removePressed (int playedKey, int channel) noexcept
{
    for (int i = 0; i < numPressed; ++i)
        if (pressed[i].playedKey == playedKey && pressed[i].channel == channel)
        {
            for (int j = i; j + 1 < numPressed; ++j)
                pressed[j] = pressed[j + 1];
            --numPressed;
            return;
        }
}
} // namespace synth
} // namespace synthyboy

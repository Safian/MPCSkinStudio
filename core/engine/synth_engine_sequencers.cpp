// SynthyBoy - engine: the clip player, the arpeggiator and the external clip: their keys, steps and clocks.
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
bool SynthEngine::clipActive() const noexcept
{
    const ClipIdx& c = paramIndex().clip;
    return base[static_cast<size_t> (c.on)] >= 0.5f && base[static_cast<size_t> (c.count)] >= 0.5f;
}

void SynthEngine::clipStop (int channel) noexcept
{
    for (int i = 0; i < numClipPlaying; ++i)
    {
        Event off;
        off.type = Event::NoteOff;
        off.channel = static_cast<int16_t> (channel);
        off.key = static_cast<int16_t> (clipPlaying[i]);
        noteOff (off);
    }
    numClipPlaying = 0;
}

/** The notes of the clip at the key of the event: the clip note plus the distance of the key from the root key, at the velocity of the clip note. */
void SynthEngine::clipStart (const Event& e) noexcept
{
    const ClipIdx& c = paramIndex().clip;
    clipStop (clipPlayOwner.channel);
    clipPlayOwner = e;
    const int count = std::clamp (static_cast<int> (base[static_cast<size_t> (c.count)] + 0.5f), 0, 16);
    const int shift = e.key - static_cast<int> (base[static_cast<size_t> (c.root)] + 0.5f);
    for (int i = 0; i < count; ++i)
    {
        Event on = e;
        on.key = static_cast<int16_t> (std::clamp (static_cast<int> (base[static_cast<size_t> (c.note[i])] + 0.5f) + shift, 0, 127));
        on.value = std::clamp (base[static_cast<size_t> (c.velocity[i])], 1.0f, 127.0f) / 127.0f;
        on.noteId = -1;
        noteOn (on);
        clipPlaying[numClipPlaying++] = on.key;
    }
}

double SynthEngine::clipGridNextSample() const noexcept
{
    const ClipIdx& c = paramIndex().clip;
    const double quantizeBeats = static_cast<double> (base[static_cast<size_t> (c.quantize)]);
    if (quantizeBeats <= 0.0)
        return seqSampleClock;
    // The source launches and releases a clip on the next point of its launch grid (default 1/16 note) of the host transport.
    const double sr = std::max (8000.0, globals.sampleRate);
    const double grid = std::max (1.0, quantizeBeats * (60.0 / std::max (20.0, globals.bpm)) * sr);
    const double phase = static_cast<double> (base[static_cast<size_t> (c.quantizePhase)]) * 0.001 * sr;
    return phase + std::ceil ((seqSampleClock - phase) / grid - 1e-6) * grid;
}

void SynthEngine::queueClipOff() noexcept
{
    const double at = clipGridNextSample();
    if (at > seqSampleClock + 1e-6)
    {
        clipStopPending = true;
        clipStopSample = at;
    }
    else
        finishClipOff();
}

void SynthEngine::finishClipOff() noexcept
{
    clipStopPending = false;
    clipStop (clipPlayOwner.channel);
    if (numClipHeld > 0 && clipActive())
        clipStart (clipHeld[numClipHeld - 1].on);
}

void SynthEngine::clipKeyOn (const Event& e) noexcept
{
    int out = 0;
    for (int i = 0; i < numClipHeld; ++i)
        if (! (clipHeld[i].on.key == e.key && clipHeld[i].on.channel == e.channel))
            clipHeld[out++] = clipHeld[i];
    numClipHeld = out;
    if (numClipHeld < 64)
        clipHeld[numClipHeld++].on = e;
    clipLaunchPending = false;
    clipStopPending = false;
    const double at = clipGridNextSample();
    if (at > seqSampleClock + 1e-6)
    {
        clipLaunchEvent = e;
        clipLaunchPending = true;
        clipLaunchSample = at;
        return;
    }
    clipStart (e);
}

void SynthEngine::clipKeyOff (const Event& e) noexcept
{
    const bool cancelled = clipLaunchPending && clipLaunchEvent.key == e.key && clipLaunchEvent.channel == e.channel;
    if (cancelled)
        clipLaunchPending = false;
    int found = -1;
    for (int i = 0; i < numClipHeld; ++i)
        if (clipHeld[i].on.key == e.key && clipHeld[i].on.channel == e.channel)
            found = i;
    if (found < 0)
    {
        if (! clipActive() && numClipHeld == 0)
            clipStop (clipPlayOwner.channel);
        return;
    }
    const bool top = found == numClipHeld - 1;
    for (int i = found; i + 1 < numClipHeld; ++i)
        clipHeld[i] = clipHeld[i + 1];
    --numClipHeld;
    if (! top)
        return;
    // A pending key may be released without ever owning the sounding clip. Keep the
    // old clip only when its key is still the most recent held key.
    if (cancelled && numClipPlaying > 0 && numClipHeld > 0)
    {
        const Event& held = clipHeld[numClipHeld - 1].on;
        if (held.key == clipPlayOwner.key && held.channel == clipPlayOwner.channel)
            return;
    }
    queueClipOff();
}

uint32_t SynthEngine::nextSeqRng() noexcept
{
    uint32_t x = seqRngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    seqRngState = x != 0 ? x : 0x9E3779B9u;
    return seqRngState;
}

void SynthEngine::stopChannelSequencers (int channel) noexcept
{
    // AllNotesOff already handled the sounding voices. Forget the corresponding
    // held keys, scheduled launches and future NoteOffs without touching other channels.
    numClipHeld = static_cast<int> (std::remove_if (clipHeld, clipHeld + numClipHeld,
        [channel] (const ClipHeld& held) { return held.on.channel == channel; }) - clipHeld);
    const bool cancelledLaunch = clipLaunchPending && clipLaunchEvent.channel == channel;
    if (cancelledLaunch)
        clipLaunchPending = false;
    const bool stoppedClip = numClipPlaying > 0 && clipPlayOwner.channel == channel;
    if (stoppedClip)
    {
        numClipPlaying = 0;
        clipStopPending = false;
    }
    if (! clipLaunchPending && (cancelledLaunch || stoppedClip))
    {
        const bool currentStillHeld = numClipPlaying > 0 && numClipHeld > 0
            && clipHeld[numClipHeld - 1].on.key == clipPlayOwner.key
            && clipHeld[numClipHeld - 1].on.channel == clipPlayOwner.channel;
        if (! currentStillHeld && (numClipPlaying > 0 || numClipHeld > 0))
            queueClipOff();
    }

    const auto onChannel = [channel] (const SeqHeldKey& held) { return held.channel == channel; };
    const int arpRemaining = static_cast<int> (std::remove_if (arpHeld, arpHeld + numArpHeld, onChannel) - arpHeld);
    if (arpRemaining != numArpHeld)
    {
        numArpHeld = arpRemaining;
        if (numArpHeld == 0)
        {
            arpRunning = false;
            arpChordLen = 0;
        }
        else if (arpActive())
        {
            arpLastIdx = -1;
            arpBuildOrder (true);
        }
    }
    for (auto& note : arpActiveNotes)
        if (note.active && note.channel == channel)
            note.active = false;

    numExtHeld = static_cast<int> (std::remove_if (extHeld, extHeld + numExtHeld, onChannel) - extHeld);
    if (extStepRunning && extStepOwner.channel == channel)
        extStepRunning = false;
    if (extOffsetRunning && extOffsetOwner.channel == channel)
        extOffsetRunning = false;
    for (auto& pending : extPending)
        if (pending.active && pending.channel == channel)
            pending.active = false;
    for (auto& note : extActiveNotes)
        if (note.active && note.channel == channel)
            note.active = false;
}

void SynthEngine::resetSequencers() noexcept
{
    clipLaunchPending = false;
    clipStopPending = false;
    numArpHeld = 0;
    arpOrderCounter = 0;
    arpChordLen = 0;
    arpLastIdx = -1;
    arpStepIdx = 0;
    arpPatBeat = 0.0;
    arpRunning = false;
    numExtHeld = 0;
    extStepIdx = 0;
    extPendDir = 1;
    extLastIdx = -1;
    extOffsetRunning = false;
    extStepRunning = false;
    seqSampleClock = 0.0;
    arpNextStepSample = 0.0;
    extNextStepSample = 0.0;
    seqRngState = 0x9E3779B9u;
    for (auto& a : arpActiveNotes) a = {};
    for (auto& a : extActiveNotes) a = {};
    for (auto& p : extPending) p = {};
}

bool SynthEngine::arpActive() const noexcept
{
    return globals.lfoContent != nullptr && globals.lfoContent->arp.enabled;
}

bool SynthEngine::extClipActive() const noexcept
{
    return globals.lfoContent != nullptr && globals.lfoContent->clip.enabled;
}

void SynthEngine::arpStopAll() noexcept
{
    for (auto& an : arpActiveNotes)
    {
        if (! an.active) continue;
        Event off;
        off.type = Event::NoteOff;
        off.channel = static_cast<int16_t> (an.channel);
        off.key = static_cast<int16_t> (an.key);
        off.noteId = an.noteId;
        noteOff (off);
        an.active = false;
    }
}

void SynthEngine::arpBuildOrder (bool resetRandOnce) noexcept
{
    const synth::CompiledArp& a = globals.lfoContent->arp;
    SeqHeldKey ordered[64];
    const int nHeld = numArpHeld;
    std::copy_n (arpHeld, nHeld, ordered);
    if (a.mode != static_cast<int> (ContentArpMode::played))
    {
        for (int i = 0; i + 1 < nHeld; ++i)
            for (int j = i + 1; j < nHeld; ++j)
                if (ordered[j].key < ordered[i].key)
                    std::swap (ordered[i], ordered[j]);
    }
    arpChordLen = 0;
    const int shifts = (a.mode == static_cast<int> (ContentArpMode::pattern)) ? 0 : std::clamp (a.transposeRange, 0, 8);
    for (int s = 0; s <= shifts; ++s)
    {
        const int off = s * a.transposeShift + a.transpose;
        for (int i = 0; i < nHeld && arpChordLen < 256; ++i)
        {
            const auto& held = ordered[i];
            arpChord[arpChordLen++] = { std::clamp (held.key + off, 0, 127), held.channel, held.velocity };
        }
    }
    if (a.mode == static_cast<int> (ContentArpMode::down) && arpChordLen > 1)
        std::reverse (arpChord, arpChord + arpChordLen);
    if (resetRandOnce || arpChordLen <= 1)
    {
        for (int i = 0; i < arpChordLen; ++i) arpPerm[i] = i;
        if (arpChordLen > 1 && (a.mode == static_cast<int> (ContentArpMode::randOnce) || a.mode == static_cast<int> (ContentArpMode::randDrift)))
        {
            for (int i = arpChordLen - 1; i > 0; --i)
            {
                const int j = static_cast<int> (nextSeqRng() % static_cast<uint32_t> (i + 1));
                std::swap (arpPerm[i], arpPerm[j]);
            }
        }
    }
}

void SynthEngine::arpTriggerStep() noexcept
{
    if (! arpActive() || numArpHeld <= 0 || arpChordLen <= 0) return;
    const synth::CompiledArp& a = globals.lfoContent->arp;
    const double sr = std::max (8000.0, globals.sampleRate);
    const double bpm = std::max (20.0, globals.bpm);
    const double stepSamples = std::max (16.0, a.beatSync ? (a.stepBeats * (60.0 / bpm) * sr) : (sr / std::max (0.1, a.freeHz)));
    const double gateSamples = std::max (8.0, stepSamples * (static_cast<double> (a.gatePercent) * 0.01));

    const auto emitNote = [&] (int key, float vel, double durSamples, int channel)
    {
        if (a.chancePercent < 100.0f)
        {
            const float r = static_cast<float> (nextSeqRng() & 0xFFFFFFu) * (100.0f / 16777216.0f);
            if (r >= a.chancePercent) return;
        }
        const int clampedKey = std::clamp (key, 0, 127);
        for (auto& slot : arpActiveNotes)
        {
            if (! slot.active)
            {
                Event on;
                on.type = Event::NoteOn;
                on.channel = static_cast<int16_t> (channel);
                on.key = static_cast<int16_t> (clampedKey);
                on.value = std::clamp (vel, 1.0f / 127.0f, 1.0f);
                on.noteId = extNextNoteId++;
                noteOn (on);
                slot = { clampedKey, channel, clampedKey, on.noteId, seqSampleClock + durSamples, true, true };
                break;
            }
        }
    };

    if (a.mode == static_cast<int> (ContentArpMode::pattern) && ! a.pattern.empty())
    {
        const double curBeat = arpPatBeat;
        bool hasRegularAtBeat = false;
        for (const auto& pn : a.pattern)
            if (pn.beat >= curBeat - 1e-4 && pn.beat < curBeat + a.stepBeats - 1e-4 && pn.note != -26)
                hasRegularAtBeat = true;
        for (const auto& pn : a.pattern)
        {
            if (pn.beat < curBeat - 1e-4 || pn.beat >= curBeat + a.stepBeats - 1e-4)
                continue;
            if (pn.note == -26 && hasRegularAtBeat && ! a.stepChord)
                continue;
            const double lenScale = std::max (1.0, static_cast<double> (pn.length) / std::max (1e-4, a.stepBeats));
            const double dur = gateSamples * lenScale;
            if (a.stepChord || pn.note == -26)
            {
                const int semi = (pn.note == -26 ? 0 : pn.note) + a.transpose;
                for (int i = 0; i < arpChordLen; ++i)
                    emitNote (arpChord[i].key + semi, pn.velocity, dur, arpChord[i].channel);
            }
            else if (pn.note < 0)
            {
                if (a.wrapPhantom)
                    emitNote (a.wrapPhantomNote + a.transpose, pn.velocity, dur, arpHeld[0].channel);
            }
            else
            {
                const int N = arpChordLen;
                const int idx = pn.note % N;
                const int wraps = pn.note / N;
                const int shift = a.wrapRange > 0 ? wraps * a.wrapTranspose : (wraps > 0 ? wraps * a.wrapTranspose : 0);
                emitNote (arpChord[idx].key + shift + a.transpose, pn.velocity, dur, arpChord[idx].channel);
            }
        }
        arpPatBeat += a.stepBeats;
        if (arpPatBeat + 1e-4 >= std::max (a.stepBeats, a.regionEndBeats))
            arpPatBeat = 0.0;
        ++arpStepIdx;
        return;
    }

    int idx = 0;
    const int M = arpChordLen;
    if (a.mode == static_cast<int> (ContentArpMode::upDown))
    {
        const int period = std::max (1, 2 * M - 2);
        const int pos = arpStepIdx % period;
        idx = pos < M ? pos : (2 * M - 2 - pos);
    }
    else if (a.mode == static_cast<int> (ContentArpMode::randNoDup))
    {
        if (M <= 1) idx = 0;
        else if (arpLastIdx < 0 || arpLastIdx >= M) idx = static_cast<int> (nextSeqRng() % static_cast<uint32_t> (M));
        else idx = (arpLastIdx + 1 + static_cast<int> (nextSeqRng() % static_cast<uint32_t> (M - 1))) % M;
        arpLastIdx = idx;
    }
    else if (a.mode == static_cast<int> (ContentArpMode::randOnce))
    {
        idx = arpPerm[arpStepIdx % M];
    }
    else if (a.mode == static_cast<int> (ContentArpMode::randDrift))
    {
        if (M > 1 && arpStepIdx > 0 && (arpStepIdx % M) == 0)
        {
            const int s = static_cast<int> (nextSeqRng() % static_cast<uint32_t> (M - 1));
            std::swap (arpPerm[s], arpPerm[s + 1]);
        }
        idx = arpPerm[arpStepIdx % M];
    }
    else
    {
        idx = arpStepIdx % M;
    }
    const auto& note = arpChord[idx];
    emitNote (note.key, note.velocity, gateSamples, note.channel);
    ++arpStepIdx;
}

void SynthEngine::arpKeyOn (const Event& e) noexcept
{
    const synth::CompiledArp& a = globals.lfoContent->arp;
    if (e.key < a.keyZoneMin || e.key > a.keyZoneMax)
    {
        noteOn (e);
        return;
    }
    int out = 0;
    for (int i = 0; i < numArpHeld; ++i)
        if (! (arpHeld[i].key == e.key && arpHeld[i].channel == e.channel))
            arpHeld[out++] = arpHeld[i];
    numArpHeld = out;
    if (numArpHeld < 64)
        arpHeld[numArpHeld++] = { e.key, e.channel, e.value, ++arpOrderCounter };
    const bool firstKey = (numArpHeld == 1 && ! arpRunning);
    const bool atZero = (! arpRunning || arpStepIdx == 0);
    arpBuildOrder (atZero);
    if (firstKey)
    {
        arpStepIdx = 0;
        arpLastIdx = -1;
        arpPatBeat = 0.0;
        arpRunning = true;
        arpNextStepSample = seqSampleClock;
    }
}

void SynthEngine::arpKeyOff (const Event& e) noexcept
{
    const synth::CompiledArp* a = globals.lfoContent != nullptr ? &globals.lfoContent->arp : nullptr;
    if (a != nullptr && a->enabled && (e.key < a->keyZoneMin || e.key > a->keyZoneMax))
    {
        noteOff (e);
        return;
    }
    int found = -1;
    for (int i = 0; i < numArpHeld; ++i)
        if (arpHeld[i].key == e.key && arpHeld[i].channel == e.channel)
            found = i;
    if (found < 0)
    {
        noteOff (e);
        return;
    }
    for (int i = found; i + 1 < numArpHeld; ++i)
        arpHeld[i] = arpHeld[i + 1];
    --numArpHeld;
    if (numArpHeld == 0)
    {
        arpRunning = false;
        arpChordLen = 0;
        arpStopAll();
    }
    else if (a != nullptr && a->enabled)
    {
        arpBuildOrder (false);
    }
}

void SynthEngine::extClipStopAll (int filterKey, int filterChannel) noexcept
{
    const bool offsetOwner = extOffsetRunning && (filterKey < 0 || (extOffsetOwner.key == filterKey && extOffsetOwner.channel == filterChannel));
    if (offsetOwner) extOffsetRunning = false;
    for (auto& an : extActiveNotes)
    {
        if (! an.active) continue;
        if (filterKey >= 0 && (an.sourceKey != filterKey || an.channel != filterChannel)) continue;
        if (! an.gated && filterKey >= 0) continue; // OneShot plays out note durations on key release
        Event off;
        off.type = Event::NoteOff;
        off.channel = static_cast<int16_t> (an.channel);
        off.key = static_cast<int16_t> (an.key);
        off.noteId = an.noteId;
        noteOff (off);
        an.active = false;
    }
    for (auto& pn : extPending)
        if (pn.active && (filterKey < 0 || ((pn.gated || offsetOwner) && pn.sourceKey == filterKey && pn.channel == filterChannel)))
            pn.active = false;
}

/** One window (one loop length) of the Offset span mode clip, starting at `windowStartSample`: every clip note at its beat minus the start offset, wrapped into the loop. */
void SynthEngine::extOffsetSchedule (double windowStartSample) noexcept
{
    const synth::CompiledClip& cl = globals.lfoContent->clip;
    const double sr = std::max (8000.0, globals.sampleRate);
    const double secPerBeat = 60.0 / std::max (20.0, globals.bpm);
    const double loop = std::max (0.25, cl.regionEndBeats);
    for (const auto& cn : cl.notes)
    {
        if (static_cast<double> (cn.beat) >= loop - 1.0e-6) continue; // a note at or beyond the region end is outside the loop
        double t = std::fmod (static_cast<double> (cn.beat) - extOffsetBeats, loop);
        if (t < 0.0) t += loop;
        const double onSample = windowStartSample + t * secPerBeat * sr;
        const double dur = std::max (16.0, static_cast<double> (cn.length) * secPerBeat * sr);
        for (auto& pn : extPending)
        {
            if (! pn.active)
            {
                pn = { std::clamp (cn.note, 0, 127), extOffsetOwner.channel, extOffsetOwner.key, cn.velocity, onSample, dur, false, true };
                break;
            }
        }
    }
    extOffsetNextWindow = windowStartSample + loop * secPerBeat * sr;
}

void SynthEngine::extClipTriggerForKey (const Event& e) noexcept
{
    if (! extClipActive()) return;
    const synth::CompiledClip& cl = globals.lfoContent->clip;
    if (cl.notes.empty()) return;
    const double sr = std::max (8000.0, globals.sampleRate);
    const double bpm = std::max (20.0, globals.bpm);
    const double secPerBeat = 60.0 / bpm;
    const int shift = (e.key - cl.root) + cl.transpose;
    const double launch = clipGridNextSample(); // the source launches a clip on the next point of its launch grid
    const bool poly = (cl.spanMode == static_cast<int> (ContentClipSpan::poly));
    const bool isOffset = (cl.spanMode == static_cast<int> (ContentClipSpan::offset));
    const bool stepped = (cl.playbackMode == static_cast<int> (ContentClipPlayback::pendulum)
                       || cl.playbackMode == static_cast<int> (ContentClipPlayback::random)
                       || cl.playbackMode == static_cast<int> (ContentClipPlayback::loop));
    if (! poly && ! isOffset && cl.noteGate)
        extClipStopAll();

    const auto startClipNote = [&] (const ContentClipNote& cn, int pitchOverride, double durSamples, bool steppedNote = false)
    {
        const int key = std::clamp (pitchOverride, 0, 127);
        for (auto& slot : extActiveNotes)
        {
            if (! slot.active)
            {
                Event on;
                on.type = Event::NoteOn;
                on.channel = e.channel;
                on.key = static_cast<int16_t> (key);
                on.value = std::clamp (cn.velocity, 1.0f / 127.0f, 1.0f);
                on.noteId = extNextNoteId++;
                noteOn (on);
                slot = { key, e.channel, e.key, on.noteId, seqSampleClock + durSamples, cl.noteGate, true, steppedNote };
                break;
            }
        }
    };

    if (stepped)
    {
        extStepOwner = e;
        extStepIdx = 0;
        extPendDir = 1;
        extLastIdx = -1;
        extStepRunning = true;
        const double stepSamples = std::max (16.0, cl.beatSync ? (cl.stepBeats * secPerBeat * sr) : (sr / std::max (0.1, cl.freeHz)));
        const ContentClipNote& cn = cl.notes[0];
        startClipNote (cn, cn.note + shift, std::max (16.0, stepSamples * 0.9), true);
        extNextStepSample = seqSampleClock + stepSamples;
        return;
    }

    if (isOffset)
    {
        // The clip loops (region end) from the start offset of the key: a quarter beat per key above the offset root, wrapped into the loop; the clip notes sound at their own pitch
        extOffsetOwner = e;
        extOffsetBeats = static_cast<double> (e.key - 36) * 0.25;
        extOffsetRunning = true;
        extOffsetSchedule (launch);
        return;
    }

    // Static or OneShot (Mono or Poly): schedule all notes by beat offset
    for (const auto& cn : cl.notes)
    {
        const double onOff = (launch - seqSampleClock) + static_cast<double> (cn.beat) * secPerBeat * sr;
        const double dur = std::max (16.0, static_cast<double> (cn.length) * secPerBeat * sr);
        if (onOff <= 1.0)
        {
            startClipNote (cn, cn.note + shift, dur);
        }
        else
        {
            for (auto& pn : extPending)
            {
                if (! pn.active)
                {
                    pn = { std::clamp (cn.note + shift, 0, 127), e.channel, e.key, cn.velocity, seqSampleClock + onOff, dur, cl.noteGate, true };
                    break;
                }
            }
        }
    }
}

void SynthEngine::extClipKeyOn (const Event& e) noexcept
{
    int out = 0;
    for (int i = 0; i < numExtHeld; ++i)
        if (! (extHeld[i].key == e.key && extHeld[i].channel == e.channel))
            extHeld[out++] = extHeld[i];
    numExtHeld = out;
    if (numExtHeld < 64)
        extHeld[numExtHeld++] = { e.key, e.channel, e.value, ++arpOrderCounter };
    extClipTriggerForKey (e);
}

void SynthEngine::extClipKeyOff (const Event& e) noexcept
{
    int found = -1;
    for (int i = 0; i < numExtHeld; ++i)
        if (extHeld[i].key == e.key && extHeld[i].channel == e.channel)
            found = i;
    if (found < 0)
    {
        if (! extClipActive() && numExtHeld == 0)
            extClipStopAll();
        return;
    }
    const bool top = found == numExtHeld - 1;
    for (int i = found; i + 1 < numExtHeld; ++i)
        extHeld[i] = extHeld[i + 1];
    --numExtHeld;
    const synth::CompiledClip* cl = globals.lfoContent != nullptr ? &globals.lfoContent->clip : nullptr;
    const bool poly = cl != nullptr && cl->spanMode == static_cast<int> (ContentClipSpan::poly);
    if (poly)
    {
        extClipStopAll (e.key, e.channel);
        return;
    }
    if (! top) return;
    extStepRunning = false;
    extClipStopAll (e.key, e.channel);
    if (numExtHeld > 0 && extClipActive())
    {
        Event back;
        back.type = Event::NoteOn;
        back.key = static_cast<int16_t> (extHeld[numExtHeld - 1].key);
        back.channel = static_cast<int16_t> (extHeld[numExtHeld - 1].channel);
        back.value = extHeld[numExtHeld - 1].velocity;
        extClipTriggerForKey (back);
    }
}

int SynthEngine::nextSequencerFrames (int pos, int maxFrames) const noexcept
{
    double minSample = 1e30;
    if (clipLaunchPending && clipLaunchSample > seqSampleClock)
        minSample = std::min (minSample, clipLaunchSample);
    if (clipStopPending && clipStopSample > seqSampleClock)
        minSample = std::min (minSample, clipStopSample);
    if (arpRunning && numArpHeld > 0 && arpNextStepSample > seqSampleClock)
        minSample = std::min (minSample, arpNextStepSample);
    for (const auto& an : arpActiveNotes)
        if (an.active && an.gated && an.offSample > seqSampleClock)
            minSample = std::min (minSample, an.offSample);
    if (extStepRunning && numExtHeld > 0 && extNextStepSample > seqSampleClock)
        minSample = std::min (minSample, extNextStepSample);
    for (const auto& an : extActiveNotes)
        if (an.active && (! an.gated || an.stepped) && an.offSample > seqSampleClock)
            minSample = std::min (minSample, an.offSample);
    for (const auto& pn : extPending)
        if (pn.active && pn.onSample > seqSampleClock)
            minSample = std::min (minSample, pn.onSample);
    if (extOffsetRunning && extOffsetNextWindow > seqSampleClock)
        minSample = std::min (minSample, extOffsetNextWindow);
    if (minSample >= 1e29)
        return maxFrames;
    const int delta = std::max (1, static_cast<int> (std::ceil (minSample - seqSampleClock)));
    return std::min (maxFrames, pos + delta);
}

void SynthEngine::advanceSequencers (int frames) noexcept
{
    seqSampleClock += static_cast<double> (frames);
    if (clipStopPending && clipStopSample <= seqSampleClock + 1e-6)
        finishClipOff();
    if (clipLaunchPending && clipLaunchSample <= seqSampleClock + 1e-6)
    {
        clipLaunchPending = false;
        clipStart (clipLaunchEvent);
    }
    for (auto& an : arpActiveNotes)
    {
        if (an.active && an.gated && an.offSample <= seqSampleClock + 1e-6)
        {
            Event off;
            off.type = Event::NoteOff;
            off.channel = static_cast<int16_t> (an.channel);
            off.key = static_cast<int16_t> (an.key);
            off.noteId = an.noteId;
            noteOff (off);
            an.active = false;
        }
    }
    if (arpRunning && numArpHeld > 0 && arpActive())
    {
        const synth::CompiledArp& a = globals.lfoContent->arp;
        const double sr = std::max (8000.0, globals.sampleRate);
        const double bpm = std::max (20.0, globals.bpm);
        const double stepSamples = std::max (16.0, a.beatSync ? (a.stepBeats * (60.0 / bpm) * sr) : (sr / std::max (0.1, a.freeHz)));
        int guard = 0;
        while (arpRunning && numArpHeld > 0 && arpNextStepSample <= seqSampleClock + 1e-6 && guard++ < 16)
        {
            arpTriggerStep();
            arpNextStepSample += stepSamples;
        }
    }
    for (auto& an : extActiveNotes)
    {
        if (an.active && (! an.gated || an.stepped) && an.offSample <= seqSampleClock + 1e-6)
        {
            Event off;
            off.type = Event::NoteOff;
            off.channel = static_cast<int16_t> (an.channel);
            off.key = static_cast<int16_t> (an.key);
            off.noteId = an.noteId;
            noteOff (off);
            an.active = false;
        }
    }
    if (extOffsetRunning && numExtHeld > 0 && extClipActive() && extOffsetNextWindow <= seqSampleClock + 1e-6)
        extOffsetSchedule (extOffsetNextWindow);
    for (auto& pn : extPending)
    {
        if (pn.active && pn.onSample <= seqSampleClock + 1e-6)
        {
            pn.active = false;
            for (auto& slot : extActiveNotes)
            {
                if (! slot.active)
                {
                    Event on;
                    on.type = Event::NoteOn;
                    on.channel = static_cast<int16_t> (pn.channel);
                    on.key = static_cast<int16_t> (pn.note);
                    on.value = std::clamp (pn.velocity, 1.0f / 127.0f, 1.0f);
                    on.noteId = extNextNoteId++;
                    noteOn (on);
                    slot = { pn.note, pn.channel, pn.sourceKey, on.noteId, seqSampleClock + pn.durSamples, pn.gated, true };
                    break;
                }
            }
        }
    }
    if (extStepRunning && numExtHeld > 0 && extClipActive())
    {
        const synth::CompiledClip& cl = globals.lfoContent->clip;
        if (! cl.notes.empty())
        {
            const double sr = std::max (8000.0, globals.sampleRate);
            const double bpm = std::max (20.0, globals.bpm);
            const double stepSamples = std::max (16.0, cl.beatSync ? (cl.stepBeats * (60.0 / bpm) * sr) : (sr / std::max (0.1, cl.freeHz)));
            const int N = static_cast<int> (cl.notes.size());
            int guard = 0;
            while (extStepRunning && numExtHeld > 0 && extNextStepSample <= seqSampleClock + 1e-6 && guard++ < 16)
            {
                if (cl.playbackMode == static_cast<int> (ContentClipPlayback::pendulum) && N > 1)
                {
                    if (extStepIdx == N - 1 && extPendDir > 0) extPendDir = -1;
                    else if (extStepIdx == 0 && extPendDir < 0) extPendDir = 1;
                    else extStepIdx += extPendDir;
                }
                else if (cl.playbackMode == static_cast<int> (ContentClipPlayback::random))
                {
                    extStepIdx = N <= 1 ? 0 : static_cast<int> (nextSeqRng() % static_cast<uint32_t> (N));
                }
                else
                {
                    extStepIdx = (extStepIdx + 1) % N;
                }
                const ContentClipNote& cn = cl.notes[static_cast<size_t> (extStepIdx)];
                const int key = std::clamp (cn.note + (extStepOwner.key - cl.root) + cl.transpose, 0, 127);
                for (auto& slot : extActiveNotes)
                {
                    if (! slot.active)
                    {
                        Event on;
                        on.type = Event::NoteOn;
                        on.channel = extStepOwner.channel;
                        on.key = static_cast<int16_t> (key);
                        on.value = std::clamp (cn.velocity, 1.0f / 127.0f, 1.0f);
                        on.noteId = extNextNoteId++;
                        noteOn (on);
                        slot = { key, extStepOwner.channel, extStepOwner.key, on.noteId, seqSampleClock + stepSamples * 0.9, cl.noteGate, true, true };
                        break;
                    }
                }
                extNextStepSample += stepSamples;
            }
        }
    }
}
} // namespace synth
} // namespace synthyboy

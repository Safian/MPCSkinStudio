// SynthyBoy - engine: the modulation matrix (64 slots, sources, aux source) (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <bitset>
#include <cstdint>
#include <cstring>
#include "../voice/voice_content.h"
#include "../voice/param_index.h"
#include "synthyboy/measure_switch.h"
#include "synthyboy/modulation.h"

namespace synthyboy
{
namespace synth
{
/** Modulation source ids == the choice values of modNN.source (the order of the list in docs/params.json); 0 = none. */
enum Source : int
{
    kSrcNone = 0,
    kSrcEnv1 = 1,            // .. 6
    kSrcLfo1 = 7,            // .. 14 (lfo1 .. lfo8)
    kSrcRlfo1 = 15,          // .. 18
    kSrcMacro1 = 19,         // .. 22 (macro1 .. macro4)
    kSrcVelocity = 23, kSrcNote, kSrcAftertouch, kSrcPitchWheel, kSrcModWheel, kSrcRandom,
    kSrcMacro5 = 29,         // .. 32
    kSrcLfo9 = 33, kSrcLfo10,
    kSrcLift = 35, kSrcSlide, kSrcOctNote, kSrcPolyAftertouch, kSrcStereo, kSrcVoiceIndex, kSrcVoiceMod1, kSrcVoiceMod2,
    kSrcOscA = 43, kSrcOscB, kSrcOscC, kSrcOscD, kSrcNoise, kSrcFilter1, kSrcFilter2,
    kSrcActiveVoices = 50, kSrcNoteOnAlt1, kSrcNoteOnAlt2, kSrcNoteOnRand2, kSrcNoteOnRandDiscrete, kSrcReleaseVelocity, kSrcExpressionX, kSrcFixed,
    kSrcRlfo1Y = 58,         // .. 61 (the Y output of rlfo1 .. rlfo4)
    kSrcMacro9 = 62,         // .. 69
    kNumSourceIds = kNumModSources + 1
};

inline bool isAudioSource (int src) noexcept { return src >= kSrcOscA && src <= kSrcFilter2; }

inline int srcEnv (int i) noexcept { return kSrcEnv1 + i; }
inline int srcLfo (int i) noexcept { return i < 8 ? kSrcLfo1 + i : kSrcLfo9 + (i - 8); }
inline int srcRlfo (int i) noexcept { return kSrcRlfo1 + i; }
inline int srcRlfoY (int i) noexcept { return kSrcRlfo1Y + i; }
inline int srcMacro (int i) noexcept { return i < 4 ? kSrcMacro1 + i : i < 8 ? kSrcMacro5 + (i - 4) : kSrcMacro9 + (i - 8); }

using SourceMask = std::bitset<kNumSourceIds>;
inline SourceMask sourceBit (int id) noexcept { SourceMask mask; mask.set (static_cast<size_t> (id)); return mask; }
inline SourceMask voiceControlBypassMask() noexcept
{
    return ~(sourceBit (kSrcVoiceIndex) | sourceBit (kSrcVoiceMod1) | sourceBit (kSrcVoiceMod2));
}

/** How the control value of a destination relates to its knob: the modulation is summed in the control domain. */
enum class DestKind : uint8_t { lin, sqrtLevel, quart, log2Seconds, log2Hz, note, volume };

inline constexpr float kClassicFilterCutoffSpan = 135.0f;
/** The modulation of the cutoff of an imported EMS Ladder spans 0.97 of that (measured: velocity and envelope slots on the keys case, level +0.59 / +0.49 dB at 1.0 and 0.0 at 0.97). */
inline constexpr float kClassicEmsCutoffModScale = 0.97f;
/** The modulation of the master tune and of the Coarse knob of an imported oscillator spans 128 st (measured: a slot at 10 / 25 / 50 / 100 percent swings both by the same 0.068 / 0.170 / 0.340 / 0.680 octaves peak to peak; the native Coarse span is 96 st, the master tune 2 st). */
inline constexpr float kClassicCoarseModSpan = 128.0f;
/** The modulation of the ratio of an imported oscillator in Ratio pitch mode spans 65 ratio units (the knob runs from -1 to 64; measured: a macro slot at 5 / 20 percent moves a ratio of 1 to 4.25 / 14.0 at the full source value, linear in the value and in the amount). */
inline constexpr float kClassicRatioModSpan = 65.0f;

struct DestLaw
{
    DestKind kind = DestKind::lin;
    float scale = 1.0f;    // lin: control = plain * scale
    float invScale = 1.0f; // 1 / scale
    float width = 1.0f;    // width D of the control range
};

/** Law of the table entry (computed once per index, cached). */
const DestLaw& destLawOf (size_t paramIndex) noexcept;

/** The plain value of the parameter after `delta` (in control units) was added in the control domain. */
float modulatedValue (const ParamInfo& info, const DestLaw& law, float base, float delta, bool fast = false) noexcept;

/** The two halves of modulatedValue () for the laws whose control value is a log2 of the plain value (log2Seconds, log2Hz, note): the part that reads the base value only, and
    the plain value from it and the modulation. modulatedValue (info, law, base, delta, fast) == destValueFromLog (law, destBaseLog (law, base, fast), delta, fast), bit for bit. */
float destBaseLog (const DestLaw& law, float base, bool fast) noexcept;
float destValueFromLog (const DestLaw& law, float baseLog, float delta, bool fast) noexcept;
inline bool isLogLaw (const DestLaw& law) noexcept { return static_cast<unsigned> (law.kind) - static_cast<unsigned> (DestKind::log2Seconds) < 3u; }

/** modulatedValue () with a memory for the log laws: a destination whose knob and modulation are the bits of its last evaluation returns the last value (no log2, no
    exp2), and one whose modulation moved while its knob did not reuses the log2 of the knob (one exp2). The results are the bits modulatedValue () gives
    (test_voice_opt.cpp mod_value_memo_...). One memo belongs to one thread (a voice keeps its own); the other laws go straight to modulatedValue (). Direct mapped by the
    table index: two log law destinations of a patch that share a place only lose the memory, never the value. */
class ModValueMemo
{
public:
    static constexpr int kPlaces = 16; // (20 bytes each in every voice; the table has 43 log law entries, a patch modulates a few of them)

    float value (int idx, const ParamInfo& info, const DestLaw& law, float base, float delta, bool fast) noexcept
    {
        if (bypass || !isLogLaw (law))
            return modulatedValue (info, law, base, delta, fast);
        Entry& e = entries[(static_cast<uint32_t> (idx) * 2654435761u) >> 28];
        const int32_t key = idx * 2 + (fast ? 1 : 0);
        uint32_t bb, db;
        std::memcpy (&bb, &base, sizeof bb);
        std::memcpy (&db, &delta, sizeof db);
        if (e.key == key && e.baseBits == bb)
        {
            if (e.deltaBits == db)
                return e.value;
        }
        else
        {
            e.key = key;
            e.baseBits = bb;
            e.baseLog = destBaseLog (law, base, fast);
        }
        e.deltaBits = db;
        e.value = destValueFromLog (law, e.baseLog, delta, fast);
        return e.value;
    }
    void clear() noexcept
    {
        for (Entry& e : entries)
            e.key = -1;
    }

private:
    bool bypass = (synthyboy::measure::off() & synthyboy::measure::kModMemo) != 0; // measurements only (bench --no-sw 16)
    struct Entry
    {
        int32_t key = -1; // table index * 2 + fast, -1: empty
        uint32_t baseBits = 0u, deltaBits = 0u;
        float baseLog = 0.0f, value = 0.0f;
    };
    Entry entries[kPlaces];
};

struct CompiledSlot
{
    int source = 0, aux = 0, dest = -1;   // dest = table index
    float amount = 0.0f, power = 0.0f, auxPower = 0.0f, auxOut = 1.0f, width = 1.0f;
    bool bipolar = false, auxInv = false, stereo = false, classicTransfer = false;
    bool global = false;                  // the destination is not a per voice parameter
    bool amountDest = false;              // the destination is the amount of another slot (modNN.amount)
    int amountSlot = -1;                  // ... of this slot (0 .. 63)
    int index = 0;                        // this slot's number (0 .. 63)
    float riseMs = 0.0f, fallMs = 0.0f;   // slew of the source
    float delayMs = 0.0f, delayBeats = 0.0f, delaySec = 0.0f;
    bool delaySync = false, hasDelay = false, hasSlew = false;
    SourceMask sourceBits;              // source and optional auxiliary source bits
    const CompiledModCurve* curve = nullptr;
    const CompiledModCurve* auxCurve = nullptr;
    bool hasPower = false, hasAuxPower = false;
    float powerDen = 1.0f, auxPowerDen = 1.0f;
    mutable uint32_t slewDtBits = 0u;
    mutable bool slewCached = false;
    mutable float riseAlpha = 0.0f, fallAlpha = 0.0f;
    /** A source <= 0 in both lanes gives an output of +-0: no curve, not bipolar, no slew, a finite power and width, and an aux transform that gives a finite
        value for every aux value that is not NaN (finite aux power of at most 80 in size, finite aux output). ModMatrix::evaluate then skips the slot; the conditions and why they suffice:
        mod_matrix.cpp, test_voice_opt.cpp (matrix_zero_skip_...). */
    bool zeroSkip = false;
};

/** The per voice state of the slots (slew, delay timer): reset at a note start. */
struct SlotState
{
    float heldL = 0.0f, heldR = 0.0f;
    bool init = false;
};

struct AudioCutoffMod
{
    uint8_t filter = 0; // 0 = filter1.cutoff, 1 = filter2.cutoff
    uint8_t slot = 0;   // ModMatrix slot index (0 .. kNumModSlots - 1)
    float scaleL = 0.0f;
    float scaleR = 0.0f;
};

struct AudioCutoffState
{
    int count = 0;
    AudioCutoffMod mods[kNumModSlots];
};

struct EvalContext
{
    const float* src = nullptr;       // source values, left lane (index = source id)
    const float* srcR = nullptr;      // right lane (nullptr = the same)
    bool global = false;              // evaluate the global slots (destinations that are not voice parameters)
    bool idleReadout = false;         // display evaluation with no voice: note-relative routes remain gated
    float* delta = nullptr;           // control domain sums per table index (left lane)
    float* deltaRight = nullptr;      // right lane or nullptr
    int* touched = nullptr;
    int* numTouched = nullptr;
    int maxTouched = 0;
    SlotState* state = nullptr;       // per voice slot state or nullptr
    AudioCutoffState* audioCut = nullptr; // per-sample audio-rate filter cutoff slots (or nullptr to skip)
    float dt = 0.0f;                  // the control period in seconds
    double bpm = 120.0;
    uint64_t* activeSlots = nullptr;  // optional display output, ORed across the routes this evaluation runs
    float voiceAge = 0.0f;            // seconds since the note start
    /** Bit k: source id k may be read; a slot that reads (as source or aux) a source outside the mask is skipped. The default reads everything; the display's
        readout of an idle engine uses the sources that have a value without a voice (macros, wheels ...). */
    SourceMask sourceMask = ~SourceMask{};
    /** Measurements (setSavingsOff, kSavingVoiceControl): every slot runs the whole evaluation, as before the skips (the same results). */
    bool reference = false;
};

// One unshaped LFO slot controls this oscillator level. The scale and offset
// are in the imported amplitude knob's domain, before squaring.
struct LfoLevelRoute
{
    int lfo = -1;
    float scale = 0.0f, offset = 0.0f;
};

class ModMatrix
{
public:
    /** Reads the 64 slots from the parameter snapshot. */
    void compile (const float* base) noexcept;

    const LfoLevelRoute& lfoLevelRoute (int osc) const noexcept { return levelRoutes[osc]; }
    int size() const noexcept { return count; }
    /** Bit k: some compiled slot reads source id k (as source or aux). `globalSourceMask`: the same for the slots whose destination is not a voice parameter. */
    SourceMask sourceMask() const noexcept { return srcMask; }
    SourceMask globalSourceMask() const noexcept { return globalSrcMask; }
    void setContent (const VoiceContent* c) noexcept { content = c; }
    /** True when a compiled slot routes Poly Aftertouch (source or aux) to Filter 1 Cutoff. */
    bool hasPolyAftertouchToFilter1Cutoff() const noexcept { return hasPolyAftertouchToCutoff; }
    /** True when a compiled classic-transfer slot routes an audio source to Filter 1 or 2 Cutoff. */
    bool hasAudioToFilterCutoff() const noexcept { return hasAudioCutoff; }
    /** Evaluates one audio-rate slot's shaped source value for sample `rawSample` (in [-1, +1]). */
    float evalAudioSource (int slotPos, float rawSample) const noexcept;
    int slotSource (int slotPos) const noexcept { return slots[slotPos].source; }
    /** True when a compiled slot has the table index `destIndex` as its destination. */
    bool targets (int destIndex) const noexcept
    {
        for (int i = 0; i < count; ++i)
            if (slots[i].dest == destIndex)
                return true;
        return false;
    }

    /** Adds the modulation of every slot of the requested scope to delta[] (table index) and records the touched entries. */
    void evaluate (const EvalContext& ctx) const noexcept;
    int slotIndex (int position) const noexcept { return slots[position].index; }

private:
    LfoLevelRoute levelRoutes[4];
    CompiledSlot slots[kNumModSlots];
    uint8_t voiceIdx[kNumModSlots] = {};
    uint8_t globalIdx[kNumModSlots] = {};
    uint8_t amountIdx[kNumModSlots] = {};
    int count = 0, voiceCount = 0, globalCount = 0, amountCount = 0;
    int audioFilterCutIdx[2] = { -1, -1 };
    SourceMask srcMask, globalSrcMask;
    uint64_t amountTargetMask = 0;
    bool hasSyncDelay = false;
    bool hasPolyAftertouchToCutoff = false;
    bool hasAudioCutoff = false;
    const VoiceContent* content = nullptr;
};
} // namespace synth
} // namespace synthyboy

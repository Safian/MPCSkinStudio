// SynthyBoy - engine: the voice (oscillators, sub, noise, two filters, six envelopes, ten LFOs, modulation) (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "../dsp/noise_coeff.h"
#include "../dsp/util.h"
#include "synthyboy/quality.h"
#include "../env_lfo/envelope.h"
#include "../env_lfo/lfo.h"
#include "../matrix/mod_matrix.h"
#include "../osc/content_set.h"
#include "../osc/lib_osc.h"
#include "../osc/wt_osc.h"
#include "voice_content.h"
#include "filter_setup.h"
#include "filter_unit.h"
#include "param_index.h"

namespace synthyboy
{
namespace synth
{
/** Pad pressure to Filter 1 cutoff (MPC shell): the cutoff range of full pressure at depth 1 (semitones, the control domain of the cutoff) and the time constant of the
    one pole smoothing of the pressure stream (seconds; the pad sends about 170 values a second per note). */
constexpr float kPadPressureSemitones = 36.0f;
constexpr float kPadPressureSeconds = 0.012f;

/** What the engine hands to every voice at the start of a control period. */
/** Audio-thread display telemetry, indexed by the engine's voice pool. */
struct VoiceReadout
{
    uint64_t modSlots = 0, audioModSlots[2] = {};
    float filterCutoff[2] = {};
};

struct TickGlobals
{
    const float* base = nullptr;          // plain values of all parameters (snapshot of the block)
    const ModMatrix* matrix = nullptr;
    double sampleRate = 48000.0;
    double bpm = 120.0, songBeats = 0.0;
    bool playing = false;
    float macro[kNumMacros] = {};                  // 0 .. 1
    const float* channelBendSemis = nullptr; // [16] the effective bend of the channel in semitones (MPE: manager + member channel)
    const float* tunedNotes = nullptr;    // [128] the tuned note (fractional MIDI note, A4 = 69) of every key now (scale, tuning, A4, MTS-ESP)
    const float* channelModWheel = nullptr;  // [16] 0 .. 1
    const float* channelAftertouch = nullptr; // [16] 0 .. 1
    const float* lfoPhase = nullptr;      // [10] free running phases in cycles (global instance)
    float freeLfoAhead = 0.0f;            // seconds: set while a note on starts a voice of the imported mode, the free LFOs of that voice then run this far ahead of the global clock
    int forcedStartDraw = -1;             // measurement only (SynthEngine::setForcedStartDrawsForTest): set while the note on of a forced serial starts its voice, the rank 0 start draw of every oscillator in Q0.16 turns
    int startHeldKeys = -1;           // polyphonic key gates just before a fresh imported note
    int startLfos = -1;                   // set while a note on starts a voice: the number of routed LFOs of the matrix (the context of the start draw rows, classicwt::voiceDraw)
    const float* rlfoValue = nullptr;     // [4] global random LFO values -1 .. 1
    const float* rlfoValueY = nullptr;    // [4] the Y outputs of the global random LFOs -1 .. 1
    const float* rlfoUnits = nullptr;     // [4] the system units the global imported attractor clocks have run (a note starts a free attractor LFO that far into the run, at most the measured cap)
    int activeVoices = 0;
    bool noSmoothing = false;             // quality.no_smoothing (classic wavetable synth Disable Smoothing): the per period ramps are skipped, values jump at the start of the period
    bool tuningNoteOnOnly = false;        // master.tuning.mts_note_on_only with an MTS-ESP master connected: a sounding note keeps the tuning it started with
    float lowestNote = 1000.0f;           // oscN.lowest_only: the lowest tuned key note of the sounding voices (SynthEngine::updateLowestNote)
    float concertA = 440.0f;
    const VoiceContent* lfoContent = nullptr;  // custom LFO shapes, modulation curves
    const LfoCore* monoCore = nullptr;    // [10] the shared instance of the mono LFOs (sync types 2 .. 5)
    double songSeconds = 0.0;             // the host song position in seconds (the clock of the HOST lock)
    int maxUnison = kMaxUnisonVoices;
    const ContentSet* content = nullptr;     // decoded content of the state (user tables, samples, instruments, curves); never null once the engine runs
    int quality = 2;                         // 0 low, 1 medium, 2 high: the interpolation tier of the sample types
    bool scalarWarp = false;                 // measurements (kSavingVectorWarp): no four lane form of the oversampled oscillator samples
    bool scalarContent = false;              // measurements (kSavingContentKernels): the library oscillators run their reference code, not the block kernels
    bool scalarFilters = false;              // measurements (setSavingsOff, kSavingVectorFilters): no pair kernels in the voice filters
    bool referenceControl = false;           // measurements (setSavingsOff, kSavingVoiceControl): the control code of the voice as it was before the caches
    bool simpleOsc = true;                   // Fast path (off when kSavingOscSimple is set): renderSimple for single-voice unwarped static-frame oscillators
    bool lfoDisplaySkip = false;             // an LFO that no slot reads is evaluated (shape, smoothing) only in the newest voice, the one the display reads; the others only advance its clock (off: every voice evaluates it)
    VoiceReadout* voiceReadout = nullptr;    // preallocated by the engine, one entry per voice pool slot
    AudioCutoffState* voiceAudioCut = nullptr;   // preallocated by the engine, one entry per voice pool slot
    uint32_t newestSerial = 0;               // the largest serial of the active voices (SynthEngine::controlTick), with lfoDisplaySkip
    uint32_t economy = 0;                    // the economy groups in force (EconomyFlags of quality.h); the three tiers: all at low, none at medium / high
    MorphCache* morphCache = nullptr;        // the engine's cache of morph cycles (may be null)
    float killSeconds = 0.05f;               // the fade of a voice that was stolen (Kill mode); tier low: SynthEngine::setLowTierKillFade
    bool lowShareMorph = false;              // tier low: the unison voices share one spectral morph cycle (SynthEngine::setLowTierMorphSpread (false))
    uint32_t baseEpoch = 0;                  // changes whenever `base` was rebuilt from the parameters (a voice may keep what it derived from them while it is the same)
    SourceMask usedSources = ~SourceMask{};    // bit k: some modulation slot (or custom shape point) reads source id k; the economy mode of tier low updates the LFOs nothing reads less often
    bool oversample = false;                 // ultra render / quality.oversample_4x: every wavetable oscillator runs 4x oversampled
    spectral::Scratch* spectralScratch = nullptr;
    uint32_t* chokeLatest = nullptr;         // [4][256] choke groups of the multisample oscillators (engine wide per slot)
    uint32_t* chokeCounter = nullptr;        // [4]
    const int* switchKey = nullptr;          // [4] last key switch of the multisample instrument of each oscillator, -1 = default
    const Wavetable* const* wtResolved = nullptr; // [4] the table each oscillator plays in this block (SynthEngine: a built-in choice when built, else the one it had; the preset table: the content's user table, null without one); null: the voice looks the choice up itself
    const int* userSpecSlot = nullptr;           // [4] SynthEngine user wavetable spectrum request slots (for lock-free background spectrum requests)
    bool lazySpectra = false;                    // true when background wavetable builder is active to build spectra off the audio thread
    float padPressureToCutoff = 0.0f;        // MPC shell: depth of the pad pressure to Filter 1 cutoff layer, 0 = off, 1 = kPadPressureSemitones at full pressure
    uint32_t mixerSoloMask = 0;
    uint32_t mixerMuteMask = 0;
    shapes::ShapeData* shapeScratch = nullptr; // engine-wide scratch for custom shapes (avoids 2 KB per voice)
    bool zeroVoiceSkip = false;                // skip audio DSP while voice output volume is zero
    bool needSourceMeters = false;             // true while pre-amp UI source meters are active
};

struct NoteStart
{
    int key = 60, channel = 0;
    int32_t noteId = -1;
    float velocity = 1.0f;
    float tunedNote = 60.0f;     // the tuned note of the key (fractional MIDI note)
    float glideFromSemis = 0.0f; // pitch to glide from (absolute semitones), only if glide
    int playedKey = -1;          // the key as the player pressed it (key is the one after the scale conforming)
    uint32_t sequence = 1;       // the note counter of the voice control (starts at 1, restarts at all sounds off)
    bool glide = false;
    bool retrigger = true;
    bool envFromCurrent = false;   // the imported mono voice retaken by a new note: every envelope attacks from the value it had instead of from zero
    classicwt::Opening classicOpening = classicwt::Opening::unknown;
    classicwt::PrngProfile classicPrngProfile = classicwt::PrngProfile::standard;
    uint32_t classicHistory = 0;     // the kinds of all starts so far, this one last (classicwt::historyAppend); 0 = not tracked
    uint32_t serial = 0;         // note counter (random seeds, alternation)
};

/** Where a voice adds its sound: the Main bus, Bus 1, Bus 2 and the Direct output, left and right (the buffers of the engine, one control period long). */
struct MixOut
{
    float* l[4];
    float* r[4];
    // Optional fixed-size per-strip stereo sums, owned/cleared by the engine for this chunk.
    float (*meterL)[kControlPeriod] = nullptr;
    float (*meterR)[kControlPeriod] = nullptr;
    // Union of solo routing closures evaluated from each sounding voice's effective sends.
    uint32_t* mixerRoutes = nullptr;
};

/** The field groups of Voice::OscPart (V7): every field of the part of an oscillator is a function of the keys of its own group alone, so a period in which a slot touched a key re-reads
    only the groups of that key (and of the keys touched in the period before, which fall back to their knob). */
enum OscField : uint32_t { kOfRoute = 1u << 0, kOfWt = 1u << 1, kOfPitch = 1u << 2, kOfFrame = 1u << 3, kOfLevel = 1u << 4, kOfUni = 1u << 5, kOfWarp = 1u << 6, kOfMorph = 1u << 7, kOfLib = 1u << 8,
                           kOfAll = (1u << 9) - 1u };

/** Per parameter index, the OscField groups its value reaches: 0 for a key of an oscillator that the part does not read (the period reads it itself), kOfAll for a key of an oscillator
    that no group claims (a key added later without a group refreshes everything instead of nothing). Built once (Voice::prepare); the test walks it. */
const uint16_t* oscFieldMasks() noexcept;

class Voice
{
    friend struct VoiceOptTest; // core/tests/test_voice_opt.cpp
public:
    void prepare (double sampleRate, int maxUnison = kMaxUnisonVoices, MorphScratch* sharedMorph = nullptr, bool deferPoolAllocs = false);
    void reset() noexcept;
    void start (const NoteStart& n, float lastOutL, float lastOutR) noexcept;
    /** Legato: a new key on a sounding voice (no envelope retrigger): glide from the old pitch. */
    void legatoTo (const NoteStart& n) noexcept;
    void release (float velocity) noexcept;
    void kill() noexcept;
    int multisampleZone (int osc) const noexcept { return lib[osc] ? lib[osc]->lastZone() : -1; }
    int multisampleKey (int osc) const noexcept { return lib[osc] ? lib[osc]->lastKey() : -1; }
    float sampleHead (int osc) const noexcept { return lib[osc] ? lib[osc]->sampleHead() : -1.0f; }
    /** The read-outs of the display for this voice (called by the audio thread at the end of a block): the read position of oscillator osc (sample, multisample, granular play head; -1 none), the
        grains of its first cloud and the read head of the noise when its source is a sample (-1 otherwise). */
    float readPosition (int osc) const noexcept { return lib[osc] ? lib[osc]->readPosition() : -1.0f; }
    int readGrains (int osc, float* pos, float* life, int maxN) const noexcept { return lib[osc] ? lib[osc]->readGrains (pos, life, maxN) : 0; }
    bool hasLibSlot (int oscIdx) const noexcept { return lib[oscIdx] != nullptr; }
    bool hasLibType (int oscIdx, int type) const noexcept { return lib[oscIdx] && lib[oscIdx]->hasType (type); }
    void ensureLibType (int oscIdx, int type, double sampleRate, int maxUnison);
    void adoptLib (int oscIdx, std::unique_ptr<LibOsc>&& slot) noexcept;
    void adoptLibPayload (int oscIdx, LibOsc::TypePayload&& p) noexcept;
    bool hasOscMorphBuf (int oscIdx) const noexcept { return osc[oscIdx].hasMorphBuf(); }
    void ensureOscMorphBuf (int oscIdx) { osc[oscIdx].ensureMorphBuf(); }
    void adoptOscMorphBuf (int oscIdx, std::vector<float>&& buf) noexcept { osc[oscIdx].adoptMorphBuf (std::move (buf)); }
    bool hasFilterClassicComb (int f) const noexcept { return filt[f].hasClassicComb(); }
    bool hasFilterExtra (int f) const noexcept { return filt[f].hasExtra(); }
    bool hasFilterExtraDelays (int f) const noexcept { return filt[f].hasExtraDelays(); }
    void ensureFilterResources (int f, bool needComb, bool needExtra, bool needExtraDelays);
    void adoptFilterClassicComb (int f, std::vector<float>&& leftComb, std::vector<float>&& rightComb) noexcept { filt[f].adoptClassicComb (0, std::move (leftComb)); filt[f].adoptClassicComb (1, std::move (rightComb)); }
    void adoptFilterExtraFilters (int f, std::unique_ptr<filters::Filter>&& l, std::unique_ptr<filters::Filter>&& r) noexcept { filt[f].adoptExtraFilters (std::move (l), std::move (r)); }
    void adoptFilterExtraDelays (int f, filters::DelayArenaData&& l, filters::DelayArenaData&& r) noexcept { filt[f].adoptExtraDelays (0, std::move (l)); filt[f].adoptExtraDelays (1, std::move (r)); }
    bool isZeroOutputSkipped() const noexcept { return voiceZeroOutput; }
    /** The phases of the unison voices of wavetable oscillator o (phase memory, phase legato: SynthEngine::startNote). */
    static constexpr int kPhaseCount = WtOsc::kMaxVoices;
    void oscPhases (int o, uint32_t* out) const noexcept { osc[o].getPhases (out); }
    void setOscPhases (int o, const uint32_t* in) noexcept { osc[o].setPhases (in); }
    /** The step (0 .. 7) of the voice control this voice plays: (the number of the note - 1) modulo the length. */
    /** Bit o: oscillator o (on) is a Sample / Granular / Spectral / Multisample oscillator without its file (the instance shows "content missing"). */
    uint32_t missingMask() const noexcept { return missingBits; }
    int voiceControlStep() const noexcept { return vcStep; }
    struct NoisePlayback
    {
        sampleosc::SampleVoice::LoopPlayback loop;
        float history[2][classicwt::kPlainHistory] = {};
    };
    void captureNoisePlayback (NoisePlayback& playback) const noexcept;
    void continueNoisePlayback (const NoisePlayback& playback) noexcept;
    float noisePosition() const noexcept { return noiseUseSample ? noiseSv.playheadFraction() : -1.0f; }

    bool isActive() const noexcept { return active; }
    /** The engine's bit set of the active voices of its pool: this voice keeps bit `index` of *mask equal to isActive (). */
    void attachPool (uint64_t* mask, int index) noexcept
    {
        poolMask = mask;
        poolBit = uint64_t (1) << index;
        setActive (active);
    }
    bool isReleased() const noexcept { return released; }
    int key() const noexcept { return keyNum; }
    int playedKey() const noexcept { return played; }
    bool killing() const noexcept { return killFading; }
    /** The last sample this voice added to the Main / Bus 1 / Bus 2 / Direct buses (left, right): where the declick ramp of a voice that is stolen at tier low starts. */
    float lastBusLeft (int target) const noexcept { return lastBusL[target]; }
    float lastBusRight (int target) const noexcept { return lastBusR[target]; }
    /** Kill mode: the envelopes fade to zero linearly in 50 ms, then the voice ends. */
    void startKill() noexcept { if (active && !killFading) { killFading = true; killElapsed = 0.0f; } }
    /** Poly legato: the envelopes continue at the stage, position and value of the held voice's envelopes. */
    void inheritEnvelopes (const Voice& from) noexcept { for (int i = 0; i < 6; ++i) env[i] = from.env[i]; }
    bool envelopeHeld() const noexcept { return active && !released && !env[0].finished(); }
    /** True while the amplitude envelope has not run out (a held key or a release that has not reached its time): the voice a source start still counts as sounding. */
    bool ampEnvelopeSounding() const noexcept { return active && !env[0].finished(); }
    void setExpressionXRaw (float v) noexcept { exprX = v; }
    float tunedKeyNote() const noexcept { return tunedKey; }
    int channel() const noexcept { return chan; }
    int32_t noteId() const noexcept { return id; }
    uint32_t serial() const noexcept { return noteSerial; }
    float ageSeconds() const noexcept { return voiceAge; }
    float velocity() const noexcept { return vel; }
    float level() const noexcept { return lastLevel; }
    /** The voice's level for the voice-count gain: envelope 1 times velocity factor. */
    float countLevel() const noexcept { return ampCur * velGain; }
    float lastL() const noexcept { return outL; }
    float lastR() const noexcept { return outR; }
    void setTuningExpression (float semis) noexcept { tuneExpr = semis; }
    void setPressure (float v) noexcept { polyPressure = v; }
    void setSlide (float v) noexcept { slide = v; }
    void setExpressionX (float v) noexcept { exprX = v; }
    float currentSemitones() const noexcept { return lastSemis; }
    /** The values of all modulation sources of the last period (index = source id, 0 .. 1). */
    const float* sourceValues() const noexcept { return src; }
    uint64_t activeModSlots() const noexcept
    {
        const auto* readout = gl != nullptr ? gl->voiceReadout : nullptr;
        return readout != nullptr ? readout[index].modSlots | readout[index].audioModSlots[0] | readout[index].audioModSlots[1] : 0;
    }
    float filterReadoutCutoff (int f) const noexcept
    {
        const auto* readout = gl != nullptr ? gl->voiceReadout : nullptr;
        return readout != nullptr && filtOn[f] && !filtStale[f] ? readout[index].filterCutoff[f] : 0.0f;
    }
    /** Read-out: stage and position (0 .. 1) of envelope e, the cycle position of LFO l, and a parameter as this voice hears it. */
    void envReadout (int e, float& stage, float& position) const noexcept
    {
        stage = static_cast<float> (env[e].stageCode());
        const int st = env[e].stageCode();
        const float len = st == 1 ? envLen[e][0] : (st == 2 ? envLen[e][1] : (st == 3 ? envLen[e][2] : (st == 4 ? envLen[e][3] : 0.0f)));
        position = len > 0.0f ? clamp01 (static_cast<float> (env[e].stageSeconds()) / len) : 0.0f;
    }
    /** The finer read-out: stage 0 idle, 1 delay, 2 attack, 3 hold, 4 decay, 5 sustain, 6 release, 7 done and the fraction 0 .. 1 of that stage that has run. */
    void envReadoutFine (int e, float& stage, float& fraction) const noexcept
    {
        const int st = env[e].fineStage();
        stage = static_cast<float> (st);
        const float len = st == 2 ? envLen[e][4] : (st == 3 ? envLen[e][1] : (st == 4 ? envLen[e][2] : (st == 6 ? envLen[e][3] : 0.0f)));
        fraction = env[e].fineFraction (len);
    }
    float lfoReadout (int l) const noexcept { return lfoReadPos[l] - ffloor (lfoReadPos[l]); }
    float modulatedParam (int idx) const noexcept { return gl != nullptr ? P (idx) : 0.0f; }

    /** Advances envelopes, LFOs and the matrix by one control period and computes the parameters of the period. */
    void tick (const TickGlobals& g, int voiceIndex, int periodPos = 0) noexcept;
    /** Adds samples t0 .. t0 + n - 1 of the current period to L / R. */
    void render (const MixOut& out, int n, int t0) noexcept;

private:
    // the value of a parameter as this voice hears it: the knob, or the knob plus the modulation of the slots (inline fast path: most parameters are not modulated)
    float P (int idx) const noexcept { return readParam (gl->base, modP, idx); }
    float PR (int idx) const noexcept { return readParam (gl->base, modRP, idx); } // the right lane (differs from P () where a slot has the stereo flag)
    /** P () / PR () with the snapshot and the deltas given (Voice::tick keeps both in locals). The delta is tested for +-0 on its bits, (bits << 1) == 0, which is d == 0.0f for every
        float (NaN included) without a float compare and its transfer of the flags to the core. */
    float readParam (const float* base, const float* delta, int idx) const noexcept
    {
        uint32_t u;
        std::memcpy (&u, delta + idx, sizeof u);
        return (u << 1) == 0u ? base[idx] : modulatedSlow (idx, base[idx], delta[idx]);
    }
    float modulatedSlow (int idx, float base, float delta) const noexcept;
    void clearMod() noexcept;
    const float* lfoLevelTargets (int oscIndex, int pos, int n, float* targets) const noexcept;
    void planLfoSpan (const TickGlobals& g, int periodPos) noexcept;
    void renderSpan (const MixOut& out, int n, int t0, int outOffset) noexcept;
    void setAmpRampEnd (float stageLength) noexcept;
    /** `advanceOnly`: the clock, the age and the display position of the LFO move as usual, the shape and the smoothing are not evaluated (the output is not made: lfoSkipped remembers it, and the
        next evaluation starts the smoothing at the value instead of at the stale state). */
    float lfoValue (int l, const TickGlobals& g, float& valueRight, int steps = 1, bool advanceOnly = false) noexcept;
    float lfoValueReference (int l, const TickGlobals& g, float& valueRight, int steps = 1) noexcept;   // as before the settings cache (TickGlobals::referenceControl)
    /** What an LFO derives from its keys, the tempo, the voice control and the sample rate: kept per voice and LFO while those are the same and no slot touched a
        key of the LFO (the key follow rate, sync 4, reads the pitch of the voice and is computed every time from the kept keys). */
    struct LfoSettings
    {
        double bpm = 0.0, sampleRate = 0.0;
        const CompiledShape* custom = nullptr;
        const VoiceContent* content = nullptr;
        const LfoCore* monoCore = nullptr;
        float rateKnob = 0.0f, keyTranspose = 0.0f, keyTune = 0.0f, rate = 0.0f;   // rate: vc.lfoFactor * lfoRateHz (...) for sync != 4
        float knob = 0.0f, delay = 0.0f, fade = 0.0f, stereo = 0.0f, swing = 0.0f, half = 0.0f;
        float dt = 0.0f, coef[2] = {};   // normal tick duration and smoothing coefficients for one or four ticks
        uint32_t epoch = 0, factorBits = 0, concertABits = 0;
        // Bounded parameter choices, not sample counts: keep the per-voice cache compact.
        int16_t shape = 0, sync = 0, syncType = 0, division = 0, dir = 0;
        bool mono = false, host = false, smooth = false, ok = false;
    };
    LfoSettings lfoSet[10];
    uint16_t lfoSkipped = 0;   // bit l: the output and the smoothing of LFO l were not evaluated in a period since they were last (lfoDisplaySkip)
    /** The same for a random LFO: its keys and the rate (except the key follow rate). */
    struct RlfoSettings
    {
        double bpm = 0.0;
        int syncType = 0, sync = 0, division = 0, style = 0;
        float rateKnob = 0.0f, keyTranspose = 0.0f, keyTune = 0.0f, rate = 0.0f;
        uint32_t epoch = 0, factorBits = 0, concertABits = 0;
        bool stereo = false, ok = false;
    };
    RlfoSettings rlfoSet[4];
    uint32_t lastTouchedGroups = 0;   // touchedGroups () of the last period, as the envelopes and LFOs read it (before this period's matrix)
    /** What an oscillator that is on derives from its keys alone: kept while the snapshot epoch is the one it was built with and no slot touched a key of the
        oscillator then or in this period. Everything that reads the note, the voice control, the content, the tables, the tempo or the state is computed every period from these. */
    struct OscPart
    {
        int dest = 0, wtChoice = 0, pmode = 0, ratioSrc = -1, transposeSnap = 0, voicesRaw = 1, stack = 0, stackRepeat = 0, mode = 0, law = 0, morphType = 0, remapSlot = 0;
        int warp[2] = {};
        float blend = 0, send[2] = {}, fixedNote = 0, coarseSemis = 0, rawCoarseSemis = 0, transpose = 0, tune001 = 0, frame = 0, frameSpread = 0, level = 0, pan = 0, panRight = 0, detuneSemis = 0, curve = 0,
              blendCos = 1.0f, blendSin = 0.0f,
              blendShape = 0, spread = 0, uniBlend = 0, morphAmount = 0, morphSpread = 0, remapRise = 0, remapFall = 0;
        float warpAmount[2] = {}, warpPhase[2] = {}, warpSpread[2] = {};
        float libV[kLibKeyCount] = {};   // the keys of the library oscillators, filled when a library type first needs them (libValid)
        uint32_t epoch = 0;
        uint32_t modFields = 0;   // the field groups (OscField) that hold a value read with a modulation delta; the others hold the knob (the delta of the next period must revert them)
        int envSel = 1;   // the amplitude envelope of the oscillator: 0 none, 1 .. 4 = Env 1 .. 4
        bool track = true, bendTrack = true, smooth = false, remapOn = false, libValid = false, ok = false;
    };
    OscPart oscPart[4];
    /** Reads the field groups `fields` (OscField bits) of the part of oscillator o: each field is a function of the keys of its own group alone (refresh by group). */
    void fillOscPart (int o, OscPart& op, uint32_t fields) noexcept;
    float customShape (const CompiledShape& cs, float u) noexcept;

    const TickGlobals* gl = nullptr;
    uint64_t* poolMask = nullptr;
    uint64_t poolBit = 0;
    void setActive (bool on) noexcept
    {
        active = on;
        if (poolMask != nullptr)
            *poolMask = on ? (*poolMask | poolBit) : (*poolMask & ~poolBit);
    }
    // the tables of the keys, looked up once in prepare (): paramIndex (), libKeys (), destLawOf () and paramTable () are function local statics whose guard
    // check (a load and a barrier on ARM) every call paid on the audio thread
    const ParamIndex* pidx = nullptr;
    const LibKeys* libk[4] = {};
    const DestLaw* laws = nullptr;       // destLawOf (i) == laws[i] for every table index
    mutable ModValueMemo modMemo;        // modulatedSlow (): the log2 of an unchanged knob and the value of an unchanged modulation; audio thread only
    const ParamInfo* infos = nullptr;
    int noiseFilterKey = -1;             // noise.filter
    const uint16_t* oscFieldMask = nullptr; // oscFieldMasks (), looked up once in prepare ()
    double sr = 48000.0;
    uint32_t sequence = 1;
    int16_t keyNum = 60, chan = 0, played = 60, declickPos = 0;
    float tunedKey = 60.0f, tuneTrack = 60.0f;
    float killElapsed = 0.0f;
    bool active = false, released = false, killFading = false;
    bool legatoInv[6] = {};
    bool fresh = true;
    bool voiceZeroOutput = false;
    bool curveFresh = true;                       // the next tick starts the curved sources at their targets (a new note)
    float vcRand[4] = {};  // the draws of the voice control: pan, cutoff, env, detune (-1 .. 1), fixed per note
    // the values of the voice control for this note (evaluated in every tick: edits reach sounding notes)
    struct VoiceCtl { float pan = 0, detuneSemis = 0, cutoffSemis = 0, envFactor = 1, lfoFactor = 1, mod1 = 0, mod2 = 0, index = 0; bool mask[5] = { true, true, true, true, true }; } vc;
    void evaluateVoiceControl (const TickGlobals& g) noexcept;
    int32_t id = -1;
    uint32_t noteSerial = 0;
    classicwt::Opening classicOpening = classicwt::Opening::unknown;
    classicwt::PrngProfile classicPrngProfile = classicwt::PrngProfile::standard;
    uint32_t classicHistory = 0;
    float velCurved = 0.0f, noteCurved = 0.0f;   // the velocity and note sources after their curves (content.curves), gliding on a legato transition when curve.*.legato is On
    float curvedSource (float x, const CompiledModCurve* curve, float& state, bool glide, float dt, float portSeconds) noexcept;
    float curveCoefDt = 0.0f, curveCoefPort = 0.0f, curveCoef = 1.0f;
    float vel = 1.0f, releaseVel = 0.0f, tuneExpr = 0.0f, polyPressure = 0.0f, smoothedPressure = 0.0f, padCoefDt = 0.0f, padCoef = 0.0f, slide = 0.0f, exprX = 0.0f;
    float glideOffset = 0.0f, glideTime = 0.0f, glideElapsed = 0.0f, glideSlope = 0.0f; // semitones left, seconds
    float lastSemis = 60.0f;
    float tuneCoefDt = 0.0f, tuneCoef = 0.0f; // 1 - exp (-period / 20 ms) for the period tuneCoefDt
    Rng rng;
    float randomPerNote = 0.0f, rand2 = 0.0f, randDiscrete = 0.0f;
    int16_t altParity = 0;
    int16_t vcStep = 0;
    int index = 0;

    Envelope env[6];
    float envOut[6] = {};
    LfoCore lfoCore[10];
    float envLen[6][6] = {};              // attack + delay, hold, decay, release (envReadout), then attack and delay alone (envReadoutFine)
    // what the voice derived from the parameters alone (no modulation touched): valid while the snapshot epoch, the note sequence and the tempo are the same
    EnvSettings envCache[6];
    uint32_t envCacheEpoch = 0, vcCacheEpoch = 0, vcCacheSequence = 0;
    double envCacheBpm = 0.0;
    bool envCacheValid = false, vcCacheValid = false;
    bool classicAmpFiltered = false;
    // the same per envelope: envCache[e] holds the settings of the parameters alone while the snapshot epoch, the tempo and the envelope factor of the voice
    // control are the ones it was built with, and no slot touched a key of envelope e then or in the last period (other keys may be modulated)
    uint32_t envSetEpoch[6] = {};
    double envSetBpm[6] = {};
    float envSetFactor[6] = {};
    bool envSetOk[6] = {};
    uint8_t spanStart = 0, spanEnd = kControlPeriod; // bounds of this voice update within the common period
    /** The group (kGroup...) of every parameter index (voice.cpp paramGroups ()), and the groups of the keys the matrix touched (bit = group). */
    const uint8_t* groupOf = nullptr;
    uint32_t touchedGroups() const noexcept;
    float lfoAge[10] = {}, lfoSmoothL[10] = {}, lfoSmoothR[10] = {};
    float lfoReadPos[10] = {};            // the cycle position the display reads (lfoReadout): the offset of the LFO, or the clock of a free-running one
    float lfoOutR[10] = {};
    float srcR[kNumSourceIds] = {};
    SlotState slotState[kNumModSlots];
    double syncedDelayTime = 0.0; // elapsed note time in the imported delay dial's 120 BPM coordinate
    float voiceAge = 0.0f;
    uint32_t tickCount = 0;   // control periods of this note so far (the phase of the decimation of unused LFOs)
    RandomLfo rlfo[4], rlfoR[4];
    float rlfoOut[4] = {}, rlfoOutR[4] = {};
    float rlfoOutY[4] = {-1.0f, -1.0f, -1.0f, -1.0f}, rlfoOutYR[4] = {-1.0f, -1.0f, -1.0f, -1.0f}; // the Y outputs of the random LFOs
    float lfoOut[10] = {};

    std::vector<float> mod, modR;
    float* modP = nullptr;   // mod.data () / modR.data (): the vectors are sized in prepare () and never reallocated
    float* modRP = nullptr;
    int padCutIdx = -1;
    bool padCutTouched = false;
    static_assert (kControlPeriod <= UINT8_MAX, "voice amplitude ramp offsets must fit one byte");
    uint8_t nextControlSample = kControlPeriod, ampRampStart = 0, ampRampEnd = kControlPeriod;
    int touched[kNumModSlots] = {};
    int numTouched = 0;
    float src[kNumSourceIds] = {};

    // sound sources
    std::unique_ptr<MorphScratch> voiceMorphScratch; // fallback when prepared standalone without an engine-shared MorphScratch
    WtOsc osc[4];
    std::unique_ptr<LibOsc> lib[4];                  // allocated lazily when an oscillator uses Sample/Granular/Spectral/Multisample
    float remapCur[4] = {};
    float remapCoefMs[4] = {}, remapCoefDt[4] = {}, remapCoef[4] = {};
    bool remapInit[4] = {};
    float pitchTap[4] = {};   // pitch of oscillators 1 .. 4 (0..3) of the last period (Ratio SRC)
    bool pitchTapOn[4] = {};
    OscTick oscTick[4];
    float oscOutScale[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, oscOutScalePrev[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float oscMono[4][kControlPeriod] = {};
    float extMono[3][kControlPeriod] = {};   // Noise, Filter 1, Filter 2 of the last chunk: the modulators of the warps from those sources
    float noiseState[2][kNoiseStateSize] = {}; // left and right generator
    NoiseColour noiseColourK;   // the constants of the noise colours at the prepared sample rate (makeNoiseColour)
    Rng noiseRng;
    sampleosc::SampleVoice noiseSv;   // noise.type = Sample: the content sample of the noise source
    const ContentSet* noiseBound = nullptr;
    bool noiseUseSample = false;
    bool classicNoisePlayback = false;
    bool classicNoiseGenerator = false;
    float noiseOutputHistory[2][classicwt::kPlainHistory] = {};
    float noiseFilt[2][2] = {}, noiseLp[2][4] = {}; // noise.filter poles, generator pitch low pass
    float noiseFilterAmount = 0.0f, noisePitchSemis = 0.0f;
    NoiseCoeffCache noiseCoeffs;   // pitch gain, pitch low pass and filter pole of the noise (they change with their parameters only)
    float noiseGain = 0.0f, noiseGainPrev = 0.0f, noisePan = 0.0f, noiseStereo = 0.0f;
    uint32_t noisePanKey = 0xFFFFFFFFu;
    float noisePanL = 0.70710678f, noisePanR = 0.70710678f;
    int16_t noiseColour = 0;
    struct Chan { float level = 0, levelPrev = 0, gl = 0, gr = 0, glPrev = 0, grPrev = 0; int dest = 3; bool env1 = true, on = false; };
    Chan noiseCh;
    int noiseEnvSel = 1;                  // the amplitude envelope of the Noise: 0 none, 1 .. 4 = Env 1 .. 4 (the end of the voice waits for it)
    int gateEnvMask = 0;                  // bit k: a powered source is gated by Env k (2 .. 4); the voice ends when those envelopes are done
    float envGatePrev[5] = {}, envGateCur[5] = {};   // the value of Env 2 .. Env 4 as a gate (previous and current period, with the kill fade)
    float oscBlend[4] = {}, oscBlendCos[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, oscBlendSin[4] = {}, oscSend[4][2] = {};
    float noiseBlend = 0.0f, noiseBlendCos = 1.0f, noiseBlendSin = 0.0f, noiseSend[2] = {}, filtSend[2][2] = {};
    uint32_t noiseBlendKey = 0u;
    int8_t oscDest[4] = { 0, 0, 0, 0 };
    int8_t filtDest[2] = { 0, 0 };
    int8_t routing = 0;
    bool linearFilterBlend = false;
    int8_t oscEnvSel[4] = { 1, 1, 1, 1 };   // the amplitude envelope of each oscillator: 0 none, 1 .. 4 = Env 1 .. 4
    bool oscOn[4] = { true, false, false, false };
    bool oscCrossPreFader[4] = {};
    bool oscWarpOnly[4] = {};   // out of its key range with Key Warp on: the oscillator runs (its signal warps the others) but is not heard
    bool filtOn[2] = { true, false };
    bool filtStale[2] = { false, false };
    bool filtEnv1[2] = { true, true };
    bool classicSubPulseCross = false;
    uint32_t missingBits = 0;   // bits 0..2 = osc 1..3 missing sample/inst, bit 8 = osc 4 missing sample/inst
    FilterUnit filt[2];
    FilterSettings filtSet[2];
    float filtLevel[2] = { 1.0f, 1.0f }, filtLevelPrev[2] = { 1.0f, 1.0f };
    struct FilterDryMix { float amount = 0.0f, scale = 0.0f, knee = 0.0f; };
    FilterDryMix filtDry[2], filtDryPrev[2];
    AudioCutoffState* audioCutState() const noexcept { return gl != nullptr && gl->voiceAudioCut != nullptr ? &gl->voiceAudioCut[index] : nullptr; }   // the audio-rate filter cutoff routes of this control period: engine-owned, one entry per voice pool slot (the audio thread never allocates it, the Voice stays small)
    FilterSetupMemo filtMemo[2];        // the exp2 results of fillFilterSettings () of each filter (the reference calls them every period)
    uint32_t lvlKey[2] = { 0, 0 };      // the bit pattern of filterN.level (dB) that lvlGain belongs to: dbToGain (+0) = 1
    float lvlGain[2] = { 1.0f, 1.0f };
    float envStart = 0.0f;
    float ampPrev = 0.0f, ampCur = 0.0f, velGain = 1.0f, velGainPrev = 1.0f;
    float srcLevel[7] = {};
    float outL = 0.0f, outR = 0.0f, lastLevel = 0.0f;
    float lastBusL[4] = {}, lastBusR[4] = {};
    float declickL[4] = {}, declickR[4] = {};
    float glideStart = 0.0f;
};
} // namespace synth
} // namespace synthyboy

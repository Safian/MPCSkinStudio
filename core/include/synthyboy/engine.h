// SynthyBoy - core: engine interface (the replacement seam of docs/ARCHITECTURE.md 3.1).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>

#include "events.h"
#include "params.h"
#include "quality.h"
#include "readout.h"
#include "state.h"

namespace synthyboy
{
struct StateContent;
namespace synth { struct ContentSet; }
class IContentStore;
namespace tuning
{
class ITuningSource;
}
} // namespace synthyboy

namespace synthyboy
{
/**
 * A synthesis engine. Shells and UIs only see this interface.
 *
 * Threading: prepare / reset / destruction are called while no process() runs. getParam and activeVoices may be called
 * from any thread at any time (lock free); process() is called from one audio thread at a time. setParam may be called
 * from any thread at any time and is lock free when the engine was prepared with QualityConfig::realtime (the content a
 * parameter needs is then built in the background). Without it (offline render, tests) setParam does that work in the
 * calling thread before it returns: it may allocate, build a wavetable spectrum or rebuild the content under the content
 * writer's lock; nothing is thrown to the caller (a failed allocation there ends the process).
 */
/** What an engine can tell about its voices and the keys it believes are held (diagnostics: the status file of the MPC shell, the note storm tests). All values as of the end of the last
    process(); the counters count since prepare() / reset (never wrap in practice). */
struct VoiceStats
{
    int active = 0;            // sounding voices, the released ones that still fade included
    int released = 0;          // of these in their release stage (or fading out)
    int sustaining = 0;        // of these not released (a key down, or the pedal)
    int heldKeys = 0;          // keys the engine believes are down (events only)
    int lowestHeld = -1, highestHeld = -1;   // MIDI notes, -1 none
    int orphans = 0;           // not released voices whose key is not held while the pedal is up: the bug state (a stuck note); always 0
    bool sustainPedal = false; // the pedal of any channel is down
    unsigned noteOns = 0, noteOffs = 0, unmatchedNoteOffs = 0, stolen = 0;
};

/** The FX cost budget of the quality (Quality::fxBudgetPct) as of the last process(): the costs are in hundredths of a percent of a 128 frame block at 44.1 kHz on the Key 61 (the cost table of
    core/engine/fx/fx_budget.h). `overModules` bit m: the module m (0 .. 12, the fx.order choices) of instance 0 is bypassed by the budget; `overSlots` bit s: the effect instance of slot s is. The bits
    are read only (for the UI and the status line); they change only when the effect configuration (type, config, on / off, rack, order) or the quality changes. */
struct FxBudgetStatus
{
    int budgetCenti = 0;     // the budget, 0 = unlimited
    int admittedCenti = 0;   // the summed cost of what runs (an instance the mask switches off is not counted)
    int requestedCenti = 0;  // the summed cost of what would run without the budget
    uint32_t overModules = 0, overSlots = 0;
};

class IEngine
{
public:
    virtual ~IEngine() = default;

    /** The only call that may allocate (voice pool etc.). Parameter values are kept. maxBlockFrames is a hint; process()
        accepts any block size. The quality is capped to the limits of quality.h. */
    virtual void prepare (double sampleRate, int maxBlockFrames, const Quality& quality) = 0;

    /**
     * Changes the quality while playing: a lock-free hand-off (any thread, no allocation), the audio thread takes it over
     * at the start of its next block. maxVoices, maxUnison, interpolation and fxMask take effect then (a voice that is
     * above a lowered cap is released, not cut); the OVERSAMPLING of the quality takes effect with the next prepare() only
     * (it resizes the engine's buffers). A caller that opted into fixedVoiceProfile in prepare() prepares again to change
     * the device voice ceiling or overflow policy. Parameter values are never touched.
     */
    virtual void setQuality (const Quality& quality) noexcept = 0;

    /** Silences all voices and snaps smoothers to the current parameter values. */
    virtual void reset() = 0;

    /** Restarts the free running phases of the effects (the LFOs of chorus, flanger, phaser) at the beginning of their cycle, as at time 0 (message thread or between two process () calls). reset ()
        does not do it (the frozen goldens depend on the phase a reset leaves); a caller that wants a render that does not depend on the renders before it (the parameter
        audit) calls it after reset (). The default does nothing (engine has no such effects). */
    virtual void restartEffectPhases() noexcept {}

    /** Silences the sounding notes and flushes the tails of the effects at once (the host transport stopped). Audio thread,
        between two process () calls: no allocation, the parameters, the controllers and the content stay as they are. The default does nothing. */
    virtual void silence() noexcept {}

    /** Sets a parameter (plain value, constrained to the parameter's range); unknown ids and NaN are ignored. */
    virtual void setParam (uint32_t id, float plain) noexcept = 0;
    /** setParam () for a caller that holds the parameter's position in paramTable () (0 .. paramCount () - 1): no search by id. An index outside the table and NaN are ignored. */
    virtual void setParamAt (int index, float plain) noexcept = 0;
    /** The start of a fresh engine: the engine holds every parameter at its table default from its constructor; this runs the side effects that a write of a default carries (the built-in wavetable request of the
        oscillators, the oscillator / morph / effect type and the filter model / style switches) and nothing else. Returns the number of parameters it wrote. Call on the thread that constructed the engine, before the audio runs. */
    virtual int applyDefaultParams() noexcept = 0;
    /** Applies the parameter table of a decoded preset. Call on the state-loading thread. */
    virtual void setPresetParams (const ParamValues& values) noexcept = 0;
    /** Ends the apply of a whole audible state (a preset or program load; not a single parameter change): call it after setPresetParams (), setMixerMasks () and the content calls of the state, from the thread that
        applied them. setPresetParams () only stages the values: the audio thread keeps playing the old state (parameters and content) while it fades the output down over kPresetFadeSeconds (core/engine/synth_engine.h),
        then at the next block start it releases every voice, restarts the state a fresh engine starts with (note and voice counters, effect state and LFO phases, global LFO phases and random seeds, the smoothed
        master gain at its target) and takes the staged values. A key held from before does not sound in the new state until it is pressed again; events that arrive in between play in the new state. With nothing
        sounding the swap is done at the start of the next block. Lock free, no allocation; any thread. The default does nothing (an engine that applies values at once). */
    virtual void beginPreset() noexcept {}
    /** Number of preset swaps the audio thread has done (beginPreset): a shell that keeps state of its own with the preset (the output trim) takes it over when this count moves. Any thread. */
    virtual uint32_t presetSwaps() const noexcept { return 0; }
    virtual float getParam (uint32_t id) const noexcept = 0;

    /** The host transport at the start of the next process() call (audio thread, before process(); no allocation). Tempo sync,
        the beat units of the envelopes and the HOST mode of the LFOs read it. Without a call the engine runs at 120 BPM with a stopped
        transport. Engines without tempo sync ignore it. */
    virtual void setTransport (const TransportInfo&) noexcept {}

    /** Runs the free-run LFO clocks ahead by `frames` samples without rendering: the phase of a free-run LFO at the first rendered sample of a host that has rendered before. */
    virtual void advanceFreeRunLfos (int frames) noexcept { (void) frames; }

    /** Measurement only: forces the rank 0 start draw (Q0.16 turns) of the oscillators of the notes with the given serials (`count` pairs, at most 8; 0 clears). An engine without start draws ignores it. */
    virtual void setForcedStartDrawsForTest (const uint32_t* serials, const uint16_t* draws, int count) noexcept { (void) serials; (void) draws; (void) count; }

    /** The `content` section of the state (custom LFO shapes, velocity / note curves, the tuning file; content_state.h). NOT real-time:
        call it from the message thread (it may allocate), it is handed to the audio thread at the start of its next block without a lock.
        It is kept across prepare() and reset(); an engine ignores the parts it does not read. */
    virtual void setContent (const StateContent&) {}
    /** Publish a content section already decoded off-thread by the MPC content loader. */
    virtual void setPreparedContent (const StateContent& state, std::shared_ptr<const synth::ContentSet>) { setContent (state); }

    /** The store that turns the references of `content` (wavetables, samples, impulse responses) into bytes (content_store.h). NOT real-time,
        message thread; the store must outlive the engine or be replaced by nullptr first. Setting it (or a new `content` by setContent ())
        decodes the referenced files and hands them to the audio thread without a lock; a reference the store cannot resolve falls back as
        documented as (Preset table: saw, Sample: silence, Preset IR: bypass).  */
    /** Non-audio thread. Shares the immutable decoded samples and spectral analysis with oscillator displays. */
    virtual std::shared_ptr<const synth::ContentSet> preparedOscContent() { return {}; }
    virtual void setContentStore (const IContentStore*) {}

    /** The MTS-ESP seam: an external dynamic tuning source that master.tuning.mts_esp uses while it
        reports itself connected. The pointer is not owned and must stay valid until it is replaced by nullptr; the shell links the
        MTS-ESP client library (the core never does) and wraps it in a tuning::ITuningSource. Any thread, lock free. */
    virtual void setTuningSource (const tuning::ITuningSource*) noexcept {}

    /** True if the engine acts on this parameter. The value of every parameter of the table is stored and read back by every
        engine, the others are simply ignored (the engine implements a subset: core/engine/README.md). */
    virtual bool supportsParam (uint32_t id) const noexcept = 0;

    /**
     * Renders numFrames of audio, overwriting left and right (right may be null for a mono output; before prepare()
     * the output is silence). events must be sorted by frame; they are applied sample accurately. No allocation, no
     * locks, no exceptions, no I/O.
     */
    virtual void process (const Event* events, int numEvents, float* left, float* right, int numFrames) noexcept = 0;

    /** The knobs whose modulated value the display wants: table indices, at most LiveValues::kMaxTargets (the rest is ignored). Any thread, lock free;
        the audio thread takes the list over at the end of its next block. */
    virtual void setReadoutTargets (const int* /*paramIndices*/, int /*count*/) noexcept {}
    /** The display shows the level meters of the SOURCE strips (LiveValues::stripPeak[0 .. 6]: Sub, A, B, C, Noise, Filter 1, Filter 2): call it at least every few frames while they are on screen. The engine measures the
        sources (a peak per voice, source and control period) only for a while (about 0.7 s of blocks) after the last call, and the strips 0 .. 6 read 0 in between; the bus and master strips (7 .. 9) are always
        measured. Any thread, lock free; a no-op for an engine without these meters. */
    virtual void requestMeters() noexcept {}
    /** Copies the live values of the last blocks (readout.h). Any thread, lock free; false (nothing written) for an engine that has none. */
    virtual bool copyReadout (LiveValues& /*out*/) const noexcept { return false; }
    /** Single atomic read of the evaluated mixer routing closure and masks (zero when unavailable). */
    virtual uint32_t mixerRouteSnapshot() const noexcept { return 0; }

    /** Not real time (the host's thread, the display thread; never the audio thread): builds on the calling thread whatever the CURRENT parameter values need and prepare () left to a background thread
        (the engine: the built-in wavetables the oscillators name). Call it after a state or program was applied. A no-op for an engine that builds everything in prepare (). */
    virtual void readyContent() noexcept {}
    /** The same for a state that is about to be applied: builds, on the calling thread, the tables the plain values `plain[0 .. count)` (indexed like the parameter table) name, BEFORE the caller sets them,
        so that the parameters and the tables they name take effect for the audio thread together. A no-op for an engine that builds everything in prepare (). */
    virtual void readyContentFor (const float* /*plain*/, size_t /*count*/) noexcept {}
    /** Not real time. True when applying `content` together with the plain values `plain[0 .. count)` (the sequence readyContentFor, setPresetParams, setContent, readyContent) needs no decoding, table build or analysis
        on the calling thread: no sample, instrument or impulse in `content`, every file wavetable already resident (and its spectrum built where the morph needs it), every built-in table and spectrum the
        values name built. False means the caller should prepare the state with prepareStateContent () on another thread first. An engine that builds everything in prepare () answers true. */
    virtual bool contentReadyFor (const StateContent&, const float* /*plain*/, size_t /*count*/) const noexcept { return true; }
    /** Not real time, any thread but the audio thread, and without touching what the engine plays: does the heavy part of the state change on the calling thread: the built-in tables and spectra
        the values name, and the decoded content set (`store` resolves the references; the caller owns it and keeps it alive for the call), with the spectra of its tables built. The result goes to
        setPreparedContent () after setPresetParams () with the same values: the audio then equals the sequence setPresetParams (), setContent (), readyContent (). Null for an engine that decodes nothing. */
    virtual std::shared_ptr<const synth::ContentSet> prepareStateContent (const StateContent&, const float* /*plain*/, size_t /*count*/, const IContentStore* /*store*/) { return {}; }
    /** true while a table the current parameter values name is still being built (the overlay pages show a small "loading" mark); the sound is that of the table the oscillator had until then. Any thread. */
    virtual bool contentPending() const noexcept { return false; }
    /** Milliseconds this engine has spent building its built-in wavetables (summed over all threads that built them; 0: none or not known): the start-up record of the shell. Any thread. */
    virtual double wavetableBuildMs() const noexcept { return 0.0; }
    /** Milliseconds the last prepare () spent on part `part` of its work: 0 the voice pool, 1 the effects (pool and the three racks); 0.0 for another part or an engine that does not know. Any thread. */
    virtual double prepareDetailMs (int /*part*/) const noexcept { return 0.0; }

    /** Number of sounding voices (including released ones that are still fading out) after the last process(). */
    virtual int activeVoices() const noexcept = 0;
    /** The voice and held key diagnostics; false (nothing written) for an engine that has none. Any thread, lock free. */
    virtual bool voiceStats (VoiceStats& /*out*/) const noexcept { return false; }
    /** The FX budget state (see FxBudgetStatus); false for an engine without one. Any thread. */
    virtual bool fxBudgetStatus (FxBudgetStatus& /*out*/) const noexcept { return false; }
    /** The content the sound needs and does not have (docs/ARCHITECTURE.md section 5, the `missing_content` flag), as of the last block; bits: 0 .. 2 the file (sample, granular, spectral,
        multisample) of oscillator 1 .. 3, 3 .. 5 the user wavetable of oscillator 1 .. 3 (the built-in saw plays), 6 the impulse of Convolve (bypassed), 7 the sample of the noise source. Any thread. */
    virtual unsigned missingContent() const noexcept { return 0; }

    /** Latency of the output in samples at the host rate, as of the last process() (any thread). Bode's Hilbert filter
        delays the signal path it sits in, the engine delays every other path to match (the Direct output, the other buses, the bands of
        a splitter, the voices that bypass the rack), so the whole output is late by this value and a host can compensate it. 0 without
        such an effect. It changes when Bode is switched on or off or moved to another rack. */
    virtual int latencySamples() const noexcept { return 0; }

    /** True when a parameter changed that the engine can only apply in prepare() (quality.oversample_4x resizes the buffers
        of the effects and the voices, which must not happen on the audio thread). Any thread, lock free. The shell then prepares the engine
        again on a thread that may allocate (the MPC shell: its display thread, with the processing suspended). */
    virtual bool needsPrepare() const noexcept { return false; }

    /** True if any output sample exceeded +-1.8 since the previous call (clearing the flag); false on engines without a safety limit. */
    virtual bool takeClipFlag() noexcept { return false; }

    /** Mixer channel strip solo and mute state readback (lock-free, realtime safe). */
    virtual bool mixerSolo (int /*strip*/) const noexcept { return false; }
    virtual bool mixerMute (int /*strip*/) const noexcept { return false; }
    /** Sets both masks at once (bit i = strip i, bits above the ten strips are ignored): what a loaded preset or project chunk does. 0, 0 clears. */
    virtual void setMixerMasks (unsigned /*mute*/, unsigned /*solo*/) noexcept {}
};

/** Engine, development only: the time of a block by section. Available only in a build with SYNTHYBOY_SECTION_TIMING (otherwise sectionTimingAvailable () is false and the
    totals stay zero). Totals are exclusive times in ms over all blocks since sectionReset () on the calling render thread; read between blocks on that thread. sectionClockCostNs (): the measured cost of one scope. */
bool sectionTimingAvailable() noexcept;
int sectionCount() noexcept;
const char* sectionName (int index) noexcept;
void sectionReset() noexcept;
void sectionRead (int index, double& totalMs, unsigned long long& calls) noexcept;
/** Inclusive render time of physical oscillator A..D (0..3); not additive to exclusive section totals. */
double sectionOscMs(int oscillator) noexcept;
double sectionClockCostNs() noexcept;
/** The scopes of other sections entered directly inside section `index` since sectionReset (). A scope reads the clock twice: about one read lands in its own time and
    about one in the time of the section around it, so a section with many small sections inside looks dearer than it is by childCalls x half the cost of a scope. */
unsigned long long sectionChildCalls (int index) noexcept;

/** SynthEngine only: the unison voices per oscillator at tier low (see SynthEngine::setLowTierUnisonCap; 0 = no cap, default 3). */
void setLowTierUnisonCap (IEngine& engine, int voices) noexcept;
/** SynthEngine only: pad pressure to Filter 1 cutoff modulation depth (0 = off, 1 = +36 semitones at full pressure). */
void setPadPressureToCutoff (IEngine& engine, float amount01) noexcept;
/** SynthEngine only: keep (default) or drop the spectral morph spread across the unison voices at tier low (see SynthEngine::setLowTierMorphSpread). */
void setLowTierMorphSpread (IEngine& engine, bool keep) noexcept;
/** SynthEngine only: the fade of a stolen voice at tier low in seconds (default 0.003; 0.05 = as at medium / high). */
void setLowTierKillFade (IEngine& engine, float seconds) noexcept;
/** SynthEngine only, for measurements: switches off ways the engine saves work without changing the sound, so that one binary can be measured with and without each
    (bench/tier_bench.cpp --no-fx-mute, --scalar-filters). Bits of `off`: kSavingFxMute = an effect whose mix is exactly 0 is processed all the same (FxModule::process),
    kSavingVectorFilters = the voice filters run their scalar loops also where a vector kernel exists, kSavingVectorWarp = the oversampled samples of a
    warped oscillator are made one by one also where the four lane form exists (--scalar-warp), kSavingContentKernels = the Sample / Granular / Spectral / Multisample oscillators run their
    per sample (or per frame) reference code instead of the block kernels (--scalar-content; the same samples, or the stated tolerance for the spectral kernels). kSavingVectorFilters also covers the
    four lane LFO refresh of the chorus. kSavingVoiceControl = the control code of the voices and the modulation matrix runs as it was before the caches and skips of
    (--no-voice-savings; the same samples and the same display values). kSavingParamDiff = a changed parameter rebuilds the whole block
    snapshot (matrix, tuning table, voice caches) as it did before the snapshot followed only the parameters that changed (the same samples; the reference of the bit identity test).
    kSavingParamDiff also makes a write of the value a parameter already holds move the parameter generation (the reference of the bit identity test of the no-op snapshot).
    kSavingVcgCache = the voice count gain makes its three libm calls every control period (the same samples). kSavingReadoutCadence = the display readout and the voice statistics
    are written at the end of every block, also while nothing polls them, and the newest voices are found with a pass over the voices for each (the audio is the same).
    kSavingLfoDisplay = every voice evaluates the shape and the smoothing of an LFO that no slot reads (otherwise only the newest voice, which the display reads, does).
    kSavingOscSimple = single-voice, unwarped, unmorphed, static-frame oscillators take the general renderPlain path instead of renderSimple.
    kSavingZeroVoice = skip audio DSP on active voices whose output volume is zero while preserving envelope, LFO, modulation, phase, release, and steal progression.
    kSavingFxSilentRack = an effect rack runs on zeros for ever instead of going to sleep after 20 s of zero input and an output below -120 dBFS (FxChain::setSilentSkip;
    this one is not the same samples: the tail below -120 dBFS is played instead of zeros, and a rack that slept wakes with the state it fell asleep with).
    Default 0 (every saving on). */
enum Saving : uint32_t { kSavingFxMute = 1u << 0, kSavingVectorFilters = 1u << 1, kSavingVectorWarp = 1u << 2, kSavingContentKernels = 1u << 3,
                            kSavingVoiceControl = 1u << 4, kSavingParamDiff = 1u << 5,
                            kSavingVcgCache = 1u << 6, kSavingLfoDisplay = 1u << 7, kSavingReadoutCadence = 1u << 8,
                            kSavingOscSimple = 1u << 9, kSavingZeroVoice = 1u << 10, kSavingFxSilentRack = 1u << 11 };
void setSavingsOff (IEngine& engine, uint32_t off) noexcept;

#define SYNTHYBOY_HAS_VOICE_COUNT_GAIN 1

constexpr float kVoiceCountAlphaDefault = 0.5f;

/** SynthEngine only: scales the voice sum by n_eff ^ -alpha. Clamped to 0 .. 1; default 0.5. Any thread, lock free. */
void setVoiceCountAlpha (IEngine& engine, float alpha) noexcept;

/** SynthEngine only: the smoothed voice-count gain of the last control period. Any thread, lock free. */
float voiceCountGain (const IEngine& engine) noexcept;

/** Creates the engine. */
std::unique_ptr<IEngine> createEngine();
} // namespace synthyboy

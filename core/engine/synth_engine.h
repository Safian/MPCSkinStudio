// SynthyBoy - engine: the classic wavetable synth-class engine behind IEngine, original code (docs/ARCHITECTURE.md 3).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <array>
#include <atomic>
#include <thread>
#include <memory>
#include <mutex>
#include <vector>

#include "dsp/classic_master_gain.h"
#include "dsp/helper_thread.h"
#include "dsp/util.h"
#include "matrix/mod_matrix.h"
#include "osc/content_set.h"
#include "synthyboy/content_state.h"
#include "synthyboy/engine.h"
#include "fx/fx_budget.h"
#include "fx/fx_chain.h"
#include "fx/fx_latency.h"
#include "voice/note_tuning.h"
#include "voice/voice.h"

namespace synthyboy
{
namespace synth
{
/** A bit of IEngine::setSavingsOff for the engine that engine.h does not list yet (it moves into Saving there): the racks report a settled period as one that may have changed the latency, so
    that the engine derives the latency plan every period, as it did before the latencies of the racks were compared (the bit identity test of test_latency_plan.cpp). */
constexpr uint32_t kSavingLatencyKey = 1u << 30;

/** The default of SynthEngine::setLowTierUnisonCap: the one place of the number. */
constexpr int kDefaultLowTierUnisonCap = 3;
/** The default of SynthEngine::setLowTierKillFade: a stolen voice (Kill mode) fades out in 3 ms at tier low instead of 50 ms, so it stops costing a full voice after a few control periods. */
constexpr float kDefaultLowTierKillSeconds = 0.003f;
/** The default of SynthEngine::setLowTierMorphSpread: keep the morph spread across the unison voices at tier low (two morph cycles instead of one shared one). */
constexpr bool kDefaultLowTierMorphSpread = true;
/** The ramp that fades the output of the old preset out before a new preset is applied (SynthEngine::beginPreset): 8 ms. A step to silence under about 5 ms is heard as a click, a ramp over more than about 10 ms is heard
    as a delay of the preset change; the test (test_preset_swap.cpp) bounds the largest sample step by the ramp length. */
constexpr float kPresetFadeSeconds = 0.008f;
/** An output peak at or below this (-120 dBFS, 36 dB under one 16 bit step) counts as silent: a preset change then needs no ramp. */
constexpr float kPresetSilentPeak = 1.0e-6f;
/** The notes and controllers that arrive between a preset change and its swap are kept (not lost) and played in the new preset; a ramp of 8 ms and one block hold a few of them, 64 is far above what a player or a
    sequencer sends in that time. A host stop cancels older events. If it fills, an ordinary event is dropped and a release replaces the old stream with an All Sound Off and that release. */
constexpr int kPresetDeferredEvents = 64;

/** The classification of the block snapshot (SynthEngine::process, "block snapshot"): true for a table position that only the effect racks read, so that a changed value does not make the voices drop what they
    derived. A position that has an effect prefix but is read by a voice is not effect only (paramHasEffectPrefix tells the prefix alone). For the tests. */
bool paramIsEffectOnly (size_t index) noexcept;
bool paramHasEffectPrefix (size_t index) noexcept;

class SynthEngine final : public IEngine
{
public:
    SynthEngine();
    ~SynthEngine() override;

    void prepare (double sampleRate, int maxBlockFrames, const Quality& quality) override;
    void setQuality (const Quality& newQuality) noexcept override;
    /** The unison voices per oscillator at tier low (a quality with oversampling 1 and no explicit Quality::economy), on top of the cap of the quality: the voice count is min (patch value, cap), the rest of the unison law
        (detune width, spread, blend, level normalisation) is that of a patch that asks for the cap. 0 = no such cap. Never touches a parameter value, never applies at
        medium / high or to an offline render (that runs on a twin at the high tier). Any thread, lock free; read at the start of every block. */
    void setLowTierUnisonCap (int voices) noexcept { lowUnisonCap.store (std::max (0, voices), std::memory_order_relaxed); }
    /** Pad pressure to Filter 1 cutoff modulation depth (0 = off, 1 = +36 semitones at full pressure). Any thread, lock free. */
    void setPadPressureToCutoff (float amount01) noexcept { padPressureToCutoff.store (std::clamp (amount01, 0.0f, 1.0f), std::memory_order_relaxed); }
    /** Tier low: true keeps the spectral morph spread across the unison voices (two morph cycles, as at medium / high), false shares one cycle between them (about half the
        morph build cost, the morph spread knob then does nothing at tier low). Any thread, lock free. */
    void setLowTierMorphSpread (bool keep) noexcept { lowKeepMorphSpread.store (keep, std::memory_order_relaxed); }
    /** Tier low: the fade of a stolen voice in seconds (0.05 = the 50 ms of medium / high). Any thread, lock free. */
    void setLowTierKillFade (float seconds) noexcept { lowKillSeconds.store (std::max (0.0005f, seconds), std::memory_order_relaxed); }
    /** Measurements only (setSavingsOff): the Saving bits that are switched off. Any thread, lock free; read at the start of every block. */
    void setSavingsOff (uint32_t off) noexcept { savingsOff.store (off, std::memory_order_relaxed); }
    /** Tests and measurements: how often the block snapshot rebuilt each consumer since the engine was made. Any thread, lock free. */
    struct SnapshotStats { uint32_t snapshots, matrixCompiles, tuningComputes, voiceEpochs; };
    SnapshotStats snapshotStats() const noexcept
    {
        return { statSnapshots.load (std::memory_order_relaxed), statMatrixCompiles.load (std::memory_order_relaxed), statTuningComputes.load (std::memory_order_relaxed),
                 statVoiceEpochs.load (std::memory_order_relaxed) };
    }
    /** Tests: the hand over of the decoded content to the audio thread (see announceContent). maxTries: the most attempts one block needed (never above kContentAnnounceTries), fallbacks: the blocks
        that kept the set they already had because a publication won every attempt, adoptions: the blocks that took a newer set. Any thread, lock free. */
    struct ContentStats { uint32_t maxTries, fallbacks, adoptions; };
    ContentStats contentStats() const noexcept
    {
        return { statContentMaxTries.load (std::memory_order_relaxed), statContentFallbacks.load (std::memory_order_relaxed), statContentAdoptions.load (std::memory_order_relaxed) };
    }
    /** Tests and measurements: how often the engine derived the latency plan of the racks (the delays that line the paths up) since it was made. Any thread, lock free. */
    uint32_t latencyPlanComputes() const noexcept { return statLatencyPlans.load (std::memory_order_relaxed); }
    /** Tests only: rack (0 Main, 1 Bus 1, 2 Bus 2) reports `samples` more latency, as if one of its modules changed it without a parameter changing. */
    void setRackLatencyOffsetForTest (int rack, int samples) noexcept { if (rack >= 0 && rack < 3) fx[rack].setLatencyOffsetForTest (samples); }
    static constexpr int contentAnnounceTries() noexcept { return kContentAnnounceTries; }
    /** Tests: `hook (arg)` runs on the audio thread between the pin and the check of every attempt of announceContent (where a publication can win), so that a test can publish exactly there. nullptr removes it. */
    void setContentAnnounceHookForTest (void (*hook) (void*), void* arg) noexcept
    {
        announceHookArg.store (arg, std::memory_order_relaxed);
        announceHook.store (hook, std::memory_order_release);
    }
    /** Tests: the set the audio thread reads now; call it only from the thread that calls process (). */
    const void* heldContentForTest() const noexcept { return contentHeld; }
    void reset() override;
    void setPresetParams (const ParamValues& values) noexcept override;
    void beginPreset() noexcept override;
    uint32_t presetSwaps() const noexcept override { return presetSwapCount.load (std::memory_order_acquire); }
    uint32_t presetEventsDropped() const noexcept { return presetDropped.load (std::memory_order_relaxed); }
    void setParam (uint32_t id, float plain) noexcept override;
    void setParamAt (int index, float plain) noexcept override;
    int applyDefaultParams() noexcept override;
    float getParam (uint32_t id) const noexcept override;
    bool supportsParam (uint32_t id) const noexcept override;
    void process (const Event* events, int numEvents, float* left, float* right, int numFrames) noexcept override;
    void setTransport (const TransportInfo& t) noexcept override;
    void advanceFreeRunLfos (int frames) noexcept override;
    void setForcedStartDrawsForTest (const uint32_t* serials, const uint16_t* draws, int count) noexcept override
    {
        forcedDrawCount = std::clamp (count, 0, 8);
        for (int i = 0; i < forcedDrawCount; ++i)
        {
            forcedDrawSerial[i] = serials[i];
            forcedDrawValue[i] = draws[i];
        }
    }
    void setReadoutTargets (const int* idx, int count) noexcept override;
    void readyContent() noexcept override;
    void readyContentFor (const float* plain, size_t count) noexcept override;
    bool contentReadyFor (const StateContent& content, const float* plain, size_t count) const noexcept override;
    std::shared_ptr<const ContentSet> prepareStateContent (const StateContent& content, const float* plain, size_t count, const IContentStore* store) override;
    bool contentPending() const noexcept override;
    double wavetableBuildMs() const noexcept override;
    double prepareDetailMs (int part) const noexcept override { return part == 0 ? prepareVoicesMs.load (std::memory_order_relaxed) : part == 1 ? prepareFxMs.load (std::memory_order_relaxed) : 0.0; }
    int activeVoices() const noexcept override { return activeCount.load (std::memory_order_relaxed); }
    bool voiceStats (VoiceStats& out) const noexcept override;
    bool fxBudgetStatus (FxBudgetStatus& out) const noexcept override;
    unsigned missingContent() const noexcept override { return missingMask.load (std::memory_order_relaxed); }
    int latencySamples() const noexcept override { return reportedLatency.load (std::memory_order_relaxed); }
    void setTuningSource (const tuning::ITuningSource* s) noexcept override { noteTuning.setSource (s); paramGen.fetch_add (1u, std::memory_order_release); }
    bool copyReadout (LiveValues& out) const noexcept override;
    uint32_t mixerRouteSnapshot() const noexcept override { return liveMixerRoute.load (std::memory_order_relaxed); }
    void requestMeters() noexcept override { meterHold.store (kMeterHoldBlocks, std::memory_order_relaxed); }
    void silence() noexcept override;
    bool takeClipFlag() noexcept override { return clipFlag.exchange (false, std::memory_order_relaxed); }
    // Both masks live in ONE atomic (mute bits 0..9, solo bits 16..25): a load that replaces them (setMixerMasks) is one store, so the audio thread can never run a block on a mix of the old
    // mute and the new solo mask (with two atomics that was one 32-frame block of a wrong mix at every load that changed both).
    static constexpr uint32_t kMixerMuteBits = 0x3ffu, kMixerSoloShift = 16u;
    bool mixerSolo (int strip) const noexcept override
    {
        return strip >= 0 && strip < 10 && (mixerMasks.load (std::memory_order_relaxed) & (1u << (strip + kMixerSoloShift))) != 0;
    }
    bool mixerMute (int strip) const noexcept override
    {
        return strip >= 0 && strip < 10 && (mixerMasks.load (std::memory_order_relaxed) & (1u << strip)) != 0;
    }
    void setMixerMasks (unsigned mute, unsigned solo) noexcept override
    {
        mixerMasks.store ((mute & kMixerMuteBits) | ((solo & kMixerMuteBits) << kMixerSoloShift), std::memory_order_release);
    }
    void setVoiceCountAlpha (float a) noexcept { voiceCountAlphaExplicit.store (true, std::memory_order_relaxed); voiceCountAlpha.store (std::clamp (a, 0.0f, 1.0f), std::memory_order_relaxed); }
    float voiceCountGain() const noexcept { return lastVoiceCountGain.load (std::memory_order_relaxed); }
    std::shared_ptr<const ContentSet> preparedOscContent() override;
    void setContent (const StateContent& content) override;
    void setPreparedContent (const StateContent& content, std::shared_ptr<const ContentSet> decoded) override;
    void setContentStore (const IContentStore* store) override;
    /** Tests only: the ledger that spreads the note starts of the Spectral oscillators over the blocks (core/spectral start_ledger.h). */
    const spectral::StartLedger& startLedgerForTest() const noexcept { return spectralScratch->start; }

private:
    bool storeParamAt (int i, float plain) noexcept;   // true when the stored bit pattern changed
    static constexpr int numChannels = 16;
    static constexpr int kSpareVoices = 4; // the spare voices of the Kill mode

    void handleEvent (const Event& e) noexcept;
    void noteOn (const Event& e) noexcept;
    void noteOff (const Event& e) noexcept;
    // the key clip player (params clip.*): a key plays the notes of one clip transposed to it; the last key held plays, the one before returns when it is released
    bool clipActive() const noexcept;
    double clipGridNextSample() const noexcept;
    void queueClipOff() noexcept;
    void finishClipOff() noexcept;
    void clipKeyOn (const Event& e) noexcept;
    void clipKeyOff (const Event& e) noexcept;
    void clipStart (const Event& e) noexcept;
    void clipStop (int channel) noexcept;
    // imported arpeggiator (content.arp) & extended clip player (content.clip) on the note path
    bool arpActive() const noexcept;
    bool extClipActive() const noexcept;
    void arpKeyOn (const Event& e) noexcept;
    void arpKeyOff (const Event& e) noexcept;
    void arpStopAll() noexcept;
    void arpTriggerStep() noexcept;
    void arpBuildOrder (bool resetRandOnce) noexcept;
    void extClipKeyOn (const Event& e) noexcept;
    void extClipKeyOff (const Event& e) noexcept;
    void extClipStopAll (int filterKey = -1, int filterChannel = -1) noexcept;
    void extClipTriggerForKey (const Event& e) noexcept;
    void extOffsetSchedule (double windowStartSample) noexcept;
    int nextSequencerFrames (int pos, int maxFrames) const noexcept;
    void advanceSequencers (int frames) noexcept;
    void stopChannelSequencers (int channel) noexcept;
    void resetSequencers() noexcept;
    uint32_t nextSeqRng() noexcept;
    void setSustain (int channel, bool down) noexcept;
    struct Pressed { int playedKey = 0, key = 0, channel = 0; float velocity = 0.0f; int32_t noteId = -1; uint32_t order = 0; };
    void startNote (const Pressed& n, bool fromRecall, const Voice* releasing) noexcept;
    void removePressed (int playedKey, int channel) noexcept;
    bool hasVoice (const Pressed& n) const noexcept;
    /** The velocity the global modulation sources read: that of the most recently pressed key that is still held, the one of the last note once all keys are up (the source plug-in). */
    float modVelocity() const noexcept;
    void updateFreeRunRateMod() noexcept;
    int polyphonyLimit() const noexcept;
    Voice* freeVoice() noexcept;
    Voice* pickVictim (bool includeKilling) noexcept;
    void applyAxes (int channel, int axis, float value) noexcept;
    int killExcess() noexcept;
    /** Gives a voice up in Kill mode: the 50 ms fade, or at tier low (economy control) the ghost ramp. killExcess () and allocateVoice () use it. */
    void killOverflowVoice (Voice& v) noexcept;
    /** oscN.lowest_only: the lowest tuned key note of the sounding voices (globals.lowestNote), read by the voices when they tick. */
    void updateLowestNote() noexcept;
    void writeReadout() noexcept;
    void controlTick() noexcept;
    Voice* allocateVoice (bool legato) noexcept;
    void applyPhaseOptions (Voice& v, const uint32_t (*prev)[Voice::kPhaseCount], bool prevHeld) noexcept;
    uint32_t memPhase[4][Voice::kPhaseCount] = {};   // Phase Memory Per Voice: the captured phases of the four oscillators
    bool memValid[4] = {};
    float readParam (uint32_t id) const noexcept;
    void rebuildContent(); // called under contentWriterMutex
    void publishContent (std::shared_ptr<const ContentSet> set);

    std::array<std::atomic<float>, kMaxParams> params;
    std::atomic<int> voiceCap { 8 }, unisonCap { kMaxUnisonVoices };
    std::atomic<int> lowUnisonCap { kDefaultLowTierUnisonCap };
    std::atomic<float> padPressureToCutoff { 0.0f };
    std::atomic<float> lowKillSeconds { kDefaultLowTierKillSeconds };
    std::atomic<bool> lowKeepMorphSpread { kDefaultLowTierMorphSpread };
    std::atomic<uint32_t> savingsOff { 0 };
    std::atomic<int> activeCount { 0 };
    // voice diagnostics (voiceStats): the counters are written by the audio thread, the snapshot at the end of every block
    unsigned cntNoteOns = 0, cntNoteOffs = 0, cntUnmatched = 0, cntStolen = 0;
    std::atomic<int> stIntegers[8] = {};   // active, released, sustaining, heldKeys, lowestHeld, highestHeld, orphans, pedal
    std::atomic<unsigned> stCounters[4] = {};
    void publishStats() noexcept;
    void publishMissing() noexcept;
    unsigned contentAskedFor() const noexcept;
    /** Bit i: voices[i] is active (each voice keeps its bit, Voice::attachPool). forEachActive (f) calls f (i) for the active voices in ascending index, the
        order of the loops over the pool it replaces (with kSavingVoiceControl: those loops). */
    uint64_t activeMask = 0;
    template <class F> void forEachActive (F&& f) noexcept;
    static_assert (kMaxVoices + kSpareVoices <= 64, "the active voices are bits of a 64 bit mask");
    std::atomic<bool> clipFlag { false };
    static_assert (std::atomic<bool>::is_always_lock_free);
    std::atomic<unsigned> missingMask { 0 };
    // transport (set from any thread by the shell between blocks; read by the audio thread)
    std::atomic<double> tpBpm { 120.0 }, tpPos { 0.0 };
    std::atomic<bool> tpPlaying { false };

    // the decoded content (message thread builds, audio thread reads without a lock; a set is freed only when the audio thread no longer uses it)
    std::mutex contentWriterMutex; // serializes setContent and setContentStore through the asset build
    StateContent contentState;
    const IContentStore* contentStore = nullptr;
    std::mutex contentMutex; // serializes access to the prepared asset snapshots
    std::vector<std::shared_ptr<const ContentSet>> contentOwned;
    // The hand over to the audio thread is wait free. The audio thread pins what it reads in one of two hazard slots (`contentHold`) and always keeps the set it read last pinned; it never frees a set.
    // A block makes at most kContentAnnounceTries attempts to pin the newest set (read current, pin it in the other slot, read current again); when every attempt lost against a publication it
    // keeps the set it already pinned (valid by construction). The publisher frees a set only when it is neither the current one nor in either slot.
    static constexpr int kContentAnnounceTries = 3;
    alignas(64) std::atomic<const ContentSet*> contentCurrent { nullptr };
    alignas(64) std::atomic<const ContentSet*> contentHold[2] = { { nullptr }, { nullptr } };
    alignas(64) const ContentSet* contentHeld = nullptr; // audio thread only: the set this engine reads (pinned in contentHold[contentHeldSlot])
    int contentHeldSlot = 0;                 // audio thread only
    std::atomic<void (*) (void*)> announceHook { nullptr };
    std::atomic<void*> announceHookArg { nullptr };
    std::atomic<uint32_t> statLatencyPlans { 0 };
    std::atomic<uint32_t> statContentMaxTries { 0 }, statContentFallbacks { 0 }, statContentAdoptions { 0 };
    const ContentSet* announceContent() noexcept;
    std::atomic<int> switchKeyAtomic[4];
    int switchKeySnap[4] = { -1, -1, -1, -1 };
    uint32_t chokeLatest[4][256] = {}, chokeCounter[4] = {};
    std::atomic<int> qualityTier { 2 };
    std::atomic<bool> tierLowCap { false };  // the quality is a plain tier low (Quality::economy negative, oversampling 1): setLowTierUnisonCap applies; a quality with explicit economy groups carries its own cap in maxUnison
    std::atomic<bool> spectralStartOn { false }; // spectralStartOf (quality): the ledger is configured from it on the audio thread, at a control period start
    std::atomic<bool> spectralStartCacheOn { false }; // Quality::spectralStartCache: copied to the Spectral scratch at a control period start
    std::atomic<int> spectralStartBudget { 0 };  // Quality::spectralStartBudgetUs: 0 = spectral::kStartBudgetUs; read with spectralStartOn
    std::atomic<uint32_t> economyMask { 0 }; // the economy groups in force (Quality::economy, EconomyFlags); read at the start of every block
    std::atomic<float> liveSampleHead[4];         // the read head of the sample oscillators (the voice that is heard), -1 = none
    std::atomic<float> liveVoicePos[4][LiveValues::kReadVoices];   // the read positions of the newest voices (newest first), -1 = none
    std::atomic<int> liveNumGrains[4];
    std::atomic<float> liveGrainPos[4][LiveValues::kReadGrains], liveGrainLife[4][LiveValues::kReadGrains];
    std::atomic<float> liveVoiceStep[LiveValues::kReadVoices];
    std::atomic<float> liveFilterVoiceCutoff[2][LiveValues::kReadVoices];
    uint64_t globalModActivity = 0, idleModActivity = 0;
    std::atomic<uint64_t> liveModActivity { 0 };
    std::atomic<float> liveEnvVoiceStage[LiveValues::kNumEnvs][LiveValues::kReadVoices], liveEnvVoiceFrac[LiveValues::kNumEnvs][LiveValues::kReadVoices];   // the fine stage and fraction of every envelope in the newest voices (newest first)
    std::atomic<float> liveLfoVoicePhase[LiveValues::kNumLfos][LiveValues::kReadVoices];   // the cycle position of every LFO in the newest voices (newest first)
    std::atomic<int> liveNumLfoVoices { 0 };
    std::atomic<float> liveNoisePos;
    std::atomic<int> multiZone[4], multiKey[4];   // the zone and key of the last multisample note (read-out)
    std::atomic<uint32_t> blockCounter { 0 };
    // the live read-out (written at the end of a block, read by the display)
    std::atomic<float> liveNewestVoiceAge {-1.0f};
    std::atomic<float> liveSource[LiveValues::kMaxSources], liveLfo[LiveValues::kNumLfos], liveEnvStage[LiveValues::kNumEnvs], liveEnvPos[LiveValues::kNumEnvs], liveEnvFine[LiveValues::kNumEnvs], liveEnvFineFrac[LiveValues::kNumEnvs], liveTarget[LiveValues::kMaxTargets], liveStripPeak[LiveValues::kMaxStrips];
    std::atomic<int> liveNumTargets { 0 }, pendingTargets[LiveValues::kMaxTargets];
    std::atomic<int> pendingCount { 0 };
    int activeTargets[LiveValues::kMaxTargets] = {}, activeTargetCount = 0;
    std::unique_ptr<spectral::Scratch> spectralScratch;

    std::vector<std::unique_ptr<Voice>> voices;
    VoiceReadout voiceReadout[kMaxVoices + kSpareVoices] = {};
    AudioCutoffState voiceAudioCut[kMaxVoices + kSpareVoices] = {};   // per voice pool slot, outside the Voice (sizeof (Voice) is guarded)
    float heldSrc[kNumSourceIds] = {};   // the source values of the voice the global modulation read last
    bool heldSrcValid = false;
    struct ClipHeld { Event on; };
    ClipHeld clipHeld[64];
    int numClipHeld = 0;
    int clipPlaying[16] = {}, numClipPlaying = 0;
    Event clipPlayOwner {};  // the key and channel that launched the current clip
    Event clipLaunchEvent {};   // a key clip launch waiting for the next grid point of the launch quantise (clip.quantize > 0)
    bool clipLaunchPending = false;
    bool clipStopPending = false;
    double clipLaunchSample = 0.0;
    double clipStopSample = 0.0;

    // imported Arp0 runtime state (audio thread only, zero heap allocations)
    struct SeqHeldKey { int key = 0, channel = 0; float velocity = 0.0f; uint32_t order = 0; };
    struct SeqActiveNote { int key = 0, channel = 0, sourceKey = -1; int32_t noteId = -1; double offSample = 0.0; bool gated = true; bool active = false; bool stepped = false; };
    SeqHeldKey arpHeld[64] = {};
    int numArpHeld = 0;
    uint32_t arpOrderCounter = 0;
    SeqActiveNote arpActiveNotes[64] = {};
    struct ArpChordNote { int key = 0, channel = 0; float velocity = 0.0f; };
    ArpChordNote arpChord[256] = {};
    int arpChordLen = 0, arpPerm[256] = {}, arpLastIdx = -1;
    int arpStepIdx = 0;
    double seqSampleClock = 0.0, arpNextStepSample = 0.0, arpPatBeat = 0.0;
    bool arpRunning = false;
    uint32_t seqRngState = 0x9E3779B9u;

    // imported extended ContentClip runtime state (audio thread only)
    SeqHeldKey extHeld[64] = {};
    int numExtHeld = 0;
    SeqActiveNote extActiveNotes[128] = {};
    int32_t extNextNoteId = 10000;
    double extNextStepSample = 0.0;
    int extStepIdx = 0, extPendDir = 1, extLastIdx = -1;
    bool extStepRunning = false;
    Event extStepOwner {};
    // Offset span mode: the clip loops from the offset of the played key; one window of the loop is scheduled at a time
    bool extOffsetRunning = false;
    Event extOffsetOwner {};
    double extOffsetBeats = 0.0, extOffsetNextWindow = 0.0;
    struct ExtPendingNote { int note = 0, channel = 0, sourceKey = -1; float velocity = 0.0f; double onSample = 0.0, durSamples = 0.0; bool gated = true; bool active = false; };
    ExtPendingNote extPending[512] = {};
    uint64_t sustainPendingMask = 0;
    std::vector<float> base;       // snapshot of all parameters for the block
    // The audio thread rebuilds the parameter snapshot, matrix and tuning table when the parameter or content generation changes.
    alignas(64) std::atomic<uint32_t> paramGen { 1 };
    alignas(64) uint32_t snapGen = 0;
    uint64_t snapContentGen = 0;
    bool snapValid = false;
    uint32_t baseEpoch = 0;        // counts the rebuilds of the snapshot that a voice can see (a changed parameter a voice reads, new content); a voice keeps what it derived from the parameters while it is the same
    uint32_t snapEpoch = 0;        // counts every rebuild of the snapshot (any changed parameter or content): the FX budget is evaluated again when it moved
    uint32_t lastControlSnapEpoch = 0xFFFFFFFFu;
    bool prevGTouched = false;
    /** Per parameter table entry, the bits of the block snapshot classes (kParamSlot ...): which consumers of `base` a changed value can reach. Built in prepare (). */
    std::vector<uint8_t> paramClass;
    std::atomic<uint32_t> statSnapshots { 0 }, statMatrixCompiles { 0 }, statTuningComputes { 0 }, statVoiceEpochs { 0 };
    // the voice count gain (updateVcg in process ()): the last results of its libm calls with the bit patterns of their arguments
    uint32_t vcgKeyNeff = 0, vcgKeyAlpha = 0, vcgKeyDb = 0;
    float vcgT = 1.0f, vcgTargetDb = 0.0f, vcgDbGain = 1.0f;
    bool vcgTargetOk = false, vcgGainOk = false;
    const VoiceContent* snapContentPtr = nullptr;   // the content the matrix was compiled with
    bool blockDirty = true;        // the snapshot of this block differs from the one of the previous block
    bool mixCached = false, latCached = false;
    uint32_t lastFxMask = 0;
    // the FX cost budget (fx/fx_budget.h): evaluated when the snapshot of the parameters, the mask or the budget changed, never per block
    int lastFxBudgetPct = -1;
    uint32_t budgetEpoch = 0xFFFFFFFFu;
    synth::FxBudgetResult fxBudget;
    std::atomic<int> fxBudgetPct { 0 };
    std::atomic<int> budgetStatus[4] = {};     // admitted, requested (centi), over modules, over slots: for fxBudgetStatus ()
    std::vector<float> gdelta, gdeltaR;     // modulation of the global parameters
    std::vector<int> gtouched;
    int gnumTouched = 0;
    std::vector<float> pdelta;              // modulation of the voice parameters by the sources an idle engine has (macros, wheels ...): the readout without a voice
    std::vector<int> ptouched;
    int pnumTouched = 0;
    ModMatrix matrix;
    FxChain fx[3];                 // the racks Main, Bus 1, Bus 2
    FxPool fxPool;                 // the 16 slots of the effect instance pool
    int fxiTypeIndex[kNumFxInstances] = {};
    std::atomic<double> prepareVoicesMs { 0.0 }, prepareFxMs { 0.0 };   // what the last prepare () spent on the voice pool and on the effects (the start-up record of the shell)
    enum HookBits : uint8_t { kHookWt = 1, kHookOscType = 2, kHookMorphType = 4, kHookFxType = 8, kHookFilterModel = 16, kHookFilterStyle = 32 };
    std::array<uint8_t, kMaxParams> paramHook {};
    int wtParamIdx[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // table positions of osc1..4.wavetable and osc1..4.spec.flt_table: the keys that name a built-in table (set once in the constructor)
    int oscTypeParamIdx[4] = { -1, -1, -1, -1 };              // table positions of osc1..4.type
    int morphTypeParamIdx[4] = { -1, -1, -1, -1 };    // table positions of osc1..4.morph.type (set once in the constructor)
    int uniLawParamIdx[4] = { -1, -1, -1, -1 };        // table positions of osc1..4.unison.law: an imported (classic law) wavetable oscillator needs the morph cycle buffer (WtOsc exactBand)
    int filterModelParamIdx[2] = { -1, -1 };
    int filterStyleParamIdx[2] = { -1, -1 };
    int userSpecSlot[4] = { -1, -1, -1, -1 };         // background builder slots for userTable[0..3] spectra
    bool lazyBank = false;                              // prepare () took a share of the background builder (stopped in the destructor)
    const Wavetable* wtHeld[4] = { nullptr, nullptr, nullptr, nullptr };   // audio thread: the table each oscillator plays now (a built-in one: the new one when it is ready, else the one it had; the preset table: the user table of the content)
    int tableSwitchHold = 0;   // audio thread: samples until the crossfade of the last table switch is over in every voice; until then wtHeld and the content set stay (one switch at a time)
    unsigned wavetableMaskOfParams() const noexcept;   // bit (1 << choice) for every built-in table the current values of those keys name
    unsigned spectralOscMask() const noexcept;         // bit (1 << o) for osc 1..4 currently set to kOscTypeSpectral
    unsigned spectralOscMaskOf (const float* plain, size_t count) const noexcept;   // the same for the plain values of a state that is not applied yet
    unsigned morphSpectrumMaskOfParams (const float* plain = nullptr, size_t count = 0) const noexcept;
    void ensureUserSpectraIfNeeded (const std::shared_ptr<const ContentSet>& set) const noexcept;
    IntDelay dlVoices, dlBusOut[2], dlBusIn[2], dlMainOut, dlDirect;  // latency compensation
    std::atomic<int> reportedLatency { 0 };
    void clearLatencyDelays() noexcept;
    // Tier low: a stolen voice stops at once and its last output is ramped to zero on the buses it fed (a few ms), by the engine, so the voice costs nothing after the steal
    struct Ghost
    {
        float v[4][2] = {};
        int age = 0, total = 0;
        bool used = false;
    };
    Ghost ghosts[16];
    void ghostKill (Voice& v) noexcept;
    void addGhosts (int n) noexcept;
    bool realtimeFlag = false;
    // The FX type parameters: setParam may be called by the host on its audio thread, and a new module is built with new / prepare (allocation). In a live (realtime) run setParam only records the wanted type here
    // and a small worker thread builds the module and hands it to the pool (FxPool::typeChanged, the same code as before); the sound is the same, the module is there a few milliseconds later. An offline run (tests,
    // renders: quality.realtime false) builds it at once on the calling thread, as it always did.
    std::atomic<int> fxWant[kNumFxInstances];
    std::atomic<bool> fxWorkDue { false }, fxWorkerStop { false };
    std::thread fxWorker;
    WakeSignal fxWake;             // wakes fxWorker: a type key was set, or stop
    void startFxWorker();
    void stopFxWorker() noexcept;
    struct PendingVoiceBatch;
    std::atomic<PendingVoiceBatch*> voicePendingHead { nullptr };
    std::atomic<PendingVoiceBatch*> voiceRetiredHead { nullptr };
    std::atomic<uint32_t> voiceResWantMask { 0 };
    std::atomic<uint32_t> voiceResBuiltMask { 0 };
    uint32_t voiceResWorkerMask = 0; // the thread that builds (fxWorker, else the thread of setParam), and prepare()
    uint32_t computeVoiceResourceMask() const noexcept;
    void ensureVoiceResourcesSync (uint32_t mask);   // prepare () only: before the audio thread runs
    PendingVoiceBatch* buildVoiceResourceBatch (uint32_t mask);
    void drainVoicePendingBatches() noexcept;
    void adoptVoiceBatch (PendingVoiceBatch& batch) noexcept;
    void clearVoiceResourceBatches() noexcept;
    void serviceVoiceResourceRequests() noexcept;
    float mixL[4][kControlPeriod] = {}, mixR[4][kControlPeriod] = {}; // Main, Bus 1, Bus 2, Direct of the current period
    // the level meters of the mixer (LiveValues::stripPeak, audio thread only until writeReadout publishes them): per strip (A, B, C, D, Noise, Filter 1, Filter 2, Bus 1, Bus 2, Master) the peak of this block and the
    // shown level (the peak with a slow release); stripMixL/R collect actual stereo voice samples for one control period.
    // the source strips (0 .. 6) are measured while meterHold > 0: requestMeters () sets it, every measured block takes one off (a request that arrives meanwhile is not overwritten: compare and exchange)
    static constexpr int kMeterHoldBlocks = 256;
    alignas(64) std::atomic<int> meterHold { 0 };
    alignas(64) bool sourceMeters = false;   // this block measures the source strips (audio thread)
    float stripBlockPeak[LiveValues::kMaxStrips] = {}, stripShown[LiveValues::kMaxStrips] = {};
    float stripMixL[7][kControlPeriod] = {}, stripMixR[7][kControlPeriod] = {};
    // Channel-major [L/R][strip]; all mutable state is audio-thread-owned until atomically published.
    float stereoBlock[2][LiveValues::kMaxStrips] = {}, stereoShown[2][LiveValues::kMaxStrips] = {};
    float stereoHold[2][LiveValues::kMaxStrips] = {};
    int stereoHoldFrames[2][LiveValues::kMaxStrips] = {}, stereoClipFrames[2][LiveValues::kMaxStrips] = {};
    std::atomic<float> liveStereoMeter[6][LiveValues::kMaxStrips] {};
    std::atomic<float> liveMasterPeakL { 0.0f }, liveMasterPeakR { 0.0f };
    std::atomic<uint32_t> liveMixerRoute { 0u };
    uint32_t mixerRouteEpoch = 0; // the base epoch associated with the previous effective closure
    std::atomic<uint32_t> liveFxAsleep { 0u };   // LiveValues::fxAsleep: written by the audio thread when a bit changes (process), read by copyReadout
    uint32_t fxAsleepShown = 0;                  // the audio thread's copy of it
    float masterBlockPeakL = 0.0f, masterBlockPeakR = 0.0f;
    float masterShownL = 0.0f, masterShownR = 0.0f;
    int lastBlockFrames = 0;   // the frames of the block that writeReadout publishes
    // The display readout and the voice statistics (writeReadout, publishStats) are written while somebody asks: copyReadout, voiceStats and setReadoutTargets set readoutDemand (as
    // requestMeters sets meterHold), every block that writes takes one off, and a block with none left does not write. A display that polls (about 30 times a second) keeps it going: the
    // readout is written every block, as it was. After blocks without a write the meters start from nothing (the memory of a peak from before the pause is not shown).
    static constexpr int kReadoutDemandBlocks = 256;
    alignas(64) mutable std::atomic<int> readoutDemand { kReadoutDemandBlocks };
    alignas(64) bool readoutIdle = false;  // the last block did not write the readout
    int cachedReadoutFrames = -1;
    float cachedReadoutRelease = 0.0f;
    // the makeup of the bypassed effects of a bus: the powers of Main, of the bus input and their cross term, smoothed over 100 ms, and the gain
    double busStat[3][3] = {};
    double busMkAlpha32 = 0.0;
    float busMkSmooth32 = 0.0f;
    float busMkNow[3] = { 1.0f, 1.0f, 1.0f }, busMkPrev[3] = { 1.0f, 1.0f, 1.0f };
    bool busMkSeen[3] = {};
    float busGain[3] = { 1.0f, 1.0f, 1.0f }, busGainPrev[3] = { 1.0f, 1.0f, 1.0f }, directGain = 1.0f, directGainPrev = 1.0f;
    std::atomic<float> voiceCountAlpha { kVoiceCountAlphaDefault };
    std::atomic<bool> voiceCountAlphaExplicit { false };
    std::atomic<float> lastVoiceCountGain { 1.0f };
    float voiceCountGainCur = 1.0f;
    float voiceCountGainPrev = 1.0f;
    float voiceCountGainDb = 0.0f;
    int soundingAtPeriodStart = 0;
    int vcgRampStart = 0, vcgRampLen = kControlPeriod;
    int busDest[2] = {}, mainBypass = 0, busBypass[2] = {};
    alignas(64) std::atomic<uint32_t> fxMask { kFxAll };
    alignas(64) std::atomic<bool> fxMakeup { true };
    alignas(64) std::atomic<uint32_t> mixerMasks { 0u };   // mute bits 0..9, solo bits 16..25 (kMixerSoloShift)
    float masterMuteGain = 1.0f;                           // audio thread: the gain of the master mute, ramped over one control chunk
    void makeupOfBus (int b, int n, float& prev, float& now) noexcept;
    MorphCache morphCache;
    std::unique_ptr<MorphScratch> engineMorphScratch;
    shapes::ShapeData engineShapeScratch;
    int preparedMaxUnison = kMaxUnisonVoices;
    TickGlobals globals;
    NoteTuning noteTuning;
    ContentHub contentHub;
    LfoCore monoCore[10];
    float tunedNotes[128] = {};
    Pressed pressed[64];
    int numPressed = 0;
    float effBend[numChannels] = {};
    float macroOverride[kNumMacros] = {};
    bool macroOverridden[kNumMacros] = {};
    int lastXyzMode = 0;
    int blockFramesLeft = 0;   // frames from the start of the chunk being processed to the end of the host block (the rest of the block of a note on)
    bool sustainDown[numChannels] = {};
    float bendSemis[numChannels] = {}, modWheel[numChannels] = {}, aftertouch[numChannels] = {};
    float cc1ModWheel[numChannels] = {};
    float lfoPhase[10] = {}, rlfoValue[4] = {}, rlfoValueY[4] = { -1.0f, -1.0f, -1.0f, -1.0f }, rlfoUnits[4] = {};   // rlfoUnits: system units the global imported attractor clock has run
    float lfoRateMod[10] = {};   // imported mode: the modulation of the rate of each free running LFO by the sources that have a value without a voice, in the rate dial units (updateFreeRunRateMod)
    RandomLfo rlfo[4];
    ClassicSampleHoldState rlfoSh[4]; // the place of each imported sample and hold LFO in the measured streams
    LinearSmoother smoothedGain;
    ClassicMasterGain classicMasterGain;
    bool useClassicMasterGain = false;
    double sampleRate = 0.0;
    bool prepared = false;
    uint32_t noteCounter = 0, voiceCtlCounter = 0;
    classicwt::OpeningState classicOpening;
    uint32_t classicHistory = classicwt::kHistoryStart; // the kinds of all starts since the last reset (classicwt::historyAppend)
    uint8_t classicPrngProfile = 0;
    uint32_t forcedDrawSerial[8] = {};   // setForcedStartDrawsForTest
    uint16_t forcedDrawValue[8] = {};
    int forcedDrawCount = 0;
    bool classicNoiseGenContext = false; // an imported generated noise source is present (it draws from the shared stream at every note start)
    int routedLfoCount() const noexcept; // the LFOs of the modulation matrix that move the source preset's shared start cursor (see the definition)
    classicwt::PrngProfile noiseGenProfileOf (const Voice* starting) const noexcept; // the noise generator draw row of a polyphonic note by the keys held (the voices that are active and not released, besides `starting`)
    // ---- the preset change (beginPreset): setPresetParams counts a stage, beginPreset counts a request and publishes the stage count it covers; the audio thread keeps the parameters and the content of the block before until the swap
    std::atomic<uint32_t> presetStaged { 0 };      // setPresetParams calls
    std::atomic<uint32_t> presetRequest { 0 };     // beginPreset calls
    std::atomic<uint32_t> presetTarget { 0 };      // beginPreset: the stage count that request covers
    std::atomic<uint32_t> presetSwapCount { 0 };   // swaps done (audio thread writes)
    std::atomic<uint32_t> presetDropped { 0 };
    uint32_t presetSeen = 0;                       // audio thread: the request count the last decision saw
    uint32_t presetTargetSeen = 0;                 // audio thread: the stage count of the request the last decision saw
    uint32_t presetApplied = 0;                    // audio thread: the stage count of the last swap (the parameters of the stages up to it are in the snapshot)
    bool presetFading = false;                     // audio thread: the old output is on its way down
    int presetFadeLeft = 0, presetFadeTotal = 1;   // samples
    bool snapMasterGain = false;                   // audio thread: the master gain takes its target at once at the next control period
    float lastOutputPeak = 0.0f;                   // audio thread: the peak of the last block
    ContentHub::Snapshot lastContentSnap;          // audio thread: the content the snapshot of the last normal block read (read again while the swap waits)
    Event presetDeferred[kPresetDeferredEvents];   // audio thread: the events of the swap window
    int presetDeferredCount = 0;
    void applyPresetBoundary() noexcept;
    int controlPos = 0;
    float lastNoteSemis = 60.0f;
    bool haveLastNote = false;
    float routeCos = 1.0f, routeSin = 0.0f;
    float lastVelocity = 0.0f;
    const int fxReverbForceIndex;
    const int fxOversampleIndex;
    const int noSmoothingIndex;
    const int convolveOnIndex;   // "convolve.on" (publishStats: no function-local static on the audio thread)
};
template <class F> inline void SynthEngine::forEachActive (F&& f) noexcept
{
    if (globals.referenceControl)
    {
        for (size_t i = 0; i < voices.size(); ++i)
            if (voices[i]->isActive())
                f (static_cast<int> (i));
        return;
    }
    // a snapshot of the set: what f (i) does to voice i (a tick that ends it) does not change the other voices, so the set is the one the loop over the pool visits
    for (uint64_t m = activeMask; m != 0; m &= m - 1)
        f (__builtin_ctzll (m));
}

} // namespace synth
} // namespace synthyboy

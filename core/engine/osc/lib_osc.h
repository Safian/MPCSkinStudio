// SynthyBoy - engine: the sample, granular, spectral and multisample oscillator types of one oscillator slot of a voice
// (the glue around the libraries core/sample-osc, granular, spectral, multisample).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "synthyboy/granular/granular.h"
#include "synthyboy/multisample/multisample.h"
#include "synthyboy/sampleosc/sample_voice.h"
#include "synthyboy/spectral/spectral.h"

#include "../dsp/util.h"
#include "content_set.h"
#include "warp_adaa.h"
#include "wt_osc.h"

namespace synthyboy
{
namespace synth
{
/** The keys of the sample-type oscillators (suffixes after "oscN."), resolved once. */
#define SB_LIB_KEYS(X) \
    X (sStart, "sample.start") X (sEnd, "sample.end") X (sRoot, "sample.root") X (sKeytrack, "sample.keytrack") X (sLoopMode, "sample.loop_mode") \
    X (sLoopStart, "sample.loop_start") X (sLoopEnd, "sample.loop_end") X (sLoopXfade, "sample.loop_xfade") X (sLoopRelative, "sample.loop_relative") \
    X (sLoopExit, "sample.loop_exit") X (sFadeEdges, "sample.fade_edges") X (sNormalize, "sample.normalize") X (sReverse, "sample.reverse") \
    X (sSliceMode, "sample.slice_mode") X (sSliceThreshold, "sample.slice_threshold") X (sSlicePlay, "sample.slice_play") X (sSliceRoot, "sample.slice_root") \
    X (sSlice, "sample.slice") X (sScan, "sample.scan") X (sScanRange, "sample.scan_range") X (sScanReverse, "sample.scan_reverse") \
    X (sScanLockTempo, "sample.scan_lock_tempo") X (sScanToBpm, "sample.scan_to_bpm") X (sLengthBeats, "sample.length_beats") \
    X (sUniStart, "sample.uni_start") X (sUniSpan, "sample.uni_span") \
    X (gWindowAmount, "gran.window_amount") X (gWindowSkew, "gran.window_skew") X (gWindowShape, "gran.window_shape") X (gDensityMode, "gran.density_mode") \
    X (gDensity, "gran.density") X (gDensitySync, "gran.density_sync") X (gDensityGrains, "gran.density_grains") X (gLengthMode, "gran.length_mode") \
    X (gLength, "gran.length") X (gLengthSync, "gran.length_sync") X (gLengthPercent, "gran.length_percent") X (gJumpStart, "gran.jump_start") \
    X (gMaxGrains, "gran.max_grains") X (gLoopGrains, "gran.loop_grains") X (gManual, "gran.manual") X (gPosition, "gran.position") \
    X (gScanKeytrack, "gran.scan_keytrack") X (gRandOffset, "gran.rand_offset") X (gRandDir, "gran.rand_dir") X (gReverseGrains, "gran.reverse_grains") \
    X (gRandPitch, "gran.rand_pitch") X (gRandLength, "gran.rand_length") X (gRandPan, "gran.rand_pan") X (gRandLevel, "gran.rand_level") \
    X (gRandWindow, "gran.rand_window") X (gRandSkew, "gran.rand_skew") X (gRandWarp, "gran.rand_warp") X (gRandWarp2, "gran.rand_warp2") \
    X (gSpawnPattern, "gran.spawn_pattern") \
    X (pFreqLo, "spec.freq_lo") X (pFreqHi, "spec.freq_hi") X (pLohiSmooth, "spec.lohi_smooth") X (pLohiPost, "spec.lohi_post_warp") X (pCut, "spec.cut") \
    X (pMix, "spec.mix") X (pFreqShift, "spec.freq_shift") X (pManual, "spec.manual") X (pPosition, "spec.position") X (pScanKeytrack, "spec.scan_keytrack") \
    X (pPhaseLock, "spec.phase_lock") X (pTransients, "spec.transients") \
    X (mOverride, "multi.override") X (mDelay, "multi.delay") X (mAttack, "multi.attack") X (mHold, "multi.hold") X (mDecay, "multi.decay") \
    X (mSustain, "multi.sustain") X (mRelease, "multi.release") X (mVelTrack, "multi.vel_track") X (mVelOverride, "multi.vel_override") X (mTimbre, "multi.timbre") \
    X (morphType, "morph.type") X (morphAmount, "morph.amount") X (morphSpread, "morph.spread") X (smooth, "smooth_interp") X (fltUse, "spec.flt_use") X (fltTable, "spec.flt_table") X (fltFrame, "spec.flt_frame") X (gYAxis, "gran.y_axis") X (gXyY, "gran.xy_y") X (pYAxis, "spec.y_axis") X (pXyY, "spec.xy_y") X (remapOn, "remap.on") X (remapRise, "remap.rise") X (remapFall, "remap.fall") X (phase, "phase") X (randomPhase, "random_phase") X (remapSlot, "remap.slot") X (ratioSrc, "ratio_src") X (pitchMode, "pitch_mode")

enum LibKey : int
{
#define X(name, str) lk_##name,
    SB_LIB_KEYS (X)
#undef X
    kLibKeyCount
};

struct LibKeys
{
    int idx[kLibKeyCount];
};

/** Index of the keys of oscillator `osc` (0 .. 3). */
const LibKeys& libKeys (int osc) noexcept;
/** True once libKeys () has built its table (its first call runs snprintf and hashing: SynthEngine::prepare () makes it, so the audio thread never does). For the test. */
bool libKeysBuilt() noexcept;

/** Values of the keys of one oscillator at the end of a control period, read by the voice. */
struct LibParams
{
    float v[kLibKeyCount] = {};
    int type = 0;
    float noteSemis = 60.0f;    // pitch of the voice incl. glide, bend and master tune (semitones)
    float noteRaw = 60.0f;      // the played key
    float transposeTune = 0.0f; // oscN.transpose + oscN.tune / 100
    float zoneTranspose = 0.0f; // unmodulated oscN.transpose (plus master.transpose in the imported mode) for multisample zone lookup
    bool pitchTrack = true, bendTrack = true;
    float velocity = 1.0f;
    float bpm = 120.0f;
    double hostRate = 48000.0;
    int quality = 2;            // 0 low, 1 medium, 2 high
    int key = 60;
    uint32_t serial = 0;
    int switchKey = -1;         // the last key switch of the instrument
    float fixedSemis = 0.0f;
    spectral::Scratch* scratch = nullptr;
    bool referenceKernels = false;     // measurements (kSavingContentKernels): the per sample reference code of the library oscillators
    uint32_t* chokeLatest = nullptr;   // [256] of this oscillator slot: the latest note sequence that started a zone of each group (engine wide for the slot)
    uint32_t* chokeCounter = nullptr;  // notes started on this slot
};

class LibOsc
{
public:
    static constexpr int kMaxU = WtOsc::kMaxVoices;
    static constexpr int kSpecU = 4;
    static constexpr int kSlots = multisample::kMaxLayerSlots;

    LibOsc();
    ~LibOsc();
    LibOsc (LibOsc&&) noexcept;
    LibOsc& operator= (LibOsc&&) noexcept;

    static constexpr uint8_t kAllTypesMask = 0x0Fu;
    static constexpr uint8_t typeBit (int type) noexcept
    {
        return (type >= kOscTypeSample && type <= kOscTypeMultisample) ? static_cast<uint8_t> (1u << (type - kOscTypeSample)) : 0u;
    }

    struct Layer
    {
        multisample::LayerVoice voice;
        int unison = 0;
    };

    /** Prebuilt per-type pool payload so audio-thread callers can adopt a library type with zero heap operations. */
    struct TypePayload
    {
        int type = 0;
        std::vector<sampleosc::SampleVoice> sampleVoices;
        std::vector<granular::GranularVoice> grainVoices;
        std::vector<spectral::SpectralVoice> specVoices;
        std::vector<float> filterGain, ring, extMag;
        std::vector<Layer> layers;
    };

    /** Allocates the voices (prepare time). `typesMask` selects which library types are preallocated now (0 = lazy). */
    void prepare (double sampleRate, int maxUnison = kMaxU, uint8_t typesMask = kAllTypesMask);
    /** Ensures all library types in `typesMask` are prepared at the current sample rate / unison cap (non-RT). */
    void prepareTypes (uint8_t typesMask);
    bool hasType (int type) const noexcept { return (preparedTypes_ & typeBit (type)) != 0; }
    int preparedMaxUnison() const noexcept { return maxUnison_; }
    static TypePayload makeTypePayload (double sampleRate, int maxUnison, int type);
    void adoptTypePayload (TypePayload&& p) noexcept;
    /** A new note on this slot: all state back to start. */
    void resetForNote() noexcept;
    /** Sets the type of the period. A change while the slot sounds starts the new type and fades the old one out over 10 ms. */
    void setType (int newType, bool fresh) noexcept;
    int type() const noexcept { return cur; }
    bool fadingFromWavetable() const noexcept { return from == 0; }
    /** Weights of the wavetable oscillator (which the voice runs alongside during a type crossfade) at the start and end of the chunk. */
    void wavetableWeights (int t0, int n, float& w0, float& w1) const noexcept;
    bool libraryRunning() const noexcept { return cur != 0 || from > 0; }

    /** A released imported zone can still sound through a route that bypasses Env 1. */
    bool hasClassicLayerTail() const noexcept;

    /** Per control period: computes pitch, unison and the parameters of the active type. `t` carries level, pan, unison and warp values of the slot. */
    void update (const OscTick& t, const LibParams& p, const ContentSet* content, int oscIndex) noexcept;
    /** update () for an oscillator that is off: only what the full call does before its early return for a wavetable slot (the content set it is bound to); the copies of the
        tick and of the parameters are not needed because a slot that plays library material gets a full update () before it renders. */
    void updateOff (const ContentSet* content) noexcept
    {
        if (cur == 0 && from <= 0)
        {
            if (boundSet != content)
            {
                if (boundSet != nullptr)
                    stopAll();
                boundSet = content;
            }
            return;
        }
        update (OscTick(), LibParams(), content, oscIdx);
    }
    void noteOff (bool loopExit) noexcept;
    /** The content under the voices changed: stop every player (they point into the old set). */
    void stopAll() noexcept;

    /** Renders samples t0 .. t0 + n - 1 of the period into L / R (overwritten). `cross` = the signals of the other two oscillators (may be null). */
    void render (int t0, int n, float* L, float* R, const float* const* cross, float invP = 1.0f / kControlPeriod) noexcept;
    float pitchTap() const noexcept { return tapSemis; }
    /** The first zone and the key of the last note of the multisample type (-1 before one was played): the read-out of the display. */
    int lastZone() const noexcept { return lastZone_; }
    int lastKey() const noexcept { return lastKey_; }
    /** The read head of the first unison player of a sample oscillator as a fraction (0 .. 1) of the file; -1 when nothing plays (the read-out of the display). Written by the audio thread. */
    float sampleHead() const noexcept { return headFrac_; }
    /** The read-outs of the display, read by the audio thread at the end of a block (the voice state is the audio thread's): where this oscillator reads its file (sample type: the first player; multisample:
        the first layer that plays; granular: the play head of the first cloud; -1 = nothing plays), the grains of the first cloud (fixed size copy) and whether the oscillator is of that type. */
    float readPosition() const noexcept;
    int readGrains (float* pos, float* life, int maxN) const noexcept;

private:
    struct Unison
    {
        float semis = 0.0f, det = 0.0f;
        float gPrevL = 0, gPrevR = 0, gL = 0, gR = 0;
        float ratioSemis = std::numeric_limits<float>::quiet_NaN(), ratio = 1.0f;   // semitonesToRatio (semis), made again only when `semis` changes
    };
    /** The libm results of update () by the inputs they were made for (a NaN input never matches): the pan law of the two channels, the detune curve and the spread pan of the lanes. Bit identical. */
    struct UpdateCache
    {
        bool pan = false, shape = false, spread = false, scanKey = false, xyPow = false;
        float panIn = 0.0f, panRightIn = 0.0f, panL = 1.0f, panR = 1.0f;
        int shapeU = 0;
        float shapeCurve = 0.0f, shape_[kMaxU] = {};
        int spreadU = 0;
        float spreadIn = 0.0f, spreadL[kMaxU] = {}, spreadR[kMaxU] = {};
        float scanKeySemis = 0.0f, scanKeyRatio = 1.0f;
        int xyPowKey = -1;
        float xyPowY = 0.0f, xyPowVal = 0.0f;
    };
    float ratioOf (Unison& un) const noexcept;
    void beginType (int type) noexcept;
    /** The Spectral voices of the note that have not started yet (specPending_): each asks the start ledger of the engine in unison order and starts when it is granted (a voice that does not fit the
        start budget of the block waits, silent, and asks again in the next control period). Called by beginType and by update () while a voice is pending. */
    void startPendingSpectral() noexcept;
    void computeExternalSpectrum (int e) noexcept;
    void ensureExternalSpectra() noexcept
    {
        for (int e = 0; e < 3; ++e)
            if (extStale[e])
                computeExternalSpectrum (e);
    }
    void renderType (int type, int t0, int n, float* L, float* R, const float* const* cross, float invP = 1.0f / kControlPeriod) noexcept;
    float modulator (int warpType, int slot, const float* const* cross, int k, float& m) const noexcept;

    double sr = 48000.0;
    float spectralGain_ = 1.0f;   // kSpectralGain scaled to the host rate (prepare ())
    int maxUnison_ = kMaxU;
    uint8_t preparedTypes_ = 0;
    bool anyPlaying = false;        // update () has run since resetForNote: the first update of a note starts the lane gains at their targets (no ramp from the cleared lanes)
    bool playersUsed = false;       // a library type has run since the players were last reset (resetForNote skips the reset of idle players)
    bool specReleasePending_ = false;      // the note was released while voices were pending: they are released when they start
    uint8_t specPending_ = 0;              // bit u: the Spectral voice u of the note has not started (it waits for the start ledger)
    int cur = 0, from = -1;
    int fadePos = 0, fadeTotal = 480;
    const ContentSet* boundSet = nullptr;
    int oscIdx = 0;
    OscTick tick;
    warpadaa::State postAa[kMaxU][2][2] = {};
    LibParams lp;
    int U = 1;
    Unison uni[kMaxU];
    UpdateCache cache_;
    float tapSemis = 60.0f;
    Rng rng;
    float randomPerNote = 0.0f;
    bool noteStarted[5] = {};

    // Sample
    std::vector<sampleosc::SampleVoice> sampleVoices;
    sampleosc::SampleOscParams sparams;
    bool sliced = false;
    bool sliceSilent = false; // imported mode: the key lies outside the slice list, the note plays nothing
    bool loopExited_ = false;
    double rateSpeed = 1.0;
    // Granular
    std::vector<granular::GranularVoice> grainVoices;
    granular::GrainParams gparams;
    // Spectral
    std::vector<spectral::SpectralVoice> specVoices;
    spectral::SpectralParams specParams;
    float specStartFrac_[kSpecU] = {};     // the start positions drawn at the note start (in unison order, so they do not depend on how long a voice waits)
    std::vector<float> filterGain;
    float lastCut = 1.0e9f, lastMix = 1.0e9f, lastFltPos = -1.0f;
    int lastFltTable = -1;
    const Wavetable* heldFlt_ = nullptr;   // the built-in table the spectral filter of this oscillator played last (kept while a newly chosen one is being built)
    int lastFilterOsc = -1;
    // Multisample
    std::vector<Layer> layers;      // kSlots * maxUnison_
    int layerCount[kSlots] = {};
    int heldZones[kSlots] = {};
    int numHeld = 0;
    int lastZone_ = -1, lastKey_ = -1, zoneKey_ = 60; // zoneKey_: the key the zones were chosen by (the key plus the oscillator transposition in the imported mode)
    double sampleFrames_ = 0.0;      // the length of the file under the sample players (set when the parameters are applied)
    float headFrac_ = -1.0f;
    int noteVelocity127 = 100;
    float noteVelocity01 = -1.0f;   // imported mode: the velocity (after the velocity curve) the gain law reads, negative: the integer velocity

    // Mask / Vocode warps: the last 2048 samples of the other oscillators and the noise, and their magnitude spectra. A spectrum is the one of the ring at its refresh point
    // (update (): every kStartStep samples at most), but it is computed only when a frame of a voice reads it (docs/dsp-knowledge/spectral-start.md "External
    // spectra"): until then it is `extStale`, and the samples the ring loses after the refresh point are kept behind the three rings (kExtKeep per source), extSamples[e] of them.
    static constexpr int kExtKeep = spectral::kStartStep + kControlPeriod;
    std::vector<float> ring, extMag;
    int ringPos = 0;
    int extSamples[3] = { 0, 0, 0 };
    bool extValid[3] = { false, false, false };
    bool extStale[3] = { false, false, false };
};
} // namespace synth
} // namespace synthyboy

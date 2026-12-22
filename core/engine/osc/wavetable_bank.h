// SynthyBoy - engine: the built-in band-limited wavetables (original definitions, additive spectra + inverse FFT).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "synthyboy/params.h"

namespace synthyboy
{
namespace synth
{
/** One wavetable: `numFrames` virtual cycles stored as `numKeys` adaptive keyframes (recursive bisection on the harmonic coefficients so every dropped frame is
    reproduced by linear interpolation of its two neighbouring keys with RMS error <= kKeyframeErrorDb), each stored as kNumLevels band-limited int16 copies (mip levels).
    Level m keeps the harmonics 1 .. maxHarmonics (m): octave steps from 1024 down to 256 harmonics, half octave steps below (that is where the pitches of music are: from
    about 94 Hz up). Memory: a level is stored with only as many samples as its band needs (eight times its highest harmonic, at most 2048, at least 256: the interpolation
    images of the 4 point read stay as low as they were with 2048 samples at every level - at 4 times the oversampling they alias into the audible band, measured at -43 dB
    against -58 dB) - the 18 levels cost 13,896 int16 samples with guard samples = 27,792 B per kept key (peak over all kept keys and levels mapped to 32767, scaled by
    `scale ()` on read), plus small per-key/per-frame lookup tables (`segOf`, `keyFrames`, `segInvSpan`): 8,591,192 B (8.59 MB / 8.19 MiB) for the eight 64-frame tables (309 of 512 keys kept) and 8,785,778 B (8.79 MB / 8.38 MiB) for all 15 built-in tables (316 keys total, down from 33,099,744 B / 33.10 MB, measured by `wavetable_bank_memory`).
    A cycle is stored with one guard sample in front and two behind (the 4 point interpolation never wraps: indices -1 .. size (level) + 2 are valid).
    The per-key spectrum (cosine / sine coefficients, harmonics 1 .. 1023) is retained for float source files; other tables compute it on demand off the audio thread by `buildSpectrum ()`
    when a spectral morph runs (Mac 256-frame `buildSpectrum ()`: ~1.6 ms). Until `spectrumReady ()` is true, the audio thread renders the plain wavetable without spectral morphing.
    Immutable after construction (except for the one-time publication of `spec` via `specState`); shared by all voices and engines (built-in tables via the bank, user/pack tables via
    `WavetableRegistry` in `wavetable_registry.h` with optional atomic `.sbwt` disk cache). On a mid-note table change, `WtOsc` crossfades old -> new over `kControlPeriod` (32 samples). */
class Wavetable
{
public:
    static constexpr int kCycle = 2048;
    static constexpr int kNumLevels = 18; // 1024, 512, 256 harmonics, then half octave steps (181, 128, 91 ... 1)
    static constexpr int kHarmonics = kCycle / 2; // spectrum arrays are indexed 0 .. kHarmonics - 1 (0 is DC)
    // + offline measurement: 70 candidate tables need 123 kept frames on average at -50 dB, 94 at -40 dB, max 256.
    static constexpr double kKeyframeErrorDb = -50.0;
    /** The memory of the whole built-in bank (all 16 tables including the 6-frame Sub table, adaptive keyframes + int16 mip data without spectra: 322 kept keys) in bytes; builtinBankBytes () must give exactly this. */
    static constexpr size_t kBankDocumentedBytes = 8952586u;

    struct KeyPair { int a; float w; };

    Wavetable() = default;
    Wavetable (const Wavetable& o)
        : frames (o.frames), keys (o.keys), frameStride (o.frameStride), dataScale (o.dataScale),
          data (o.data), keyFrames (o.keyFrames), segOf (o.segOf), segInvSpan (o.segInvSpan)
    {
        classicTop = o.classicTop;
        std::copy (std::begin (o.levelOffset), std::end (o.levelOffset), std::begin (levelOffset));
        if (o.spectrumReady())
        {
            spec = o.spec;
            specState.store (o.specState.load (std::memory_order_relaxed), std::memory_order_relaxed);
        }
    }
    Wavetable& operator= (const Wavetable& o)
    {
        if (this == &o)
            return *this;
        frames = o.frames;
        keys = o.keys;
        frameStride = o.frameStride;
        dataScale = o.dataScale;
        classicTop = o.classicTop;
        std::copy (std::begin (o.levelOffset), std::end (o.levelOffset), std::begin (levelOffset));
        data = o.data;
        keyFrames = o.keyFrames;
        segOf = o.segOf;
        segInvSpan = o.segInvSpan;
        if (o.spectrumReady())
        {
            spec = o.spec;
            specState.store (o.specState.load (std::memory_order_relaxed), std::memory_order_release);
        }
        else
        {
            spec.clear();
            specState.store (0, std::memory_order_relaxed);
        }
        return *this;
    }
    Wavetable (Wavetable&& o) noexcept
        : frames (o.frames), keys (o.keys), frameStride (o.frameStride), dataScale (o.dataScale),
          data (std::move (o.data)), keyFrames (std::move (o.keyFrames)), segOf (std::move (o.segOf)), segInvSpan (std::move (o.segInvSpan))
    {
        classicTop = o.classicTop;
        std::copy (std::begin (o.levelOffset), std::end (o.levelOffset), std::begin (levelOffset));
        if (o.spectrumReady())
        {
            spec = std::move (o.spec);
            specState.store (o.specState.load (std::memory_order_relaxed), std::memory_order_release);
        }
        o.specState.store (0, std::memory_order_relaxed);
    }
    Wavetable& operator= (Wavetable&& o) noexcept
    {
        if (this == &o)
            return *this;
        frames = o.frames;
        keys = o.keys;
        frameStride = o.frameStride;
        dataScale = o.dataScale;
        classicTop = o.classicTop;
        std::copy (std::begin (o.levelOffset), std::end (o.levelOffset), std::begin (levelOffset));
        data = std::move (o.data);
        keyFrames = std::move (o.keyFrames);
        segOf = std::move (o.segOf);
        segInvSpan = std::move (o.segInvSpan);
        if (o.spectrumReady())
        {
            spec = std::move (o.spec);
            specState.store (o.specState.load (std::memory_order_relaxed), std::memory_order_release);
        }
        else
        {
            spec.clear();
            specState.store (0, std::memory_order_relaxed);
        }
        o.specState.store (0, std::memory_order_relaxed);
        return *this;
    }

    /** Samples per cycle of a level (power of two). */
    static int size (int level) noexcept;

    /** Virtual frame count of the source table (e.g. 256). */
    int numFrames() const noexcept { return frames; }
    /** Number of kept keyframes actually stored (1 .. numFrames). */
    int numKeys() const noexcept { return keys; }
    /** Virtual frame index of stored key `k` (key 0 = 0, last key = numFrames () - 1, strictly increasing). */
    int keyFrame (int k) const noexcept { return (k >= 0 && k < keys) ? keyFrames[static_cast<size_t> (k)] : 0; }
    /** O(1) locator: maps a virtual frame position in [0, numFrames - 1] to stored key pair (a, a + 1) and linear blend weight w in [0, 1].
        For a single frame table returns {0, 0.0f}. At virtualPos = numFrames - 1 returns a = numKeys - 2, w = 1.0f. Audio-thread safe, noexcept, no allocation. */
    KeyPair locate (float virtualPos) const noexcept
    {
        if (keys < 2 || frames < 2 || ! (virtualPos > 0.0f))
            return { 0, 0.0f };
        const float maxPos = static_cast<float> (frames - 1);
        if (virtualPos >= maxPos)
            return { keys - 2, 1.0f };
        const int v = static_cast<int> (virtualPos);
        const int a = static_cast<int> (segOf[static_cast<size_t> (v)]);
        const float w = (virtualPos - static_cast<float> (keyFrames[static_cast<size_t> (a)])) * segInvSpan[static_cast<size_t> (a)];
        return { a, std::clamp (w, 0.0f, 1.0f) };
    }

    /** The highest harmonic kept by level m. */
    static int maxHarmonics (int level) noexcept;
    /** The coarsest level that keeps every harmonic below `nyquistOverFundamental` (>= 1). */
    static int levelFor (float nyquistOverFundamental) noexcept;
    /** A plain imported table can use the adjacent finer level when its significant partials in every key fit below Nyquist. */
    int classicLevel (int nominal, float ratio) const noexcept
    {
        return nominal > 0 && ratio >= classicTop[nominal - 1] ? nominal - 1 : nominal;
    }
    float classicLevelBlend (int level, float ratio) const noexcept;
    /** The blend of two adjacent levels (tier high, WtOsc): the weight 0 .. 1 of `level` = levelFor (nyquistOverFundamental), the rest belongs to the next coarser level
        `level + 1`. A level becomes legal at the ratio of its harmonic count H (level); from there its weight rises linearly with the ratio and reaches 1 after
        kLevelBlendZone of the way to the next finer level's H (2 H (0) above level 0), so a pitch sweep fades the new harmonics in instead of switching them on. Both levels
        are legal (every harmonic below the limit), so the blend aliases no more than `level` alone. No library call. */
    static float levelBlend (int level, float nyquistOverFundamental) noexcept;
    /** The part of the ratio interval of a level over which levelBlend () fades it in. Half: the upper half of every interval reads one level (the bits and the cost of the hard
        pick), the top harmonics are at full level from there (docs/dsp-knowledge/antialiasing.md "Mip level blend"). */
    static constexpr float kLevelBlendZone = 0.5f;
    /** cycle (key, level + 1) - cycle (key, level): the same for every key and every table (the level sizes are fixed). */
    static std::ptrdiff_t levelStep (int level) noexcept { return static_cast<std::ptrdiff_t> (size (level)) + 4; }

    /** Pointer to sample 0 of the int16 cycle (index -1 .. size (level) + 2 are valid), indexed by STORED KEY `key`. */
    const int16_t* cycle (int key, int level) const noexcept
    {
        return data.data() + static_cast<size_t> (key) * frameStride + levelOffset[level] + 1;
    }
    /** Float multiplier converting stored int16 samples back to signal amplitude (table peak across all keys and levels maps to 32767). */
    float scale() const noexcept { return dataScale; }

    /** True once the per-key spectral morph coefficients have been built and published. Audio-thread safe (atomic acquire). */
    bool spectrumReady() const noexcept { return specState.load (std::memory_order_acquire) >= 2; }
    /** The spectrum was taken from the decoded float source before the int16 mip bake. */
    bool hasSourceSpectrum() const noexcept { return specState.load (std::memory_order_acquire) == kSourceSpectrum; }
    /** Builds the per-key spectrum on demand from the stored level-0 cycles (allocates, FFTs: NOT for the audio thread). Idempotent and thread-safe. */
    void buildSpectrum() const;

    /** Cosine coefficients (index h) of stored key `key`; the sine coefficients follow at + kHarmonics. In a source spectrum the unused sine[0] holds the real Nyquist coefficient (DFT bin N/2 divided by N). Returns nullptr until published. */
    const float* spectrum (int key) const noexcept
    {
        if (! spectrumReady() || key < 0 || key >= keys)
            return nullptr;
        return spec.data() + static_cast<size_t> (key) * 2 * kHarmonics;
    }

    /** The memory of the table without the spectra (those are built on demand and published once, so they depend on what was asked of the table). */
    size_t tableBytes() const noexcept
    {
        return data.size() * sizeof (int16_t)
                     + segOf.size() * sizeof (uint16_t)
                     + keyFrames.size() * sizeof (int)
                     + segInvSpan.size() * sizeof (float);
    }
    size_t memoryBytes() const noexcept
    {
        size_t bytes = tableBytes();
        if (spectrumReady())
            bytes += spec.size() * sizeof (float);
        return bytes;
    }

    /** Builds a table from per frame harmonic spectra: sine[h] and cosine[h] coefficients (h = 1 .. 1024) of  sum a_h cos (h t) + b_h sin (h t),
        every frame normalised to a peak of 1 when `normalizePeak` (the built-in tables; user tables keep their level: the bake of Render OSC Warp relies on it). */
    void build (const std::vector<std::vector<float>>& cosCoeff, const std::vector<std::vector<float>>& sinCoeff, bool normalizePeak = true);
    /** The same, checking `cancel` between frames: false (and the table unusable: the caller drops it) when it became true. */
    bool buildCancellable (const std::vector<std::vector<float>>& cosCoeff, const std::vector<std::vector<float>>& sinCoeff, bool normalizePeak, const std::atomic<bool>* cancel, bool sourceNyquist = false);

private:
    friend struct WavetableStorageTest; // core/tests/test_wavetable_storage.cpp
    static constexpr int kSourceSpectrum = 3;
    friend std::unique_ptr<Wavetable> makeWavetableFromSamples (const float*, int, bool);
    friend class WavetableRegistry;     // core/engine/osc/wavetable_registry.h
    int frames = 0;
    int keys = 0;
    size_t frameStride = 0;
    size_t levelOffset[kNumLevels] = {};
    void measureClassicLevels();
    std::array<uint16_t, kNumLevels> classicTop {};
    float dataScale = 0.0f;
    std::vector<int16_t> data;
    std::vector<int> keyFrames;
    std::vector<uint16_t> segOf;
    std::vector<float> segInvSpan;
    mutable std::vector<float> spec;
    mutable std::atomic<int> specState { 0 }; // 0 = absent, 1 = building, 2 = reconstructed from mips, 3 = source
};

/** Shared immutable bank of the built-in tables (index = oscN.wavetable choice; 13 "Preset table" has no entry here: nullptr; 15 is the 6-frame Sub comparison table; index kNumWavetableChoices = 16 is the
    rounded rectangle of the sub oscillator). Every table is built once, on first need, by whoever needs it first and is not the audio thread.
    builtinWavetable (): the table, built on the calling thread when it is not there yet (allocates, FFTs: NOT for the audio thread; tests, tools, the overlay's drawing). */
constexpr int kRoundedRectTable = kNumWavetableChoices;
const Wavetable* builtinWavetable (int choice) noexcept;
/** The audio thread's read: the table when it is built, nullptr when it is not (yet): no build, no allocation, no lock, one acquire load. The caller NEVER substitutes another table for it: the engine
    keeps the table an oscillator had until the new one is ready (SynthEngine, TickGlobals::wtResolved). */
const Wavetable* builtinWavetableIfReady (int choice) noexcept;
/** true when `choice` needs no wait: it is built, or it has no built-in table at all ("Preset table"), or its build failed (out of memory: the oscillator keeps the table it had
    until a later ensureBuiltinWavetables () builds it). Any thread. */
bool builtinWavetableSettled (int choice) noexcept;
/** Any thread, lock free (an atomic store): oscillator slot `slot` (0 .. 7: osc 1 .. 4 wavetable, osc 1 .. 4 spectral filter table) now wants table `choice`. The background builder takes the latest
    request of every slot; a table that was passed over (a knob swept past it) is not built. A table is built at most once per process and then kept, so the cost exists only for the first use of each table. */
void requestBuiltinWavetable (int slot, int choice) noexcept;
/** Builds, on the calling thread, the tables whose bit (1 << choice) is set in `mask` (waits for a table the background builder is making); a table whose earlier build failed is built again. Not for the audio thread. */
void ensureBuiltinWavetables (unsigned mask) noexcept;
/** Any thread, lock free: requests on the background builder thread that built-in table `choice` build its spectral-morph spectrum (and the table itself if not built). */
void requestBuiltinWavetableSpectrum (int choice) noexcept;
/** Builds, on the calling thread, the spectral-morph spectra for built-in tables whose bit (1 << choice) is set in `mask` (builds the table first if needed). Not for the audio thread. */
void ensureBuiltinWavetableSpectra (unsigned mask) noexcept;
/** Registers/updates/releases a user wavetable slot for background spectrum building (off the audio thread). */
int registerUserWavetableSlot() noexcept;
void setUserWavetableSlot (int slotId, std::shared_ptr<const Wavetable> wt) noexcept;
void releaseUserWavetableSlot (int slotId) noexcept;
/** Any thread, lock free: requests on the background builder thread that the user wavetable in `slotId` build its spectral-morph spectrum. */
void requestUserWavetableSpectrum (int slotId) noexcept;
/** The tables of one cycle (sine, saw, square, triangle, pulse, saw down, rounded rectangle): a few milliseconds all together; the eight 64 frame tables are the cost. */
void ensureBuiltinSingleCycleTables() noexcept;
/** All tables, on the calling thread and a few helper threads (the former behaviour of the first call of builtinWavetable (); offline rendering). */
void ensureAllBuiltinWavetables() noexcept;
/** An engine that runs lazily (Quality::lazyTables) takes a share of the background builder, a low priority thread that builds the requested tables (the first user starts it). Not for the audio thread. */
void startBuiltinBankBackground() noexcept;
/** Gives the share back; when it was the last, the thread is stopped and joined: it checks the stop flag between frames of a table (a frame is a few ms on the Key 61), so the bound is one frame plus
    the thread's wake up (about 10 ms). A table in the making is dropped (never published, so nothing half built is ever read). The thread holds no pointer to an engine. */
void stopBuiltinBankBackground() noexcept;
/** TESTS ONLY. Pauses / resumes the background builder (a table it would build waits); the host-thread builds (ensure...) are not affected. */
void setBuiltinBuilderPausedForTests (bool paused) noexcept;
/** TESTS ONLY. The next `count` table builds fail as an allocation failure would. */
void failBuiltinBuildsForTests (int count) noexcept;
/** TESTS ONLY. Forgets every built table (frees them). Only valid while no engine exists and no builder thread runs. */
void resetBuiltinBankForTests() noexcept;
/** Milliseconds spent building tables so far, summed over all threads (the status file: open_ms_detail_wavetables). */
double builtinBankBuildMs() noexcept;

/** A table from decoded audio: `samples` holds numFrames * 2048 samples (frames one after the other). Not real time (allocates, FFTs). Null for no frames. */
std::unique_ptr<Wavetable> makeWavetableFromSamples (const float* samples, int numFrames, bool retainSourceSpectrum = false);
/** Total memory of the built-in bank (all tables), in bytes. */
size_t builtinBankBytes() noexcept;
} // namespace synth
} // namespace synthyboy

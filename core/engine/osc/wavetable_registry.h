// SynthyBoy - engine: process-wide shared wavetable registry and on-disk cache.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "wavetable_bank.h"

namespace synthyboy
{
namespace synth
{
/** Process-wide registry of decoded user/pack `Wavetable` objects, with an optional persistent on-disk cache.
    - Key: SHA-256 over the storage format version (`kFormatVersion`) and either the decoded float sample buffer, frame count and source-spectrum flag (`keyForSamples`)
      or a store-verified content reference SHA-256 (`keyForContentRef`).
    - RAM sharing: stores `std::weak_ptr<const Wavetable>`; multiple oscillators or plugin instances loading an identical table share one immutable
      object, and the last `std::shared_ptr` holder frees it. Concurrent requests for the same key build once while waiters wait.
    - Float WAVs retain per-key source spectra shared by all holders. Other tables build their spectra on demand via `Wavetable::buildSpectrum ()`.
    - Disk cache (optional, off the audio thread only): little-endian binary files `<cacheDir>/<keyHex>.sbwt` written atomically (temp + rename) with
      header metadata and payload SHA-256 verification; corrupted, truncated, or mismatched-version files are refused and rebuilt. LRU eviction by
      total bytes when `cacheMaxBytes > 0` (default `0` = no cap). */
class WavetableRegistry
{
public:
    static constexpr uint32_t kFormatVersion = 3u;

    WavetableRegistry();
    ~WavetableRegistry();
    WavetableRegistry (const WavetableRegistry&) = delete;
    WavetableRegistry& operator= (const WavetableRegistry&) = delete;

    static WavetableRegistry& instance() noexcept;

    /** Computes the 64-char hex registry key from decoded wavetable samples (`numFrames * Wavetable::kCycle` floats) + `kFormatVersion`. */
    static std::string keyForSamples (const float* samples, int numFrames, bool retainSourceSpectrum = false);
    /** Computes the 64-char hex registry key from a verified content reference SHA-256 hex string + `kFormatVersion`. Empty if `sha256Hex` is not 64 hex chars. */
    static std::string keyForContentRef (const std::string& sha256Hex);

    /** Sets the directory for on-disk cached tables (empty disables disk caching). Non-real-time. */
    void setCacheDirectory (const std::string& dir);
    std::string cacheDirectory() const;

    /** Sets the LRU size cap in bytes for the on-disk cache (`0` = no cap, the default). Non-real-time. */
    void setCacheMaxBytes (uint64_t maxBytes) noexcept;
    uint64_t cacheMaxBytes() const noexcept;

    /** Optional asynchronous disk-cache writes (default: false for synchronous test determinism).
        When enabled, newly built tables are persisted and LRU-evicted on a low-priority worker thread
        so preset loads are not stalled by flash/eMMC I/O. */
    void setAsyncCacheWrites (bool enabled) noexcept;
    bool asyncCacheWrites() const noexcept;
    /** Waits until all queued asynchronous disk-cache writes finish. */
    void flushCacheWrites() noexcept;

    /** Returns an existing live table for `keyHex`, loads it from the disk cache if valid, or invokes `buildFn` once (serializing concurrent callers on
        the same key). Never call from the audio thread. `createdNew` (when non-null) is true only for the caller that actually constructed/loaded the
        table into RAM; `loadedFromCache` (when non-null) is true when satisfied from the on-disk cache. */
    std::shared_ptr<const Wavetable> getOrBuildWith (const std::string& keyHex,
                                                     const std::function<std::unique_ptr<Wavetable>()>& buildFn,
                                                     bool* createdNew = nullptr,
                                                     bool* loadedFromCache = nullptr);

    /** Convenience wrapper for decoded float samples (`numFrames * Wavetable::kCycle`). Non-real-time. */
    std::shared_ptr<const Wavetable> getOrBuildFromSamples (const float* samples, int numFrames,
                                                            bool* createdNew = nullptr,
                                                            bool* loadedFromCache = nullptr,
                                                            bool retainSourceSpectrum = false);

    /** Returns the live shared table if currently resident in RAM, else nullptr (does not read disk or build). */
    std::shared_ptr<const Wavetable> find (const std::string& keyHex) const;

    /** Diagnostics / tests: number of live tables currently held in RAM, and their summed `memoryBytes ()`. */
    size_t liveCount() const;
    size_t totalMemoryBytes() const;
    uint64_t buildCount() const noexcept;
    uint64_t cacheHitCount() const noexcept;
    uint64_t cacheWriteCount() const noexcept;
    uint64_t cacheBytesOnDisk() const;

    /** Tests only: clears in-memory entries and resets counters (does not delete files on disk). */
    void clearForTests();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
} // namespace synth
} // namespace synthyboy

// SynthyBoy - core: the A/B switches of the engine savings that are measured on the devices.
// Measurement hook only (bench/tier_bench.cpp --no-sw): production never sets it. A bit set runs the form before the saving; the oscillator, the spectral voice and the
// modulation memo read it when they are made, so it is set before the engines are made.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace synthyboy::measure
{
enum Off : uint32_t
{
    kDecimatorRuns = 2,    // WtOsc::setDecimatorRuns (false): the exact 4x decimator as sums per output
    kSharedDecimator = 8,  // WtOsc::setSharedDecimator (false): a decimator per voice
    kModMemo = 16,         // ModValueMemo: every read of a modulated log law parameter calls modulatedValue ()
    kLevelBlend = 32,      // OscTick::blendLevels never set: the band limit levels of the table read switch instead of cross-fading
    kExtSpectra = 64,      // LibOsc: the spectrum of a Mask / Vocode source is computed at its refresh point, not when a frame reads it
    kExactBand = 128,      // OscTick::exactBand never set: an imported plain table reads the mip level instead of a cycle built to the exact harmonic count
    kAll = 250
};

inline std::atomic<uint32_t> gOff { 0 };

/** The bits that are switched OFF (0 = every saving active). */
inline uint32_t off() noexcept
{
    return gOff.load (std::memory_order_relaxed);
}

inline void setOff (uint32_t mask) noexcept
{
    gOff.store (mask, std::memory_order_relaxed);
}
} // namespace synthyboy::measure

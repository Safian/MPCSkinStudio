// SynthyBoy - engine: the small pure rules of the oscillator options that change which note an oscillator plays: the transpose snap (a scale mask of the semitones of an octave, as modern wavetable synth's
// transpose quantize: bits 0 .. 11 the allowed notes, bit 12 snaps the whole note instead of the transpose alone) and the key fold of the key range (classic wavetable synth manual p.271).
// No allocation, no state: usable on the audio thread.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>

namespace synthyboy
{
namespace synth
{
namespace detail
{
/** Nearest allowed semitone to `idx` (0 .. 12) for non-zero 12-bit scale `mask12`; a tie goes down. */
inline float snapSingle (uint32_t mask12, int idx) noexcept
{
    // 36-bit periodic mask: bit (k + 12) represents note k in [-12 .. 23], avoiding modulo in the outward search.
    const uint64_t m = static_cast<uint64_t> (mask12);
    const uint64_t ext = m | (m << 12) | (m << 24);
    const int base = idx + 12;
    for (int d = 0; d < 12; ++d)
    {
        if (((ext >> (base - d)) & 1ull) != 0ull)
            return static_cast<float> (idx - d);
        if (((ext >> (base + d)) & 1ull) != 0ull)
            return static_cast<float> (idx + d);
    }
    return 0.0f;
}
} // namespace detail

/** The transpose in semitones an oscillator plays after the snap. `mask` 0 (or no note bit) leaves it as it is. Local (bit 12 clear): the transpose alone is snapped to the scale, the note is then added;
    global (bit 12 set): the sum of the note `midi` and the transpose is snapped, so the played note always lies in the scale. */
inline float snapTranspose (int mask, float midi, float transpose) noexcept
{
    const uint32_t m = static_cast<uint32_t> (mask) & 4095u;
    if (m == 0u)
        return transpose;
    const bool global = (mask >> 12) != 0;
    const float x = global ? midi + transpose : transpose;
    const float inOct = x - 12.0f * std::floor (x / 12.0f);
    const int idx = static_cast<int> (std::lround (inOct));
    const int clamped = idx < 0 ? 0 : (idx > 12 ? 12 : idx);
    const float snapped = (x - inOct) + detail::snapSingle (m, clamped);
    return global ? snapped - midi : snapped;
}

/** The key an oscillator plays for `key` when its key range [lo, hi] folds: a key outside is moved by whole octaves into the range. A range narrower than an octave cannot take every key: the key then stays where it
    is (and is out of range). */
inline int foldKey (int key, int lo, int hi) noexcept
{
    if (key >= lo && key <= hi)
        return key;
    if (hi - lo + 1 < 12)
        return key;
    while (key < lo)
        key += 12;
    while (key > hi)
        key -= 12;
    return key;
}
} // namespace synth
} // namespace synthyboy

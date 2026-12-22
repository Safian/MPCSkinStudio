// SynthyBoy - the header bytes of a RIFF / WAVE file: the one writer every WAV encoder of the project uses.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace synthyboy
{
namespace wavheader
{
/** "RIFF" size "WAVE" "fmt " and the 16 byte format: what every writer starts with. */
inline constexpr size_t kRiffFmtBytes = 36;
/** "data" and its size. */
inline constexpr size_t kChunkHeadBytes = 8;
/** A file with nothing between the format and the data: kRiffFmtBytes + kChunkHeadBytes. */
inline constexpr size_t kPlainHeaderBytes = kRiffFmtBytes + kChunkHeadBytes;

inline void put16 (uint8_t* dst, uint32_t v) noexcept
{
    dst[0] = static_cast<uint8_t> (v);
    dst[1] = static_cast<uint8_t> (v >> 8);
}

inline void put32 (uint8_t* dst, uint32_t v) noexcept
{
    dst[0] = static_cast<uint8_t> (v);
    dst[1] = static_cast<uint8_t> (v >> 8);
    dst[2] = static_cast<uint8_t> (v >> 16);
    dst[3] = static_cast<uint8_t> (v >> 24);
}

/** Writes the first kRiffFmtBytes of a file into dst. riffSize is the size of the file minus 8 (a writer that does not know it yet passes 0 and calls
    putRiffSize at the end); bits 32 is IEEE float (format 3), every other depth integer PCM (format 1). */
inline void putRiffFmt (uint8_t* dst, uint32_t riffSize, uint32_t channels, uint32_t sampleRate, uint32_t bits) noexcept
{
    const uint32_t blockAlign = channels * (bits / 8u);
    std::memcpy (dst, "RIFF", 4);
    put32 (dst + 4, riffSize);
    std::memcpy (dst + 8, "WAVEfmt ", 8);
    put32 (dst + 16, 16u);
    put16 (dst + 20, bits == 32u ? 3u : 1u);
    put16 (dst + 22, channels);
    put32 (dst + 24, sampleRate);
    put32 (dst + 28, sampleRate * blockAlign);
    put16 (dst + 32, blockAlign);
    put16 (dst + 34, bits);
}

/** The size field of the RIFF chunk of a file whose first bytes are at `file`. */
inline void putRiffSize (uint8_t* file, uint32_t riffSize) noexcept { put32 (file + 4, riffSize); }

/** Writes a chunk head (kChunkHeadBytes): the four characters of `id` and the size of what follows. */
inline void putChunkHead (uint8_t* dst, const char* id, uint32_t size) noexcept
{
    std::memcpy (dst, id, 4);
    put32 (dst + 4, size);
}
} // namespace wavheader
} // namespace synthyboy

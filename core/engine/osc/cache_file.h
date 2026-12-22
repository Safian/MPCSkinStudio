// SynthyBoy - engine: the file operations of the wavetable disk cache (the only file access of the registry).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace synthyboy
{
namespace synth
{
namespace cachefile
{
/** One cache file opened for reading. A file is taken only when it is a regular file (a symbolic link is refused) whose size is within the bounds. Never on the audio thread. */
class Reader
{
public:
    enum class Open { ok, missing, refused };

    Reader() = default;
    ~Reader() { close(); }
    Reader (const Reader&) = delete;
    Reader& operator= (const Reader&) = delete;

    /** missing: no file of that name. refused: it exists and is not a regular file of minBytes .. maxBytes (the caller removes it). */
    Open open (const std::string& path, uint64_t minBytes, uint64_t maxBytes) noexcept;
    uint64_t size() const noexcept { return size_; }
    /** The next `size` bytes; false when the file ends before them or the read fails. */
    bool readExact (uint8_t* dst, size_t size) noexcept;
    void close() noexcept;

private:
    int fd_ = -1;
    uint64_t size_ = 0;
};

/** The whole file (within the bounds) into `out`; false and an empty `out` otherwise. */
bool readWhole (const std::string& path, uint64_t minBytes, uint64_t maxBytes, std::vector<uint8_t>& out) noexcept;

/** Writes the four parts, one after the other, into a temporary file beside `path` and renames it over `path`: a reader sees the old file or the whole new one. A part of size 0 is skipped. */
bool writeAtomic (const std::string& path, const uint8_t* p0, size_t s0, const uint8_t* p1, size_t s1, const uint8_t* p2, size_t s2, const uint8_t* p3, size_t s3) noexcept;

/** Sets the modification time of the file to now (the eviction order of the cache). */
void touch (const std::string& path) noexcept;
} // namespace cachefile
} // namespace synth
} // namespace synthyboy

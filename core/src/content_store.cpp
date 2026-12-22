// SynthyBoy - core: content store implementations.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/content_store.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "sha256.h"
#include "synthyboy/flac_decode.h"

namespace synthyboy
{
namespace
{
bool shaMatches (const ContentFileRef& ref, const std::vector<uint8_t>& bytes)
{
    if (ref.sha256.empty())
        return true;
    return Sha256::hashBufferHex (bytes.data(), bytes.size()) == ref.sha256;
}

bool hasWavSuffix (const std::string& path) noexcept
{
    if (path.size() < 4)
        return false;
    const size_t p = path.size() - 4;
    return path[p] == '.'
        && std::tolower (static_cast<unsigned char> (path[p + 1])) == 'w'
        && std::tolower (static_cast<unsigned char> (path[p + 2])) == 'a'
        && std::tolower (static_cast<unsigned char> (path[p + 3])) == 'v';
}

std::string replaceWavWithFlac (const std::string& path)
{
    return path.substr (0, path.size() - 4) + ".flac";
}

bool isSafeRelPath (const std::string& s) noexcept
{
    if (s.empty())
        return true;
    if (s[0] == '/' || s.find ('\\') != std::string::npos || s.find (':') != std::string::npos)
        return false;
    size_t pos = 0;
    while (pos <= s.size())
    {
        const size_t next = s.find ('/', pos);
        const size_t len = (next == std::string::npos) ? (s.size() - pos) : (next - pos);
        if (len == 2 && s[pos] == '.' && s[pos + 1] == '.')
            return false;
        if (next == std::string::npos)
            break;
        pos = next + 1;
    }
    return true;
}

std::FILE* openPackFile (const std::string& root, const std::string& pack, const std::string& file)
{
    const std::string path = root + "/" + (pack.empty() ? std::string() : pack + "/") + file;
    return std::fopen (path.c_str(), "rb");
}

bool readFileStreamBounded (std::FILE* f, size_t limit, std::vector<uint8_t>& bytes, bool* tooLarge)
{
    bytes.clear();
    if (std::fseek (f, 0, SEEK_END) == 0)
    {
        const long endPos = std::ftell (f);
        if (endPos >= 0)
        {
            if (static_cast<uint64_t> (endPos) > static_cast<uint64_t> (limit))
            {
                std::fclose (f);
                if (tooLarge != nullptr)
                    *tooLarge = true;
                return false;
            }
            bytes.reserve (static_cast<size_t> (endPos));
        }
        std::fseek (f, 0, SEEK_SET);
    }
    uint8_t buffer[65536];
    size_t n;
    while ((n = std::fread (buffer, 1, sizeof buffer, f)) > 0)
    {
        if (n > limit - bytes.size())
        {
            std::fclose (f);
            bytes.clear();
            if (tooLarge != nullptr)
                *tooLarge = true;
            return false;
        }
        bytes.insert (bytes.end(), buffer, buffer + n);
    }
    const bool readErr = std::ferror (f) != 0;
    std::fclose (f);
    if (readErr)
    {
        bytes.clear();
        return false;
    }
    return true;
}

bool decodeFlacFallbackWav (const ContentFileRef& ref, const std::vector<uint8_t>& flacBytes, size_t limit, std::vector<uint8_t>& bytes, bool* tooLarge)
{
    std::vector<uint8_t> wav;
    if (! flacToCanonicalWav (flacBytes.data(), flacBytes.size(), limit / 2u, wav))
        return false;
    if (wav.size() > limit)
    {
        if (tooLarge != nullptr)
            *tooLarge = true;
        return false;
    }
    if (! shaMatches (ref, wav))
        return false;
    bytes = std::move (wav);
    return true;
}
} // namespace

void MemoryContentStore::add (const std::string& pack, const std::string& file, std::vector<uint8_t> bytes)
{
    files_[pack + "/" + file] = std::move (bytes);
}

bool MemoryContentStore::readFile (const ContentFileRef& ref, std::vector<uint8_t>& bytes) const
{
    const auto it = files_.find (ref.pack + "/" + ref.file);
    if (it != files_.end())
    {
        if (it->second.size() > kMaxContentFileBytes || ! shaMatches (ref, it->second))
            return false;
        bytes = it->second;
        return true;
    }
    if (hasWavSuffix (ref.file))
    {
        const auto flacIt = files_.find (ref.pack + "/" + replaceWavWithFlac (ref.file));
        if (flacIt != files_.end() && flacIt->second.size() <= kMaxContentFileBytes)
            return decodeFlacFallbackWav (ref, flacIt->second, kMaxContentFileBytes, bytes, nullptr);
    }
    return false;
}

bool DirectoryContentStore::readFile (const ContentFileRef& ref, std::vector<uint8_t>& bytes) const
{
    return readFileBounded (ref, bytes, kMaxContentFileBytes, nullptr);
}

bool DirectoryContentStore::readFileBounded (const ContentFileRef& ref, std::vector<uint8_t>& bytes, size_t maxBytes, bool* tooLarge) const
{
    if (tooLarge != nullptr)
        *tooLarge = false;
    if (ref.file.empty() || ! isSafeRelPath (ref.pack) || ! isSafeRelPath (ref.file))
        return false;
    const size_t limit = std::min (maxBytes, kMaxContentFileBytes);
    if (std::FILE* f = openPackFile (root_, ref.pack, ref.file))
    {
        if (! readFileStreamBounded (f, limit, bytes, tooLarge))
            return false;
        if (! shaMatches (ref, bytes))
        {
            bytes.clear();
            return false;
        }
        return true;
    }
    if (hasWavSuffix (ref.file))
    {
        if (std::FILE* ff = openPackFile (root_, ref.pack, replaceWavWithFlac (ref.file)))
        {
            std::vector<uint8_t> flacBytes;
            if (! readFileStreamBounded (ff, limit, flacBytes, tooLarge))
                return false;
            return decodeFlacFallbackWav (ref, flacBytes, limit, bytes, tooLarge);
        }
    }
    return false;
}
} // namespace synthyboy

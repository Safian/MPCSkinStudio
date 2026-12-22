// SynthyBoy - core: preset container (.sbpreset) and metadata discovery (docs/ARCHITECTURE.md 4.2).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/preset.h"

#include "json_string.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace synthyboy
{
namespace
{
constexpr size_t kMaxPresetFileBytes = kMaxStateBytes;

void escapeJsonString (const std::string& in, std::string& out)
{
    out += '"';
    for (char c : in)
    {
        switch (c)
        {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char> (c) < 0x20)
                {
                    char buf[8];
                    std::snprintf (buf, sizeof buf, "\\u%04x", static_cast<unsigned char> (c));
                    out += buf;
                }
                else
                {
                    out += c;
                }
                break;
        }
    }
    out += '"';
}

class FastMetaParser
{
public:
    FastMetaParser (const char* b, const char* e) noexcept : p (b), end (e) {}

    bool parseMetaOnly (PresetMeta& meta) noexcept
    {
        skipBOM();
        skipWs();
        if (! consume ('{'))
            return false;

        bool inFormatSeen = false;
        bool isPresetFormat = false;
        bool hasMeta = false;

        while (p < end)
        {
            skipWs();
            if (consume ('}'))
                return isPresetFormat && hasMeta;

            char key[64];
            bool truncated = false;
            if (! parseString (key, sizeof key, truncated))
                return false;

            skipWs();
            if (! consume (':'))
                return false;
            skipWs();

            if (! truncated && std::strcmp (key, "format") == 0)
            {
                char fmt[32];
                if (parseString (fmt, sizeof fmt, truncated))
                {
                    inFormatSeen = true;
                    isPresetFormat = (std::strcmp (fmt, kPresetFormatName) == 0);
                    if (isPresetFormat && hasMeta)
                        return true;
                }
                else
                {
                    return false;
                }
            }
            else if (! truncated && std::strcmp (key, "meta") == 0 && p < end && *p == '{')
            {
                if (! parseMetaBody (meta))
                    return false;
                hasMeta = true;
                if (isPresetFormat)
                    return true;
            }
            else
            {
                if (! skipValue (1))
                    return false;
            }

            skipWs();
            if (consume (','))
                continue;
            if (consume ('}'))
                break;
            return false;
        }

        return inFormatSeen && isPresetFormat && hasMeta;
    }

    /** loadPreset () in one walk over the members of the file. The file is taken for a preset at the member that completes "format is the preset format, and a meta object was read" (metaOut is set there);
        the state is the first `state` member with an object value. In the order savePreset () writes (format, version, meta, state) the state object is parsed where it stands (loadStateObject) and the
        walk ends at its closing brace. A state object that stands before that point is only measured on the way and parsed once the file is taken for a preset. */
    LoadResult load (PresetMeta& metaOut, ParamValues& valuesOut, StateContent* contentOut) noexcept
    {
        const LoadResult invalid;
        skipBOM();
        skipWs();
        if (! consume ('{'))
            return invalid;

        PresetMeta meta;
        bool isPresetFormat = false, hasMeta = false, taken = false;
        const char* earlyState = nullptr;
        size_t earlyStateLen = 0;

        while (p < end)
        {
            skipWs();
            if (consume ('}'))
                return invalid;

            char key[64];
            bool truncated = false;
            if (! parseString (key, sizeof key, truncated))
                return invalid;

            skipWs();
            if (! consume (':'))
                return invalid;
            skipWs();

            const bool stateObject = ! truncated && std::strcmp (key, "state") == 0 && p < end && *p == '{';
            if (taken)
            {
                if (stateObject)
                {
                    size_t consumed = 0;
                    return loadStateObject (p, static_cast<size_t> (end - p), valuesOut, contentOut, consumed);
                }
                if (! skipValue (1))
                    return invalid;
            }
            else if (! truncated && std::strcmp (key, "format") == 0)
            {
                char fmt[32];
                if (! parseString (fmt, sizeof fmt, truncated))
                    return invalid;
                isPresetFormat = (std::strcmp (fmt, kPresetFormatName) == 0);
            }
            else if (! truncated && std::strcmp (key, "meta") == 0 && p < end && *p == '{')
            {
                if (! parseMetaBody (meta))
                    return invalid;
                hasMeta = true;
            }
            else
            {
                const char* s = p;
                if (! skipValue (1))
                    return invalid;
                if (stateObject && earlyState == nullptr)
                {
                    earlyState = s;
                    earlyStateLen = static_cast<size_t> (p - s);
                }
            }

            if (! taken && isPresetFormat && hasMeta)
            {
                taken = true;
                metaOut = meta;
                if (earlyState != nullptr)
                    return contentOut != nullptr ? loadStateWithContent (earlyState, earlyStateLen, valuesOut, *contentOut) : loadState (earlyState, earlyStateLen, valuesOut);
            }

            skipWs();
            if (consume (','))
                continue;
            return invalid;   // the closing brace of the file, or a broken one, without a state object
        }
        return invalid;
    }

private:
    const char* p;
    const char* end;

    void skipBOM() noexcept
    {
        if (end - p >= 3 && static_cast<unsigned char> (p[0]) == 0xef && static_cast<unsigned char> (p[1]) == 0xbb
            && static_cast<unsigned char> (p[2]) == 0xbf)
            p += 3;
    }

    void skipWs() noexcept
    {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
            ++p;
    }

    bool consume (char c) noexcept
    {
        if (p < end && *p == c)
        {
            ++p;
            return true;
        }
        return false;
    }

    bool parseString (char* out, size_t cap, bool& truncated) noexcept
    {
        truncated = false;
        size_t n = 0;
        auto put = [&] (char c) noexcept
        {
            if (out != nullptr && n + 1 < cap)
                out[n++] = c;
            else
                truncated = true;
        };
        const bool ok = json::readString (p, end, put, [&] (int code) noexcept { json::putUtf8 (code, put); });
        if (ok && out != nullptr && cap > 0)
            out[n] = '\0';
        return ok;
    }

    bool skipValue (int depth) noexcept
    {
        if (depth > 16 || p >= end)
            return false;

        skipWs();
        if (p >= end) return false;

        const char c = *p;
        if (c == '"')
        {
            bool tr = false;
            return parseString (nullptr, 0, tr);
        }
        if (c == '{' || c == '[')
        {
            const char close = (c == '{') ? '}' : ']';
            ++p;
            skipWs();
            if (consume (close))
                return true;
            for (;;)
            {
                if (c == '{')
                {
                    bool tr = false;
                    if (! parseString (nullptr, 0, tr))
                        return false;
                    skipWs();
                    if (! consume (':'))
                        return false;
                }
                if (! skipValue (depth + 1))
                    return false;
                skipWs();
                if (consume (','))
                    continue;
                if (consume (close))
                    return true;
                return false;
            }
        }
        if (c == '-' || (c >= '0' && c <= '9'))
        {
            while (p < end && (*p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E' || (*p >= '0' && *p <= '9')))
                ++p;
            return true;
        }
        if (end - p >= 4 && std::strncmp (p, "true", 4) == 0) { p += 4; return true; }
        if (end - p >= 5 && std::strncmp (p, "false", 5) == 0) { p += 5; return true; }
        if (end - p >= 4 && std::strncmp (p, "null", 4) == 0) { p += 4; return true; }
        return false;
    }

    bool parseMetaBody (PresetMeta& meta) noexcept
    {
        if (! consume ('{'))
            return false;

        skipWs();
        if (consume ('}'))
            return true;

        for (;;)
        {
            char key[64];
            bool truncated = false;
            skipWs();
            if (! parseString (key, sizeof key, truncated))
                return false;

            skipWs();
            if (! consume (':'))
                return false;
            skipWs();

            if (p < end && *p == '"')
            {
                // Parse into a small stack buffer first (avoids 4-8 KB heap allocations per metadata field while scanning preset folders).
                char smallBuf[256];
                const char* const strStart = p;
                if (! parseString (smallBuf, sizeof smallBuf, truncated))
                    return false;   // also when the buffer ends inside the string: a partial read (the scan's 4 KB prefix) is never taken for a complete meta object
                if (! truncated)
                {
                    if (std::strcmp (key, "name") == 0) meta.name = smallBuf;
                    else if (std::strcmp (key, "category") == 0) meta.category = smallBuf;
                    else if (std::strcmp (key, "author") == 0) meta.author = smallBuf;
                    else if (std::strcmp (key, "license") == 0) meta.license = smallBuf;
                    else if (std::strcmp (key, "tags") == 0) meta.tags = smallBuf;
                    else if (std::strcmp (key, "description") == 0) meta.description = smallBuf;
                }
                else
                {
                    // Fallback for long descriptions up to 8 KB.
                    p = strStart;
                    std::string val (std::min<size_t> (static_cast<size_t> (end - p) + 1, 8192u), '\0');
                    if (! parseString (&val[0], val.size(), truncated))
                        return false;
                    if (! truncated)
                    {
                        val.resize (std::strlen (val.c_str()));
                        if (std::strcmp (key, "name") == 0) meta.name = std::move (val);
                        else if (std::strcmp (key, "category") == 0) meta.category = std::move (val);
                        else if (std::strcmp (key, "author") == 0) meta.author = std::move (val);
                        else if (std::strcmp (key, "license") == 0) meta.license = std::move (val);
                        else if (std::strcmp (key, "tags") == 0) meta.tags = std::move (val);
                        else if (std::strcmp (key, "description") == 0) meta.description = std::move (val);
                    }
                }
            }
            else
            {
                if (! skipValue (1))
                    return false;
            }

            skipWs();
            if (consume (','))
                continue;
            if (consume ('}'))
                return true;
            return false;
        }
    }
};
} // namespace

PresetMeta PresetMeta::initDefault() noexcept
{
    PresetMeta m;
    m.name = "Init";
    m.category = "Init";
    m.author = "Safian Szabolcs";
    m.license = "CC0-1.0";
    m.tags = "init,basic";
    m.description = "Clean default patch";
    return m;
}

std::string savePreset (const PresetMeta& meta, const ParamValues& values)
{
    return savePreset (meta, values, StateContent {});
}

std::string savePreset (const PresetMeta& meta, const ParamValues& values, const StateContent& content, bool allowEmptyAuthor)
{
    std::string s;
    s.reserve (256 + 1024 + paramCount() * 28);
    s += "{\"format\":\"";
    s += kPresetFormatName;
    s += "\",\"version\":";
    s += std::to_string (kPresetVersion);
    s += ",\"meta\":{";

    s += "\"name\":"; escapeJsonString (meta.name.empty() ? "Init" : meta.name, s);
    s += ",\"category\":"; escapeJsonString (meta.category.empty() ? "Lead" : meta.category, s);
    const std::string author = (! allowEmptyAuthor && meta.author.empty()) ? "Safian Szabolcs" : meta.author;
    s += ",\"author\":"; escapeJsonString (author, s);
    s += ",\"license\":"; escapeJsonString (meta.license.empty() ? "CC0-1.0" : meta.license, s);
    s += ",\"tags\":"; escapeJsonString (meta.tags, s);
    s += ",\"description\":"; escapeJsonString (meta.description, s);

    s += "},\"state\":";
    s += saveState (values, content);
    s += "}";
    return s;
}

std::string savePreset (const PresetMeta& meta, const ParamValues& values, const StateContent& content)
{
    return savePreset (meta, values, content, false);
}

bool readPresetMeta (const void* data, size_t size, PresetMeta& metaOut) noexcept
{
    if (data == nullptr || size == 0 || size > kMaxPresetFileBytes)
        return false;

    const char* b = static_cast<const char*> (data);
    FastMetaParser parser (b, b + size);
    PresetMeta parsed;
    if (! parser.parseMetaOnly (parsed))
        return false;
    metaOut = std::move (parsed);
    return true;
}

namespace
{
LoadResult loadPresetImpl (const void* data, size_t size, PresetMeta& metaOut, ParamValues& valuesOut, StateContent* contentOut) noexcept
{
    LoadResult res;
    if (data == nullptr || size == 0)
    {
        res.status = LoadStatus::empty;
        return res;
    }
    if (size > kMaxPresetFileBytes)
        return res;

    const char* b = static_cast<const char*> (data);
    return FastMetaParser (b, b + size).load (metaOut, valuesOut, contentOut);
}
} // namespace

LoadResult loadPreset (const void* data, size_t size, PresetMeta& metaOut, ParamValues& valuesOut) noexcept
{
    return loadPresetImpl (data, size, metaOut, valuesOut, nullptr);
}

LoadResult loadPreset (const void* data, size_t size, PresetMeta& metaOut, ParamValues& valuesOut, StateContent& contentInOut) noexcept
{
    return loadPresetImpl (data, size, metaOut, valuesOut, &contentInOut);
}

std::vector<PresetEntry> scanPresetDirectory (const std::string& directoryPath)
{
    std::vector<PresetEntry> entries;
    std::error_code ec;
    std::filesystem::path root (directoryPath);

    if (! std::filesystem::exists (root, ec) || ! std::filesystem::is_directory (root, ec))
        return entries;

    std::vector<char> buf (65536);
    for (const auto& item : std::filesystem::recursive_directory_iterator (root, std::filesystem::directory_options::skip_permission_denied, ec))
    {
        if (ec)
            break;

        if (! item.is_regular_file (ec))
            continue;

        if (item.path().extension() == ".sbpreset")
        {
            const std::string filePath = item.path().string();
            FILE* f = std::fopen (filePath.c_str(), "rb");
            if (f != nullptr)
            {
                // The meta object is at the start of the document (the container writes it before the state, which is about 50 KB of parameters): the first 4 KB are read and parsed;
                // only when they do not hold a complete meta object (a long description, another key order) the first 64 KB are, as before. On a cold slow medium reading every file
                // of the factory bank whole (6.9 MB) was the biggest part of the first open of the plugin.
                constexpr size_t kPrefix = 4096;
                size_t n = std::fread (buf.data(), 1, kPrefix, f);
                PresetMeta meta;
                bool ok = n > 0 && readPresetMeta (buf.data(), n, meta);
                if (! ok && n == kPrefix)
                {
                    n += std::fread (buf.data() + n, 1, buf.size() - n, f);
                    meta = PresetMeta();
                    ok = readPresetMeta (buf.data(), n, meta);
                }
                std::fclose (f);
                if (ok)
                    entries.push_back ({ filePath, std::move (meta) });
            }
        }
    }

    std::sort (entries.begin(), entries.end(), [] (const PresetEntry& a, const PresetEntry& b) {
        if (a.meta.category != b.meta.category)
            return a.meta.category < b.meta.category;
        return a.meta.name < b.meta.name;
    });

    return entries;
}
} // namespace synthyboy

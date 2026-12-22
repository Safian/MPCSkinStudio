// SynthyBoy - shared JSON string decoding for preset and state readers.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace synthyboy::json
{
inline bool readHexUnit (const char*& p, const char* end, int& code) noexcept
{
    if (end - p < 4)
        return false;
    code = 0;
    for (int i = 0; i < 4; ++i)
    {
        const char c = p[i];
        int digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return false;
        code = (code << 4) | digit;
    }
    p += 4;
    return true;
}

template <typename Put>
void putUtf8 (int code, Put& put) noexcept(noexcept (put ('x')))
{
    if (code < 0x80)
    {
        put (static_cast<char> (code));
        return;
    }
    if (code < 0x800)
        put (static_cast<char> (0xc0 | (code >> 6)));
    else
    {
        if (code < 0x10000)
            put (static_cast<char> (0xe0 | (code >> 12)));
        else
        {
            put (static_cast<char> (0xf0 | (code >> 18)));
            put (static_cast<char> (0x80 | ((code >> 12) & 0x3f)));
        }
        put (static_cast<char> (0x80 | ((code >> 6) & 0x3f)));
    }
    put (static_cast<char> (0x80 | (code & 0x3f)));
}

/** Reads a quoted JSON string. Unicode escapes yield scalars; isolated surrogate halves yield U+FFFD. */
template <typename Put, typename PutCode>
bool readString (const char*& p, const char* end, Put& put, PutCode&& putCode) noexcept(noexcept (put ('x')) && noexcept (putCode (0)))
{
    if (p == end || *p != '"')
        return false;
    ++p;
    while (p < end)
    {
        const unsigned char c = static_cast<unsigned char> (*p++);
        if (c == '"')
            return true;
        if (c < 0x20)
            return false;
        if (c != '\\')
        {
            put (static_cast<char> (c));
            continue;
        }
        if (p == end)
            return false;
        switch (*p++)
        {
            case '"': put ('"'); break;
            case '\\': put ('\\'); break;
            case '/': put ('/'); break;
            case 'b': put ('\b'); break;
            case 'f': put ('\f'); break;
            case 'n': put ('\n'); break;
            case 'r': put ('\r'); break;
            case 't': put ('\t'); break;
            case 'u':
            {
                int code;
                if (! readHexUnit (p, end, code))
                    return false;
                if (code >= 0xd800 && code <= 0xdbff && end - p >= 6 && p[0] == '\\' && p[1] == 'u')
                {
                    // Consume the second escape only when it completes the pair.
                    const char* next = p + 2;
                    int low;
                    if (readHexUnit (next, end, low) && low >= 0xdc00 && low <= 0xdfff)
                    {
                        p = next;
                        code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                    }
                }
                putCode (code >= 0xd800 && code <= 0xdfff ? 0xfffd : code);
                break;
            }
            default: return false;
        }
    }
    return false;
}
} // namespace synthyboy::json

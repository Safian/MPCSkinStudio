// SynthyBoy - core/tuning: internal utilities for tuning parsers and formatting.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace synthyboy
{
namespace tuning
{
namespace detail
{
inline std::string trim (const std::string& s)
{
    size_t begin = 0;
    size_t end = s.size();
    while (begin < end && std::isspace (static_cast<unsigned char> (s[begin])))
        ++begin;
    while (end > begin && std::isspace (static_cast<unsigned char> (s[end - 1])))
        --end;
    return s.substr (begin, end - begin);
}

inline std::string toLower (std::string s)
{
    for (char& c : s)
        c = static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
    return s;
}

inline std::vector<std::string> splitTokens (const std::string& line, const char* delims = " \t\r\n")
{
    std::vector<std::string> tokens;
    const size_t len = line.size();
    size_t i = 0;
    auto isDelim = [delims] (char c) noexcept
    {
        for (const char* d = delims; *d != '\0'; ++d)
            if (c == *d)
                return true;
        return false;
    };
    while (i < len)
    {
        while (i < len && isDelim (line[i]))
            ++i;
        const size_t start = i;
        while (i < len && ! isDelim (line[i]))
            ++i;
        if (i > start)
            tokens.emplace_back (line.data() + start, i - start);
    }
    return tokens;
}

inline std::vector<std::string> splitLines (const char* text, size_t size)
{
    std::vector<std::string> lines;
    if (text == nullptr || size == 0)
        return lines;

    const char* ptr = text;
    const char* end = text + size;
    // Strip UTF-8 BOM if present so line 1 comments / headers parse cleanly.
    if (size >= 3 && static_cast<unsigned char> (ptr[0]) == 0xEF && static_cast<unsigned char> (ptr[1]) == 0xBB && static_cast<unsigned char> (ptr[2]) == 0xBF)
        ptr += 3;

    const char* lineStart = ptr;
    while (ptr < end)
    {
        const char c = *ptr;
        if (c == '\r' || c == '\n')
        {
            lines.emplace_back (lineStart, static_cast<size_t> (ptr - lineStart));
            ++ptr;
            if (c == '\r' && ptr < end && *ptr == '\n')
                ++ptr; // consume \n of \r\n
            lineStart = ptr;
        }
        else
        {
            ++ptr;
        }
    }
    if (ptr > lineStart)
        lines.emplace_back (lineStart, static_cast<size_t> (ptr - lineStart));

    return lines;
}

/** Zero-allocation, locale-independent classic-C decimal parser (strictly noexcept, rejects NaN/Inf/trailing junk). */
inline bool parseDoubleLocaleClassic (const std::string& str, double& out) noexcept
{
    const char* p = str.data();
    const char* end = p + str.size();
    while (p < end && std::isspace (static_cast<unsigned char> (*p)))
        ++p;
    while (end > p && std::isspace (static_cast<unsigned char> (*(end - 1))))
        --end;
    if (p >= end)
        return false;

    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    else if (*p == '+') { ++p; }
    if (p >= end)
        return false;

    uint64_t mantissa = 0;
    int sigDigits = 0;
    int exp10 = 0;
    bool anyDigit = false;
    bool sawDot = false;

    while (p < end)
    {
        const unsigned char c = static_cast<unsigned char> (*p);
        if (c >= '0' && c <= '9')
        {
            anyDigit = true;
            const uint64_t d = static_cast<uint64_t> (c - '0');
            if (mantissa == 0 && d == 0)
            {
                if (sawDot)
                    --exp10;
            }
            else if (sigDigits < 19)
            {
                mantissa = mantissa * 10u + d;
                ++sigDigits;
                if (sawDot)
                    --exp10;
            }
            else
            {
                if (! sawDot)
                    ++exp10;
            }
            ++p;
        }
        else if (c == '.' && ! sawDot)
        {
            sawDot = true;
            ++p;
        }
        else
            break;
    }

    if (! anyDigit)
        return false;

    if (p < end && (*p == 'e' || *p == 'E'))
    {
        ++p;
        bool expNeg = false;
        if (p < end && (*p == '-' || *p == '+')) { expNeg = (*p == '-'); ++p; }
        if (p >= end || ! std::isdigit (static_cast<unsigned char> (*p)))
            return false;
        int e = 0;
        while (p < end && std::isdigit (static_cast<unsigned char> (*p)))
        {
            if (e < 100000)
                e = e * 10 + (*p - '0');
            ++p;
        }
        exp10 += expNeg ? -e : e;
    }

    if (p != end)
        return false;

    if (mantissa == 0)
    {
        out = neg ? -0.0 : 0.0;
        return true;
    }

    static constexpr double kPow10[23] = {
        1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
        1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
    };
    double val = static_cast<double> (mantissa);
    if (exp10 > 0)
    {
        if (exp10 <= 22) val *= kPow10[exp10];
        else val *= std::pow (10.0, static_cast<double> (exp10));
    }
    else if (exp10 < 0)
    {
        if (exp10 >= -22) val /= kPow10[-exp10];
        else val *= std::pow (10.0, static_cast<double> (exp10));
    }
    if (neg)
        val = -val;
    if (! std::isfinite (val))
        return false;

    out = val;
    return true;
}

/** Zero-allocation, locale-independent classic-C signed int parser (strictly noexcept, overflow-checked). */
inline bool parseIntLocaleClassic (const std::string& str, int& out) noexcept
{
    const char* p = str.data();
    const char* end = p + str.size();
    while (p < end && std::isspace (static_cast<unsigned char> (*p)))
        ++p;
    while (end > p && std::isspace (static_cast<unsigned char> (*(end - 1))))
        --end;
    if (p >= end)
        return false;

    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    else if (*p == '+') { ++p; }
    if (p >= end)
        return false;

    const int64_t limit = neg ? -static_cast<int64_t> (std::numeric_limits<int>::min()) : static_cast<int64_t> (std::numeric_limits<int>::max());
    int64_t acc = 0;
    while (p < end)
    {
        const unsigned char c = static_cast<unsigned char> (*p);
        if (c < '0' || c > '9')
            return false;
        acc = acc * 10 + static_cast<int64_t> (c - '0');
        if (acc > limit)
            return false;
        ++p;
    }

    out = static_cast<int> (neg ? -acc : acc);
    return true;
}

} // namespace detail
} // namespace tuning
} // namespace synthyboy

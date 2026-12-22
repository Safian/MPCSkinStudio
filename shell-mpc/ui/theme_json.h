// SynthyBoy - MPC plugin-drawn layer: minimal, bounded, iterative JSON reader for theme token files.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Supports the JSON subset used by components/colors.json and components/sizes.json (objects, arrays,
// strings, numbers, booleans, null). No recursion, no exceptions, locale-independent number parsing.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace synthyboy_mpc { namespace ui { namespace theme { namespace json {

enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };

struct Node
{
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    int32_t str = -1;
    int32_t key = -1;
    int32_t first = -1;
    int32_t last = -1;
    int32_t next = -1;
    uint32_t count = 0;
};

struct Doc
{
    std::vector<Node> nodes;
    std::vector<std::string> strings;

    const Node& root() const noexcept { return nodes[0]; }
    const std::string& text (int32_t index) const noexcept { return strings[static_cast<size_t> (index)]; }

    /** Member `key` of `objectNode` (last if duplicated), -1 if absent or not an object. */
    int find (int objectNode, const char* key) const noexcept
    {
        if (objectNode < 0 || static_cast<size_t> (objectNode) >= nodes.size())
            return -1;
        const Node& obj = nodes[static_cast<size_t> (objectNode)];
        if (obj.type != Type::Object)
            return -1;
        int found = -1;
        for (int c = obj.first; c >= 0; c = nodes[static_cast<size_t> (c)].next)
        {
            const Node& child = nodes[static_cast<size_t> (c)];
            if (child.key >= 0 && strings[static_cast<size_t> (child.key)] == key)
                found = c;
        }
        return found;
    }
};

namespace detail
{

constexpr int kMaxDepth = 64;
constexpr size_t kMaxWorkingBytes = 4u * 1024u * 1024u;

struct Frame
{
    int32_t nodeIdx = -1;
    bool isObject = false;
    bool expectKeyOrEnd = false;
    bool expectValue = false;
    bool expectCommaOrEnd = false;
    int32_t pendingKey = -1;
};

struct Parser
{
    const char* p = nullptr;
    const char* end = nullptr;
    const char* begin = nullptr;
    Doc& doc;
    std::string& error;
    size_t budget = kMaxWorkingBytes;

    bool fail (const char* msg) noexcept
    {
        try
        {
            char buf[96];
            std::snprintf (buf, sizeof buf, "%s at offset %zu", msg, static_cast<size_t> (p - begin));
            error = buf;
        }
        catch (...) {}
        return false;
    }

    bool charge (size_t bytes) noexcept
    {
        if (bytes > budget)
            return fail ("JSON working memory budget exceeded");
        budget -= bytes;
        return true;
    }

    void skipWs() noexcept
    {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
            ++p;
    }

    static void appendUtf8 (std::string& s, uint32_t cp)
    {
        if (cp < 0x80u)
        {
            s += static_cast<char> (cp);
        }
        else if (cp < 0x800u)
        {
            s += static_cast<char> (0xC0u | (cp >> 6));
            s += static_cast<char> (0x80u | (cp & 0x3Fu));
        }
        else if (cp < 0x10000u)
        {
            s += static_cast<char> (0xE0u | (cp >> 12));
            s += static_cast<char> (0x80u | ((cp >> 6) & 0x3Fu));
            s += static_cast<char> (0x80u | (cp & 0x3Fu));
        }
        else
        {
            s += static_cast<char> (0xF0u | (cp >> 18));
            s += static_cast<char> (0x80u | ((cp >> 12) & 0x3Fu));
            s += static_cast<char> (0x80u | ((cp >> 6) & 0x3Fu));
            s += static_cast<char> (0x80u | (cp & 0x3Fu));
        }
    }

    bool hex4 (uint32_t& out) noexcept
    {
        if (end - p < 4)
            return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = p[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t> (c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t> (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t> (c - 'A' + 10);
            else return false;
        }
        p += 4;
        out = v;
        return true;
    }

    int32_t parseString()
    {
        if (p >= end || *p != '"')
            return (fail ("expected string"), -1);
        ++p;
        std::string s;
        for (;;)
        {
            if (p >= end)
                return (fail ("unterminated string"), -1);
            const unsigned char uc = static_cast<unsigned char> (*p++);
            if (uc == '"')
                break;
            if (uc < 0x20u)
                return (fail ("unescaped control character in string"), -1);
            if (uc != '\\')
            {
                s += static_cast<char> (uc);
                continue;
            }
            if (p >= end)
                return (fail ("unterminated escape"), -1);
            const char e = *p++;
            switch (e)
            {
                case '"':  s += '"'; break;
                case '\\': s += '\\'; break;
                case '/':  s += '/'; break;
                case 'b':  s += '\b'; break;
                case 'f':  s += '\f'; break;
                case 'n':  s += '\n'; break;
                case 'r':  s += '\r'; break;
                case 't':  s += '\t'; break;
                case 'u':
                {
                    uint32_t cp = 0;
                    if (! hex4 (cp))
                        return (fail ("invalid unicode escape"), -1);
                    if (cp >= 0xD800u && cp <= 0xDBFFu)
                    {
                        if (end - p >= 6 && p[0] == '\\' && p[1] == 'u')
                        {
                            const char* save = p;
                            p += 2;
                            uint32_t lo = 0;
                            if (hex4 (lo) && lo >= 0xDC00u && lo <= 0xDFFFu)
                            {
                                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                            }
                            else
                            {
                                p = save;
                                cp = 0xFFFDu;
                            }
                        }
                        else
                        {
                            cp = 0xFFFDu;
                        }
                    }
                    else if (cp >= 0xDC00u && cp <= 0xDFFFu)
                    {
                        cp = 0xFFFDu;
                    }
                    appendUtf8 (s, cp);
                    break;
                }
                default:
                    return (fail ("invalid escape sequence"), -1);
            }
        }
        if (! charge (sizeof (std::string) + s.size()))
            return -1;
        const int32_t idx = static_cast<int32_t> (doc.strings.size());
        doc.strings.push_back (std::move (s));
        return idx;
    }

    /** Locale-independent RFC 8259 JSON number parser. */
    bool parseNumber (double& out) noexcept
    {
        bool neg = false;
        if (p < end && *p == '-')
        {
            neg = true;
            ++p;
        }
        if (p >= end || *p < '0' || *p > '9')
            return fail ("invalid number");

        uint64_t mant = 0;
        int sigDigits = 0;
        int exp10 = 0;

        if (*p == '0')
        {
            ++p;
            if (p < end && *p >= '0' && *p <= '9')
                return fail ("leading zero in number");
        }
        else
        {
            while (p < end && *p >= '0' && *p <= '9')
            {
                if (sigDigits < 18)
                {
                    mant = mant * 10u + static_cast<uint64_t> (*p - '0');
                    ++sigDigits;
                }
                else
                {
                    ++exp10;
                }
                ++p;
            }
        }

        if (p < end && *p == '.')
        {
            ++p;
            if (p >= end || *p < '0' || *p > '9')
                return fail ("invalid fraction in number");
            while (p < end && *p >= '0' && *p <= '9')
            {
                if (mant == 0 && *p == '0')
                {
                    --exp10;
                }
                else if (sigDigits < 18)
                {
                    mant = mant * 10u + static_cast<uint64_t> (*p - '0');
                    ++sigDigits;
                    --exp10;
                }
                ++p;
            }
        }

        if (p < end && (*p == 'e' || *p == 'E'))
        {
            ++p;
            bool expNeg = false;
            if (p < end && (*p == '+' || *p == '-'))
            {
                expNeg = (*p == '-');
                ++p;
            }
            if (p >= end || *p < '0' || *p > '9')
                return fail ("invalid exponent in number");
            int e = 0;
            while (p < end && *p >= '0' && *p <= '9')
            {
                if (e < 10000)
                    e = e * 10 + (*p - '0');
                ++p;
            }
            exp10 += expNeg ? -e : e;
        }

        double v = static_cast<double> (mant);
        if (mant != 0 && exp10 != 0)
        {
            if (exp10 > 308 || exp10 < -324)
                return fail ("number out of range");
            v *= std::pow (10.0, static_cast<double> (exp10));
        }
        if (! std::isfinite (v))
            return fail ("number not finite");
        out = neg ? -v : v;
        return true;
    }

    int32_t allocNode (const Node& n)
    {
        if (! charge (sizeof (Node)))
            return -1;
        const int32_t idx = static_cast<int32_t> (doc.nodes.size());
        doc.nodes.push_back (n);
        return idx;
    }

    void attachChild (int32_t parentIdx, int32_t childIdx) noexcept
    {
        if (parentIdx < 0)
            return;
        Node& parent = doc.nodes[static_cast<size_t> (parentIdx)];
        if (parent.first < 0)
            parent.first = childIdx;
        else
            doc.nodes[static_cast<size_t> (parent.last)].next = childIdx;
        parent.last = childIdx;
        ++parent.count;
    }

    bool matchLit (const char* lit, size_t len) noexcept
    {
        if (static_cast<size_t> (end - p) < len || std::memcmp (p, lit, len) != 0)
            return false;
        p += len;
        return true;
    }

    bool run()
    {
        if (size_t (end - p) >= 3
            && static_cast<unsigned char> (p[0]) == 0xEFu
            && static_cast<unsigned char> (p[1]) == 0xBBu
            && static_cast<unsigned char> (p[2]) == 0xBFu)
            p += 3;

        skipWs();
        if (p >= end)
            return fail ("empty JSON document");

        std::vector<Frame> stack;
        stack.reserve (16);

        auto pushContainer = [&] (bool isObject, int32_t parentIdx, int32_t keyIdx) -> bool
        {
            if (static_cast<int> (stack.size()) >= kMaxDepth)
                return fail ("JSON nesting too deep");
            Node n;
            n.type = isObject ? Type::Object : Type::Array;
            n.key = keyIdx;
            const int32_t idx = allocNode (n);
            if (idx < 0)
                return false;
            attachChild (parentIdx, idx);
            Frame f;
            f.nodeIdx = idx;
            f.isObject = isObject;
            f.expectKeyOrEnd = isObject;
            f.expectValue = ! isObject;
            stack.push_back (f);
            ++p;
            return true;
        };

        auto parseScalarInto = [&] (int32_t parentIdx, int32_t keyIdx) -> bool
        {
            Node n;
            n.key = keyIdx;
            const char ch = *p;
            if (ch == '"')
            {
                const int32_t s = parseString();
                if (s < 0)
                    return false;
                n.type = Type::String;
                n.str = s;
            }
            else if (ch == '-' || (ch >= '0' && ch <= '9'))
            {
                double v = 0.0;
                if (! parseNumber (v))
                    return false;
                n.type = Type::Number;
                n.number = v;
            }
            else if (matchLit ("true", 4))
            {
                n.type = Type::Bool;
                n.boolean = true;
            }
            else if (matchLit ("false", 5))
            {
                n.type = Type::Bool;
                n.boolean = false;
            }
            else if (matchLit ("null", 4))
            {
                n.type = Type::Null;
            }
            else
            {
                return fail ("unexpected token");
            }
            const int32_t idx = allocNode (n);
            if (idx < 0)
                return false;
            attachChild (parentIdx, idx);
            return true;
        };

        if (*p == '{')
        {
            if (! pushContainer (true, -1, -1))
                return false;
        }
        else if (*p == '[')
        {
            if (! pushContainer (false, -1, -1))
                return false;
        }
        else
        {
            if (! parseScalarInto (-1, -1))
                return false;
        }

        while (! stack.empty())
        {
            skipWs();
            if (p >= end)
                return fail ("unexpected end of JSON");

            Frame& top = stack.back();
            const char closeCh = top.isObject ? '}' : ']';

            if (top.expectCommaOrEnd)
            {
                if (*p == closeCh)
                {
                    ++p;
                    stack.pop_back();
                    continue;
                }
                if (*p != ',')
                    return fail (top.isObject ? "expected ',' or '}'" : "expected ',' or ']'");
                ++p;
                skipWs();
                if (p >= end)
                    return fail ("unexpected end after ','");
                top.expectCommaOrEnd = false;
                if (top.isObject)
                    top.expectKeyOrEnd = true;
                else
                    top.expectValue = true;
            }

            if (top.isObject && top.expectKeyOrEnd)
            {
                if (*p == '}' && doc.nodes[static_cast<size_t> (top.nodeIdx)].count == 0)
                {
                    ++p;
                    stack.pop_back();
                    continue;
                }
                if (*p != '"')
                    return fail ("expected object key string");
                const int32_t k = parseString();
                if (k < 0)
                    return false;
                skipWs();
                if (p >= end || *p != ':')
                    return fail ("expected ':' after object key");
                ++p;
                top.pendingKey = k;
                top.expectKeyOrEnd = false;
                top.expectValue = true;
                continue;
            }

            if (top.expectValue)
            {
                if (! top.isObject && *p == ']' && doc.nodes[static_cast<size_t> (top.nodeIdx)].count == 0)
                {
                    ++p;
                    stack.pop_back();
                    continue;
                }
                const int32_t parentIdx = top.nodeIdx;
                const int32_t keyIdx = top.isObject ? top.pendingKey : -1;
                top.pendingKey = -1;
                top.expectValue = false;
                top.expectCommaOrEnd = true;

                if (*p == '{')
                {
                    if (! pushContainer (true, parentIdx, keyIdx))
                        return false;
                }
                else if (*p == '[')
                {
                    if (! pushContainer (false, parentIdx, keyIdx))
                        return false;
                }
                else
                {
                    if (! parseScalarInto (parentIdx, keyIdx))
                        return false;
                }
                continue;
            }

            return fail ("internal parser state error");
        }

        skipWs();
        if (p != end)
            return fail ("trailing characters after root JSON value");
        return ! doc.nodes.empty();
    }
};

} // namespace detail

inline bool parse (const char* data, size_t size, Doc& out, std::string& error) noexcept
{
    try
    {
        out.nodes.clear();
        out.strings.clear();
        error.clear();
        if (data == nullptr && size > 0)
        {
            error = "null JSON buffer";
            return false;
        }
        detail::Parser parser { data, data + size, data, out, error };
        return parser.run();
    }
    catch (...)
    {
        error = "out of memory parsing JSON";
        return false;
    }
}

}}}} // namespace synthyboy_mpc::ui::theme::json

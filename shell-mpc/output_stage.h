// SynthyBoy - MPC shell: output stage. The stage itself is the one of every shell, core/include/synthyboy/output_stage.h (make-up gain, then a stereo-linked look-ahead peak
// limiter with a program-dependent release at -0.5 dB full scale, a hard safety clip behind it). This header adds what is the MPC shell's own: the limiter as the plugin setting LIMIT
// (default OFF, kOutputLimiterDefaultOn: the default sound is unity gain staging without dynamics; the limiter is the user's choice), the environment override SYNTHYBOY_MPC_OUTPUT_LIMITER for tests, and the chunk member "mpcOutputLimiter".
// Tested by shell-mpc/tests/output_stage_host.cpp and output_stage_lanes_host.cpp (tests/run_output_stage_test.sh).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include "synthyboy/output_stage.h"

namespace synthyboy_mpc {

/** The stage of the MPC shell: the shared one (switchable while running, crossfaded). */
using OutputStage = synthyboy::OutputStage;

// ---- the limiter as a plugin setting ----
/** The default of the setting "LIMIT" on the Master page (OUTPUT block): the one constant to flip. A project saved before the setting existed keeps this default. */
constexpr bool kOutputLimiterDefaultOn = false;

/** SYNTHYBOY_MPC_OUTPUT_LIMITER in the environment forces the limiter for tests: "1" on, "0" off, anything else (or unset) leaves it to the setting. Returns -1 (not forced), 0 (off) or 1 (on). */
inline int outputLimiterForced() noexcept
{
    const char* e = std::getenv ("SYNTHYBOY_MPC_OUTPUT_LIMITER");
    if (e != nullptr && e[0] == '0' && e[1] == '\0') return 0;
    if (e != nullptr && e[0] == '1' && e[1] == '\0') return 1;
    return -1;
}

/** Appends the member of the chunk (,"mpcOutputLimiter":0 / 1). The members of the pad pressure follow it: they are read from the very end. */
inline void appendOutputLimiterMember (std::string& out, bool on)
{
    out += on ? ",\"mpcOutputLimiter\":1" : ",\"mpcOutputLimiter\":0";
}

/** The chunk with the member "mpcOutputLimiter":0 / 1 before the last closing brace (the members of the pad pressure follow it: they are read from the very end). */
inline std::string chunkWithOutputLimiter (std::string chunk, bool on)
{
    const size_t close = chunk.rfind ('}');
    if (close == std::string::npos)
        return chunk;
    std::string member;
    appendOutputLimiterMember (member, on);
    chunk.insert (close, member);
    return chunk;
}

/** Reads the member from the last 240 bytes of a chunk. True when it is there (then `on` is set); false leaves `on` as it is. Never reads outside `size`. */
inline bool outputLimiterFromChunk (const void* data, size_t size, bool& on) noexcept
{
    if (data == nullptr || size < 24)
        return false;
    const size_t tailLen = std::min<size_t> (size, 240);
    const std::string_view tail (static_cast<const char*> (data) + (size - tailLen), tailLen);
    static constexpr std::string_view kKey = "\"mpcOutputLimiter\":";
    const size_t a = tail.rfind (kKey);
    if (a == std::string_view::npos)
        return false;
    const size_t p = a + kKey.size();
    if (p + 1 >= tail.size() || (tail[p] != '0' && tail[p] != '1') || (tail[p + 1] != ',' && tail[p + 1] != '}'))
        return false;
    on = tail[p] == '1';
    return true;
}

/** The preset's own choice of the output limiter: the optional top-level member "outputLimiter" of a .sbpreset file (1 / 0 or true / false; written by
    editing the preset files for the presets whose measured overshoot asks for it). True when it is there (then `on` is set); false leaves `on` as it is. A program without
    the member gets the default (kOutputLimiterDefaultOn: off) from the caller. Never reads outside `size`. */
inline bool outputLimiterFromPreset (const void* data, size_t size, bool& on) noexcept
{
    if (data == nullptr || size == 0)
        return false;
    const std::string_view text (static_cast<const char*> (data), size);
    static constexpr std::string_view kKey = "\"outputLimiter\":";
    const size_t a = text.find (kKey);
    if (a == std::string_view::npos)
        return false;
    size_t q = a + kKey.size();
    while (q < text.size() && (text[q] == ' ' || text[q] == '\t'))
        ++q;
    const std::string_view v = text.substr (q, 5);
    if (v.substr (0, 1) == "1" || v.substr (0, 4) == "true")
        on = true;
    else if (v.substr (0, 1) == "0" || v.substr (0, 5) == "false")
        on = false;
    else
        return false;
    return true;
}

/** The preset's tier trim in dB for the low-profile device (Key 61) relative to XL:
    the optional top-level member "tierTrimDb" of a .sbpreset file (clamped to -6..+9).
    Returns true when present and parsed; false otherwise, leaving trimDb unchanged.
    Never reads outside size. */
inline bool tierTrimDbFromPreset (const void* data, size_t size, float& trimDb) noexcept
{
    if (data == nullptr || size == 0)
        return false;
    const std::string_view text (static_cast<const char*> (data), size);
    static constexpr std::string_view kKey = "\"tierTrimDb\":";
    const size_t a = text.find (kKey);
    if (a == std::string_view::npos)
        return false;
    size_t q = a + kKey.size();
    while (q < text.size() && (text[q] == ' ' || text[q] == '\t'))
        ++q;
    if (q >= text.size())
        return false;
    size_t end = q;
    if (text[end] == '+' || text[end] == '-')
        ++end;
    bool hasDigits = false;
    while (end < text.size() && text[end] >= '0' && text[end] <= '9')
    {
        hasDigits = true;
        ++end;
    }
    if (end < text.size() && text[end] == '.')
    {
        ++end;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9')
        {
            hasDigits = true;
            ++end;
        }
    }
    if (! hasDigits)
        return false;
    char buf[32];
    const size_t len = std::min (end - q, sizeof (buf) - 1);
    std::memcpy (buf, text.data() + q, len);
    buf[len] = '\0';
    char* endptr = nullptr;
    const float val = std::strtof (buf, &endptr);
    if (endptr == buf)
        return false;
    trimDb = std::clamp (val, -6.0f, 9.0f);
    return true;
}

/** The text of a .sbpreset document with its "tierTrimDb" member set to trimDb (clamped to -6..+9, the shortest decimal text that reads back as the same float): the member sits
    between "meta" and "state", an existing one is replaced, a trim of 0 leaves no member. The one writer of the key.
    A document without a ,"state": member is returned unchanged. */
inline std::string presetTextWithTierTrimDb (std::string text, float trimDb)
{
    static constexpr std::string_view kKey = ",\"tierTrimDb\":";
    for (size_t a = text.find (kKey); a != std::string::npos; a = text.find (kKey))
    {
        size_t end = a + kKey.size();
        while (end < text.size() && (text[end] == '+' || text[end] == '-' || text[end] == '.' || text[end] == 'e' || text[end] == 'E' || (text[end] >= '0' && text[end] <= '9')))
            ++end;
        text.erase (a, end - a);
    }
    trimDb = std::clamp (trimDb, -6.0f, 9.0f);
    if (trimDb == 0.0f)
        return text;
    const size_t at = text.find (",\"state\":");
    if (at == std::string::npos)
        return text;
    char num[32];
    for (int digits = 1; digits <= 9; ++digits)
    {
        std::snprintf (num, sizeof (num), "%.*g", digits, static_cast<double> (trimDb));
        if (std::strtof (num, nullptr) == trimDb)
            break;
    }
    text.insert (at, std::string (kKey) + num);
    return text;
}

} // namespace synthyboy_mpc

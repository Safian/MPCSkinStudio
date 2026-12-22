// SynthyBoy - MPC shell: the chunk-only view state of the merged tabs ("mpcTabView"). Small numbers, no host parameter and no engine parameter:
//   rnd     0 .. 4   the random LFO being edited on the LFO tab (0 = a standard LFO; the standard one is the Play LFO selector)
//   waveView 0 .. 1  the oscillator wavetable display view (0 = 2D: only the current wave, 1 = STACK: the frames stacked with a vertical offset)
// The chunk member is `,"mpcTabView":{"rnd":2,"waveView":1}` before the last closing brace, after the Play selectors (and before the limiter and pad pressure members, which are read from the tail).
// A chunk without it gives the defaults (0, 0) at a project reload.
// Pure functions: no OS headers.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace synthyboy_mpc { namespace tabview {

constexpr int kFields = 2;                    // rnd, waveView
constexpr int kMax[kFields] = { 4, 1 };       // the largest value of each field

/** Appends the member of the chunk (,"mpcTabView":{"rnd":N,"waveView":N}). Values outside the range are clamped. */
inline void appendTabViewMember (std::string& out, const int v[kFields])
{
    char buf[96];
    std::snprintf (buf, sizeof buf, ",\"mpcTabView\":{\"rnd\":%d,\"waveView\":%d}",
                   std::clamp (v[0], 0, kMax[0]), std::clamp (v[1], 0, kMax[1]));
    out += buf;
}

/** The chunk with the member before the last closing brace. Values outside the range are clamped. */
inline std::string chunkWithTabView (std::string chunk, const int v[kFields])
{
    const size_t close = chunk.rfind ('}');
    if (close == std::string::npos)
        return chunk;
    std::string member;
    appendTabViewMember (member, v);
    chunk.insert (close, member);
    return chunk;
}

/** Reads the member from the last 400 bytes of a chunk (the tail holds the Play selectors, the limiter and the pad pressure members after it at most). true: it is there and well formed (v is set, values in range);
    false leaves `v` as it is. Never reads outside `size`. */
inline bool tabViewFromChunk (const void* data, size_t size, int v[kFields]) noexcept
{
    if (data == nullptr || size < 40)
        return false;
    const size_t tailLen = size < 400 ? size : 400;
    const std::string tail (static_cast<const char*> (data) + (size - tailLen), tailLen);
    static const char kKey[] = "\"mpcTabView\":{\"rnd\":";
    static const char kWaveView[] = ",\"waveView\":";
    const size_t a = tail.rfind (kKey);
    if (a == std::string::npos)
        return false;
    size_t p = a + sizeof (kKey) - 1;
    size_t q = p;
    int n = 0;
    while (q < tail.size() && tail[q] >= '0' && tail[q] <= '9' && q - p < 3)
        n = n * 10 + (tail[q++] - '0');
    if (q == p || n > kMax[0])
        return false;
    p = q;
    if (tail.compare (p, sizeof (kWaveView) - 1, kWaveView) != 0)
        return false;
    p += sizeof (kWaveView) - 1;
    q = p;
    int w = 0;
    while (q < tail.size() && tail[q] >= '0' && tail[q] <= '9' && q - p < 3)
        w = w * 10 + (tail[q++] - '0');
    if (q == p || w > kMax[1])
        return false;
    p = q;
    if (p >= tail.size() || tail[p] != '}')
        return false;
    v[0] = n;
    v[1] = w;
    return true;
}

}} // namespace synthyboy_mpc::tabview

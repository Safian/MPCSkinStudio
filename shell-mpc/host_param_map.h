// SynthyBoy - MPC shell: the parameter ids inside the plugin and the host parameter list (the dense list the host sees).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Two index spaces. The INTERNAL id is what the plugin addresses a parameter by inside itself: an engine parameter has its index in the parameter table (synthyboy::paramTable ()), the blocks of the
// shell follow (the ONE place that defines their bases and the total; native_ui_params.h, play_params.h and q_router.h give the sizes of their blocks). The HOST index is the position on the
// host parameter list (host_list.inc: one line per parameter something uses, in host order): the skin (skin/*.json, Q-Links.json) binds `Parameter N` with N = the host index.
// internalToHost / hostToInternal translate at the VST boundary (the dispatcher, getParameter / setParameter and every call of the host); a parameter that is not on the list has no host index and is
// never told to the host. The internal blocks, in order:
//   0 .. kEngineCount - 1     : the engine parameters, internal id == table index
//   kPadPressureBase          : Pad Pressure, Pad Pressure Amount
//   kOverlayIndex             : Overlay Instance
//   kReservedIndex            : Reserved (host parameter 0: a boolean the host may write, nothing reads it)
//   kPlayBase                 : Play selectors + Play proxies (play::kParams)
//   kQBase                    : Q 1 .. Q 16 proxies (QRouter::kCount)
//   kNativeUiBase             : the native UI handle bank (nativeui::kCount)
#pragma once

#include <array>
#include <cstddef>

#include "native_ui_params.h"
#include "play_params.h"
#include "q_router.h"
#include "synthyboy/params.h"

namespace synthyboy_mpc { namespace hostmap
{

constexpr int kEngineCount = static_cast<int> (synthyboy::kParamCount);
constexpr int kPadPressureCount = 2;
constexpr int kOverlayCount = 1;
constexpr int kReservedCount = 1;
constexpr int kPadPressureBase = kEngineCount;
constexpr int kOverlayIndex = kPadPressureBase + kPadPressureCount;
constexpr int kReservedIndex = kOverlayIndex + kOverlayCount;
constexpr int kPlayBase = kReservedIndex + kReservedCount;
constexpr int kQBase = kPlayBase + play::kParams;
constexpr int kNativeUiBase = kQBase + QRouter::kCount;
/** The number of internal ids. */
constexpr int kInternalCount = kNativeUiBase + nativeui::kCount;

/** The table index of the engine parameter with internal id `internal`, -1 when the id is not an engine parameter. */
inline constexpr int internalToEngine (int internal) noexcept { return internal >= 0 && internal < kEngineCount ? internal : -1; }

/** The internal id of the engine parameter at table index `engineIndex`, -1 when the index is outside the table. */
inline constexpr int engineToInternal (int engineIndex) noexcept { return engineIndex >= 0 && engineIndex < kEngineCount ? engineIndex : -1; }

// ---- the host list ----
enum class HostKind { Engine, Native, Play, Q, Pad, Overlay, Reserved };
struct HostEntry
{
    HostKind kind;
    const char* key;   // Engine: the engine key
    int value;         // Native: the offset inside the native UI bank; Play, Q, Pad: the index inside the block
};

namespace hostlist
{
using namespace nativeui;
#define HOST_ENGINE(k) { HostKind::Engine, k, 0 },
#define HOST_NATIVE(offset) { HostKind::Native, nullptr, (offset) },
#define HOST_PLAY(i) { HostKind::Play, nullptr, (i) },
#define HOST_Q(i) { HostKind::Q, nullptr, (i) },
#define HOST_PAD(i) { HostKind::Pad, nullptr, (i) },
#define HOST_OVERLAY() { HostKind::Overlay, nullptr, 0 },
#define HOST_RESERVED() { HostKind::Reserved, nullptr, 0 },
inline constexpr HostEntry kEntries[] = {
#include "host_list.inc"
};
#undef HOST_ENGINE
#undef HOST_NATIVE
#undef HOST_PLAY
#undef HOST_Q
#undef HOST_PAD
#undef HOST_OVERLAY
#undef HOST_RESERVED
}

constexpr int kHostCount = static_cast<int> (sizeof (hostlist::kEntries) / sizeof (hostlist::kEntries[0]));
constexpr int kMaxInternal = kInternalCount;

struct Dense
{
    std::array<int, kHostCount> hostToInternal {};
    std::array<int, kMaxInternal> internalToHost {};
    int count = 0;     // the lines of the list (== kHostCount); `unresolved` says how many of them name nothing (a broken table: such a line is an inert parameter)
    int unresolved = 0;
};

inline Dense buildDense() noexcept
{
    Dense d {};
    d.internalToHost.fill (-1);
    for (const HostEntry& e : hostlist::kEntries)
    {
        int internal = -1;
        switch (e.kind)
        {
            case HostKind::Engine:
            {
                const int eng = synthyboy::findParamIndex (synthyboy::hashKey (e.key));
                internal = engineToInternal (eng);
                break;
            }
            case HostKind::Native:  internal = kNativeUiBase + e.value; break;
            case HostKind::Play:    internal = kPlayBase + e.value; break;
            case HostKind::Q:       internal = kQBase + e.value; break;
            case HostKind::Pad:     internal = kPadPressureBase + e.value; break;
            case HostKind::Overlay: internal = kOverlayIndex; break;
            case HostKind::Reserved: internal = kReservedIndex; break;
        }
        if (internal < 0 || internal >= kMaxInternal || d.internalToHost[static_cast<size_t> (internal)] >= 0)
        {
            // an unknown engine key, an id out of range or a second line for the same parameter: the line keeps its host index as a parameter of nothing
            // (hostToInternal -1), so every later line stays at the index the skin binds
            ++d.unresolved;
            d.hostToInternal[static_cast<size_t> (d.count)] = -1;
            ++d.count;
            continue;
        }
        d.hostToInternal[static_cast<size_t> (d.count)] = internal;
        d.internalToHost[static_cast<size_t> (internal)] = d.count;
        ++d.count;
    }
    return d;
}

/** The translation tables, built once (the first call; the plugin makes it while it is created, so the audio thread never builds them). */
inline const Dense& dense() noexcept
{
    static const Dense kDense = buildDense();
    return kDense;
}

/** The number of parameters the host sees. */
inline int hostParamCount() noexcept { return dense().count; }

/** The internal id of host parameter `hostIndex`, -1 when the host index is not on the list. O(1). */
inline int hostToInternal (int hostIndex) noexcept
{
    const Dense& d = dense();
    return hostIndex >= 0 && hostIndex < d.count ? d.hostToInternal[static_cast<size_t> (hostIndex)] : -1;
}

/** The host index of internal parameter `internal`, -1 when the host does not see it (nothing may be told to the host about it). O(1). */
inline int internalToHost (int internal) noexcept
{
    return internal >= 0 && internal < kMaxInternal ? dense().internalToHost[static_cast<size_t> (internal)] : -1;
}

/** The host index of engine parameter `engineIndex`, -1 when the host does not see it. */
inline int engineToHost (int engineIndex) noexcept { return internalToHost (engineToInternal (engineIndex)); }

}} // namespace synthyboy_mpc::hostmap

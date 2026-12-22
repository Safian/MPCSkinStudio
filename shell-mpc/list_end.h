// SynthyBoy - MPC: "the open list ends" (the in-page list panel).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>

/** The list panel is a part of the page (skin `nativeListPanel`, gated on "Choice List Open"); the plugin ends a list by writing the gate back to 0 (the display thread reports it with audioMasterAutomate,
    never from inside the host's own setParameter: the pattern of Open MPC `wrapper/popup.h`). "The list ends" is one counter: a leaf row of a view-owned list was applied, the host wrote "List Close"
    (a tap beside the drawer), or the overlay controller saw the tab change. Every consumer (the overlay controller for the lists a view owns, the display thread for the choice lists) keeps the count it has
    seen and acts when the counter moved. Header only, one atomic: no lock, nothing allocated, never blocks the display or the audio thread. */
namespace synthyboy_mpc { namespace listend {

inline std::atomic<unsigned long long>& count() noexcept
{
    static std::atomic<unsigned long long> counter { 0 };
    return counter;
}

/** The open list is to end. Any thread. */
inline void request() noexcept { count().fetch_add (1, std::memory_order_acq_rel); }

/** True once per count since `seen` (the consumer's own last-seen count, updated). */
inline bool take (unsigned long long& seen) noexcept
{
    const unsigned long long now = count().load (std::memory_order_acquire);
    if (now == seen)
        return false;
    seen = now;
    return true;
}

}} // namespace synthyboy_mpc::listend

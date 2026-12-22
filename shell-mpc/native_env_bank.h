// SynthyBoy - the cell bank of the standalone ENV editor (kept apart from native_env_controls.h: that one is read by the scripts/xl-ui-test probe without the engine headers).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_env_controls.h"
#include "native_fx_cells.h"

namespace synthyboy_mpc::nativeui::env
{
/** The Env editor's cell bank. Leaving the tab suspends it: the display values stay readable (no reset to 0), nothing is posted or taken
    until the next publish renews the input revisions (page-load pattern rule 6). */
class Bank : public NativeCellBank<kFields>
{
public:
    void suspend() noexcept { suspended_.store (true, std::memory_order_release); }
    bool suspended() const noexcept { return suspended_.load (std::memory_order_relaxed); }

    void publish (int layout, const FxCell* cells) noexcept
    {
        if (suspended_.load (std::memory_order_relaxed))
            renewInputRevisions();
        NativeCellBank<kFields>::publish (layout, cells);
        suspended_.store (false, std::memory_order_release);
    }

    void post (Snapshot current, float value) noexcept
    {
        if (suspended_.load (std::memory_order_acquire))
            return;
        NativeCellBank<kFields>::post (current, value);
    }

    bool take (int field, const FxCell& expected, float& value) noexcept
    {
        if (suspended_.load (std::memory_order_relaxed))
            return false;
        return NativeCellBank<kFields>::take (field, expected, value);
    }

private:
    std::atomic<bool> suspended_ { false };
};
}

// Read-only cached settings cell bank of the standalone Osc root panels.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_fx_cells.h"
#include "native_osc_controls.h"

namespace synthyboy_mpc::nativeui::osc
{
/** Read-only cached settings cell bank for the standalone Osc root panels. */
class SettingsBank : public NativeCellBank<kSettingsAll>
{
public:
    void suspend() noexcept
    {
        suspended_.store (true, std::memory_order_release);
        renewInputRevisions();
    }

    void publish (int source, int view, const FxCell* fields, bool interactive = true) noexcept
    {
        if (! interactive)
            suspended_.store (true, std::memory_order_release);
        const bool wasSuspended = suspended_.load (std::memory_order_relaxed);
        const bool sourceChanged = source_ != source;
        if (sourceChanged)
        {
            source_ = source;
            invalidate();
        }
        else if (wasSuspended || ! interactive)
            renewInputRevisions();
        NativeCellBank<kSettingsAll>::publish (view, fields);
        suspended_.store (! interactive, std::memory_order_release);
    }

    int source() const noexcept { return source_; }

    void post (Snapshot current, float value) noexcept
    {
        if (suspended_.load (std::memory_order_acquire))
            return;
        NativeCellBank<kSettingsAll>::post (current, value);
    }

    /** The standalone source cell opens on either state of its host toggle, including before the first binding report after a tab switch. */
    bool postSourceOpener (Snapshot current, float value) noexcept
    {
        if (suspended_.load (std::memory_order_acquire))
            return false;
        const FxCell cell = current.cell();
        if (current.slot != kSettings + AbcSource || cell.kind != SettingsSource || ! std::isfinite (value))
            return false;
        storePendingUnreported (current, 1.0f);
        return true;
    }

    bool take (int slot, const FxCell& expected, float& value) noexcept
    {
        if (suspended_.load (std::memory_order_relaxed))
            return false;
        return NativeCellBank<kSettingsAll>::take (slot, expected, value);
    }

    bool suspended() const noexcept { return suspended_.load (std::memory_order_acquire); }

private:
    std::atomic<bool> suspended_ { true };
    int source_ = 0;
};
} // namespace synthyboy_mpc::nativeui::osc

// SynthyBoy - transient native FX chain and gallery handles.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>

#include "native_fx_cells.h"
#include "synthyboy/fx_rack.h"

namespace synthyboy_mpc::nativeui::fxchain
{
constexpr int kSlots = 16, kVisibleSlots = 8, kTypes = 16, kIconLastFrame = 16;
enum Offset
{
    View, Count, Select, Power = Select + kVisibleSlots, Icon = Power + kVisibleSlots,
    Selected = Icon + kVisibleSlots, Menu = Icon + kTypes, kHandles = Menu + 1
};
enum Mode { Hidden = 0, CanAdd = 1, Full = 2, kModes = 3 };
static_assert (kSlots == synthyboy::kNumFxSlots);
static_assert (kHandles == kFxChainHandles);
static_assert (Icon == 18 && Selected == 26 && Menu == 34);

struct Card
{
    int item = -1, kind = 0, rack = 0;
    bool on = false;
};

struct State
{
    Mode mode = Hidden;
    int scope = 0, count = 0, selected = 0;
    uint32_t structure = 0, offered = 0;
    std::array<Card, kVisibleSlots> cards {};

    bool available (int type) const noexcept { return (offered & (1u << type)) != 0; }

    FxCell cell (int offset) const noexcept
    {
        if (mode == Hidden)
            return {};
        const int n = std::clamp (count, 0, kVisibleSlots);
        if (offset >= Select && offset < Select + n)
        {
            const auto& c = cards[static_cast<size_t> (offset - Select)];
            return { c.item, c.kind, kFxDial };
        }
        if (offset == Menu && mode == CanAdd)
            return { scope, offset, kFxDial };
        return {};
    }
};

class Bank
{
public:
    void suspend() noexcept { actions_.suspend(); }
    bool suspended() const noexcept { return actions_.suspended(); }
    void renewInputRevisions() noexcept { actions_.renewInputRevisions(); }

    void publish (const State& s, uint64_t preset, bool interactive = true) noexcept
    {
        if (! interactive)
            suspend();
        if (suspended())
            renewInputRevisions();
        if (structure_ != s.structure || preset_.load (std::memory_order_relaxed) != preset)
            actions_.invalidate();
        structure_ = s.structure;
        offered_.store (s.offered, std::memory_order_release);
        const int n = std::clamp (s.count, 0, kVisibleSlots);
        for (int i = 0; i < kVisibleSlots; ++i)
        {
            if (i < n)
            {
                const auto& c = s.cards[static_cast<size_t> (i)];
                cards_[i].store (c.kind | (c.rack << 5) | (c.on ? 1 << 9 : 0), std::memory_order_release);
            }
            else
            {
                cards_[i].store (0, std::memory_order_release);
            }
        }
        FxCell links[kHandles];
        for (int field = Select; field < kHandles; ++field)
            links[field] = s.cell (field);
        actions_.publish (s.mode, links, interactive);
        preset_.store (preset, std::memory_order_release);
        view_.store (s.mode | (n << 3) | (s.selected << 8), std::memory_order_release);
    }

    Card card (int slot) const noexcept
    {
        if (slot < 0 || slot >= count (view_.load (std::memory_order_acquire)))
            return {};
        const int bits = cards_[slot].load (std::memory_order_acquire);
        return { -1, bits & 31, (bits >> 5) & 15, ((bits >> 9) & 1) != 0 };
    }

    float value (int offset) const noexcept
    {
        const int view = view_.load (std::memory_order_acquire);
        const int n = count (view);
        const int sel = (view >> 8) & 31;
        if (offset == View)
            return static_cast<float> (view & 7) / (kModes - 1);
        if (offset == Count)
            return static_cast<float> (n) / kVisibleSlots;
        if (offset >= Select && offset < Select + kVisibleSlots)
        {
            const int slot = offset - Select;
            return slot < n && sel == slot + 1 ? 1.0f : 0.0f;
        }
        if (offset >= Power && offset < Power + kVisibleSlots)
        {
            const int slot = offset - Power;
            return slot < n && card (slot).on ? 1.0f : 0.0f;
        }
        if (offset >= Icon && offset < Icon + kVisibleSlots)
        {
            const int slot = offset - Icon;
            const int kind = slot < n ? std::clamp (card (slot).kind, 0, kIconLastFrame) : 0;
            return static_cast<float> (kind) / kIconLastFrame;
        }
        if (offset >= Selected && offset < Selected + kVisibleSlots)
        {
            const int slot = offset - Selected;
            return slot < n && sel == slot + 1 ? 1.0f : 0.0f;
        }
        return 0.0f;
    }

    void post (int field, float value, uint64_t preset) noexcept
    {
        if (suspended() || field < Select || preset_.load (std::memory_order_acquire) != preset)
            return;
        actions_.post (actions_.at (field), value);
    }

    /** A choice of the host list (the ADD EFFECT menu): survives the tab being left while the list is open (NativeCellBank::postList). */
    void postList (int field, float value, uint64_t preset) noexcept
    {
        if (field < Select || preset_.load (std::memory_order_acquire) != preset)
            return;
        actions_.postList (actions_.at (field), value);
    }

    uint32_t offered() const noexcept { return offered_.load (std::memory_order_acquire); }
    /** The published cell of one field (the choice list asks whether the ADD menu is bound). */
    NativeCellBank<kHandles>::Snapshot at (int field) const noexcept { return actions_.at (field); }

    bool take (int field, const State& expected, float& v) noexcept
    {
        const bool same = actions_.layout() == expected.mode && structure_ == expected.structure;
        return actions_.take (field, same ? expected.cell (field) : FxCell {}, v);
    }

    template <class Report>
    void poll (Report&& report)
    {
        const int view = view_.load (std::memory_order_acquire);
        const int n = count (view);
        const auto fieldReport = [&] (int field, bool always = false)
        {
            const auto link = actions_.at (field);
            const bool live = link.cell().target >= 0;
            if (live || always)
                report (field, value (field), live && actions_.needsReport (link));
            if (live)
                actions_.report (link);
        };
        for (int slot = 0; slot < kVisibleSlots; ++slot)
        {
            fieldReport (Select + slot, slot < n);
            report (Power + slot, value (Power + slot), false);
            report (Icon + slot, value (Icon + slot), false);
            report (Selected + slot, value (Selected + slot), false);
        }
        fieldReport (Menu);
        report (Count, value (Count), false);
        report (View, value (View), false);
    }

private:
    static int count (int view) noexcept { return std::clamp ((view >> 3) & 31, 0, kVisibleSlots); }
    NativeCellBank<kHandles> actions_;
    std::atomic<int> view_ {}, cards_[kVisibleSlots] {};
    std::atomic<uint32_t> offered_ {};
    std::atomic<uint64_t> preset_ {};
    // Observed solely by the overlay thread.
    uint32_t structure_ = 0;
};
}

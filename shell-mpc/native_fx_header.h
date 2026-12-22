// SynthyBoy - source-bound actions in the native FX editor header.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_fx_cells.h"
#include "synthyboy/fx_rack.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace synthyboy_mpc::nativeui::fxheader
{
enum Layout { Hidden = 0, EffectPanel = 1, SplitterLanes = 2, kLastLayout = 2 };
enum BandMode { NoBand, LowAndMid, AllBands, MidAndHigh };
static_assert (kItems == synthyboy::kNumFxSlots * 2);

struct State
{
    int item = -1;
    int kind = 0;
    int layout = Hidden;
    int rack = 0;
    int activeRack = 0;
    int band = 1;
    int bandMode = NoBand;
    int tab = 0;
    int panelCount = 1;
    bool powerOn = true;
    bool canMoveLeft = false;
    bool canMoveRight = false;
    bool inBand = false;
    bool hasSelection = false;
    bool choiceGate[kFxChoices] = {};
    const char* title = "";
    const char* path = "";
    const char* notice = "";
    const char* tabLabels[3] = { "", "", "" };

    bool permitsBand (int choice) const noexcept
    {
        return bandMode != NoBand && choice >= 0 && choice <= 2
            && (choice != 0 || bandMode != MidAndHigh) && (choice != 2 || bandMode != LowAndMid);
    }

    bool on() const noexcept { return powerOn; }
    bool hasNotice() const noexcept { return notice != nullptr && notice[0] != '\0'; }
    /** The top step of the `TabCount` handle. It is one above the largest tab count, so no tab gate of the skin opens on the top step of the handle: the host kept
        `RangedEnabling/3/3/4` closed at the value 1 (docs/dsp-knowledge/skin-host-behaviour.md, "Visibility gates"). */
    static constexpr int kTabCountTop = 4;
    int tabCount() const noexcept { return std::clamp (panelCount, 0, 3); }
    int tabIndex() const noexcept { return std::clamp (tab, 0, std::max (0, tabCount() - 1)); }
    int rackCount() const noexcept { return item >= 0 && item < 13 ? synthyboy::kNumFxRacks : synthyboy::kNumPoolRacks; }

    static constexpr int kGlobalTarget = kItems;
    static constexpr bool isInputAction (int field) noexcept
    {
        return field == Power || field == Rack || field == Page || field == Remove
            || field == MoveLeft || field == MoveRight || field == ActiveRack || field == ExitBand;
    }
    static constexpr bool isTextField (int field) noexcept
    {
        return field == Tab0Label || field == Tab1Label || field == Tab2Label
            || field == Title || field == Notice || field == BandPath;
    }
    static constexpr bool isChoiceField (int field) noexcept
    {
        return field == Choice0 || field == Choice1 || field == Choice2 || field == Choice3;
    }

    FxCell cell (int field) const noexcept
    {
        if (field == ActiveRack)
            return ! inBand ? FxCell { kGlobalTarget, kind, kFxDial } : FxCell {};
        if (field == ExitBand)
            return inBand ? FxCell { kGlobalTarget, kind, kFxDial } : FxCell {};
        if (! hasSelection || layout == Hidden || item < 0 || item >= kItems)
            return {};
        if (! isInputAction (field))
            return {};
        if (field == Page && tabCount() <= 1)
            return {};
        if (field == MoveLeft && ! canMoveLeft)
            return {};
        if (field == MoveRight && ! canMoveRight)
            return {};
        // Selection actions (Power, Remove, MoveLeft, MoveRight, Rack, Page) stay active even when bypassed (!on()).
        return { item, field == Page ? kind | (tabIndex() << 5) | (tabCount() << 7) : kind, kFxDial };
    }

    float value (int field) const noexcept
    {
        switch (field)
        {
            case Source: return hasSelection && item >= 0 ? static_cast<float> (item + 1) / kItems : 0.0f;
            case Layout: return static_cast<float> (std::clamp (layout, 0, static_cast<int> (kLastLayout))) / kLastLayout;
            case Power: return on() ? 1.0f : 0.0f;
            case Rack: return hasSelection && rackCount() > 1 ? static_cast<float> (std::clamp (rack, 0, rackCount() - 1)) / (rackCount() - 1) : 0.0f;
            case Page: return static_cast<float> (tabIndex()) / 2.0f;
            case CanMoveLeft: return canMoveLeft ? 1.0f : 0.0f;
            case CanMoveRight: return canMoveRight ? 1.0f : 0.0f;
            case ActiveRack: return static_cast<float> (std::clamp (activeRack, 0, 2)) / 2.0f;
            case InBand: return inBand ? 1.0f : 0.0f;
            case TabCount: return static_cast<float> (tabCount()) / kTabCountTop;
            case HasNotice: return hasNotice() ? 1.0f : 0.0f;
            case HasSelection: return hasSelection ? 1.0f : 0.0f;
            case ChoiceGate0: case ChoiceGate1: case ChoiceGate2: case ChoiceGate3:
                return choiceGate[field - ChoiceGate0] ? 1.0f : 0.0f;
            default: return 0.0f;
        }
    }
};

/** Single retargeted header for the FX tab and effect panel. Leaving the tab suspends
    writes while keeping display values and labels readable (page-load pattern rule 6). */
class Bank
{
public:
    void suspend() noexcept { suspended_.store (true, std::memory_order_release); }
    bool suspended() const noexcept { return suspended_.load (std::memory_order_relaxed); }
    void renewInputRevisions() noexcept { actions_.renewInputRevisions(); }

    void publish (State state, uint64_t preset, bool interactive = true) noexcept
    {
        if (! interactive)
            suspend();
        if (suspended_.load (std::memory_order_relaxed))
            renewInputRevisions();

        const char* const texts[kTextSlots] = {
            state.tabLabels[0], state.tabLabels[1], state.tabLabels[2],
            state.title, state.notice, state.path
        };
        labelsRevision_.fetch_add (1u, std::memory_order_acq_rel);
        bool anyChanged = false;
        for (int s = 0; s < kTextSlots; ++s)
        {
            const char* text = texts[s] != nullptr ? texts[s] : "";
            size_t i = 0;
            bool slotChanged = false;
            for (; i < kLabelSize - 1 && text[i] != '\0'; ++i)
                slotChanged |= labels_[s][i].exchange (text[i], std::memory_order_relaxed) != text[i];
            slotChanged |= labels_[s][i].exchange ('\0', std::memory_order_release) != '\0';
            if (slotChanged)
            {
                textNonEmpty_[s].store (text[0] != '\0', std::memory_order_relaxed);
                textRev_[s].fetch_add (1u, std::memory_order_release);
                anyChanged = true;
            }
            else
            {
                textNonEmpty_[s].store (text[0] != '\0', std::memory_order_relaxed);
            }
        }
        labelsRevision_.fetch_add (1u, std::memory_order_release);
        if (anyChanged)
            labelsChanged_.store (true, std::memory_order_release);

        if (preset_.load (std::memory_order_relaxed) != preset)
            actions_.invalidate();

        FxCell fields[kFields];
        for (int field = 0; field < kFields; ++field)
            fields[field] = state.cell (field);
        // Keep action bank layout = 1 so ActiveRack/ExitBand stay live even when selection is empty.
        actions_.publish (1, fields, interactive);
        state_.store (pack (state), std::memory_order_release);
        preset_.store (preset, std::memory_order_release);
        suspended_.store (! interactive, std::memory_order_release);
    }

    bool takeLabelsChanged() noexcept { return labelsChanged_.exchange (false, std::memory_order_acq_rel); }

    void label (int field, char* out, size_t cap) const noexcept
    {
        if (out == nullptr || cap == 0)
            return;
        out[0] = '\0';
        const int slot = textSlotOf (field);
        if (slot < 0)
            return;
        const auto revision = labelsRevision_.load (std::memory_order_acquire);
        if (revision & 1u)
            return;
        size_t i = 0;
        for (; i < std::min (cap - 1, kLabelSize - 1); ++i)
            if ((out[i] = labels_[slot][i].load (std::memory_order_acquire)) == '\0')
                break;
        out[i] = '\0';
        if (labelsRevision_.load (std::memory_order_acquire) != revision)
            out[0] = '\0';
    }

    float textValue (int field) const noexcept
    {
        const int slot = textSlotOf (field);
        if (slot < 0 || ! textNonEmpty_[slot].load (std::memory_order_acquire))
            return 0.0f;
        const uint32_t rev = textRev_[slot].load (std::memory_order_acquire);
        return rev == 0 ? 0.0f : static_cast<float> ((rev - 1u) % 250u + 1u) / 251.0f;
    }

    State state() const noexcept
    {
        const uint64_t s = state_.load (std::memory_order_acquire);
        State out;
        out.item = static_cast<int> (s & 63ull) - 1;
        out.kind = static_cast<int> ((s >> 6) & 31ull);
        out.layout = static_cast<int> ((s >> 11) & 3ull);
        out.rack = static_cast<int> ((s >> 13) & 15ull);
        out.activeRack = static_cast<int> ((s >> 17) & 3ull);
        out.band = static_cast<int> ((s >> 19) & 3ull) - 1;
        out.bandMode = static_cast<int> ((s >> 21) & 3ull);
        out.tab = static_cast<int> ((s >> 23) & 3ull);
        out.panelCount = static_cast<int> ((s >> 25) & 3ull);
        out.powerOn = ((s >> 27) & 1ull) != 0;
        out.canMoveLeft = ((s >> 28) & 1ull) != 0;
        out.canMoveRight = ((s >> 29) & 1ull) != 0;
        out.inBand = ((s >> 30) & 1ull) != 0;
        out.hasSelection = ((s >> 31) & 1ull) != 0;
        for (int i = 0; i < kFxChoices; ++i)
            out.choiceGate[i] = ((s >> (32 + i)) & 1ull) != 0;
        return out;
    }

    float value (int field) const noexcept
    {
        if (State::isTextField (field))
            return textValue (field);
        return state().value (field);
    }

    void post (int field, float value, uint64_t preset) noexcept
    {
        if (suspended_.load (std::memory_order_acquire) || preset_.load (std::memory_order_acquire) != preset || ! State::isInputAction (field))
            return;
        actions_.post (actions_.at (field), value);
    }

    /** A choice of the host list (the RACK dropdown): survives the tab being left while the list is open (NativeCellBank::postList). */
    void postList (int field, float value, uint64_t preset) noexcept
    {
        if (preset_.load (std::memory_order_acquire) != preset || ! State::isInputAction (field))
            return;
        actions_.postList (actions_.at (field), value);
    }

    bool take (int field, const State& expected, float& value) noexcept
    {
        if (! State::isInputAction (field))
            return false;
        const bool sameEditor = pack (state()) == pack (expected);
        return actions_.take (field, sameEditor ? expected.cell (field) : FxCell {}, value);
    }

    using Snapshot = NativeCellBank<kFields>::Snapshot;
    Snapshot at (int field) const noexcept { return actions_.at (field); }
    bool report (Snapshot link) noexcept { return actions_.report (link); }
    bool needsReport (Snapshot link) const noexcept { return actions_.needsReport (link); }

    /** Report every field in deterministic order before Source and Layout (no 0.0f blanking pulse). */
    template <class Report>
    void poll (Report&& reportValue)
    {
        const auto header = state();
        for (int field = Power; field < kFields; ++field)
        {
            if (State::isChoiceField (field))
                continue;
            const bool isAction = State::isInputAction (field);
            bool force = false;
            if (isAction)
            {
                const auto link = actions_.at (field);
                const auto cell = link.cell();
                const auto expected = header.cell (field);
                if (cell.target >= 0 && cell.target == expected.target && cell.source == expected.source)
                {
                    force = actions_.needsReport (link);
                    actions_.report (link);
                }
            }
            reportValue (field, value (field), force);
        }
        reportValue (Source, header.value (Source), false);
        reportValue (Layout, header.value (Layout), false);
    }

private:
    static constexpr int kTextSlots = 6;
    static constexpr int textSlotOf (int field) noexcept
    {
        switch (field)
        {
            case Tab0Label: return 0;
            case Tab1Label: return 1;
            case Tab2Label: return 2;
            case Title: return 3;
            case Notice: return 4;
            case BandPath: return 5;
            default: return -1;
        }
    }

    static uint64_t pack (const State& s) noexcept
    {
        uint64_t v = static_cast<uint64_t> (std::clamp (s.item, -1, kItems - 1) + 1)
            | (static_cast<uint64_t> (s.kind & 31) << 6)
            | (static_cast<uint64_t> (s.layout & 3) << 11)
            | (static_cast<uint64_t> (s.rack & 15) << 13)
            | (static_cast<uint64_t> (s.activeRack & 3) << 17)
            | (static_cast<uint64_t> (std::clamp (s.band, -1, 2) + 1) << 19)
            | (static_cast<uint64_t> (s.bandMode & 3) << 21)
            | (static_cast<uint64_t> (s.tab & 3) << 23)
            | (static_cast<uint64_t> (s.panelCount & 3) << 25)
            | (s.powerOn ? (1ull << 27) : 0ull)
            | (s.canMoveLeft ? (1ull << 28) : 0ull)
            | (s.canMoveRight ? (1ull << 29) : 0ull)
            | (s.inBand ? (1ull << 30) : 0ull)
            | (s.hasSelection ? (1ull << 31) : 0ull);
        for (int i = 0; i < kFxChoices; ++i)
            if (s.choiceGate[i])
                v |= (1ull << (32 + i));
        return v;
    }

    static constexpr size_t kLabelSize = 128;
    std::array<std::array<std::atomic<char>, kLabelSize>, kTextSlots> labels_ {};
    std::array<std::atomic<uint32_t>, kTextSlots> textRev_ {};
    std::array<std::atomic<bool>, kTextSlots> textNonEmpty_ {};
    std::atomic<bool> labelsChanged_ {};
    std::atomic<unsigned> labelsRevision_ {};
    std::atomic<uint64_t> state_ {};
    std::atomic<uint64_t> preset_ {};
    std::atomic<bool> suspended_ { false };
    NativeCellBank<kFields> actions_;
};
}

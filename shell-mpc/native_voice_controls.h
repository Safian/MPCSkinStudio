// SynthyBoy - native control context for the Voice step sequence.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_fx_cells.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace synthyboy_mpc::nativeui::voice
{
enum Field { kRow, kStep, kValue, kCount };
static_assert (kCount == kVoiceSequenceCount);
constexpr int kRows = 6, kSteps = 8;
constexpr const char* kNames[kCount] { "Voice Row List", "Voice Step Select", "Voice Step Value" };
constexpr const char* kRowNames[kRows] { "PAN", "DETUNE", "CUTOFF", "ENV", "MOD 1", "MOD 2" };

struct ViewState
{
    bool active = false;
    int row = 0, step = 0, target = -1;
    uint64_t preset = 0;

    FxCell cell (int field) const noexcept
    {
        if (! active)
            return {};
        switch (field)
        {
            case kRow: return { row, step, kFxDial };
            case kStep: return { step, row, kFxDial };
            case kValue: return { target, row * kSteps + step, kFxBipolar };
            default: return {};
        }
    }
};

/** One editor per plugin instance. A native write belongs to the reported
    binding, including its row, step and preset, until the overlay takes it. */
class Bank : public NativeCellBank<kCount>
{
public:
    Bank() noexcept
    {
        const auto* first = synthyboy::findParamByKey ("voicectl.s1.pan");
        display_.store ({static_cast<int16_t> (first ? first - synthyboy::paramTable() : -1), 0, 0});
    }

    // The host can paint the new tab before the overlay recognises it. Retain
    // the selection for readout only. Writes still need a live, reported link.
    FxCell displayCell (int field) const noexcept
    {
        const auto selected = display_.load (std::memory_order_relaxed);
        return ViewState {true, selected.row, selected.step, selected.target}.cell (field);
    }

    void cancelEdits() noexcept
    {
        suspend();
        for (auto& choice : listChoice_) choice.store (0, std::memory_order_release);
    }

    void publish (const ViewState& next) noexcept
    {
        if (next.active)
            display_.store ({static_cast<int16_t> (next.target), static_cast<uint8_t> (next.row),
                             static_cast<uint8_t> (next.step)}, std::memory_order_relaxed);
        if (next.preset != preset_)
        {
            invalidate();
            for (auto& choice : listChoice_)
                choice.store (0, std::memory_order_release);   // a row chosen for the previous preset is not applied to the new one
        }
        preset_ = next.preset;
        const FxCell cells[kCount] { next.cell (kRow), next.cell (kStep), next.cell (kValue) };
        NativeCellBank<kCount>::publish (next.active ? 1 : 0, cells);
    }

    /** A row of the list panel (nativeListPanel) chose the value of `field`. The list hides the page, so the tab is left and its links are zero while the row is tapped: the choice is kept
        here until the page takes it on its next update (`take`), whatever the link. */
    void postListChoice (int field, float value) noexcept
    {
        if (field < 0 || field >= kCount || ! std::isfinite (value))
            return;
        value = std::clamp (value, 0.0f, 1.0f);
        uint32_t bits;
        std::memcpy (&bits, &value, sizeof bits);
        listChoice_[field].store (kListChoiceSet | bits, std::memory_order_release);
    }

    bool take (const ViewState& expected, int field, float& value) noexcept
    {
        if (field >= 0 && field < kCount && expected.active && expected.preset == preset_)
            if (const uint64_t choice = listChoice_[field].exchange (0, std::memory_order_acq_rel); choice != 0)
            {
                const auto bits = static_cast<uint32_t> (choice);
                std::memcpy (&value, &bits, sizeof bits);
                return true;
            }
        const FxCell cell = expected.preset == preset_ ? expected.cell (field) : FxCell {};
        return NativeCellBank<kCount>::take (field, cell, value);
    }

private:
    struct Selection { int16_t target; uint8_t row, step; };
    static_assert (synthyboy::kMaxParams <= INT16_MAX);
    std::atomic<Selection> display_ {};
    static constexpr uint64_t kListChoiceSet = 1ull << 32;
    std::atomic<uint64_t> listChoice_[kCount] {};
    uint64_t preset_ = 0;  // overlay thread only
};
}

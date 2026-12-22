// SynthyBoy - native settings of the standalone oscillator detail pages.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_fx_cells.h"
#include "synthyboy/tuning.h"

#include <string_view>

namespace synthyboy_mpc::nativeui::oscdetail
{
enum Frame { Hidden, Root, RootSmall, Setup, Graph, GraphWithLoad, LastFrame = GraphWithLoad };
enum Kind { Empty, Uni, Bi, Toggle, Number, Choice, Action, Semitone, Snap, Phase, SnapRoot, SnapScale,
            RadioCurve, RadioSliceMode, RadioScanRange, RadioSpawnPattern, RadioSlicePlay, RadioDensityMode, RadioLengthMode,
            RadioSetup, RadioPitchMode, SnapHardware, GridNumber, LastKind = GridNumber };   // GridNumber: a Number field of a graph page; the skin shows it with the Uni dial
constexpr std::string_view kMenuSuffixes[] { "gran.density_sync", "gran.length_sync", "gran.window_shape", "gran.y_axis",
    "morph.type", "sample.fade_edges", "spec.flt_table", {}, {}, "spec.y_axis",
    {}, "sample.loop_mode", {}, {}, {} };
constexpr int kBaseMenus = 10, kExtraMenus = 5;
constexpr int kMenus = static_cast<int> (std::size (kMenuSuffixes)), kFirstMenuKind = LastKind + 1, kVisualKinds = Action + kMenus;
static_assert (kMenus == kBaseMenus + kExtraMenus);
constexpr int kColumns = 8, kRows = 4, kCells = kColumns * kRows;
constexpr int kSetupHardwareSlot = 31;
constexpr int kSetupSpreadPanelSlot = 17;   // Setup publishes the Voice Spread card gate in this grid slot.
constexpr int kBack = kCells, kLoad = kBack + 1;   // the fields after the grid cells: BACK and LOAD
constexpr int kRootLoad = kLoad + 1, kBindings = kRootLoad + 1;
// The handles: the view, the values, the kinds, the two navigation handles (back, load), the menus.
constexpr int kView = 0, kValue = 1, kKind = kValue + kCells;
constexpr int kNavigation = kKind + kCells, kMenusBase = kNavigation + 2, kHandles = kMenusBase + kBaseMenus;
static_assert (kHandles == kOscDetailHandles);
static_assert (kExtraMenus == kOscDetailExtraMenuCount && kBaseMenus == 10 && kMenusBase == 67);
constexpr int kLeft = 8, kWidth = 158, kHeight = 92, kTop = 172, kRowStep = 116;
constexpr int kGraphY = 68, kGraphHeight = 200;
constexpr int kBackX = 4, kBackY = 4, kBackW = 120, kBackH = 56;
constexpr int kLoadX = 490, kLoadY = 196, kLoadW = 300, kLoadH = 64;
// The multisample envelope page uses the component of the Env page (skin `oscMultiEnvFields` of `panel.skin_group_pages`: the group captions with their rules and the dial cells of the Env band), not the grid
// tiles. Its seven fields live in grid slots that have no tile; the Action kind of slot kEnvelopeBand is the gate of the band. kEnvelopeCells: the cell of each field in tab
// coordinates, the bounds of the skin table (scripts/tests/test_group_page.py compares the two).
constexpr int kEnvelopeBand = 28, kEnvelopeFit = 29, kEnvelopeGraphX = 8, kEnvelopeGraphHeight = 332;   // the graph: the rectangle of the Env page's graph (drawn by the plugin, frame included)
constexpr int kEnvelopeFitX = 1232, kEnvelopeFitY = 8, kEnvelopeFitSize = 40;   // the fit button (skin `Multi Env Fit` of oscNativeDetail, an Action in slot kEnvelopeFit): the envelope fills the graph again
constexpr int kEnvelopeFields[2][4] = { { 4, 12, 16, 20 }, { 24, 15, 27, -1 } };   // by Q group and place: ADSR (attack, decay, sustain, release), TIME (delay, hold, override)
struct EnvelopeCell { int field, x, y, w, h; };
constexpr EnvelopeCell kEnvelopeCells[] = { { 4, 14, 446, 114, 168 }, { 12, 132, 446, 114, 168 }, { 16, 250, 446, 114, 168 }, { 20, 368, 446, 114, 168 },
                                            { 24, 526, 446, 113, 168 }, { 15, 643, 446, 113, 168 }, { 27, 766, 502, 108, 56 } };

constexpr int pitchRadioIndex (int mode) noexcept { return mode >= 0 && mode <= 2 ? mode : 0; }
constexpr int slot (int column, int row) noexcept { return column * kRows + row; }
constexpr int kind (int code) noexcept
{
    if (code == Semitone || code == Phase) return Number;
    if (code == Snap || code == SnapHardware) return Toggle;
    if (code == GridNumber) return Uni;
    if (code == SnapRoot || code == SnapScale) return Choice;
    // The kinds sent to the skin use the Choice gate and the vacant menu gates.
    if (code == RadioCurve || code == RadioSetup || code == RadioPitchMode) return Choice;
    if (code == RadioSliceMode) return 14;
    if (code == RadioScanRange) return 15;
    if (code == RadioSpawnPattern) return 17;
    if (code == RadioSlicePlay) return 19;
    if (code == RadioDensityMode) return 20;
    if (code == RadioLengthMode) return 21;
    if (code >= kFirstMenuKind) return 1 + Action + code - kFirstMenuKind;
    return code;
}

namespace snap
{
enum Scale { Off = 0, Major = 1, NaturalMinor = 2, MajorPentatonic = 3, MinorPentatonic = 4, Custom = 5, kScales = 6 };
constexpr const char* kScaleNames[kScales] = { "Off", "Major", "Natural minor", "Major pentatonic", "Minor pentatonic", "Custom" };
constexpr const char* kRootNames[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
constexpr uint16_t kPresetMasks[] {
    0, synthyboy::tuning::kScalePitchMasks[1], synthyboy::tuning::kScalePitchMasks[2],
    synthyboy::tuning::kScalePitchMasks[10], synthyboy::tuning::kScalePitchMasks[11]
};

constexpr uint16_t rotateMask (uint16_t mask, int root) noexcept
{
    const int r = ((root % 12) + 12) % 12;
    return static_cast<uint16_t> (((mask << r) | (mask >> (12 - r))) & 0xfffu);
}

constexpr Scale matchScale (uint16_t bits, int& rootOut) noexcept
{
    const uint16_t m = bits & 0xfffu;
    if (m == 0)
        return Off;
    for (int pass = 0; pass < 13; ++pass)
    {
        const int r = pass == 0 ? (((rootOut % 12) + 12) % 12) : (pass - 1);
        for (int s = 1; s <= 4; ++s)
            if (rotateMask (kPresetMasks[s], r) == m)
            {
                rootOut = r;
                return static_cast<Scale> (s);
            }
    }
    return Custom;
}
}

/** The MIDI thread accumulates pitch-class parity, and Setup consumes it as one edit.
    Session changes invalidate in-flight MIDI events before they can affect another oscillator. */
class SnapInput
{
    static_assert (std::atomic<uint64_t>::is_always_lock_free, "MIDI note capture requires a lock-free session");

public:
    using Ticket = uint64_t;

    void bind (int target) noexcept
    {
        auto state = state_.load (std::memory_order_relaxed);
        while (targetOf (state) != target
               && ! state_.compare_exchange_weak (state, nextSession (state, target, false))) {}
    }

    bool armed (int target) const noexcept
    {
        const auto state = state_.load (std::memory_order_relaxed);
        return (state & kArmed) != 0 && targetOf (state) == target;
    }

    void arm (int target, bool on) noexcept
    {
        auto state = state_.load (std::memory_order_relaxed);
        while (target >= 0 && targetOf (state) == target && ((state & kArmed) != 0) != on
               && ! state_.compare_exchange_weak (state, nextSession (state, target, on))) {}
    }

    Ticket ticket() const noexcept
    {
        const auto state = state_.load (std::memory_order_relaxed);
        return (state & kArmed) != 0 ? state & ~kNotes : 0;
    }

    void noteOn (Ticket ticket, int note) noexcept
    {
        if (ticket == 0)
            return;
        auto state = state_.load (std::memory_order_relaxed);
        const uint64_t bit = uint64_t { 1 } << (note % 12);
        while ((state & ~kNotes) == ticket
               && ! state_.compare_exchange_weak (state, state ^ bit)) {}
    }

    uint16_t take (int target) noexcept
    {
        auto state = state_.load (std::memory_order_relaxed);
        while (targetOf (state) == target && (state & kNotes) != 0)
            if (state_.compare_exchange_weak (state, state & ~kNotes))
                return static_cast<uint16_t> (state & kNotes);
        return 0;
    }

private:
    static constexpr uint64_t kNotes = 0xfff, kArmed = 1u << 12;
    static constexpr int kTargetShift = 13, kEpochShift = 32;
    static constexpr int targetOf (uint64_t state) noexcept
    {
        return static_cast<int> (static_cast<uint32_t> (state) >> kTargetShift) - 1;
    }
    static constexpr uint64_t nextSession (uint64_t state, int target, bool on) noexcept
    {
        const auto epoch = ((state >> kEpochShift) + 1) << kEpochShift;
        return epoch | (static_cast<uint64_t> (target + 1) << kTargetShift) | (on ? kArmed : 0);
    }
    std::atomic<uint64_t> state_ { 0 };
};

struct State
{
    Frame frame = Hidden;
    int source = 0, page = 0, type = 0;
    uint64_t preset = 0;
    std::array<FxCell, kBindings> fields {};
    std::array<const char*, kBindings> labels {};
};

class Bank : public NativeCellBank<kBindings>
{
public:
    void suspend() noexcept
    {
        suspended_.store (true, std::memory_order_release);
        setMenu (-1);
        renewInputRevisions();
    }

    void publish (const State& next, bool interactive = true) noexcept
    {
        if (! interactive)
            suspended_.store (true, std::memory_order_release);
        if (suspended_.load (std::memory_order_relaxed))
            renewInputRevisions();
        if (next.frame == Hidden)
            setMenu (-1);
        if (source_ != next.source || page_ != next.page || type_ != next.type || preset_ != next.preset)
            invalidate();
        source_ = next.source;
        page_ = next.page;
        type_ = next.type;
        preset_ = next.preset;
        for (int i = 0; i < kBindings; ++i)
            names_[i].store (next.labels[i], std::memory_order_release);
        NativeCellBank<kBindings>::publish (next.frame, next.fields.data());
        announcedPreset_.store (next.preset, std::memory_order_release);
        suspended_.store (! interactive, std::memory_order_release);
    }

    bool suspended() const noexcept { return suspended_.load (std::memory_order_acquire); }

    const char* name (int i) const noexcept
    {
        return i >= 0 && i < kBindings ? names_[i].load (std::memory_order_acquire) : nullptr;
    }

    void post (Snapshot link, float value, uint64_t preset) noexcept
    {
        if (suspended_.load (std::memory_order_acquire))
            return;
        if (announcedPreset_.load (std::memory_order_acquire) == preset)
            NativeCellBank<kBindings>::post (link, value);
    }

    void setMenu (int menu) noexcept
    {
        if (menu_ == menu)
            return;
        menu_ = menu;
        for (int i = 0; i < kMenus; ++i)
            menus_[i].store (menu == -2 || menu == i ? domain (kFirstMenuKind + i).link : 0, std::memory_order_release);
    }

    void postMenu (int menu, float value, uint64_t preset) noexcept
    {
        if (suspended_.load (std::memory_order_acquire) || menu < 0 || menu >= kMenus)
            return;
        const auto snapshot = domain (kFirstMenuKind + menu);
        if (snapshot.link != 0 && menus_[menu].load (std::memory_order_acquire) == snapshot.link)
            post (snapshot, value, preset);
    }

    bool take (const State& expected, int field, float& value) noexcept
    {
        if (suspended_.load (std::memory_order_relaxed) || field < 0 || field >= kBindings)
            return false;
        const bool match = source_ == expected.source && page_ == expected.page && type_ == expected.type && preset_ == expected.preset;
        return NativeCellBank<kBindings>::take (field, match ? expected.fields[field] : FxCell {}, value);
    }

private:
    std::atomic<bool> suspended_ { true };
    int source_ = 0, page_ = 0, type_ = 0;
    uint64_t preset_ = 0;
    std::atomic<uint64_t> announcedPreset_ { 0 };
    std::array<std::atomic<const char*>, kBindings> names_ {};
    std::array<std::atomic<uint64_t>, kMenus> menus_ {};
    int menu_ = -1;
};
}

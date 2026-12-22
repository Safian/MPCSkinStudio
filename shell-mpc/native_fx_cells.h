// SynthyBoy - native FX controls, between the selected overlay editor and the VST skin.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_ui_params.h"
#include "synthyboy/params.h"
#include "synthyboy/filters/filter_types.h"

#include <cstdint>
#include <cstring>

namespace synthyboy_mpc::nativeui
{
struct ChoiceSlot
{
    int target = -1;        // engine parameter of the active effect, kBandTarget for Compressor BAND, or -1 if hidden
    int source = -1;        // canonical paramTable index (or -1)
    int kind = kFxHidden;   // fxDomainKind(...) or kFxDial for view-local BAND
    char label[24] = {};    // left-aligned dropdown caption ("ALGORITHM", "ROOM", "BAND", ...)
    static constexpr int kBandTarget = -2;
    bool isBand() const noexcept { return target == kBandTarget; }
    bool live() const noexcept { return kind != kFxHidden && (target >= 0 || isBand()); }
};

inline int fxSlotKind (int cellKind) noexcept
{
    switch (cellKind)
    {
        case kFxDial: return kFxSlotUniDial;
        case kFxBipolar: return kFxSlotBiDial;
        case kFxToggle: return kFxSlotToggle;
        default: return kFxSlotHidden;
    }
}

// Each slot refers to a canonical choice list. The right delay has a dedicated
// handle because the two divisions can be visible and editable simultaneously.
struct FxChoiceDomain { int id; const char* key; };
constexpr FxChoiceDomain kFxChoiceDomains[] = {
    { kFxModel, "fxfilter.model" },
    { kFxSync, "chorus.sync" }, { kFxSync, "delay.sync" }, { kFxSync, "flanger.sync" },
    { kFxSync, "phaser.sync" }, { kFxSync, "bode.sync" }, { kFxSync, "convolve.sync" },
    { kFxLongDivision, "chorus.division" }, { kFxLongDivision, "flanger.division" }, { kFxLongDivision, "phaser.division" },
    { kFxBands, "compressor.bands" },
    { kFxShortDivision, "delay.division" }, { kFxShortDivision, "bode.division" }, { kFxShortDivision, "convolve.division" },
    { kFxDelayRightDivision, "delay.division2" }, { kFxDelayStyle, "delay.style" },
    { kFxDistortion, "distortion.type" }, { kFxFilterOrder, "distortion.filter_order" },
    { kFxLowMode, "eq.low.mode" }, { kFxMidMode, "eq.mid.mode" }, { kFxHighMode, "eq.high.mode" },
    { kFxConvolveIr, "convolve.ir" }, { kFxCompressorMode, "compressor.limit" },
    { kFxReverbType, "reverb.type" }, { kFxReverbRoom, "reverb.room" },
    { kFxMid2Mode, "eq.mid2.mode" }, { kFxLaw, "eq.law" }, { kFxConvolveLaw, "convolve.law" },
    { kFxVoices, "chorus.voices" }, { kFxUnison, "hyperdim.unison" },
};

inline int fxDomainKind (const synthyboy::ParamInfo& source, int styleModel) noexcept
{
    if (std::strcmp (source.key, "fxfilter.style") == 0)
        return kFxFirstDomain + kFxStyleBase + std::clamp (styleModel, 0, kFxStyleModels - 1);
    for (const auto& domain : kFxChoiceDomains)
        if (std::strcmp (source.key, domain.key) == 0)
            return kFxFirstDomain + domain.id;
    return kFxHidden;
}

struct FxCell
{
    int target = -1;     // engine parameter of the actual selected instance
    int source = -1;     // canonical parameter format of the selected effect type
    int kind = kFxHidden;
};

inline int fxStyleModel (int kind) noexcept
{
    const int model = kind - kFxFirstDomain - kFxStyleBase;
    return model >= 0 && model < kFxStyleModels ? model : -1;
}

inline const synthyboy::ParamInfo* fxDomainSource (int domain) noexcept
{
    if (domain >= kFxStyleBase && domain < kFxDomains)
        return synthyboy::findParamByKey ("fxfilter.style");
    for (const auto& item : kFxChoiceDomains)
        if (item.id == domain)
            return synthyboy::findParamByKey (item.key);
    return nullptr;
}

inline float fxUiValue (const FxCell& cell, float engineNormalised) noexcept
{
    const int model = fxStyleModel (cell.kind);
    if (model < 0)
        return engineNormalised;
    const int last = synthyboy::filters::filterModelStyleCount (model) - 1;
    const auto& pi = synthyboy::paramTable()[cell.source];
    const float plain = synthyboy::fromNormalised (pi, engineNormalised);
    return last > 0 ? std::clamp (static_cast<float> (std::lround (plain)) / last, 0.0f, 1.0f) : 0.0f;
}

inline float fxEngineValue (const FxCell& cell, float hostNormalised) noexcept
{
    const auto& pi = synthyboy::paramTable()[cell.source];
    const int model = fxStyleModel (cell.kind);
    const float plain = model >= 0 ? std::round (hostNormalised * (synthyboy::filters::filterModelStyleCount (model) - 1))
                                  : synthyboy::fromNormalised (pi, hostNormalised);
    return synthyboy::toNormalised (pi, synthyboy::constrainValue (pi, plain));
}

inline bool fxCellProxy (int kind) noexcept { return kind == kFxDial || kind == kFxToggle || kind == kFxBipolar; }

/** One writer publishes the editor on the overlay thread. VST input is queued
    with the exact reported cell revision and can only be applied by that editor.
    Each bound value is atomically published with its canonical format and kind. */
template <int CellCount>
class NativeCellBank
{
public:
    struct Snapshot
    {
        uint64_t link = 0;
        int slot = -1;
        FxCell cell() const noexcept { return decode (static_cast<uint32_t> (link)); }
    };

    void suspend() noexcept { suspended_.store (true, std::memory_order_release); }
    bool suspended() const noexcept { return suspended_.load (std::memory_order_relaxed); }

    void publish (int layout, const FxCell* cells, bool interactive = true) noexcept
    {
        if (! interactive)
            suspend();
        if (suspended_.load (std::memory_order_relaxed))
            renewInputRevisions();
        if (layout_.exchange (layout, std::memory_order_relaxed) != layout)
            invalidate();
        for (int i = 0; i < CellCount; ++i)
        {
            const uint32_t code = layout > 0 && cells != nullptr ? encode (cells[i]) : 0u;
            const uint64_t old = links_[i].load (std::memory_order_relaxed);
            if (code != static_cast<uint32_t> (old))
                links_[i].store (next (old, code), std::memory_order_release);
        }
        suspended_.store (! interactive, std::memory_order_release);
    }

    void invalidate () noexcept
    {
        for (int i = 0; i < CellCount; ++i)
        {
            const uint64_t old = links_[i].load (std::memory_order_relaxed);
            links_[i].store (next (old, 0), std::memory_order_release);
        }
    }

    // A returning tab can reuse its display bindings while invalidating gestures from
    // the previous visit. An unreported binding still needs its normal first report.
    void renewInputRevisions() noexcept
    {
        for (int i = 0; i < CellCount; ++i)
        {
            auto old = links_[i].load (std::memory_order_relaxed);
            const auto renewed = next (old, static_cast<uint32_t> (old));
            links_[i].store (renewed, std::memory_order_release);
            reported_[i].compare_exchange_strong (old, renewed, std::memory_order_acq_rel);
        }
    }

    int layout() const noexcept { return layout_.load (std::memory_order_relaxed); }
    Snapshot at (int slot) const noexcept
    {
        return validSlot (slot) ? Snapshot { links_[slot].load (std::memory_order_acquire), slot } : Snapshot {};
    }
    Snapshot domain (int kind) const noexcept
    {
        for (int i = 0; i < CellCount; ++i)
        {
            const auto snapshot = at (i);
            if (snapshot.cell().kind == kind)
                return snapshot;
        }
        return {};
    }

    bool report (Snapshot current) noexcept
    {
        return validSlot (current.slot) && reported_[current.slot].exchange (current.link, std::memory_order_release) != current.link;
    }
    bool needsReport (Snapshot current) const noexcept
    {
        return validSlot (current.slot) && reported_[current.slot].load (std::memory_order_acquire) != current.link;
    }

    void post (Snapshot current, float value) noexcept
    {
        if (suspended_.load (std::memory_order_acquire))
            return;
        const FxCell cell = current.cell();
        const int model = fxStyleModel (cell.kind);
        if (! validSlot (current.slot) || cell.target < 0 || ! std::isfinite (value)
            || (model >= 0 && synthyboy::filters::filterModelStyleCount (model) <= 1)
            || reported_[current.slot].load (std::memory_order_acquire) != current.link)
            return;
        storePendingUnreported (current, value);
    }

    /** Queues `value` for an active binding that does not depend on prior host acknowledgement of `links_[slot]`. */
    void storePendingUnreported (Snapshot current, float value) noexcept
    {
        if (! validSlot (current.slot) || ! std::isfinite (value))
            return;
        value = std::clamp (value, 0.0f, 1.0f);
        uint32_t bits;
        std::memcpy (&bits, &value, sizeof bits);
        pending_[current.slot].store ((current.link & kRevisionMask) | bits, std::memory_order_release);
    }

    /** A row of the list panel (nativeListPanel) chose a value. The list hides the page, so the tab is left (the bank suspended, its input revisions renewed) before the page is updated again: the choice must survive both.
        It is kept until the next take of the slot, which applies it when the slot still holds the same binding (target, source, kind), whatever the revision or the suspension. */
    void postList (Snapshot current, float value) noexcept
    {
        const FxCell cell = current.cell();
        if (! validSlot (current.slot) || cell.target < 0 || ! std::isfinite (value))
            return;
        value = std::clamp (value, 0.0f, 1.0f);
        uint32_t bits;
        std::memcpy (&bits, &value, sizeof bits);
        listPending_[current.slot].store (kListSet | bits, std::memory_order_release);
    }

    bool take (int slot, const FxCell& expected, float& value) noexcept
    {
        if (! validSlot (slot))
            return false;
        if (const uint64_t list = listPending_[slot].exchange (0, std::memory_order_acq_rel); list != 0)
        {
            if (expected.target >= 0 && encode (expected) == static_cast<uint32_t> (at (slot).link))
            {
                const auto bits = static_cast<uint32_t> (list);
                std::memcpy (&value, &bits, sizeof bits);
                return true;
            }
        }
        if (suspended_.load (std::memory_order_relaxed))
            return false;
        const uint64_t pending = pending_[slot].exchange (0, std::memory_order_acq_rel);
        const auto active = at (slot);
        if (pending == 0 || expected.target < 0 || encode (expected) != static_cast<uint32_t> (active.link)
            || (pending & kRevisionMask) != (active.link & kRevisionMask))
            return false;
        const auto bits = static_cast<uint32_t> (pending);
        std::memcpy (&value, &bits, sizeof bits);
        return true;
    }

private:
    static bool validSlot (int slot) noexcept { return slot >= 0 && slot < CellCount; }
    static constexpr int kIndexBits = 13;
    static constexpr uint32_t kIndexMask = (1u << kIndexBits) - 1;
    static constexpr uint64_t kRevisionMask = 0xffffffff00000000ull;
    static constexpr uint64_t kListSet = 1ull << 32;
    static_assert (synthyboy::kMaxParams <= kIndexMask && kFxKindLast < 64);
    static uint32_t encode (const FxCell& cell) noexcept
    {
        if (cell.kind == kFxHidden || cell.target < 0 || cell.source < 0)
            return 0;
        return (static_cast<uint32_t> (cell.kind) << (2 * kIndexBits))
             | (static_cast<uint32_t> (cell.source + 1) << kIndexBits)
             | static_cast<uint32_t> (cell.target + 1);
    }
    static FxCell decode (uint32_t code) noexcept
    {
        return { static_cast<int> (code & kIndexMask) - 1,
                 static_cast<int> ((code >> kIndexBits) & kIndexMask) - 1,
                 static_cast<int> (code >> (2 * kIndexBits)) };
    }
    static uint64_t next (uint64_t old, uint32_t code) noexcept
    {
        return ((old & kRevisionMask) + (1ull << 32)) | code;
    }

    std::atomic<int> layout_ { 0 };
    std::atomic<bool> suspended_ { false };
    std::atomic<uint64_t> links_[CellCount] {}, reported_[CellCount] {}, pending_[CellCount] {}, listPending_[CellCount] {};
};
using FxCellBank = NativeCellBank<kFxSlotCount>;

/** Four retargeted left-column choice dropdowns (the fxheader Choice0 .. Choice3 handles). */
class FxChoiceBank
{
public:
    static constexpr int kBandSentinel = 8190;   // disjoint from 0 .. kMaxParams - 1, fits 13-bit kIndexMask (8191)
    static_assert (kBandSentinel >= static_cast<int> (synthyboy::kMaxParams) && kBandSentinel < 8191);
    using Snapshot = NativeCellBank<kFxChoices>::Snapshot;

    void suspend() noexcept { bank_.suspend(); }
    bool suspended() const noexcept { return bank_.suspended(); }
    void renewInputRevisions() noexcept { bank_.renewInputRevisions(); }

    void publish (const ChoiceSlot* slots, int count = kFxChoices, bool interactive = true) noexcept
    {
        FxCell cells[kFxChoices];
        labelRev_.fetch_add (1u, std::memory_order_acq_rel);
        for (int i = 0; i < kFxChoices; ++i)
        {
            const ChoiceSlot slot = slots != nullptr && i < count ? slots[i] : ChoiceSlot {};
            const char* text = slot.live() ? slot.label : "";
            size_t j = 0;
            for (; j < sizeof (slot.label) - 1 && text[j] != '\0'; ++j)
                labels_[i][j].store (text[j], std::memory_order_relaxed);
            labels_[i][j].store ('\0', std::memory_order_release);
            if (! slot.live())
                cells[i] = {};
            else if (slot.isBand())
                cells[i] = { kBandSentinel, kBandSentinel, kFxDial };
            else
                cells[i] = { slot.target, slot.source, slot.kind };
        }
        labelRev_.fetch_add (1u, std::memory_order_release);
        bank_.publish (1, cells, interactive);
    }

    Snapshot at (int index) const noexcept { return bank_.at (index); }
    bool report (Snapshot current) noexcept { return bank_.report (current); }
    bool needsReport (Snapshot current) const noexcept { return bank_.needsReport (current); }
    void post (Snapshot current, float value) noexcept { bank_.post (current, value); }
    void postList (Snapshot current, float value) noexcept { bank_.postList (current, value); }

    bool take (int index, const ChoiceSlot& expected, float& value) noexcept
    {
        if (! expected.live())
            return false;
        const FxCell cell = expected.isBand()
            ? FxCell { kBandSentinel, kBandSentinel, kFxDial }
            : FxCell { expected.target, expected.source, expected.kind };
        return bank_.take (index, cell, value);
    }

    void label (int index, char* out, size_t cap) const noexcept
    {
        if (out == nullptr || cap == 0)
            return;
        out[0] = '\0';
        if (index < 0 || index >= kFxChoices)
            return;
        const unsigned rev = labelRev_.load (std::memory_order_acquire);
        if (rev & 1u)
            return;
        size_t i = 0;
        for (; i < std::min (cap - 1, sizeof (ChoiceSlot::label) - 1); ++i)
            if ((out[i] = labels_[index][i].load (std::memory_order_acquire)) == '\0')
                break;
        out[i] = '\0';
        if (labelRev_.load (std::memory_order_acquire) != rev)
            out[0] = '\0';
    }

private:
    NativeCellBank<kFxChoices> bank_;
    std::array<std::array<std::atomic<char>, sizeof (ChoiceSlot::label)>, kFxChoices> labels_ {};
    std::atomic<unsigned> labelRev_ { 0 };
};
} // namespace synthyboy_mpc::nativeui

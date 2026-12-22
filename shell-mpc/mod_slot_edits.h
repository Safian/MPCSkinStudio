// SynthyBoy - generation-bound Mod Matrix content edits.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>
#include "synthyboy/content_state.h"
#include "synthyboy/modulation.h"

namespace synthyboy_mpc
{
/** Overlay posts, display applies, save projects. A pending edit stays visible until the committed snapshot is published.
    Multiple edits of a slot coalesce; a subsequent assignment never forgets the earlier curve reset. */
class ModSlotEdits
{
public:
    struct Edit
    {
        synthyboy::ContentExternalTarget target;
        unsigned project = 0;
        uint64_t generation = 0;
        bool clearCurves = false;
        uint64_t revision = 0;
    };
    using Batch = std::vector<Edit>;

    void post (Edit e)
    {
        if (e.target.slot < 0 || e.target.slot >= synthyboy::kNumModSlots)
            return;
        std::lock_guard<std::mutex> lock (mutex_);
        auto& pending = slots_[e.target.slot];
        if (pending && pending->generation > e.generation)
            return;
        if (pending && pending->generation == e.generation)
            e.clearCurves |= pending->clearCurves;
        e.revision = ++revision_;
        pending = std::move (e);
    }

    Batch snapshot (uint64_t generation) const
    {
        std::lock_guard<std::mutex> lock (mutex_);
        Batch batch;
        for (const auto& pending : slots_)
            if (pending && pending->generation == generation)
                batch.push_back (*pending);
        return batch;
    }

    bool pending (int slot, uint64_t generation) const
    {
        if (slot < 0 || slot >= synthyboy::kNumModSlots)
            return false;
        std::lock_guard<std::mutex> lock (mutex_);
        const auto& edit = slots_[slot];
        return edit && edit->generation == generation;
    }

    bool resetPending (int slot, uint64_t generation) const
    {
        if (slot < 0 || slot >= synthyboy::kNumModSlots)
            return false;
        std::lock_guard<std::mutex> lock (mutex_);
        const auto& edit = slots_[slot];
        return edit && edit->generation == generation && edit->clearCurves;
    }

    // Only acknowledge the exact applied revision, after publication. A newer edit remains pending.
    void acknowledge (const Batch& batch, uint64_t generation)
    {
        std::lock_guard<std::mutex> lock (mutex_);
        for (const auto& e : batch)
        {
            auto& pending = slots_[e.target.slot];
            if (pending && pending->revision == e.revision)
                pending.reset();
        }
        for (auto& pending : slots_)
            if (pending && pending->generation < generation)
                pending.reset();
    }

    template<class ReadCommitted>
    synthyboy::ContentExternalTarget target (int slot, uint64_t generation, ReadCommitted readCommitted) const
    {
        if (slot < 0 || slot >= synthyboy::kNumModSlots)
            return {};
        std::lock_guard<std::mutex> lock (mutex_);
        const auto& pending = slots_[slot];
        if (pending && pending->generation == generation)
            return pending->target;
        // The committed snapshot is read while holding the same mutex used to acknowledge publication.
        return readCommitted();
    }

    struct Changes { bool target = false, curves = false; };
    static Changes apply (synthyboy::StateContent& content, const Edit& e)
    {
        Changes result;
        const int slot = e.target.slot;
        if (slot < 0 || slot >= synthyboy::kNumModSlots)
            return result;
        auto& targets = content.externalTargets;
        const auto current = std::find_if (targets.begin(), targets.end(), [slot] (const auto& t) { return t.slot == slot; });
        if (e.target.valid() ? current == targets.end() || ! (*current == e.target) : current != targets.end())
        {
            targets.erase (std::remove_if (targets.begin(), targets.end(), [slot] (const auto& t) { return t.slot == slot; }), targets.end());
            if (e.target.valid())
                targets.push_back (e.target);
            result.target = true;
        }
        if (e.clearCurves)
        {
            auto& curves = content.modCurves;
            const auto before = curves.size();
            curves.erase (std::remove_if (curves.begin(), curves.end(), [slot] (const auto& c) { return c.slot == slot + 1; }), curves.end());
            result.curves = curves.size() != before;
        }
        return result;
    }

private:
    mutable std::mutex mutex_;
    std::array<std::optional<Edit>, synthyboy::kNumModSlots> slots_ {};
    uint64_t revision_ = 0;
};
}

// The revisions behind the MPC's UNDO / REDO of curve and shape edits (kContentUndoRev, 0..255): a fixed ring of {revision, content} slots.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
// The host keeps the history of the parameter and sets it back or forward; the plugin answers with the content stored for that revision.
// Threading: rev () may be read by any thread with no lock (the host's getParameter); every other member is called by one thread at a
// time (the caller holds its own mutex). A commit drops the redo branch: after an undo the next revision number is used again, and the
// slots stored after the current one must not answer for it. Tested by tests/run_content_undo_ring_test.sh.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace synthyboy_mpc
{
template <class Content, int Slots = 64>
class ContentUndoRing
{
    static_assert (Slots >= 2, "a ring needs the current revision and at least one more");

public:
    static constexpr int kSlots = Slots;

    int rev() const noexcept { return rev_.load (std::memory_order_acquire); }

    /** A loaded state: the history is gone, revision 0 holds `current`. */
    void reset (const Content& current)
    {
        for (Slot& s : slots_)
            s.rev = kEmpty;
        rev_.store (0, std::memory_order_release);
        store (0, current);
    }

    /** Gives the current revision its content if it has none (the first edit after construction). */
    void seed (const Content& current)
    {
        if (slotOf (rev()) == nullptr)
            store (rev(), current);
    }

    /** A finished edit: drops the redo branch, stores `after` as the next revision and returns its number. */
    int commit (const Content& after)
    {
        const int cur = rev();
        if (const Slot* at = slotOf (cur))
        {
            const std::uint64_t seq = at->seq;
            for (Slot& s : slots_)
                if (s.rev != kEmpty && s.seq > seq)
                    s.rev = kEmpty;
        }
        const int next = (cur + 1) & 0xFF;
        store (next, after);
        rev_.store (next, std::memory_order_release);
        return next;
    }

    const Content* find (int targetRev) const noexcept
    {
        const Slot* s = slotOf (targetRev);
        return s != nullptr ? &s->content : nullptr;
    }

    /** The host's undo / redo: false (nothing changes) if `targetRev` is the current revision or has no slot. */
    bool moveTo (int targetRev, Content& out)
    {
        const Slot* s = targetRev != rev() ? slotOf (targetRev) : nullptr;
        if (s == nullptr)
            return false;
        out = s->content;
        rev_.store (targetRev, std::memory_order_release);
        return true;
    }

private:
    static constexpr int kEmpty = -1;
    struct Slot
    {
        int rev = kEmpty;
        std::uint64_t seq = 0;
        Content content {};
    };

    /** The slot stored last for the revision (a revision number can be in two slots only until the commit that drops the older). */
    const Slot* slotOf (int r) const noexcept
    {
        const Slot* best = nullptr;
        if (r < 0 || r > 0xFF)
            return nullptr;
        for (const Slot& s : slots_)
            if (s.rev == r && (best == nullptr || s.seq > best->seq))
                best = &s;
        return best;
    }

    /** Into an empty slot if there is one, else over the slot stored first. */
    void store (int r, const Content& c)
    {
        Slot* to = &slots_[0];
        for (Slot& s : slots_)
        {
            if (s.rev == kEmpty)
            {
                to = &s;
                break;
            }
            if (s.seq < to->seq)
                to = &s;
        }
        to->rev = r;
        to->seq = ++seq_;
        to->content = c;
    }

    std::array<Slot, static_cast<std::size_t> (Slots)> slots_ {};
    std::uint64_t seq_ = 0;
    std::atomic<int> rev_ { 0 };
};
} // namespace synthyboy_mpc

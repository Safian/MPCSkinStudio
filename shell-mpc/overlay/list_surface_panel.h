// SynthyBoy - MPC overlay: the list container "panel" (the in-page list panel `nativeListPanel`).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Included at the end of controller.h (a friend of Controller): not a header of its own.

namespace synthyboy_mpc { namespace overlay {

/** An open list is a panel of the page itself (skin `nativeListPanel`): it covers the left marker and the instance picture of the page it is open on, the right marker stays. While a list is up the page on
    screen is the one whose right marker is read; any other picture means the tab changed (or the page left the screen): the list ends (list_end.h). The panel stays on screen for a few frames after the
    list ended (the host takes the gate 0 first): the page is covered then as well (`covering_`), its stack is not closed. */
class PanelSurface final : public ListSurface
{
public:
    listcontainer::Kind kind() const noexcept override { return listcontainer::Kind::panel; }
    double limitWait (double wait) const noexcept override { return wait; }

    /** The open list ends ("List Close" written by the host, a leaf row of a list the page owns, the tab changed: list_end.h): the page's own list is closed here, the display thread ends a choice list. */
    void service (Controller& c, double) override
    {
        if (! listend::take (listEndSeen_))
            return;
        std::lock_guard<std::mutex> g (c.mu_);
        closeOwnedListLocked (c);
    }

    bool beginCheck (Controller& c, const Detection& d, int view) override
    {
        listUp_ = false;
        if (c.current_ >= 0 && c.activeSlot_ >= 0)
        {
            std::lock_guard<std::mutex> g (c.mu_);
            if (const mpckit::IInstance* v = c.slots_.at (c.activeSlot_))
                listUp_ = v->nativeChoiceListOpen() || v->nativeScreenListOpen();
        }
        return view < 0 && (listUp_ || covering_) && d.readable && c.current_ >= 0 && c.activeSlot_ >= 0 && d.rightView == c.current_;
    }

    int assumedSlot (Controller& c, int) const override { return c.activeSlot(); }

    /** The list ends when the page under it is gone: the tab changed (another right marker), the page left the screen, or another page is whole on screen. The display thread ends a choice list and reports the
        gate 0 (the panel goes), the page's own list is closed by `service`; a covered page stays as it is. */
    bool afterCheck (Controller& c, const Detection& d, int, int, bool covered, double) override
    {
        if (listUp_ && d.readable && (c.rotationKnown() || ! c.rotationAmbiguous_) && ! covered
            && ! (d.view >= 0 && d.view == c.current_ && (d.slot == c.activeSlot_ || d.slot == kSlotUnknown)))
        {
            listend::request();
            ++tabCloses_;
        }
        covering_ = covered;
        return covered;   // the stack of the page the list is open on stays (a targets page of the Play page, ...)
    }

    int stackSlot (const Controller& c) const noexcept override { return c.activeSlot_; }
    bool keepsView (const Controller&, int, bool) const noexcept override { return false; }

    bool endedEdge() noexcept override
    {
        const bool ended = wasUp_ && ! listUp_;
        wasUp_ = listUp_;
        return ended;
    }

    bool coversPage() const noexcept override { return listUp_ || covering_; }

    /** An open list keeps its page running while our plane is off (the rows are the host's, the page is not drawn): one update of the view, then the opener flag of the instance is taken. */
    void serviceCovered (Controller& c, double nowMs) override
    {
        bool changed = false;
        if (! c.updateView (nowMs, changed))
            return;
        std::lock_guard<std::mutex> g (c.mu_);
        if (mpckit::IInstance* v = c.slots_.at (c.activeSlot_))
            v->clearNativeScreenListRequested();
    }

    bool serviceAbsent (Controller&, double) override { return false; }

    void status (std::ostream& out) const override { out << "\nlist_tab_closes: " << tabCloses_; }

private:
    /** The list the page on screen owns ends (a leaf row, a tap beside the drawer, the tab changed): the view closes it and the instance forgets the opener. The controller's lock is held. */
    static void closeOwnedListLocked (Controller& c)
    {
        if (c.current_ < 0 || c.activeSlot_ < 0)
            return;
        if (mpckit::IInstance* v = c.slots_.at (c.activeSlot_))
        {
            v->clearNativeScreenListRequested();
            if (c.viewSlot_[c.current_] == c.activeSlot_ && c.viewGeneration_[c.current_] == c.slots_.generation (c.activeSlot_))
                c.views_[static_cast<size_t> (c.current_)]->closeOwnedList (c.ui_[c.activeSlot_], *v);
        }
        c.needFrame_ = true;
    }

    bool listUp_ = false;                     // the instance of the page on screen reports an open list (a choice list or a list the page owns), read at the start of every check
    bool wasUp_ = false;                      // the last check's listUp_ (the edge brings our plane back)
    bool covering_ = false;                   // the last check read the page by its right marker only (the panel covers the left one): kept while the panel is still on screen after the list ended
    unsigned long long listEndSeen_ = 0;      // listend::count() already handled
    unsigned tabCloses_ = 0;                  // lists ended because the page under them changed or left
};

}} // namespace synthyboy_mpc::overlay

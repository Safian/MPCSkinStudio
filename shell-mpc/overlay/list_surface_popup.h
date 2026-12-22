// SynthyBoy - MPC overlay: the list container "popup" (the host's list popup `nativeListOverlay`).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Included at the end of controller.h (a friend of Controller): not a header of its own.

#include "../host_popup_close.h"

namespace synthyboy_mpc { namespace overlay {

/** An open list is the host's own popup: it blurs the primary framebuffer and takes the page's markers off the screen, no page is on screen while it is open. The popup of a list a screen view owns is followed
    here (`popupView_`: the page it was opened on is kept, its view keeps running); the host keeps the popup open after a row, so the end of a list (list_end.h: a leaf row of a view) is turned into ONE tap beside
    the drawer, injected into the touch screen's own node (host_popup_close.h). */
class PopupSurface final : public ListSurface
{
public:
    PopupSurface() { hostpopup::cancel(); }   // a request made before this controller existed belongs to no popup of its time

    listcontainer::Kind kind() const noexcept override { return listcontainer::Kind::popup; }

    double limitWait (double wait) const noexcept override
    {
        return popupTapDown_ || hostpopup::pending() ? std::min (wait, Controller::kMinFrameGapMs) : wait;   // a closing tap is taken, or is held: the next step (the loop's shortest) releases it
    }

    /** Closes the host's list popup after a leaf row was applied (host_popup_close.h): one tap beside the drawer injected into the touch screen's own node. A due request is acted on only while NO page of ours is
        on screen (the popup hides it); with our page on screen the popup is closed already and the request is dropped: a tap is never injected onto a page. The release of the tap comes in a later step, about
        step after the press (no sleeping, no thread, no hold time). A list a view owns ends with `listend::request()` (the views do not know the container): here that becomes the close request. */
    void service (Controller& c, double) override
    {
        if (listend::take (listEndSeen_))
            hostpopup::requestClose();
        const long long now = hostpopup::steadyMs();
        if (popupTapDown_)
        {
            if (c.touchIn_ != nullptr)
                c.touchIn_->injectTapUp();
            popupTapDown_ = false;
            return;
        }
        if (! hostpopup::takeDue (now))
            return;
        if (c.touchIn_ == nullptr || c.touchEligible())
            return;   // our page is on screen: the popup is closed already (or nothing can be injected)
        c.touchIn_->configure (c.presenter_.panelWidth(), c.presenter_.panelHeight(), c.rotation_);
        int tapX = 0, tapY = 0;
        hostpopup::tapPoint (c.presenter_.panelWidth(), c.presenter_.panelHeight(), c.rotation_, tapX, tapY);
        if (c.touchIn_->injectTapDown (tapX, tapY))
        {
            popupTapDown_ = true;
            ++popupCloseTaps_;
        }
    }

    bool beginCheck (Controller&, const Detection&, int) override { return false; }

    /** While a list popup of the host is open the page's markers are gone and no instance is active; when it closes over a full screen page (a targets page), that page is the popup's instance's. */
    int assumedSlot (Controller& c, int view) const override { return c.activeSlot() >= 0 ? c.activeSlot() : (popupView_ == view ? popupSlot_ : -1); }

    bool afterCheck (Controller& c, const Detection&, int view, int slot, bool, double nowMs) override
    {
        bool holdPopupStack = false;
        std::lock_guard<std::mutex> g (c.mu_);
        const int candView = popupView_ >= 0 ? popupView_ : c.current_;
        const int candSlot = popupView_ >= 0 ? popupSlot_ : c.activeSlot();
        if (view < 0)
        {
            if (candView >= 0 && candSlot >= 0 && c.isUiPage (candView))
            {
                if (mpckit::IInstance* v = c.slots_.at (candSlot); v != nullptr && v->nativeScreenListOpen())
                {
                    if (popupView_ < 0)
                    {
                        popupView_ = candView;
                        popupSlot_ = candSlot;
                        popupOpenedAtMs_ = nowMs;
                    }
                    popupMarkersLost_ = true;
                    holdPopupStack = true;
                }
            }
            if (! holdPopupStack && popupView_ >= 0)
                closePopupListLocked (c);
        }
        else
        {
            if (popupView_ >= 0)
            {
                const mpckit::IInstance* pv = c.slots_.at (popupSlot_);
                if (popupMarkersLost_ || pv == nullptr || ! pv->nativeScreenListOpen()
                    || popupView_ != view || popupSlot_ != slot
                    || (nowMs - popupOpenedAtMs_ >= listcontainer::kPopupOpenGuardMs))
                    closePopupListLocked (c);
            }
            if (popupView_ < 0 && slot >= 0 && c.isUiPage (view))
            {
                if (const mpckit::IInstance* v = c.slots_.at (slot); v != nullptr && v->nativeScreenListOpen())
                {
                    popupView_ = view;
                    popupSlot_ = slot;
                    popupOpenedAtMs_ = nowMs;
                    popupMarkersLost_ = false;
                }
            }
        }
        return holdPopupStack;
    }

    int stackSlot (const Controller&) const noexcept override { return popupSlot_; }

    bool keepsView (const Controller& c, int view, bool holdStack) const noexcept override
    {
        return view < 0 && holdStack && popupView_ == c.current_ && popupSlot_ == c.activeSlot_;   // the view stays: the host popup is over it
    }

    bool endedEdge() noexcept override { return false; }
    bool coversPage() const noexcept override { return false; }
    void serviceCovered (Controller&, double) override {}

    /** No page is on screen and a list popup of a view is open: the page keeps running (its rows are published), until the popup closes. */
    bool serviceAbsent (Controller& c, double nowMs) override
    {
        if (popupView_ < 0)
            return false;
        pumpPopupList (c, nowMs);
        return true;
    }

    void status (std::ostream& out) const override { out << "\npopup_close_taps: " << popupCloseTaps_; }

private:
    void closePopupListLocked (Controller& c)
    {
        if (popupView_ < 0)
            return;
        if (popupSlot_ >= 0)
        {
            if (mpckit::IInstance* v = c.slots_.at (popupSlot_))
            {
                v->clearNativeScreenListRequested();
                if (c.viewSlot_[popupView_] == popupSlot_ && c.viewGeneration_[popupView_] == c.slots_.generation (popupSlot_))
                    c.views_[static_cast<size_t> (popupView_)]->closeOwnedList (c.ui_[popupSlot_], *v);
            }
        }
        popupView_ = -1;
        popupSlot_ = -1;
        popupOpenedAtMs_ = 0.0;
        popupMarkersLost_ = false;
        c.needFrame_ = true;
    }

    void pumpPopupList (Controller& c, double nowMs)
    {
        std::lock_guard<std::mutex> g (c.mu_);
        if (popupView_ < 0 || popupSlot_ < 0)
            return;
        mpckit::IInstance* v = c.slots_.at (popupSlot_);
        if (v == nullptr)
        {
            closePopupListLocked (c);
            return;
        }
        if (c.isUiPage (popupView_))
            c.ensureUiPage (popupSlot_, popupView_);
        IView& view = *c.views_[static_cast<size_t> (popupView_)];
        const size_t liveBytes = c.factory_.liveBytes();
        const bool haveLive = liveBytes > 0 && v->readLive (c.liveBuf_.data(), liveBytes);
        ViewInput in;
        in.instance = v;
        in.live = haveLive ? c.liveBuf_.data() : nullptr;
        const int base = c.targetBase_[popupView_];
        in.targets = haveLive ? c.factory_.viewTargets (c.liveBuf_.data(), base, c.targetCount_[popupView_]) : nullptr;
        in.nowMs = nowMs;
        in.rotation = c.rotation_;
        in.panelEdgeX = c.keyEdge_;
        in.io = v;
        in.ui = &c.ui_[popupSlot_];
        view.update (in);
        v->clearNativeScreenListRequested();
        if (! v->nativeScreenListOpen())
            closePopupListLocked (c);
    }

    int popupView_ = -1, popupSlot_ = -1;
    double popupOpenedAtMs_ = 0.0;
    bool popupMarkersLost_ = false;
    bool popupTapDown_ = false;          // the tap that closes the host's list popup is down (released by `service`)
    unsigned popupCloseTaps_ = 0;
    unsigned long long listEndSeen_ = 0; // listend::count() already handled
};

}} // namespace synthyboy_mpc::overlay

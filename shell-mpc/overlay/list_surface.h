// SynthyBoy - MPC overlay: what the controller does about an open list, per list container (panel | popup).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>
#include <ostream>

#include "../list_container.h"
#include "page_detector.h"

namespace synthyboy_mpc { namespace overlay {

class Controller;

/** The list container of the overlay controller (shell-mpc/list_container.h): ONE object chosen when the controller is made, from the token `list.container`. The controller calls these hooks at fixed
    places of its step and never asks which container it is. `PanelSurface` (list_surface_panel.h): the list is a panel of the page, it covers the left marker, the page is read by its right marker, the list ends
    when the plugin reports the gate 0. `PopupSurface` (list_surface_popup.h): the list is the host's popup, it takes the page's markers off the screen, the popup is closed by one injected tap. The
    implementations are friends of the Controller and live in their own headers, included at the end of controller.h. */
class ListSurface
{
public:
    virtual ~ListSurface() = default;
    virtual listcontainer::Kind kind() const noexcept = 0;

    /** The longest the controller may sleep before its next step: a closing tap that waits for its time, or is held, wants the next step. */
    virtual double limitWait (double wait) const noexcept = 0;
    /** The first thing of a step (after the touch was read): the end of a list is acted on, a closing tap is released. */
    virtual void service (Controller& c, double nowMs) = 0;
    /** The start of a page check: reads whether a list is up. True: the page is COVERED by the list (its picture is not read, the page that was on screen is still there). */
    virtual bool beginCheck (Controller& c, const Detection& d, int view) = 0;
    /** The slot the page is assumed to belong to when its instance picture is not readable. */
    virtual int assumedSlot (Controller& c, int view) const = 0;
    /** After the view and the slot of the check were decided: the list that lost its page ends, the popup is followed. True: the stack of the page the list is open on stays (`stackSlot`). */
    virtual bool afterCheck (Controller& c, const Detection& d, int view, int slot, bool covered, double nowMs) = 0;
    virtual int stackSlot (const Controller& c) const noexcept = 0;
    /** The view that went off the screen is kept (not hidden): the host popup is over it. */
    virtual bool keepsView (const Controller& c, int view, bool holdStack) const noexcept = 0;
    /** True once when an open list has ended: our plane comes back. */
    virtual bool endedEdge() noexcept = 0;
    /** The list is on screen over the page: our plane stays off and the touches are the host's. */
    virtual bool coversPage() const noexcept = 0;
    /** An open list keeps its page running while the page is covered. */
    virtual void serviceCovered (Controller& c, double nowMs) = 0;
    /** No page is on screen but a popup list is open: its page keeps running. True: the step is done. */
    virtual bool serviceAbsent (Controller& c, double nowMs) = 0;
    /** The status file lines of this container. */
    virtual void status (std::ostream& out) const = 0;
};

inline std::unique_ptr<ListSurface> makeListSurface (listcontainer::Kind kind);

}} // namespace synthyboy_mpc::overlay

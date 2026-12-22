// SynthyBoy - MPC: the list container (the in-page panel or the host popup), chosen once at start.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstring>

#include "host_popup_close.h"
#include "list_end.h"

/** Every list of the plugin (choice lists and the lists a screen view owns) is shown in ONE container, chosen by the token `list.container` of Content/sizes.json ("panel" | "popup"; the skin of the package
    carries the same container, `scripts/validate_synthyboy_skin.py` checks the pair):
      - panel: the list is part of the page (skin `nativeListPanel`, gated on "Choice List Open"); the plugin ends it by writing the gate back to 0 (list_end.h); the page under it is read by its right marker.
      - popup: the host's own popup (skin `nativeListOverlay`, a `MenuOverlay` opened by `Show Overlay`); the host keeps it open after a row, so the overlay controller injects one tap beside the drawer
        (host_popup_close.h); its end is seen by the page markers returning.
    The theme loader selects the container once, before any instance or overlay thread starts (`select`); everything else asks `ListContainer::current()`. Shared row, title and model code (ChoiceList, the rows, the
    cell banks) is the same in both: only open, close and "is the list on screen" differ, and those differences live behind this interface and `overlay/list_surface.h` (no `#ifdef`, no scattered checks). */
namespace synthyboy_mpc { namespace listcontainer {

enum class Kind { panel, popup };

/** Why a choice list session ended (diagnostics of the overlay status file, `kReasonNames`). */
enum CloseReason { kCloseNone, kClosePreset, kCloseScreen, kCloseMarkers, kCloseGuard, kCloseApply, kClosePlugin };
inline constexpr const char* kReasonNames[] = { "none", "preset", "screen", "markers", "guard", "apply", "plugin" };

/** Guard between the opener write and the host blurring the primary framebuffer for its popup (docs/dsp-knowledge/mpc-display.md: about 7.5 x the longest measured commit gap of 198.4 ms). */
inline constexpr double kPopupOpenGuardMs = 1500.0;

/** What the display thread keeps per open choice list session (display thread only). */
struct SessionWatch
{
    double openedAtMs = 0.0;     // when the session opened (the popup open guard)
    bool popupSeen = false;      // true once the page markers went off while the session is open (the host popup is on screen)
};

/** Parses the token value. false: neither "panel" nor "popup". */
inline bool parse (const char* text, Kind& out) noexcept
{
    if (text == nullptr)
        return false;
    if (std::strcmp (text, "panel") == 0)
    {
        out = Kind::panel;
        return true;
    }
    if (std::strcmp (text, "popup") == 0)
    {
        out = Kind::popup;
        return true;
    }
    return false;
}

/** The plugin side of a container. Stateless: what the display thread needs to keep is a `SessionWatch` of the instance. Both containers are static objects. */
class ListContainer
{
public:
    virtual ~ListContainer() = default;
    virtual Kind kind() const noexcept = 0;
    virtual const char* name() const noexcept = 0;

    /** The host name of "Choice List Open" (a popup shows it as its title bar, the panel never shows it). */
    virtual const char* gateName() const noexcept = 0;
    /** The highest integer of "Choice List Open": a popup's gate has three steps (the host closes its popup at a tap beside it only for a handle that has replacementStrings), the panel's two. */
    virtual int gateMaxInteger() const noexcept = 0;
    /** The value of "Choice List Open": `choiceListOpen` = a choice list session is open, `viewListUp` = a list a screen view owns is up. */
    virtual float gateValue (bool choiceListOpen, bool viewListUp) const noexcept = 0;
    /** The skin binds "List Close" and "List Title" (the panel's scrim and title); the plugin keeps them up only then. */
    virtual bool bindsPanelHandles() const noexcept = 0;

    /** True once per list end the container wants the display thread to act on (`seen`: the display thread's last count): the panel takes the end of list_end.h (a view's leaf row, "List Close", the tab
        change), the popup never (its end is the host popup closing). */
    virtual bool takeEnd (unsigned long long& seen) const noexcept = 0;
    /** The session just opened (display thread). */
    virtual void sessionOpened (SessionWatch& watch, bool reporting, int screen, double nowMs) const noexcept = 0;
    /** kCloseNone, or why the open session ends by what is on screen (display thread, every poll): the popup by the page markers (gone, then back; or never gone within the guard time), the panel never. */
    virtual int endedByScreen (SessionWatch& watch, bool reporting, int screen, double nowMs) const noexcept = 0;
    /** A leaf row of a choice list was applied: the popup asks for its host popup to be closed (host_popup_close.h). */
    virtual void leafApplied() const noexcept = 0;
    /** The session ends on the display thread right after a leaf row (the panel); the popup's session ends when its markers come back. */
    virtual bool endsSessionOnLeaf() const noexcept = 0;

    static const ListContainer& of (Kind kind) noexcept;
    static const ListContainer& current() noexcept;
};

inline std::atomic<Kind>& chosen() noexcept
{
    static std::atomic<Kind> kind { Kind::popup };   // the committed default token; a host test that never loads a theme runs the popup
    return kind;
}

/** Selects the container of this process (once, by the theme loader, before any instance or overlay starts). */
inline void select (Kind kind) noexcept { chosen().store (kind, std::memory_order_release); }
inline Kind kind() noexcept { return chosen().load (std::memory_order_acquire); }

class PanelContainer final : public ListContainer
{
public:
    Kind kind() const noexcept override { return Kind::panel; }
    const char* name() const noexcept override { return "panel"; }
    const char* gateName() const noexcept override { return "List Open"; }
    int gateMaxInteger() const noexcept override { return 1; }
    float gateValue (bool choiceListOpen, bool viewListUp) const noexcept override { return choiceListOpen || viewListUp ? 1.0f : 0.0f; }   // a list a view owns shows the panel too
    bool bindsPanelHandles() const noexcept override { return true; }
    bool takeEnd (unsigned long long& seen) const noexcept override { return listend::take (seen); }
    void sessionOpened (SessionWatch& watch, bool, int, double) const noexcept override { watch = SessionWatch {}; }
    int endedByScreen (SessionWatch&, bool, int, double) const noexcept override { return kCloseNone; }
    void leafApplied() const noexcept override {}
    bool endsSessionOnLeaf() const noexcept override { return true; }
};

class PopupContainer final : public ListContainer
{
public:
    Kind kind() const noexcept override { return Kind::popup; }
    const char* name() const noexcept override { return "popup"; }
    const char* gateName() const noexcept override { return "Select"; }   // the host draws this name in the title bar of the list popup (its MenuOverlay is bound to this handle)
    int gateMaxInteger() const noexcept override { return 2; }
    float gateValue (bool choiceListOpen, bool) const noexcept override { return choiceListOpen ? 1.0f : 0.0f; }
    bool bindsPanelHandles() const noexcept override { return false; }
    bool takeEnd (unsigned long long&) const noexcept override { return false; }
    void sessionOpened (SessionWatch& watch, bool reporting, int screen, double nowMs) const noexcept override
    {
        watch.openedAtMs = nowMs;
        watch.popupSeen = reporting && screen < 0;
    }
    int endedByScreen (SessionWatch& watch, bool reporting, int screen, double nowMs) const noexcept override
    {
        if (! reporting)
            return kCloseNone;
        if (screen < 0)
        {
            watch.popupSeen = true;   // the host popup obscured the page markers
            return kCloseNone;
        }
        if (watch.popupSeen)
            return kCloseMarkers;   // the markers returned after the popup closed
        if (nowMs - watch.openedAtMs >= kPopupOpenGuardMs)
            return kCloseGuard;     // the popup never appeared before the guard timeout
        return kCloseNone;
    }
    void leafApplied() const noexcept override { hostpopup::requestClose(); }
    bool endsSessionOnLeaf() const noexcept override { return false; }
};

inline const ListContainer& ListContainer::of (Kind kind) noexcept
{
    static const PanelContainer panel;
    static const PopupContainer popup;
    return kind == Kind::popup ? static_cast<const ListContainer&> (popup) : static_cast<const ListContainer&> (panel);
}

inline const ListContainer& ListContainer::current() noexcept { return of (chosen().load (std::memory_order_acquire)); }

}} // namespace synthyboy_mpc::listcontainer

// SynthyBoy - MPC: closing the host's list popup (nativeListOverlay) after a final row was applied.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <chrono>

/** The host keeps a list popup (nativeListOverlay) open after a row was tapped; it closes when a tap lands beside the drawer.: every LEAF row closes the popup. The place that
    applies a leaf row calls requestClose() (any thread); the overlay controller asks takeDue() every step and, when it is due and no page of ours is on screen, injects ONE tap beside the drawer into the
    touch screen's evdev node (overlay/touch_linux.h injectTapDown / injectTapUp). Header only, one atomic: no lock, nothing allocated, never blocks the display or the audio thread. */
namespace synthyboy_mpc { namespace hostpopup {

/** Width in upright UI pixels of the host's list drawer: the rows the plugin gives the popup are 426 px wide (skin component `nativeListRow_426x62`, docs/dsp-knowledge/skin-host-behaviour.md "Who draws the
    names": x 0..426), the drawer is on the left side. The host closes the popup only at a tap beside it (same page, "the popup container"; SDK ui-reference.md has no close for a plugin). */
inline constexpr int kDrawerWidth = 426;

/** The point of the closing tap in upright UI pixels, from the panel size and its rotation: the middle of the screen strip to the right of the drawer (no fixed pixel: it follows the screen the device reports). */
inline void tapPoint (int panelW, int panelH, int rotation, int& x, int& y) noexcept
{
    const bool turned = rotation == 90 || rotation == 270;   // the upright screen is panelH wide for 90 / 270 degrees (touch_decoder.h mapUiToPanel)
    const int uprightW = turned ? panelH : panelW;
    const int uprightH = turned ? panelW : panelH;
    x = (kDrawerWidth + uprightW) / 2;
    y = uprightH / 2;
}

/** Milliseconds on the steady clock. */
inline long long steadyMs() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** The time of the pending request, -1: none. */
inline std::atomic<long long>& requestAt() noexcept
{
    static std::atomic<long long> at { -1 };
    return at;
}

/** A leaf row of a host list was applied: the popup is to be closed. Any thread. The row is applied inside the host's own call, so the host has taken its value when this is called; the controller
    closes the popup on its next step. A second call before the first is taken renews the request. */
inline void requestClose (long long nowMs) noexcept { requestAt().store (nowMs, std::memory_order_release); }
inline void requestClose() noexcept { requestClose (steadyMs()); }

/** A request waits (due or not). */
inline bool pending() noexcept { return requestAt().load (std::memory_order_acquire) >= 0; }

/** True ONCE for a pending request, from the next controller step on (the request waits for no time of its own: a request made while the controller did not run is dropped by cancel () when the controller is built). */
inline bool takeDue (long long nowMs) noexcept
{
    std::atomic<long long>& at = requestAt();
    long long r = at.load (std::memory_order_acquire);
    if (r < 0)
        return false;
    if (nowMs < r)
        return false;   // a clock that went back
    return at.compare_exchange_strong (r, -1, std::memory_order_acq_rel);   // false: renewed meanwhile, not ours to take
}

/** Forgets a pending request (the popup is closed already: our page is on screen). */
inline void cancel() noexcept { requestAt().store (-1, std::memory_order_release); }

}} // namespace synthyboy_mpc::hostpopup

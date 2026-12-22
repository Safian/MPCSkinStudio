// SynthyBoy - MPC overlay: the interface of a view. A view is a region of one tab (overlay_layout.json) with a data source and a draw function. The controller owns one
// object per view of the layout, shows at most one of them (the one whose marker pair is on screen) and calls update () / render () of that one only.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <ostream>

#include "../kit/instance.h"
#include "drm_interfaces.h"
#include "gpu/scene.h"
#include "touch_decoder.h"
#include "ui_stack.h"

namespace synthyboy_mpc { namespace overlay {

/** What a view gets for one update (everything is valid for the call only). The instance is the kit's generic interface (mpckit::IInstance); the views of SynthyBoy know theirs is an IInstanceView and
    cast it (view_cast.h: instanceOf, ioOf, liveOf). */
struct ViewInput
{
    const mpckit::IInstance* instance = nullptr;
    const void* live = nullptr;                    // the plugin's live block (IInstance::readLive; SynthyBoy: synthyboy::LiveValues), opaque here; null: the engine has written nothing yet
    const float* targets = nullptr;                // the readout values of this view's targets (null with `live`), in the order of IView::targets ()
    double nowMs = 0.0;
    int rotation = 90;
    int panelEdgeX = 1280;                         // the x the picture is cut at: right of it the host shows through (its Q-Link panel, which slides in and out; panel_key.h); 1280: nothing of the host over the tab
    mpckit::IInstance* io = nullptr;               // the same instance, writable: the overlay pages write parameters through it (null in a test that has none)
    UiStack* ui = nullptr;                         // the instance's page stack, guarded by the controller. Native page actions use the same stack as overlay touch.
    bool holdAnimation = false;                    // true while waking from static rest: freeze view switch timers so first GPU frame matches static frame
    bool standbyNativeBackground = false;         // confirmed native background on the same page before the host dimmed it
};

/** Scoped static region on a page that can safely rest inside the host's primary framebuffers while settled. */
struct StaticTransferSpec
{
    static constexpr int kMaxExcludes = 8;
    bool eligible = false;
    bool settled = false;
    Rect region {};
    Rect excludes[kMaxExcludes] {};
    int numExcludes = 0;
    uint32_t contentKey = 0;
    const char* waitReason = "no static plot";
};

/** Per view counters of the status file. */
struct ViewCounters
{
    unsigned long updates = 0, changes = 0, recomputes = 0;
    double lastComputeMs = 0.0;
};

class IView
{
public:
    virtual ~IView() = default;
    virtual const char* name() const noexcept = 0;
    /** The table indices of the parameters this view wants in the engine's readout (appended to `out`; at most 8). */
    virtual void targets (std::vector<int>& out) const = 0;
    /** Reads the inputs and refreshes the data. true: the picture must be drawn again. Never throws what the draw needs; allocation only on the first call and when the content changes. */
    virtual bool update (const ViewInput& in) = 0;
    /** There is something to show (the data exists). false: the controller keeps the plane off ("no data yet"). */
    virtual bool valid() const noexcept = 0;
    /** Draws the whole picture into the canvas (the size of the region, premultiplied ARGB8888, tightly packed), opaque views with their dark background. */
    virtual void render (uint32_t* canvas, int w, int h) = 0;
    /** The same picture as a scene for the GPU helper (gpu/scene.h): a display list in canvas pixels of a region of w x h. false: this view cannot be described (the CPU draws it). */
    virtual bool describe (gpu::SceneBuilder&, int /*viewIndex*/, int /*w*/, int /*h*/) const { return false; }
    /** The view wants another rectangle than the layout's (UI pixels of the screen, y from the top of the screen); false: the layout's. Constant for the life of the view. */
    virtual bool regionOverride (Rect&) const { return false; }
    /** The UiStack element id of the full-screen page this view ALWAYS shows (a page the plugin draws entirely, page_view.h): the controller keeps that page open for the instance on screen and closes the
        stack of the instance when the view changes. -1: the view has no page of its own (the Play view opens its elements itself). */
    virtual int pageElement() const noexcept { return -1; }
    /** A touch in UI pixels (screen coordinates). `stack` is the instance's UiStack (the caller holds its lock: the view may open and close pages), `io` the instance. true: the touch belongs to this
        view's overlay pages (the application gets it as well: the screen cannot keep it from the host). */
    virtual bool onTouch (const TouchEvent&, UiStack&, mpckit::IInstance&, double /*nowMs*/) { return false; }
    /** The mouse wheel at (x, y) in UI pixels, `notches` positive away from the user: the control under the pointer takes it (a knob a Q-Link step, a stepper or a list one step, a scrolled list scrolls). true: it
        lay over a control of this view's overlay pages. `stack` as for onTouch. */
    virtual bool onWheel (int /*x*/, int /*y*/, int /*notches*/, UiStack&, mpckit::IInstance&, double /*nowMs*/) { return false; }
    /** The clock while a finger is down (long press). */
    virtual void onTick (UiStack&, mpckit::IInstance&, double /*nowMs*/) {}
    /** A finger is down on the overlay pages (the controller keeps its pace fast). */
    /** The view comes on screen again after another view (or none) was on it: whatever it set in a shared place (the Q group of the four hardware knobs: the router keeps what the LAST page set) is to be set again. */
    virtual void onShown() {}
    virtual bool fingerDown() const noexcept { return false; }
    /** The stack of the instance was closed from outside (the Play page left): a running gesture ends. */
    virtual void dropGesture() noexcept {}
    /** The view went off the screen (a host dialog over it, another page, no instance): a running gesture ends and the open pop-up lists close (the caller holds the controller's lock). */
    virtual void onHidden() {}
    /** Closes the list the page owns when it ends (a leaf row, a tap beside the drawer, the tab changed: list_end.h); the caller holds the controller's lock. */
    virtual void closeOwnedList (UiStack&, mpckit::IInstance&) {}
    /** A host action popup was observed or closed: `action` is the index of the page's action marker in it (page_detector.h), kOtherActionPopup a popup with no action marker, -1 closed. */
    static constexpr int kOtherActionPopup = -2;
    virtual void setNativeActionPopup (int /*action*/) noexcept {}
    /** The view has a static background in the host's skin: the square (UI pixels of the screen) and the colour the page detector must read on the host's framebuffer before the view may go transparent
        (host_background.h). false: no background, the view always draws everything. */
    void setSentinel (const Rect& r, uint32_t rgb) noexcept { sentinel_ = r; sentinelRgb_ = rgb; }
    bool hasSentinel() const noexcept { return sentinel_.w > 0; }
    virtual bool hostBackgroundSentinel (Rect& r, uint32_t& rgb) const
    {
        r = sentinel_;
        rgb = sentinelRgb_;
        return hasSentinel();
    }
    void setNativeTabKey (Rect r) noexcept { nativeTabKey_ = r; }
    bool onNativeTabKey (int x, int y) const noexcept
    {
        return x >= nativeTabKey_.x && x < nativeTabKey_.x + nativeTabKey_.w &&
               y >= nativeTabKey_.y && y < nativeTabKey_.y + nativeTabKey_.h;
    }
    /** The sentinel was read (true): the view draws only what moves, over the host's background; false: it draws everything, ground included. Called before every update. */
    virtual void setHostBackground (bool) {}
    /** Describes the static region of this view eligible for host-primary baking while settled. false: never baked. */
    virtual bool staticTransferSpec (StaticTransferSpec&) const noexcept { return false; }
    /** Hash (FNV-1a) of what is drawn, for the status file. */
    virtual uint32_t hash() const noexcept = 0;
    /** `key: value` lines of this view's own numbers (the status file, one second). */
    virtual void writeStatus (std::ostream& out) const = 0;
    /** The data of the picture as text (the dump switch). */
    virtual void writeDump (std::ostream& out) const = 0;
    const ViewCounters& counters() const noexcept { return counters_; }
    /** A view made new for another instance carries on counting from the numbers of the one it replaces (the status file counts per view, not per instance). */
    void adoptCounters (const ViewCounters& c) noexcept { counters_ = c; }

protected:
    ViewCounters counters_;

private:
    Rect sentinel_ {}, nativeTabKey_ {};
    uint32_t sentinelRgb_ = 0;
};

inline uint32_t fnv (uint32_t h, int32_t v) noexcept
{
    for (int b = 0; b < 4; ++b)
        h = (h ^ ((static_cast<uint32_t> (v) >> (8 * b)) & 255u)) * 16777619u;
    return h;
}

}} // namespace synthyboy_mpc::overlay

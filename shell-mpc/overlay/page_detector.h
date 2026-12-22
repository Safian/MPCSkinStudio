// SynthyBoy - MPC overlay: the page detector. "A view of OUR skin is on screen and not covered" = both marker pictures of that view (two small solid squares of colours
// that no other view uses, inside its region, the page set of the plugin: kit/page_set.h, for SynthyBoy shell-mpc/overlay/overlay_layout.json) are in the application's primary framebuffer. The overlay lives on another plane, so the markers
// stay readable while it covers them. A popup, a menu or another tab covers or replaces them, and the overlay goes.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstdlib>

#include "drm_interfaces.h"
#include "instance_slots.h"
#include "standby.h"

namespace synthyboy_mpc { namespace overlay {

struct MarkerSpec
{
    Rect rect;      // landscape UI pixels
    uint32_t rgb;   // 0xRRGGBB
};

struct Detection
{
    static constexpr int kMaxViews = 40;   // the page set of SynthyBoy has 37 (24 until the LFO sub-tabs): at most 10 pixel reads a view and a picture, about 400 at the limit
    bool readable = false;           // the framebuffer could be read
    int view = -1;                   // the first view whose two markers are both on screen, -1 when none
    int slot = kSlotUnknown;         // with a view: the instance the page belongs to (the colour of the view's instance picture): 0 .. 15, kSlotNone, or kSlotUnknown (blank or not a colour of the table)
    uint32_t instanceSeen = 0xffffffffu;   // the pixel at the centre of that picture (0xffffffff when it could not be read), for the status file
    uint32_t seen[kMaxViews][2] = {};   // the pixel at the centre of every marker (0xRRGGBB; 0xffffffff when it could not be read), for the status file
    bool qlinkPanel = false;         // the host's Q-Link side panel is drawn over the right edge (while a hardware knob is turned); it covers the right marker of a page, the view is still on screen (our layer is transparent in the strip meanwhile)
    bool partialLook = false;        // with partialView: the host's panel look (the black line and the fill, see qlinkPanelOnScreen) is on screen: the panel is fully in
    int partialView = -1;            // with no view on screen: the first view whose left marker (and its instance picture) is on screen while the right one is NOT, and the panel is not recognised either: the picture of the host's Q-Link panel sliding in or out (it covers the right marker first and last), or something else on top of the right marker
    int rightView = -1;              // the first view whose RIGHT marker alone is on screen (whatever the left one shows): the list panel covers the left marker of the page it is open on, the right one stays, so the tab under an open list is read from it
    int sentinelView = -1;           // the page whose native background matched in this same framebuffer read
    int nativeActionPopup = -1;      // index of a narrower marker within a host dialog
    bool nativeModal = false;       // a requested set of markers belonging to a native control's editor
    int count = 0;                   // views checked
};

/** The result of looking for our own markers under every rotation. */
struct RotationSearch
{
    bool readable = false;     // the framebuffer could be read
    int rotation = -1;         // the one rotation under which a view's marker pair is on screen; -1 when none or ambiguous
    int matches = 0;           // how many different rotations matched (more than one: the pictures cannot be told apart, nothing is decided)
    Detection detection;       // the detection under the rotation found (a view, its instance), or an empty one
};

/** Looks for the marker pairs of all views (two markers each) in the primary framebuffer. The colours of the pairs differ from one another by more than the tolerance, so at most one
    view matches: the one whose tab is on screen. For that view it also reads the instance picture (a film strip frame of one solid colour, bound to the display parameter "Overlay
    Instance": the colour says which plugin instance the page on screen belongs to, instance_slots.h). */
class PageDetector
{
public:
    static constexpr int kTolerance = 2;   // per channel
    /** The host draws a Q-Link panel over the right edge of the screen while a knob is turned (docs/ui-reference.md 1.4: "roughly x >= 1025"): a 2 pixel black line at x 1024 and 1025 over the whole
        height, and to the right of it the dark fill 1e1d1e. Measured on the Key 61 (tests/fixtures/qlink_panel_fixtures.bin). */
    static constexpr int kPanelLineX = 1024, kPanelFillRgb = 0x1e1d1e;
    static constexpr int kPanelRows[6] = { 20, 120, 250, 400, 560, 700 };   // above the tab bar (it is black at the bottom of the screen)

    /** `instances`: one rectangle per view (landscape UI pixels), null: the views have no instance picture (the slot then stays kSlotUnknown). `colours`: the colours of the instance film strip (the page set's;
        null: the defaults of instance_slots.h, SynthyBoy's); the object must outlive the detector. */
    PageDetector (IFrameSource& source, const MarkerSpec* markers, int numViews, const Rect* instances = nullptr, const mpckit::InstanceColours* colours = nullptr, const MarkerSpec* backgrounds = nullptr)
        : source_ (source), markers_ (markers), backgrounds_ (backgrounds), instances_ (instances), colours_ (colours != nullptr ? colours : &defaultInstanceColours()), count_ (numViews > Detection::kMaxViews ? Detection::kMaxViews : numViews) {}

    /** Reads the sample pixels of every marker (the four corners of an inset square and the centre) through the shared UI -> panel mapping. */
    Detection check (int rotation, const MarkerSpec* modal = nullptr, int modalMarkers = 0,
                     const MarkerSpec* actions = nullptr, int actionMarkers = 0)
    {
        Detection d;
        d.count = count_;
        int w = 0, h = 0;
        for (int i = 0; i < count_; ++i)
            d.seen[i][0] = d.seen[i][1] = 0xffffffffu;
        if (count_ <= 0 || ! source_.begin (w, h))
            return d;
        d.readable = true;
        for (int i = 0; i < count_; ++i)
        {
            bool all = true, rightOnlyMissing = true, rightMarkerOk = false;
            for (int m = 0; m < 2; ++m)
            {
                uint32_t centre = 0xffffffffu;
                const bool markerOk = markerOnSource (source_, markers_[i * 2 + m], rotation, w, h, &centre);
                d.seen[i][m] = centre;
                if (m == 1)
                    rightMarkerOk = markerOk;
                if (! markerOk)
                {
                    all = false;
                    if (m == 0)
                        rightOnlyMissing = false;
                }
            }
            if (rightMarkerOk && d.rightView < 0)
                d.rightView = i;
            // the right marker lies under the host's Q-Link panel and the view's instance picture does not (the pages of the Play tab): the left marker and the panel's own look say the page is still there
            if (! all && rightOnlyMissing && instances_ && markers_[i * 2 + 1].rect.x >= kPanelLineX + 2 && instances_[i].x + instances_[i].w < kPanelLineX && qlinkPanelOnSource (source_, rotation, w, h))
            {
                all = true;
                if (d.view < 0)
                    d.qlinkPanel = true;
            }
            if (! all && rightOnlyMissing && d.partialView < 0)
            {
                d.partialView = i;
                d.partialLook = qlinkPanelOnSource (source_, rotation, w, h);
            }
            if (all && d.view < 0)
            {
                d.view = i;
                if (instances_)
                    readInstanceFromSource (source_, instances_[i], rotation, w, h, d);
            }
        }
        const int candidate = d.view >= 0 ? d.view : d.partialView;
        if (backgrounds_ && candidate >= 0 && backgrounds_[candidate].rect.w > 0 &&
            markerOnSource (source_, MarkerSpec { backgrounds_[candidate].rect, backgrounds_[candidate].rgb }, rotation, w, h))
            d.sentinelView = candidate;
        d.nativeModal = modal != nullptr && modalMarkers > 0;
        for (int i = 0; i < modalMarkers && d.nativeModal; ++i)
            d.nativeModal = markerOnSource (source_, modal[i], rotation, w, h);
        for (int i = 0; i < actionMarkers && d.nativeModal; ++i)
            if (markerOnSource (source_, actions[i], rotation, w, h))
            {
                d.nativeActionPopup = i;
                break;
            }
        if (d.view >= 0 && ! d.nativeModal)
            rememberAwakePatches (d.view, rotation, d.slot, w, h, d.qlinkPanel);
        source_.end();
        return d;
    }

    /** The rotation of the UI on the panel, without a table: the marker pair of the view on screen is looked for under 90, 270, 0 and 180 degrees. The solid squares of OUR skin (colours no
        other view uses) are at the places one rotation says and nowhere else: exactly one rotation may match, else nothing is decided (a second look follows at the next check). */
    RotationSearch searchRotation()
    {
        RotationSearch r;
        static const int kRotations[4] = { 90, 270, 0, 180 };
        for (int rot : kRotations)
        {
            const Detection d = check (rot);
            r.readable = r.readable || d.readable;
            if (d.view >= 0)
            {
                ++r.matches;
                r.rotation = rot;
                r.detection = d;
            }
        }
        if (r.matches != 1)
        {
            r.rotation = -1;
            r.detection = Detection();
            r.detection.readable = r.readable;
        }
        return r;
    }

    /** The host's standby dim (standby.h): the two markers of `view` as the host's half brightness picture shows them. Only for the view that is held on screen; the page identity is the held one. */
    bool dimLook (int view, int rotation, double factor, bool rightMayBeUnderPanel)
    {
        if (view < 0 || view >= count_)
            return false;
        int w = 0, h = 0;
        if (! source_.begin (w, h))
            return false;
        const bool ok = standby::markersLookDimmed (source_, markers_ + view * 2, rotation, w, h, factor, rightMayBeUnderPanel);
        source_.end();
        return ok;
    }

    /** The picture-alone dim evidence of the held `view` (standby.h rule (b)): `ok` = the blurred markers of the view (both of its pair and the instance picture of `slot` when it is a slot 0 .. 15) are on
        screen at the measured `factor`; `measured` = the host's background level near the markers gave a factor (valid even when `ok` is false, for darkening our own picture). */
    struct BlurLook { bool ok = false, measured = false; double factor = 1.0; };
    BlurLook blurLook (int view, int rotation, int slot, bool rightMayBeUnderPanel)
    {
        BlurLook r;
        if (view < 0 || view >= count_)
            return r;
        int w = 0, h = 0;
        if (! source_.begin (w, h))
            return r;
        standby::BlurSource s[3];
        int n = 2;
        for (int m = 0; m < 2; ++m)
        {
            const Rect& q = markers_[view * 2 + m].rect;
            s[m].x = q.x; s[m].y = q.y; s[m].w = q.w; s[m].h = q.h; s[m].rgb = markers_[view * 2 + m].rgb; s[m].known = true;
        }
        if (instances_ && instances_[view].w > 0)
        {
            const Rect& q = instances_[view];
            s[2].x = q.x; s[2].y = q.y; s[2].w = q.w; s[2].h = q.h;
            s[2].known = slot >= 0 && slot < mpckit::kMaxInstances;
            s[2].rgb = s[2].known ? colours_->slot[slot] : 0u;
            n = 3;
        }
        const double f = standby::measureFactor (source_, s, n, rotation, w, h);
        if (f > 0.0)
        {
            r.measured = true;
            r.factor = f;
            r.ok = standby::blurredPicture (source_, s, n, rotation, w, h, f, rightMayBeUnderPanel);
        }
        // The stock skin may be coloured behind the markers. Try the XL's
        // undarkened blur on that backing only with all three identities present.
        if (! r.ok && n == 3 && s[2].known
            && standby::blurredPicture (source_, s, n, rotation, w, h, 1.0, false, standby::BlurBackdrop::NativeSkinRow))
            r = { true, true, 1.0 };
        // Fallback using the live awake patches remembered for this view and slot (handles styled native rows beneath markers such as Osc A).
        const bool slotMatches = ! (instances_ && instances_[view].w > 0)
            || (awake_[2].valid() && (slot < 0 || awakeSlot_ < 0 || slot == awakeSlot_));
        if (! r.ok && view == awakeView_ && rotation == awakeRotation_ && awake_[0].valid() && slotMatches)
        {
            bool fitOk = true;
            double f0 = 1.0;
            for (int m : { 0, 2, 1 })
            {
                if (! awake_[m].valid())
                    continue;
                standby::Patch now;
                now.x = awake_[m].x; now.y = awake_[m].y; now.w = awake_[m].w; now.h = awake_[m].h;
                const standby::BlurFit fit = standby::readPatch (source_, now, rotation, w, h) ? standby::fitBlurred (awake_[m], now) : standby::BlurFit();
                if (m == 0)
                    f0 = fit.factor;
                const bool good = fit.ok && std::fabs (fit.factor - f0) <= 0.05;
                if (! good && ! (m == 1 && rightMayBeUnderPanel))
                {
                    fitOk = false;
                    break;
                }
            }
            if (fitOk)
                r = { true, true, f0 };
        }
        source_.end();
        return r;
    }

    /** Verifies on `src` (already opened on this buffer, or opened/closed here) that `expectedView` at `rotation` and `expectedSlot` is still shown, without a native modal. */
    bool matchesSource (IFrameSource& src, int expectedView, int expectedSlot, int rotation, bool qlinkPanelOk,
                        bool requireSentinel = false, const MarkerSpec* modal = nullptr, int modalMarkers = 0) const
    {
        if (expectedView < 0 || expectedView >= count_)
            return false;
        int w = 0, h = 0;
        if (! src.begin (w, h))
            return false;
        struct End { IFrameSource& s; ~End() { s.end(); } } endGuard { src };
        if (! markerOnSource (src, markers_[expectedView * 2 + 0], rotation, w, h))
            return false;
        if (! markerOnSource (src, markers_[expectedView * 2 + 1], rotation, w, h))
        {
            const bool rightPanel = qlinkPanelOk && instances_ && markers_[expectedView * 2 + 1].rect.x >= kPanelLineX + 2
                && instances_[expectedView].x + instances_[expectedView].w < kPanelLineX && qlinkPanelOnSource (src, rotation, w, h);
            if (! rightPanel)
                return false;
        }
        if (instances_ && instances_[expectedView].w > 0 && expectedSlot >= 0 && expectedSlot < mpckit::kMaxInstances)
        {
            Detection tmp;
            readInstanceFromSource (src, instances_[expectedView], rotation, w, h, tmp);
            if (tmp.slot != expectedSlot)
                return false;
        }
        if (requireSentinel && backgrounds_ && backgrounds_[expectedView].rect.w > 0
            && ! markerOnSource (src, MarkerSpec { backgrounds_[expectedView].rect, backgrounds_[expectedView].rgb }, rotation, w, h))
            return false;
        if (modal != nullptr && modalMarkers > 0)
        {
            bool modalOpen = true;
            for (int i = 0; i < modalMarkers && modalOpen; ++i)
                modalOpen = markerOnSource (src, modal[i], rotation, w, h);
            if (modalOpen)
                return false;
        }
        return true;
    }

    /** Convenience overload that wraps `frame` via BufferFrameView and verifies page identity before reading/modifying its pixels. */
    bool matchesFrame (const WritableFrame& frame, int expectedView, int expectedSlot, int rotation, bool qlinkPanelOk,
                       bool requireSentinel = false, const MarkerSpec* modal = nullptr, int modalMarkers = 0) const
    {
        BufferFrameView view (frame);
        return matchesSource (view, expectedView, expectedSlot, rotation, qlinkPanelOk, requireSentinel, modal, modalMarkers);
    }

    /** An un-darkened standby frame is safe to update only when its two page markers and instance patch match the awake page. */
    bool matchesUndarkenedStandbyFrame (const WritableFrame& frame, int view, int slot, int rotation) const
    {
        if (view != awakeView_ || slot != awakeSlot_ || rotation != awakeRotation_)
            return false;
        BufferFrameView source (frame);
        int w = 0, h = 0;
        if (! source.begin (w, h))
            return false;
        for (const standby::Patch& awake : awake_)
        {
            if (! awake.valid())
                return false;
            standby::Patch dim;
            dim.x = awake.x; dim.y = awake.y; dim.w = awake.w; dim.h = awake.h;
            if (! standby::readPatch (source, dim, rotation, w, h))
                return false;
            const auto fit = standby::fitBlurred (awake, dim);
            if (! fit.ok || std::fabs (fit.factor - 1.0) > 0.02)
                return false;
        }
        return true;
    }

private:
    void rememberAwakePatches (int view, int rotation, int slot, int w, int h, bool rightCovered)
    {
        const bool sameBase = view == awakeView_ && rotation == awakeRotation_
            && (! (instances_ && instances_[view].w > 0) || slot < 0 || slot == awakeSlot_);
        if (! sameBase)
        {
            for (auto& a : awake_)
                a = standby::Patch();
            awakeView_ = view;
            awakeRotation_ = rotation;
            awakeSlot_ = slot;
        }
        const int uiW = (rotation == 90 || rotation == 270) ? h : w;
        const int uiH = (rotation == 90 || rotation == 270) ? w : h;
        for (int m = 0; m < 3; ++m)
        {
            if (m == 1 && rightCovered)
                continue;
            if (m == 2 && ! (instances_ && instances_[view].w > 0))
                continue;
            // The marker can appear before the native controls and backdrop have finished painting.
            // Keep the latest confirmed awake picture for the standby fit, with the same patch storage.
            const Rect q = m == 2 ? instances_[view] : markers_[view * 2 + m].rect;
            auto& p = awake_[m];
            const int x0 = std::max (0, q.x - standby::kPatchMargin), y0 = std::max (0, q.y - standby::kPatchMargin);
            const int x1 = std::min (uiW, q.x + q.w + standby::kPatchMargin), y1 = std::min (uiH, q.y + q.h + standby::kPatchMargin);
            p.x = x0; p.y = y0; p.w = x1 - x0; p.h = y1 - y0;
            standby::readPatch (source_, p, rotation, w, h);
        }
    }

    static bool markerOnSource (IFrameSource& src, const MarkerSpec& spec, int rotation, int w, int h, uint32_t* centreOut = nullptr)
    {
        bool markerOk = true;
        const Rect& r = spec.rect;
        const int ix = r.w > 3 ? 1 : 0, iy = r.h > 3 ? 1 : 0;
        const int xs[5] = { r.x + ix, r.x + r.w - 1 - ix, r.x + ix, r.x + r.w - 1 - ix, r.x + r.w / 2 };
        const int ys[5] = { r.y + iy, r.y + iy, r.y + r.h - 1 - iy, r.y + r.h - 1 - iy, r.y + r.h / 2 };
        for (int k = 0; k < 5; ++k)
        {
            int px = 0, py = 0;
            uint32_t v = 0;
            uiPointToPanel (rotation, xs[k], ys[k], w, h, px, py);
            const bool ok = src.pixel (px, py, v);
            if (k == 4 && centreOut != nullptr)
                *centreOut = ok ? v : 0xffffffffu;
            if (! ok || ! close (v, spec.rgb))
                markerOk = false;
        }
        return markerOk;
    }

    /** The panel's signature in the framebuffer: on every sample row the black line (x 1024 and 1025), not black just left of it, the fill colour at three columns right of it. */
    static bool qlinkPanelOnSource (IFrameSource& src, int rotation, int w, int h)
    {
        for (int y : kPanelRows)
        {
            const int xs[6] = { kPanelLineX - 2, kPanelLineX, kPanelLineX + 1, kPanelLineX + 6, kPanelLineX + 60, 1270 };
            for (int k = 0; k < 6; ++k)
            {
                int px, py;
                uint32_t v = 0;
                uiPointToPanel (rotation, xs[k], y, w, h, px, py);
                if (! src.pixel (px, py, v))
                    return false;
                const bool wantBlack = k == 1 || k == 2, wantFill = k >= 3;
                if (wantBlack && ! close (v, 0x000000u))
                    return false;
                if (wantFill && ! close (v, static_cast<uint32_t> (kPanelFillRgb)))
                    return false;
                if (k == 0 && close (v, 0x000000u))
                    return false;
            }
        }
        return true;
    }

    /** The five sample pixels of the instance picture (the same pattern as a marker) must all be the same colour of the table. */
    void readInstanceFromSource (IFrameSource& src, const Rect& r, int rotation, int w, int h, Detection& d) const
    {
        const int ix = r.w > 3 ? 1 : 0, iy = r.h > 3 ? 1 : 0;
        const int xs[5] = { r.x + ix, r.x + r.w - 1 - ix, r.x + ix, r.x + r.w - 1 - ix, r.x + r.w / 2 };
        const int ys[5] = { r.y + iy, r.y + iy, r.y + r.h - 1 - iy, r.y + r.h - 1 - iy, r.y + r.h / 2 };
        int slot = kSlotUnknown;
        for (int k = 0; k < 5; ++k)
        {
            int px, py;
            uint32_t v = 0;
            uiPointToPanel (rotation, xs[k], ys[k], w, h, px, py);
            const bool ok = src.pixel (px, py, v);
            if (k == 4)
                d.instanceSeen = ok ? v : 0xffffffffu;
            const int s = ok ? classifyInstanceRgb (v, kTolerance, *colours_) : kSlotUnknown;
            if (k == 0)
                slot = s;
            else if (s != slot)
                slot = kSlotUnknown;
        }
        d.slot = slot;
    }

    static bool close (uint32_t a, uint32_t b) noexcept
    {
        for (int shift = 0; shift <= 16; shift += 8)
            if (std::abs (static_cast<int> ((a >> shift) & 255u) - static_cast<int> ((b >> shift) & 255u)) > kTolerance)
                return false;
        return true;
    }

    IFrameSource& source_;
    const MarkerSpec* markers_;
    const MarkerSpec* backgrounds_;
    const Rect* instances_;
    const mpckit::InstanceColours* colours_;
    int count_;
    standby::Patch awake_[3];
    int awakeView_ = -1, awakeRotation_ = -1, awakeSlot_ = -1;
};

}} // namespace synthyboy_mpc::overlay

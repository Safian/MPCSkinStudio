// SynthyBoy - MPC overlay tests: end-to-end oscillator waveform static-in-host-primary <-> GPU handoff on SynthyBoyController.
// Covers first/last frame visual continuity, delayed-ack gating (preventing premature host restore and premature GPU hide),
// zero double-alpha / zero blank frames, scoped boundaries (excluding apertures, labels, markers, and non-Osc tabs),
// idle host repaint & buffer flip, page/modal transitions without scribbling, unwritable/copy-fail degradation,
// and XL / Key 61 standby dim behavior on Osc A.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../backgrounds_manifest.h"
#include "../controller_synthyboy.h"
#include "../native_marker_covers.h"
#include "../rest_bake.h"
#include "../scene_cpu.h"
#include "../standby.h"
#include "fakes.h"

using namespace ovt;
using namespace synthyboy_mpc::overlay;

namespace
{
constexpr int kUiW = 1280, kUiH = 800;
constexpr int kPanelW = 800, kPanelH = 1280;

int findViewIndex (const char* name) noexcept
{
    for (int i = 0; i < layout::kNumViews; ++i)
        if (std::strcmp (layout::kViews[i].name, name) == 0)
            return i;
    return -1;
}

int findMultiFrameBuiltinTable()
{
    synthyboy::OscCycle probe;
    synthyboy::ParamValues pv = synthyboy::ParamValues::defaults();
    pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.on")->id)] = 1.0f;
    std::vector<float> a (synthyboy::OscCycle::kSamples), b (a);
    for (int t = 0; t < synthyboy::kNumBuiltinWavetables; ++t)
    {
        if (t == synthyboy::kWavetablePresetTable)
            continue;
        pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.wavetable")->id)] = static_cast<float> (t);
        pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.frame")->id)] = 0.0f;
        probe.computeDisplay (pv, {}, a.data());
        pv.plain[synthyboy::findParamIndex (synthyboy::findParamByKey ("osc1.frame")->id)] = 100.0f;
        probe.computeDisplay (pv, {}, b.data());
        if (a != b)
            return t;
    }
    return 0;
}

/** Simulates the MPC host's multi-buffer primary swap chain in panel orientation with realistic Osc A skin/buttons/markers. */
class VirtualHostFrame final : public IFrameSource
{
public:
    struct Buffer
    {
        uint64_t id = 0;
        int paintedView = -1;
        bool hasModal = false;
        bool writable = true;
        std::vector<uint32_t> panel;   // kPanelW * kPanelH, XRGB8888 (0xffRRGGBB)
    };

    VirtualHostFrame (int rotation, int count = 3) : rot_ (rotation)
    {
        bufs_.resize (static_cast<size_t> (count));
        for (int i = 0; i < count; ++i)
        {
            bufs_[static_cast<size_t> (i)].id = static_cast<uint64_t> (1000 + i);
            bufs_[static_cast<size_t> (i)].panel.assign (static_cast<size_t> (kPanelW) * static_cast<size_t> (kPanelH), 0xff121930u);
        }
    }

    int rotation() const noexcept { return rot_; }
    size_t frontIndex() const noexcept { return front_; }
    Buffer& buf (size_t i) noexcept { return bufs_[i]; }
    const Buffer& buf (size_t i) const noexcept { return bufs_[i]; }
    Buffer& front() noexcept { return bufs_[front_]; }
    const Buffer& front() const noexcept { return bufs_[front_]; }

    void setFront (size_t i) noexcept { front_ = i % bufs_.size(); }

    void setAllWritability (bool w) noexcept
    {
        for (auto& b : bufs_)
            b.writable = w;
    }

    /** Paints one buffer in UI orientation then rotates onto panel storage, matching XL skin layout around Osc A markers and controls. */
    void paintPage (size_t bufIdx, int viewIdx, int slot, bool nativeBg = true, bool modal = false,
                    bool blurred = false, double dimFactor = 1.0)
    {
        Buffer& b = bufs_[bufIdx];
        b.paintedView = viewIdx;
        b.hasModal = modal;

        std::vector<uint32_t> ui (static_cast<size_t> (kUiW) * static_cast<size_t> (kUiH), 0xff121930u);
        // Header strip, tab bottom border (matching Osc A y=720..737), and tab bar at bottom
        fillUi (ui, { 0, 0, kUiW, 128 }, 0xff090d19u);
        fillUi (ui, { 0, 720, kUiW, 18 }, 0xff090d19u);
        fillUi (ui, { 0, 738, kUiW, 62 }, 0xff000000u);
        // Distinctive strip from the left edge across the row of the display: the part left of the transfer region is never baked
        fillUi (ui, { 0, 220, 260, 40 }, 0xff334455u);
        // Distinctive native controls inside Osc A display header/bottom slots (power, routing, wave view radio)
        fillUi (ui, { 360, 184, 72, 32 }, 0xff667788u);
        fillUi (ui, { 920, 184, 96, 32 }, 0xff778899u);
        fillUi (ui, { 880, 438, 144, 56 }, 0xff5588aau);

        if (viewIdx >= 0 && viewIdx < layout::kNumViews)
        {
            const layout::View& v = layout::kViews[viewIdx];
            fillUi (ui, { v.markers[0].rect.x, v.markers[0].rect.y, v.markers[0].rect.w, v.markers[0].rect.h }, 0xff000000u | v.markers[0].rgb);
            fillUi (ui, { v.markers[1].rect.x, v.markers[1].rect.y, v.markers[1].rect.w, v.markers[1].rect.h }, 0xff000000u | v.markers[1].rgb);
            if (slot >= 0 && slot < mpckit::kMaxInstances && v.instance.w > 0)
            {
                const uint32_t slotRgb = mpckit::synthyboy_adapter::PageSet::get().instanceColours().slot[slot];
                fillUi (ui, { v.instance.x, v.instance.y, v.instance.w, v.instance.h }, 0xff000000u | slotRgb);
            }
            if (nativeBg)
            {
                if (const BackgroundTab* bg = backgroundOf (v.name))
                    fillUi (ui, { bg->sentinelX, layout::kTabOriginY + bg->sentinelY, 5, 5 }, 0xff000000u | bg->sentinelRgb);
            }
        }
        if (modal)
        {
            for (const auto& m : kNativeParameterModalMarkers)
                fillUi (ui, m.rect, 0xff000000u | m.rgb);
        }

        if (blurred || std::fabs (dimFactor - 1.0) > 0.001)
            applyHostDimBlur (ui, blurred, dimFactor);

        rotateCanvasInto (rot_, ui.data(), kUiW, kUiH, b.panel.data(), static_cast<size_t> (kPanelW) * 4u);
    }

    void paintAll (int viewIdx, int slot, bool nativeBg = true, bool modal = false, bool blurred = false, double dimFactor = 1.0)
    {
        for (size_t i = 0; i < bufs_.size(); ++i)
            paintPage (i, viewIdx, slot, nativeBg, modal, blurred, dimFactor);
    }

    /** Simulates host idle repaint over a UI rectangle (e.g. wiping displayRect back to host panel fill). */
    void repaintUiRect (size_t bufIdx, const Rect& r, uint32_t rgb)
    {
        Buffer& b = bufs_[bufIdx];
        for (int y = std::max (0, r.y); y < std::min (kUiH, r.y + r.h); ++y)
        {
            for (int x = std::max (0, r.x); x < std::min (kUiW, r.x + r.w); ++x)
            {
                int px = 0, py = 0;
                uiPointToPanel (rot_, x, y, kPanelW, kPanelH, px, py);
                b.panel[static_cast<size_t> (py) * kPanelW + static_cast<size_t> (px)] = 0xff000000u | rgb;
            }
        }
    }

    uint32_t uiPixel (size_t bufIdx, int x, int y) const noexcept
    {
        int px = 0, py = 0;
        uiPointToPanel (rot_, x, y, kPanelW, kPanelH, px, py);
        return bufs_[bufIdx].panel[static_cast<size_t> (py) * kPanelW + static_cast<size_t> (px)];
    }

    // ---- IFrameSource ----
    bool begin (int& pw, int& ph) override
    {
        if (! readable)
            return false;
        pw = kPanelW;
        ph = kPanelH;
        inRead_ = true;
        return true;
    }

    bool pixel (int px, int py, uint32_t& rgb) noexcept override
    {
        if (! inRead_ || px < 0 || py < 0 || px >= kPanelW || py >= kPanelH)
            return false;
        rgb = bufs_[front_].panel[static_cast<size_t> (py) * kPanelW + static_cast<size_t> (px)] & 0x00ffffffu;
        return true;
    }

    void end() noexcept override { inRead_ = false; }
    uint64_t bufferId() const noexcept override { return inRead_ ? bufs_[front_].id : 0; }

    int writableFrames (WritableFrame* out, int max) noexcept override
    {
        int n = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (size_t i = 0; i < bufs_.size() && n < max; ++i)
            {
                if ((pass == 0) != (i == front_) || ! bufs_[i].writable)
                    continue;
                out[n++] = WritableFrame { bufs_[i].id, bufs_[i].panel.data(), static_cast<size_t> (kPanelW) * 4u, kPanelW, kPanelH };
            }
        return n;
    }

    bool readable = true;

private:
    static void fillUi (std::vector<uint32_t>& ui, const Rect& r, uint32_t argb) noexcept
    {
        const int x0 = std::max (0, r.x), y0 = std::max (0, r.y);
        const int x1 = std::min (kUiW, r.x + r.w), y1 = std::min (kUiH, r.y + r.h);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                ui[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)] = argb;
    }

    static void applyHostDimBlur (std::vector<uint32_t>& ui, bool blurred, double factor)
    {
        if (blurred)
        {
            const std::vector<uint32_t> src = ui;
            double wgt[9];
            for (int k = -4; k <= 4; ++k)
                wgt[k + 4] = standby::detail::boxCover (0, k, 1);
            // Blur the full marker/instance bands (and surrounding patches) accurately using the measured kernel
            for (int y = 4; y < kUiH - 4; ++y)
            {
                for (int x = 4; x < kUiW - 4; ++x)
                {
                    if (! (y >= 705 || y <= 145))
                        continue;
                    uint32_t out = 0xff000000u;
                    for (int c = 0; c < 3; ++c)
                    {
                        double acc = 0.0;
                        for (int j = -4; j <= 4; ++j)
                            for (int k = -4; k <= 4; ++k)
                                acc += wgt[j + 4] * wgt[k + 4] * standby::detail::channelOf (src[static_cast<size_t> (y + j) * kUiW + static_cast<size_t> (x + k)], c);
                        const uint32_t v = static_cast<uint32_t> (std::clamp (std::lround (acc * factor), 0l, 255l));
                        out |= v << (16 - 8 * c);
                    }
                    ui[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)] = out;
                }
            }
            for (int y = 0; y < kUiH; ++y)
                if (! (y >= 705 && y < kUiH - 4) && ! (y >= 4 && y <= 145))
                    for (int x = 0; x < kUiW; ++x)
                        ui[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)] = standby::scaleRgba (src[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)], factor);
        }
        else
        {
            for (uint32_t& p : ui)
                p = standby::scaleRgba (p, factor);
        }
    }

    int rot_;
    size_t front_ = 0;
    bool inRead_ = false;
    std::vector<Buffer> bufs_;
};

/** GPU + Plane backend simulator using real scene_cpu::renderScene with explicit controllable ack delivery. */
class SimPlaneAndGpu final : public IPlaneBackend, public gpu::IGpuOverlay
{
public:
    // IPlaneBackend
    bool open (int& w, int& h, std::string&) override { w = kPanelW; h = kPanelH; return true; }
    bool createBuffers (int, int, std::string&) override { return true; }
    uint32_t* buffer (int, size_t&) noexcept override { return nullptr; }
    bool setPlane (int, const Rect&, std::string&) override { return false; }
    void disablePlane() noexcept override {}
    void destroyBuffers() noexcept override {}
    bool allowsStaticHostBake() const noexcept override { return allowHostBake; }
    bool copyPlanePicture (std::vector<uint32_t>& px, int& w, int& h) override
    {
        if (! allowCopy || ! shown_ || presentedPanel_.empty())
            return false;
        w = presentedW_;
        h = presentedH_;
        px = presentedPanel_;
        return true;
    }

    // IGpuOverlay
    void request (double) override { active_ = true; }
    void poll (double) override
    {
        if (pendingHide_)
        {
            pendingHide_ = false;
            hiding_ = false;
            planeVisible_ = false;
        }
        if (autoAck && unacked_ && ! guardPending_)
            deliverFrame();
    }
    bool active() const noexcept override { return active_; }
    bool planeFree() const noexcept override { return ! shown_ && ! hiding_; }
    bool show (const Rect& ui, const Rect& panel, int rotation, int viewIndex, const char*, double) override
    {
        if (! active_)
            return false;
        if (shown_ && ui == ui_ && panel == panel_ && rotation == rot_ && viewIndex == viewIdx_)
            return true;
        if (hiding_)
            return true;
        ui_ = ui;
        panel_ = panel;
        rot_ = rotation;
        viewIdx_ = viewIndex;
        showFloorSeq_ = lastSeq_;
        presentedValid_ = false;
        shown_ = true;
        return true;
    }
    bool submit (const gpu::SceneData& scene, double) override
    {
        if (! active_ || ! shown_ || hiding_)
            return false;
        stagedSeq_ = ++seqCounter_;
        lastSeq_ = stagedSeq_;
        unacked_ = true;
        stagedScene_ = scene;
        hasStagedScene_ = true;
        ++submits;
        if (autoAck && ! guardPending_)
            deliverFrame();
        return true;
    }
    uint32_t submittedSeq() const noexcept override { return lastSeq_; }
    bool scenePresented (uint32_t seq) const noexcept override
    {
        return active_ && shown_ && ! hiding_ && ! guardPending_ && presentedValid_
            && seq != 0 && static_cast<int32_t> (seq - showFloorSeq_) > 0
            && static_cast<int32_t> (ackedSeq_ - seq) >= 0;
    }
    bool latestPresented() const noexcept override
    {
        return active_ && shown_ && ! hiding_ && ! guardPending_ && ! unacked_
            && presentedValid_ && lastSeq_ != 0 && ackedSeq_ == lastSeq_
            && static_cast<int32_t> (ackedSeq_ - showFloorSeq_) > 0;
    }
    void hide (double) override
    {
        if (! shown_)
            return;
        shown_ = false;
        presentedValid_ = false;
        planeVisible_ = false;
        if (delayHide)
            hiding_ = true;
        else
            hiding_ = false;
    }
    void setForceCpu (bool f, double) override { active_ = ! f; }
    void shutdown() noexcept override { shown_ = hiding_ = unacked_ = presentedValid_ = planeVisible_ = false; }
    void abandonPlane() noexcept override { shutdown(); }
    gpu::GpuStatus status() const override
    {
        gpu::GpuStatus s;
        s.active = active_;
        s.state = active_ ? "running" : "idle";
        s.frames = presentedFrames_;
        return s;
    }

    /** Delivers the helper's kMsgFrame acknowledgement by rendering stagedScene_ to scanout. */
    void deliverFrame()
    {
        if (! shown_ || ! hasStagedScene_)
            return;
        std::vector<uint32_t> canvas;
        renderScene (stagedScene_, canvas);
        presentedW_ = panel_.w;
        presentedH_ = panel_.h;
        presentedPanel_.assign (static_cast<size_t> (presentedW_) * static_cast<size_t> (presentedH_), 0u);
        rotateCanvasInto (rot_, canvas.data(), stagedScene_.w, stagedScene_.h, presentedPanel_.data(), static_cast<size_t> (presentedW_) * 4u);
        ackedSeq_ = stagedSeq_;
        unacked_ = false;
        presentedValid_ = true;
        planeVisible_ = true;
        ++presentedFrames_;
    }

    void completeHide() noexcept
    {
        hiding_ = false;
        pendingHide_ = false;
        planeVisible_ = false;
    }

    /** Produces the exact 1280 x 800 UI composite scanout visible on the device right now. */
    std::vector<uint32_t> compositeScanoutUi (const VirtualHostFrame& host) const
    {
        std::vector<uint32_t> out (static_cast<size_t> (kUiW) * static_cast<size_t> (kUiH), 0u);
        for (int y = 0; y < kUiH; ++y)
        {
            for (int x = 0; x < kUiW; ++x)
            {
                uint32_t p = host.uiPixel (host.frontIndex(), x, y);
                if (planeVisible_)
                {
                    int px = 0, py = 0;
                    uiPointToPanel (rot_, x, y, kPanelW, kPanelH, px, py);
                    if (px >= panel_.x && px < panel_.x + presentedW_ && py >= panel_.y && py < panel_.y + presentedH_)
                    {
                        const uint32_t fg = presentedPanel_[static_cast<size_t> (py - panel_.y) * static_cast<size_t> (presentedW_) + static_cast<size_t> (px - panel_.x)];
                        p = restbake::compositePremul (p, fg);
                    }
                }
                out[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)] = p;
            }
        }
        return out;
    }

    bool active_ = true, autoAck = true, allowCopy = true, delayHide = false, allowHostBake = true;
    bool shown_ = false, hiding_ = false, pendingHide_ = false, unacked_ = false, guardPending_ = false, presentedValid_ = false, planeVisible_ = false;
    int rot_ = 270, viewIdx_ = -1, presentedW_ = 0, presentedH_ = 0;
    Rect ui_ {}, panel_ {};
    uint32_t seqCounter_ = 0, lastSeq_ = 0, stagedSeq_ = 0, ackedSeq_ = 0, showFloorSeq_ = 0;
    unsigned long submits = 0, presentedFrames_ = 0;
    gpu::SceneData stagedScene_ {};
    bool hasStagedScene_ = false;
    std::vector<uint32_t> presentedPanel_;
};

int maxDiffInRect (const std::vector<uint32_t>& a, const std::vector<uint32_t>& b, const Rect& r, const Rect* excludes = nullptr, int nEx = 0, size_t* diffPixels = nullptr)
{
    int worst = 0;
    size_t diffs = 0;
    for (int y = r.y; y < r.y + r.h; ++y)
    {
        for (int x = r.x; x < r.x + r.w; ++x)
        {
            bool ex = false;
            for (int e = 0; e < nEx; ++e)
                if (restbake::pointInRect (x, y, excludes[e]))
                {
                    ex = true;
                    break;
                }
            if (ex)
                continue;
            const uint32_t pa = a[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)];
            const uint32_t pb = b[static_cast<size_t> (y) * kUiW + static_cast<size_t> (x)];
            int md = 0;
            for (int c = 0; c < 3; ++c)
                md = std::max (md, std::abs (static_cast<int> ((pa >> (8 * c)) & 255u) - static_cast<int> ((pb >> (8 * c)) & 255u)));
            if (md > 0)
                ++diffs;
            worst = std::max (worst, md);
        }
    }
    if (diffPixels != nullptr)
        *diffPixels = diffs;
    return worst;
}

Timing testTiming()
{
    Timing t;
    t.detectEveryMs = 10.0;
    t.switchesEveryMs = 50.0;
    t.frameEveryMs = 16.0;
    t.gpuFrameEveryMs = 16.0;
    return t;
}

class NativeSettingsInstance final : public FakeInstance
{
public:
    bool nativeOscSettingsSupported() const noexcept override { return true; }
};

void runHandoffSuiteForRotation (int rotation)
{
    const std::string tag = "rot=" + std::to_string (rotation) + ": ";
    const int osca = findViewIndex ("osca");
    const int filter1 = findViewIndex ("filter1");
    const int table = findMultiFrameBuiltinTable();

    // ---- 1. Static bake on Osc A + delayed-ack settle guard + 2D->STACK wake bridge continuity + apertures/labels untouched ----
    {
        TempDir dir;
        VirtualHostFrame host (rotation, 3);
        host.paintAll (osca, 0, true, false);
        SimPlaneAndGpu sim;
        CpuCurveRenderer cpu;
        NativeSettingsInstance inst;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", static_cast<float> (table));
        inst.set ("osc1.frame", 20.0f);
        inst.setTabView (IInstanceView::kTabViewWaveView, 0);

        SynthyBoyController ctl (sim, host, cpu, dir.paths(), testTiming(), -1.0, &sim);
        ctl.attach (&inst);

        double now = 0.0;
        for (int i = 0; i < 8; ++i)
        {
            now += 20.0;
            ctl.tick (now);
        }
        check (ctl.currentIndex() == osca && ctl.visible() && ctl.restKeeper().live(), tag + "Osc A becomes visible and Live");

        // Wait until first GPU frame has presented, capture StaticTransferSpec & original aperture pixels before resting
        StaticTransferSpec spec;
        const bool hasSpec = ctl.currentView() && ctl.currentView()->staticTransferSpec (spec);
        check (hasSpec && spec.eligible, tag + "Osc A root wavetable advertises StaticTransferSpec");
        check (spec.numExcludes >= 2, tag + "Osc A excludes power/routing/waveViewSlot apertures");
        std::vector<uint32_t> origApertureCenter;
        for (int e = 0; e < spec.numExcludes; ++e)
            origApertureCenter.push_back (host.uiPixel (0, spec.excludes[e].x + 2, spec.excludes[e].y + 2) & 0x00ffffffu);

        // Guard premature hide with delayed ack while settling (> 150 ms)
        sim.autoAck = false;
        inst.set ("osc1.frame", 35.0f);
        now += 20.0;
        ctl.tick (now);
        now += 400.0;   // the final frame is not acked yet: no bake whatever the time
        ctl.tick (now);
        now += 200.0;
        ctl.tick (now);
        check (sim.unacked_ && sim.shown_ && ctl.restKeeper().live() && ctl.restKeeper().bakes() == 0,
               tag + "delayed final ack prevents premature bake and keeps GPU plane shown");

        // Deliver final settled ack, then allow settle delay
        sim.deliverFrame();
        sim.autoAck = true;
        now += 200.0;
        ctl.tick (now);
        check (ctl.restKeeper().resting() && ! sim.shown_ && ctl.visible() && ctl.restKeeper().bakedBufferCount() == 3,
               tag + "final presented frame rests into all 3 verified host buffers and hides GPU plane");

        const std::vector<uint32_t> staticScan = sim.compositeScanoutUi (host);
        // Verify apertures, labels, markers, and Q-Link area were NEVER baked or modified
        check (spec.region.x >= 8 && (host.uiPixel (0, spec.region.x - 6, 228) & 0x00ffffffu) == 0x334455u, tag + "strip left of the transfer region untouched on host buffer");
        for (int e = 0; e < spec.numExcludes; ++e)
            check ((host.uiPixel (0, spec.excludes[e].x + 2, spec.excludes[e].y + 2) & 0x00ffffffu) == origApertureCenter[static_cast<size_t> (e)],
                   tag + "excluded native aperture untouched on host buffer");
        const auto& lm = layout::kViews[osca].markers[0];
        check ((host.uiPixel (0, lm.rect.x + 2, lm.rect.y + 2) & 0x00ffffffu) == lm.rgb, tag + "host marker untouched by bake");

        // Trigger 2D -> STACK animation with delayed ack on the wake bridge frame
        sim.autoAck = false;
        inst.setTabView (IInstanceView::kTabViewWaveView, 1);
        now += 20.0;
        ctl.tick (now);
        check (ctl.restKeeper().waking() && sim.unacked_, tag + "wave view toggle transitions Resting -> Waking and submits bridge scene");
        check (ctl.restKeeper().restores() == 0, tag + "delayed wake ack does NOT prematurely restore host buffer");

        // Advance several ticks while wake bridge ack is still pending: scanout stays blank-free and identical to static
        for (int k = 0; k < 4; ++k)
        {
            now += 20.0;
            ctl.tick (now);
            check (ctl.restKeeper().restores() == 0, tag + "host buffers stay intact across delayed wake ticks");
            const std::vector<uint32_t> duringDelay = sim.compositeScanoutUi (host);
            check (maxDiffInRect (staticScan, duringDelay, spec.region, spec.excludes, spec.numExcludes) == 0,
                   tag + "composite scanout stays visually identical to static while wake ack is delayed");
        }

        // Now deliver helper ack for the bridge frame -> GPU plane presents bridge frame matching static pixel-for-pixel
        sim.deliverFrame();
        const std::vector<uint32_t> firstGpu = sim.compositeScanoutUi (host);
        check (maxDiffInRect (staticScan, firstGpu, spec.region, spec.excludes, spec.numExcludes) == 0,
               tag + "first presented GPU frame matches last static frame pixel-for-pixel (no double alpha, no jump, no blank)");

        // Next tick sees scenePresented(bridgeSeq) -> restores host buffers behind opaque GPU plane and advances motion
        sim.autoAck = true;
        now += 20.0;
        ctl.tick (now);
        check (ctl.restKeeper().live() && ctl.restKeeper().restores() >= 3,
               tag + "after bridge ack, Waking finishes and restores all verified host buffers behind opaque GPU plane");

        // Continue animation ticks -> STACK motion moves curve noticeably away from 2D static
        size_t motionDiffs = 0;
        for (int i = 0; i < 6; ++i)
        {
            now += 32.0;
            ctl.tick (now);
        }
        const std::vector<uint32_t> movingGpu = sim.compositeScanoutUi (host);
        maxDiffInRect (staticScan, movingGpu, spec.region, spec.excludes, spec.numExcludes, &motionDiffs);
        check (motionDiffs > 100, tag + "after bridge ack, STACK animation produces visible motion (" + std::to_string (motionDiffs) + " px)");

        // Wait until STACK settles -> capture final GPU frame -> allow RestKeeper to settle -> verify final GPU == next static
        std::vector<uint32_t> finalGpu;
        while (ctl.restKeeper().live() && now < 5000.0)
        {
            finalGpu = sim.compositeScanoutUi (host);
            now += 25.0;
            ctl.tick (now);
        }
        const std::vector<uint32_t> settledStaticStack = sim.compositeScanoutUi (host);
        check (ctl.restKeeper().resting(), tag + "re-settles cleanly into Resting after STACK animation ends");
        check (! finalGpu.empty() && ! sim.shown_
                   && maxDiffInRect (finalGpu, settledStaticStack, spec.region, spec.excludes, spec.numExcludes) == 0,
               tag + "settled STACK static pixels match the final presented GPU frame");

        // Trigger a data edit (FRAME 35% -> 80%) while Resting and confirm exact first-frame continuity too
        sim.autoAck = false;
        inst.set ("osc1.frame", 80.0f);
        now += 20.0;
        ctl.tick (now);
        check (ctl.restKeeper().waking() && ctl.restKeeper().restores() == 3, tag + "FRAME edit wakes Resting -> Waking without premature restore");
        sim.deliverFrame();
        const std::vector<uint32_t> frameBridgeGpu = sim.compositeScanoutUi (host);
        check (maxDiffInRect (settledStaticStack, frameBridgeGpu, spec.region, spec.excludes, spec.numExcludes) == 0,
               tag + "FRAME edit bridge GPU frame matches prior static STACK frame pixel-for-pixel");
        sim.autoAck = true;
        now += 20.0;
        ctl.tick (now);
        now += 400.0;
        for (int i = 0; i < 20 && ! ctl.restKeeper().resting(); ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
        const std::vector<uint32_t> newFrameStatic = sim.compositeScanoutUi (host);
        size_t newFrameDiffs = 0;
        maxDiffInRect (settledStaticStack, newFrameStatic, spec.region, spec.excludes, spec.numExcludes, &newFrameDiffs);
        check (ctl.restKeeper().resting() && newFrameDiffs > 50, tag + "FRAME edit settles onto updated static waveform");

        ctl.shutdown();
    }

    // ---- 2. Idle host repaint, buffer flip, non-Osc tab exclusion, and no scribbling on page switch / modal ----
    {
        TempDir dir;
        VirtualHostFrame host (rotation, 3);
        host.paintAll (osca, 0, true, false);
        SimPlaneAndGpu sim;
        CpuCurveRenderer cpu;
        FakeInstance inst;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", static_cast<float> (table));
        inst.set ("osc1.frame", 45.0f);

        SynthyBoyController ctl (sim, host, cpu, dir.paths(), testTiming(), -1.0, &sim);
        ctl.attach (&inst);
        double now = 0.0;
        for (int i = 0; i < 40 && ! ctl.restKeeper().resting(); ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
        check (ctl.restKeeper().resting(), tag + "reached Resting for repaint & page transition checks");
        const std::vector<uint32_t> refStatic = sim.compositeScanoutUi (host);
        StaticTransferSpec spec;
        ctl.currentView()->staticTransferSpec (spec);

        // Idle host repaint over displayRect preserves waveform
        host.repaintUiRect (0, spec.region, 0xff121930u);
        for (int i = 0; i < 20; ++i)
        {
            now += 15.0;
            ctl.tick (now);
        }
        const std::vector<uint32_t> afterRepaint = sim.compositeScanoutUi (host);
        check (ctl.visible() && maxDiffInRect (refStatic, afterRepaint, spec.region, spec.excludes, spec.numExcludes) == 0,
               tag + "idle host repaint preserves waveform identically");

        // Switch buffer to filter1 (foreign page) while Resting -> controller switches view and NEVER scribbles on filter1 buffer
        host.paintPage (1, filter1, 0, true, false);
        host.setFront (1);
        now += 20.0;
        ctl.tick (now);
        now += 20.0;
        ctl.tick (now);
        check (ctl.currentIndex() == filter1 && ctl.restKeeper().live(), tag + "page transition to filter1 exits Resting cleanly");
        check ((host.uiPixel (1, 500, 300) & 0x00ffffffu) == 0x121930u, tag + "foreign filter1 buffer was never scribbled on by Osc A restore/bake");
        // Verify filter1 NEVER bakes even after settling long enough
        for (int i = 0; i < 30; ++i)
        {
            now += 30.0;
            ctl.tick (now);
        }
        check (! ctl.currentView()->staticTransferSpec (spec) && ctl.restKeeper().bakes() == 1,
               tag + "non-Osc tab (filter1) never opts into static baking");

        // Return to Osc A, settle, open native modal -> never scribbles on modal buffer
        host.paintAll (osca, 0, true, false);
        host.setFront (0);
        for (int i = 0; i < 40 && ! ctl.restKeeper().resting(); ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
        check (ctl.restKeeper().resting(), tag + "returned to Resting on Osc A");
        host.paintPage (0, osca, 0, true, true);
        now += 15.0;
        ctl.tick (now);
        now += 15.0;
        ctl.tick (now);
        check (! ctl.restKeeper().resting() && (host.uiPixel (0, 500, 300) & 0x00ffffffu) == 0x121930u,
               tag + "native modal detection leaves Resting cleanly without scribbling on modal buffer");
        ctl.shutdown();
    }

    // ---- 3. Unwritable host buffers & copy failure degrade safely without hiding GPU ----
    {
        TempDir dir;
        VirtualHostFrame host (rotation, 2);
        host.paintAll (osca, 0, true, false);
        host.setAllWritability (false);
        SimPlaneAndGpu sim;
        CpuCurveRenderer cpu;
        FakeInstance inst;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", static_cast<float> (table));
        SynthyBoyController ctl (sim, host, cpu, dir.paths(), testTiming(), -1.0, &sim);
        ctl.attach (&inst);
        double now = 0.0;
        for (int i = 0; i < 35; ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
        check (ctl.restKeeper().live() && sim.shown_ && ctl.restKeeper().bakeFails() >= 1,
               tag + "unwritable host buffers degrade cleanly on GPU without dropping visibility");

        host.setAllWritability (true);
        sim.allowCopy = false;
        now += 250.0;
        ctl.tick (now);
        check (ctl.restKeeper().live() && sim.shown_, tag + "plane copy failure degrades cleanly on GPU");
        ctl.shutdown();
    }
}

void runOscADimStandbyTests()
{
    const int osca = findViewIndex ("osca");
    const int table = findMultiFrameBuiltinTable();

    // ---- XL Standby: blurred markers with native Osc A row colors (no backlight drop) ----
    {
        TempDir dir;
        VirtualHostFrame host (270, 2);
        host.paintAll (osca, 0, true, false);
        SimPlaneAndGpu sim;
        CpuCurveRenderer cpu;
        FakeInstance inst;
        inst.set ("osc1.on", 1.0f);
        inst.set ("osc1.type", 0.0f);
        inst.set ("osc1.wavetable", static_cast<float> (table));

        SynthyBoyController ctl (sim, host, cpu, dir.paths(), testTiming(), -1.0, &sim);
        ctl.attach (&inst);
        double now = 0.0;
        for (int i = 0; i < 40 && ! ctl.restKeeper().resting(); ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
        check (ctl.restKeeper().resting(), "XL dim: settled into Resting while awake (remembered patches captured)");

        const auto settledPixel = host.uiPixel (0, 500, 300);
        check ((settledPixel & 0x00ffffffu) != 0x121930u, "XL dim test samples a baked plot pixel");

        // Host enters XL blur dim without changing backlight (no backlight dir in TempDir)
        host.paintAll (osca, 0, true, false, /*blurred=*/true, /*dimFactor=*/1.0);
        for (int i = 0; i < 6; ++i)
        {
            now += 20.0;
            ctl.tick (now);
        }
        const std::string st = dir.read ("status.txt");
        check (st.find ("dimmed: yes") != std::string::npos && ctl.currentIndex() == osca && ctl.visible()
                   && ! sim.shown_ && ctl.restKeeper().resting(),
               "XL dim preserves the static curve without restarting the GPU plane (reason: " + ctl.restKeeper().lastReason() + ")");
        check (host.uiPixel (0, 500, 300) == settledPixel, "XL dim repaints the same resting graph pixels");

        // Host wakes back to awake crisp markers.
        host.paintAll (osca, 0, true, false, false, 1.0);
        for (int i = 0; i < 6; ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
        check (ctl.restKeeper().resting() && ! sim.shown_ && host.uiPixel (0, 500, 300) == settledPixel,
               "XL wake restores the static picture without restarting the GPU plane");
        ctl.shutdown();
    }

}

void runKey61GpuOnlyTest()
{
    const int osca = findViewIndex ("osca");
    const int filter1 = findViewIndex ("filter1");
    const int table = findMultiFrameBuiltinTable();

    TempDir dir;
    dir.write ("backlight/panel/brightness", "220\n");
    VirtualHostFrame host (90, 3);
    host.paintAll (osca, 0, true, false);
    SimPlaneAndGpu sim;
    sim.allowHostBake = false;
    CpuCurveRenderer cpu;
    NativeSettingsInstance inst;
    inst.set ("osc1.on", 1.0f);
    inst.set ("osc1.type", 0.0f);
    inst.set ("osc1.wavetable", static_cast<float> (table));
    inst.set ("osc1.frame", 25.0f);

    SynthyBoyController ctl (sim, host, cpu, dir.paths(), testTiming(), -1.0, &sim);
    ctl.attach (&inst);
    double now = 0.0;
    auto tick = [&] (int count) {
        for (int i = 0; i < count; ++i)
        {
            now += 25.0;
            ctl.tick (now);
        }
    };
    tick (40);
    StaticTransferSpec spec {};
    check (ctl.currentView() && ctl.currentView()->staticTransferSpec (spec) && spec.eligible,
           "Key 61: the device disables host transfer on an otherwise eligible Osc A plot");
    const auto frozen2d = sim.compositeScanoutUi (host);
    const unsigned long submitsAtRest = sim.submits;
    auto gpuOwnsPlot = [&] {
        return ctl.currentIndex() == osca && ctl.visible() && sim.shown_ && sim.planeVisible_
            && ctl.restKeeper().live() && ctl.restKeeper().bakes() == 0
            && ctl.restKeeper().bakedBufferCount() == 0;
    };
    auto plotDiff = [&] (const std::vector<uint32_t>& reference) {
        return maxDiffInRect (reference, sim.compositeScanoutUi (host), spec.region, spec.excludes, spec.numExcludes);
    };
    tick (8);
    check (gpuOwnsPlot() && sim.submits == submitsAtRest, "Key 61: settled 2D keeps its GPU buffer without any new submits");
    host.paintPage (1, osca, 0, true, false);
    host.setFront (1);
    tick (8);
    check (gpuOwnsPlot() && sim.submits == submitsAtRest && plotDiff (frozen2d) == 0,
           "Key 61: a host repaint preserves the settled 2D waveform");
    check ((host.uiPixel (1, 500, 300) & 0x00ffffffu) == 0x121930u,
           "Key 61: the host plot has no baked pixels");

    inst.setTabView (IInstanceView::kTabViewWaveView, 1);
    tick (60);
    check (gpuOwnsPlot() && plotDiff (frozen2d) > 0, "Key 61: 2D to STACK updates the GPU without baking");
    inst.setTabView (IInstanceView::kTabViewWaveView, 0);
    tick (60);
    check (gpuOwnsPlot() && plotDiff (frozen2d) == 0, "Key 61: STACK to 2D restores the same plot without baking");

    dir.write ("backlight/panel/brightness", "105\n");
    host.paintAll (osca, 0, true, false, true, 0.5);
    tick (8);
    check (gpuOwnsPlot() && plotDiff (frozen2d) > 0, "Key 61: standby presents a dimmed GPU plot without baking");
    dir.write ("backlight/panel/brightness", "220\n");
    host.paintAll (osca, 0, true, false);
    tick (35);
    check (gpuOwnsPlot() && plotDiff (frozen2d) == 0, "Key 61: wake restores the awake GPU plot without baking");

    host.paintPage (1, filter1, 0, true, false);
    host.setFront (1);
    tick (4);
    check (ctl.currentIndex() == filter1 && ctl.restKeeper().bakes() == 0
               && (host.uiPixel (1, 500, 300) & 0x00ffffffu) == 0x121930u,
           "Key 61: switching to another plugin page leaves its host buffer intact");
    host.paintPage (2, -1, 0, false, false);
    host.setFront (2);
    tick (4);
    check (! ctl.visible() && ! sim.shown_ && ! sim.planeVisible_,
           "Key 61: leaving the plugin withdraws the GPU plane");
    ctl.shutdown();
}
} // namespace

int main()
{
    runHandoffSuiteForRotation (270);   // MPC XL
    runHandoffSuiteForRotation (90);    // also verify the transfer geometry with the opposite rotation
    runOscADimStandbyTests();
    runKey61GpuOnlyTest();
    std::printf ("%s: %d failed\n", g_fails ? "FAIL" : "PASS", g_fails);
    return g_fails ? 1 : 0;
}

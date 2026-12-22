// SynthyBoy - MPC overlay: the MIXER UI, the page of the Mixer tab (the plugin draws the whole tab, page_view.h): ten channel strips (A, B, C, D, Noise, Filter 1, Filter 2, Bus 1, Bus 2, Master) over the whole
// tab (the native skin strips; this page holds only the LEVEL Q banks, the meters and the native bridge) wired to the engine's parameters. One object per (page view, plugin
// instance). Pure: no OS headers, no threads of its own; the overlay thread calls update () / touch () / tick () / draw (), with the instance as IInstanceView. Docs: docs/ui-components/screens/mixer.md.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Values: every value is written with the parameter's own format (uibind::formatValue): the level of a strip in % or dB as the parameter is, the pan as C / L 35 / R 35, the sends in %. The meters are the
// engine's stereo peak, hold and clip readouts. The Q groups are the LEVELS only (Key 61: [A, B, C, D], [NOISE, F1, F2, MAIN], [BUS 1, BUS 2]; XL: fixed strip order; the strip you touched makes its group the active one, published at the touch; PAN and the sends are touch only); a member the engine has no parameter for
// (the buses and the master have a level only; the master has no destination either) is left out: not drawn, no chip, no touch (hidden, never a dimmed dummy). The destination is a native dropdown (the host list); the page draws no control.
#pragma once

#include <array>
#include <cstdint>
#include <algorithm>

#include "../native_ui_params.h"
#include "../ui/binding.h"
#include "../ui/native_apertures.h"
#include "../ui/qgroup.h"
#include "instance_view.h"
#include "native_marker_covers.h"
#include "page_view.h"
#include "q_publish.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "ui_stack.h"
#include "synthyboy/mixer_routing.h"
#include "synthyboy/params.h"
#include "synthyboy/readout.h"

namespace synthyboy_mpc { namespace overlay {

class MixerUi
{
public:
    static constexpr int kElementPage = 5;          // the page of the Mixer tab (the oscillator is 1, the envelope 2, the LFO 3, the filter 4)

    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kStrips = 10, kMaxGroups = 3;
    // Native tab-relative strip contract; pinned against the ten skin/TUI.json frame bounds.
    static constexpr int kStripX = 10, kStripY = 10, kStripW = 115, kStripH = 606, kStripPitch = 127;

    enum class DrawPass : uint8_t { All, LiveOnly };

    /** The only parameters routed by the overlay are the ten LEVELs. Native skin cells own all other bindings. */
    static constexpr const char* kLevelKeys[kStrips] = {
        "osc1.level", "osc2.level", "osc3.level", "osc4.level", "noise.level",
        "filter1.level", "filter2.level", "bus1.level", "bus2.level", "master.volume"
    };
    /** Q bank entries index kLevelKeys directly. */
    static constexpr binding::QTable<kMaxGroups> kQ4 { { { 0, 1, 2, 3 }, { 4, 5, 6, 9 }, { 7, 8, -1, -1 } } };
    static constexpr binding::QTable<kMaxGroups> kQ16 { { { 0, 1, 2, 3 }, { 4, 5, 6, 7 }, { 8, 9, -1, -1 } } };
    static const binding::QTable<kMaxGroups>& qTable() noexcept { return ui::QGroup::wideDevice() ? kQ16 : kQ4; }
    static int stripOfSlot (int group, int slot) noexcept { return qTable().row (group, slot); }
    static int groupOfStrip (int strip) noexcept
    {
        int g = 0, s = 0;
        return qTable().find (strip, g, s) ? g : 0;
    }

    MixerUi()
    {
        for (int s = 0; s < kStrips; ++s)
            levelParams_[s] = uibind::indexOfKey (kLevelKeys[s]);
        setCanvas (kCanvasW, kCanvasH);
        selectStrip (0);
    }

    void setCanvas (int w, int h) { w_ = w; h_ = h; }

    // ---- the geometry of the native cells (the rectangles of the host skin the page leaves open) ------------------------------------------------------------------------------------------------
    ui::Rect tabRect() const noexcept { return { 0, kTabY, w_, kTabH }; }
    ui::Rect stripRect (int s) const noexcept
    {
        return { kStripX + s * kStripPitch, kTabY + kStripY, kStripW, kStripH };
    }

    bool hostConfirmed() const noexcept
    {
        return &ui::theme::L() == &ui::theme::kLook1 && drawPass_ == DrawPass::LiveOnly;
    }

    bool nativeBase() const noexcept { return useNativeCells(); }


    int topPage() const noexcept { return 0; }
    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    void setHostBackground (bool on) noexcept { drawPass_ = on ? DrawPass::LiveOnly : DrawPass::All; }
    bool hostBackground() const noexcept { return hostConfirmed(); }

    /** Reads the instance: the switches, the meters, the pages of the stack, the Q group. */
    void update (IInstanceView& inst, UiStack& stack, double nowMs, const page::Input& in)
    {
        (void) stack;
        nativeCellsAvailable_ = inst.nativeMixerCellsAvailable();
        inst.requestMeters();   // the source strips of this page: the engine measures them only while a page asks (every update of the page)
        for (int s = 0; s < kStrips; ++s)
            levelEnabled_[s] = stripLevelEditable (s, inst);

        // the meters of the engine: the six stereo fields of every channel strip (all 10 channels)
        (void) nowMs;
        for (int s = 0; s < kStrips; ++s)
        {
            if (nativeBase())
            {
                float stereo[6] {};
                if (in.live != nullptr)
                {
                    stereo[0] = in.live->stripPeakL[s]; stereo[1] = in.live->stripPeakR[s];
                    stereo[2] = in.live->stripHoldL[s]; stereo[3] = in.live->stripHoldR[s];
                    stereo[4] = in.live->stripClipL[s]; stereo[5] = in.live->stripClipR[s];
                }
                inst.setNativeMixerStereoMeter (s, stereo);
            }
        }
        inst.setUiFullOpen (! nativeBase());   // a native root keeps the ordinary Overlay Instance frame, never Frame 24
        inst.setNativeMixerActive (nativeBase());
        publishQGroup (inst);
    }

    /** The cover of the host's stale pixels (page_view_base.h drawGround; it is no drawing of the page): until the sentinel of the host's background is read the tab is covered by the canvas colour around the native strips, and the marker
        squares and the instance picture of the skin (they lie under the transparent plane) always. */
    void drawPageGround (gpu::SceneBuilder& sb) const
    {
        if (! nativeBase())
            page::ground (sb);
        else if (! hostBackground())
        {
            // A native channel strip includes its header, meters and controls.
            std::array<ui::Rect, kStrips> holes;
            for (int s = 0; s < kStrips; ++s)
                holes[s] = stripRect (s);
            ui::drawNativeCanvas (sb, tabRect(), holes);
        }
        if (nativeBase())
            drawNativeMarkerCovers (sb, "mixer");
    }

    /** Nothing is drawn by the page itself: the strips, their names, the meters and the destinations are native cells of the skin. */
    void draw (gpu::SceneBuilder&) const {}

    /** Every control of the page is a native cell of the host skin: the overlay claims no touch of the tab. */
    bool covers (int, int) const noexcept { return false; }

    /** A touch on a strip only selects it (its group becomes the active Q bank); the gesture itself belongs to the host's native control. */
    bool touch (const TouchEvent& ev, UiStack&, IInstanceView& inst, double)
    {
        if (ev.kind != TouchEvent::Down || ! tabRect().contains (ev.x, ev.y))
            return false;
        for (int s = 0; s < kStrips; ++s)
            if (stripRect (s).contains (ev.x, ev.y))
            {
                if (selectedStrip_ != s)
                {
                    selectStrip (s);
                    publishQGroup (inst);
                }
                break;
            }
        return false;
    }


    void leftTab (IInstanceView& inst) noexcept
    {
        inst.setNativeMixerActive (false);
        inst.setUiFullOpen (false);   // never leak Frame 24 into the next tab (page-load pattern P7)
        for (int s = 0; s < kStrips; ++s)
        {
            const float stereo[6] {};
            inst.setNativeMixerStereoMeter (s, stereo);
        }
    }

    void tick (double, UiStack&, IInstanceView&) {}
    bool wheel (int, int, int, UiStack&, IInstanceView&, double) { return false; }
    bool fingerDown() const noexcept { return false; }
    void dropGesture() noexcept {}
    void forgetQGroup() noexcept { qSlots_.forget(); }

private:
    int w_ = kCanvasW, h_ = kCanvasH;
    bool nativeCellsAvailable_ = false;
    DrawPass drawPass_ = DrawPass::All;
    int levelParams_[kStrips] {};
    bool levelEnabled_[kStrips] = {};
    int selectedStrip_ = 0, activeGroup_ = 0;
    QSlots qSlots_;

    /** A strip is selected: the group of its level is the active one. */
    void selectStrip (int strip) noexcept
    {
        if (strip < 0 || strip >= kStrips)
            return;
        selectedStrip_ = strip;
        activeGroup_ = groupOfStrip (strip);
    }

    /** Only generators actually stop their signal when powered off. A bypassed filter/FX still routes audio. */
    bool stripLevelEditable (int s, const IInstanceView& inst) const noexcept
    {
        const auto& route = synthyboy::MixerRouteParams::get();
        const int power = s < 4 ? route.oscOn[s] : s == 4 ? route.noiseOn : -1;
        return levelParams_[s] >= 0 && (power < 0 || inst.param (power) >= 0.5f);
    }

    bool useNativeCells() const noexcept
    {
        return w_ == page::kW && h_ == page::kH
            && (nativeCellsAvailable_ || hostConfirmed());
    }

    /** The groups of the page are the LEVELS of the strips: the active group is on Q 1 .. 4 of the Key 61 (the banks follow in order); the XL keeps them on 1 .. 4, 5 .. 8, 9 .. 10.
        PAN, the sends and the destinations are touch only. */
    void publishQGroup (IInstanceView& inst)
    {
        selectStrip (selectedStrip_);   // the device rule may have changed since the last call: the group of the selected strip follows it
        const int a = activeGroup_;
        constexpr int kN = kMaxGroups;
        qSlots_.publish (inst, kN, a, [this] (int g, int* t)
        {
            for (int k = 0; k < binding::QTable<kMaxGroups>::kSlots; ++k)
            {
                const int strip = stripOfSlot (g, k);
                t[k] = strip >= 0 && levelEnabled_[strip] ? levelParams_[strip] : -1;
            }
        });
    }
};

}} // namespace synthyboy_mpc::overlay

// SynthyBoy - MPC overlay: the FX UI, the page of the FX tab: the chain of the effects of ONE rack at a time (Main, Bus 1 or Bus 2: the rack view of the screen header) and the page of the selected effect, wired to the
// engine's FX racks (fx_rack.h: the modules of the fixed chain and the slots of the pool) and to the parameter descriptors of the effect types (fx_types.h: the name, the range and the unit of every parameter come from the
// descriptor's source key: one source of truth).: the C++ layer has no UI elements. Every control of the page (the tiles of the chain, the + tile, the header with its rack view, the move arrows, the
// power, the trash, the rack move dropdown, the choice dropdowns, the dials, the toggles) is a native component of the host skin; this page holds the DATA behind them (FxEditorModel: the table of the effect, the live controls,
// the geometry the skin lays out) and the native bridge (the chain, the header, the choices, the cells and the band lanes), the Q-Link groups (one per row of the effect) and the displays (ui::FxDisplay: the graph of every
// effect the host cannot draw). One object per (page view, plugin instance). Pure: no OS headers, no threads of its own; the overlay thread calls update () / touch () / tick () / draw (), with the instance as IInstanceView.
// Docs: docs/ui-components/screens/fx.md, mixer.md
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it shows: the page is always open. The screen header holds the rack view (MAIN | BUS 1 | BUS 2: the chain below shows that one serial rack) and, for the selected effect, the move arrows (< >: the effect moves one
// place earlier or later in its rack, a bypassed one too), the power and the trash (REMOVE: the slots of the pool are freed, the modules of the fixed chain are switched off). A native tap on a tile selects the effect; the
// + tile opens the native list of the effect types and adds the chosen one at the end of the viewed rack (an effect of a band: at the end of the band). Eight tiles are visible: the window of the chain slides with the
// selection. The panel of the effect has its rack dropdown (the effect moves to another rack and the view follows it), the tabs, up to four choice dropdowns, the display and up to ten dials / toggles in two rows (a row of
// four values is one Q group; the rows of the panel are the groups).
// THE RACKS OF THE BANDS: the page of a splitter has the data of one lane per band (FxBandData: the tile and the chain of the band). The commands of a lane (openBand, bandAdd, bandSelect, bandPower, bandMove) open the chain
// of the band (scope_): the chain row then holds the cards of that band (engine racks 3 .. 9; only the 13 modules of instance 0 that are no splitters sit in them), the header shows "< SPLITTER" (ExitBand: the way up) and the
// place of the band, and the page of the selected effect is the same table page as in the Main chain. The chain offers the types whose module is free (off and not in a band), moves the module into the band and switches it on;
// the rack dropdown of the page moves the effect to any of the ten racks; REMOVE switches the effect off and takes it out of its band. The lanes are the native BandLane component (components/native/band_lane, handles
// nativeui::fxbands): the tile and ADD open the band, a card selects or switches, a drag of the MOVE grip of a card reorders it.
// LEAVING THE TAB suspends the four banks (suspendNativeFx: writes disarmed, the display values stay readable); prepareSnapshot () fills them before the tab is ever shown (cold pre-population).
#pragma once

#include <cstdint>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../native_fx_bands.h"
#include "../native_fx_chain.h"
#include "../native_fx_cells.h"
#include "../native_fx_header.h"
#include "../filter_style_groups.h"
#include "../q_router.h"
#include "../ui/binding.h"
#include "../ui/choice_names.h"
#include "../ui/content_name.h"
#include "../ui/native_apertures.h"
#include "fx_editor_model.h"
#include "instance_view.h"
#include "native_marker_covers.h"
#include "page_view.h"
#include "q_publish.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "ui_stack.h"
#include "synthyboy/content_decode.h"
#include "synthyboy/filter_response.h"
#include "synthyboy/filters/filter_types.h"
#include "synthyboy/fx_rack.h"
#include "synthyboy/fx_types.h"
#include "synthyboy/modulation.h"
#include "synthyboy/params.h"
#include "synthyboy/readout.h"

namespace synthyboy_mpc { namespace overlay {

class FxUi
{
public:
    static constexpr int kElementPage = 6;        // the page of the FX tab (the oscillator is 1, the envelope 2, the LFO 3, the filter 4)

    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;

    enum class DrawPass : uint8_t { All, LiveOnly };

    // ---- the geometry of the native header and chain row (tab space + kTabY = screen.2: the rectangles the plugin leaves open) -----------------------------------------------
    static constexpr int kHeaderH = 56, kChainY = 64, kChainH = 96;
    static constexpr int kTileX = 12, kTileW = 132, kTileH = 84, kTilePitch = 148, kTileTop = 6, kAddTileW = 72;
    static constexpr int kVisibleTiles = nativeui::fxchain::kVisibleSlots;
    ui::Rect headerRect() const noexcept { return { 0, kTabY, w_, kHeaderH }; }
    ui::Rect chainTileRect (int i) const noexcept { return { kTileX + i * kTilePitch, kTabY + kChainY + kTileTop, kTileW, kTileH }; }
    ui::Rect chainAddRect (int count) const noexcept { return { kTileX + std::clamp (count, 0, kVisibleTiles) * kTilePitch, kTabY + kChainY + kTileTop, kAddTileW, kTileH }; }
    // ---- the native band lanes of a splitter page (nativeui::fxbands::geometry: the skin's fxNativeBandLane entries; screen coordinates) -------------------------------------------------------------------------
    static_assert (kTabY + nativeui::fxbands::geometry::kY == FxEditorModel::bandLaneRect (0).y && nativeui::fxbands::geometry::kPitch == FxEditorModel::bandLaneRect (1).y - FxEditorModel::bandLaneRect (0).y
                   && nativeui::fxbands::geometry::kX == FxEditorModel::bandLaneRect (0).x, "the lanes stand where the editor model leaves them open");
    ui::Rect bandLaneRect (int lane) const noexcept
    {
        namespace g = nativeui::fxbands::geometry;
        return { g::kX, kTabY + g::kY + lane * g::kPitch, g::kAddX + g::kAddW, g::kHeight };
    }
    ui::Rect bandTileRect (int lane) const noexcept { const auto r = bandLaneRect (lane); return { r.x, r.y, nativeui::fxbands::geometry::kTileW, r.h }; }
    ui::Rect bandAddRect (int lane) const noexcept { const auto r = bandLaneRect (lane); return { r.x + nativeui::fxbands::geometry::kAddX, r.y, nativeui::fxbands::geometry::kAddW, r.h }; }
    ui::Rect bandCardRect (int lane, int card) const noexcept
    {
        namespace g = nativeui::fxbands::geometry;
        const auto r = bandLaneRect (lane);
        return { r.x + g::kCardX + card * g::kCardPitch, r.y, g::kCardW, r.h };
    }
    ui::Rect bandPowerRect (int lane, int card) const noexcept { auto r = bandCardRect (lane, card); r.h = nativeui::fxbands::geometry::kPowerH; r.w = nativeui::fxbands::geometry::kGripX; return r; }
    ui::Rect bandGripRect (int lane, int card) const noexcept
    {
        namespace g = nativeui::fxbands::geometry;
        const auto r = bandCardRect (lane, card);
        return { r.x + g::kGripX, r.y, g::kGripW, g::kGripH };
    }
    ui::Rect bandSelectRect (int lane, int card) const noexcept
    {
        namespace g = nativeui::fxbands::geometry;
        const auto r = bandCardRect (lane, card);
        return { r.x, r.y + g::kPowerH, r.w, r.h - g::kPowerH };
    }
    bool bandsShown() const noexcept { return editorShown_ && editor_.hasBands() && editor_.bands.numBands > 0 && scope_ == 0; }
    FxUi()
    {
        plain_.assign (synthyboy::paramCount(), 0.0f);
        cardItems_.reserve (kMaxItems);
        setCanvas (kCanvasW, kCanvasH);
        setNativeControls (true);
    }

    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        editor_.setCanvas (w);
    }

    FxEditorModel& editor() noexcept { return editor_; }
    const FxEditorModel& editor() const noexcept { return editor_; }

    int selectedSlot() const noexcept { return selectedSlot_; }
    int numCards() const noexcept { return static_cast<int> (cardItems_.size()); }
    const synthyboy::FxRackItem& cardItem (int i) const noexcept { return cardItems_[static_cast<size_t> (i)]; }
    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }
    void setHostBackground (bool on) noexcept { drawPass_ = on ? DrawPass::LiveOnly : DrawPass::All; }
    bool hostBackground() const noexcept { return &ui::theme::L() == &ui::theme::kLook1 && drawPass_ == DrawPass::LiveOnly; }
    void setNativeControls (bool on) noexcept { nativeControls_ = on; setHostBackground (on); }
    bool nativeControls() const noexcept { return nativeControls_; }
    /** The tab was left: the four banks and the choices stay readable but disarm their writes (page-load pattern rule 6); the root frame is the ordinary one. Nothing is reset to 0 or empty. */
    void leftTab (IInstanceView& inst) noexcept
    {
        inst.suspendNativeFx();
        inst.setUiFullOpen (false);
    }
    int topPage() const noexcept { return 0; }
    /** The chain on the page: 0 the chain of the viewed bus (activeRack ()), 3 .. 9 the chain of that band rack (fxl::bandOfRack). */
    int scope() const noexcept { return scope_; }
    /** The rack the chain row shows: 0 Main, 1 Bus 1, 2 Bus 2 (the rack view of the screen header). */
    int activeRack() const noexcept { return activeRack_; }
    /** The first tile of the viewed chain that is in the window of eight tiles. */
    int windowStart() const noexcept { return windowStart_; }

    /** Reads the instance: the chain (only when its structure changed), the selected effect with its cells, display data and Q group; takes the presses of the native controls; publishes the banks. */
    void update (IInstanceView& inst, const UiStack& stack, double nowMs, const page::Input& in)
    {
        (void) nowMs;
        (void) stack;
        live_ = in.live;
        fxBudget_ = {};
        inst.fxBudgetStatus (fxBudget_);
        // the structure of the chain: a signature of the parameters that decide it
        readRackStructure (inst);
        const uint64_t generation = inst.stateGeneration();
        const bool sameInstance = lastInstance_ == &inst;
        const bool bindingChanged = generation != stateGeneration_ || ! sameInstance;
        const uint32_t sig = structureSignature();
        if (bindingChanged)
        {
            inst.suspendNativeFx();   // the next publish renews the input revisions of the banks: a gesture of the previous state cannot be applied
            const bool preserve = sameInstance && renderedEditorStillLive();
            selectedItem_ = preserve ? renderedItem_ : Item { false, -1 };
            if (! preserve)
                editor_.setPage (0);
            stateGeneration_ = generation;
            lastInstance_ = &inst;
            selectedSlot_ = 0;
            selectionChanged_ = true;
            dropGesture();
            qSlots_.forget();
        }
        refreshEditor (inst, sig);
        // The native editor uses the regular instance marker: the page never needs to mask the underlying tab.
        inst.setUiFullOpen (false);
        if (syncNativeChain (inst)
            || syncNativeBands (inst)
            || syncNativeHeader (inst)
            || syncNativeChoices (inst))
        {
            readRackStructure (inst);
            refreshEditor (inst, structureSignature());
        }
        syncNativeCells (inst);
        publishNative (inst);
        publishQGroup (inst);
    }

    /** Cold pre-population (page-load pattern rule 7): the data of the Main rack with its first effect (an empty chain when there is none) is read and published through `inst` BEFORE the tab is ever shown; `inst` publishes
        the banks read-only (a private view whose setNativeFx* calls publish with `interactive = false`, the banks then stay suspended). It claims no gesture, no Q group and no root frame. Called after every program or chunk
        change and at the start, with the same `in` as update (). */
    void prepareSnapshot (IInstanceView& inst, const page::Input& in)
    {
        live_ = in.live;
        fxBudget_ = {};
        inst.fxBudgetStatus (fxBudget_);
        readRackStructure (inst);
        stateGeneration_ = inst.stateGeneration();
        lastInstance_ = &inst;
        activeRack_ = 0;
        scope_ = 0;
        windowStart_ = 0;
        selectedItem_ = { false, -1 };
        selectedSlot_ = 0;
        selectionChanged_ = true;
        editor_.setPage (0);
        refreshEditor (inst, structureSignature());
        publishNative (inst);
        syncNativeCellsPublishOnly (inst);
    }

    void drawPageGround (gpu::SceneBuilder&) const noexcept {}

    void draw (gpu::SceneBuilder& sb) const
    {
        if (! hostBackground())
        {
            page::ground (sb);
            clearNativeApertures (sb);
        }
        else
            drawNativeMarkerCovers (sb, "fx");
        // the display (the graph the host cannot draw): its static part, then the live parts
        if (editorShown_ && editor_.hasDisplay() && editor_.display.kind != ui::FxDisplay::Kind::None)
        {
            editor_.display.draw (sb);
            editor_.display.drawLive (sb);
        }
        // The CPU markers (the tile outline with its CPU badge, the CPU LIMIT pill) are skin Images gated by the nativeui::fxcpu flags (cpuMarkers ()).
    }

    bool covers (int x, int y) const noexcept
    {
        const ui::Rect bounds { 0, kTabY, w_, kTabH };
        const bool inTab = bounds.contains (x, y);
        if (! inTab)
            return false;
        if (bandsShown())
            for (int l = 0; l < editor_.bands.numBands; ++l)
                for (int i = 0; i < std::min (editor_.bands.lane[l].numCards, nativeui::fxbands::kVisibleCards); ++i)
                    if (bandGripRect (l, i).contains (x, y))
                        return true;
        bool found = editorShown_ && editor_.isNativeControl (x, y);
        visitNativeChainControls ([&] (ui::Rect area) { found = found || area.contains (x, y); });
        return ! found;
    }

    bool touch (const TouchEvent& ev, UiStack& stack, IInstanceView& inst, double nowMs)
    {
        (void) stack;
        (void) nowMs;
        if (inst.stateGeneration() != stateGeneration_)
        {
            const bool held = gestureDown_;
            dropGesture();
            return held;
        }
        if (ev.kind == TouchEvent::Down)
        {
            dropGesture();
            if (! covers (ev.x, ev.y))
                return false;
            dragSignature_ = chainSig_;
            if (bandsShown())
                for (int l = 0; l < editor_.bands.numBands && bandDrag_.lane < 0; ++l)
                    for (int i = 0; i < std::min (editor_.bands.lane[l].numCards, nativeui::fxbands::kVisibleCards); ++i)
                        if (bandGripRect (l, i).contains (ev.x, ev.y))
                        {
                            bandDrag_ = { l, i };   // the MOVE grip of a card of a lane: the drop picks the place in that lane
                            break;
                        }
            gestureDown_ = true;   // the touch of a part of the page the overlay owns (the display, a MOVE grip): swallowed
            if (bandDrag_.lane < 0)
                beginDisplayDrag (ev, inst);
            return true;
        }
        if (bandDrag_.lane >= 0)
        {
            if (ev.kind == TouchEvent::Up)
            {
                const int lane = bandDrag_.lane, card = bandDrag_.card, count = std::min (editor_.bands.lane[lane].numCards, nativeui::fxbands::kVisibleCards);
                int target = card, best = 1 << 30;   // the card the finger was released over (the nearest one)
                for (int i = 0; i < count; ++i)
                {
                    const ui::Rect r = bandCardRect (lane, i);
                    const int d = std::abs (ev.x - (r.x + r.w / 2));
                    if (d < best)
                    {
                        best = d;
                        target = i;
                    }
                }
                if (target != card)
                    bandMove (inst, lane, card, target);
                dropGesture();
            }
            return true;
        }
        if (! gestureDown_)
            return false;
        if (displayDrag_.active)
        {
            applyDisplayDrag (ev, inst);
            if (ev.kind == TouchEvent::Up)
                dropGesture();
            return true;
        }
        if (ev.kind == TouchEvent::Up)
            gestureDown_ = false;
        return true;
    }

    void tick (double, UiStack&, IInstanceView&) {}

    /** The mouse wheel: every control of the page is a native cell of the host; the overlay takes no wheel. */
    bool wheel (int, int, int, UiStack&, IInstanceView&, double) { return false; }

    bool fingerDown() const noexcept { return gestureDown_; }
    void dropGesture() noexcept
    {
        gestureDown_ = false;
        bandDrag_ = {};
        displayDrag_ = {};
    }
    void forgetQGroup() noexcept { qSlots_.forget(); }
    /** The hardware knob `knobIndex` (0 .. 3) of the active row turned by `delta`: the member of the row in that slot. A knob moves by `delta` (normalised units), a number or a choice by whole steps, a toggle on / off by the sign. */
    void turnQ (int knobIndex, double delta, UiStack&, IInstanceView& inst)
    {
        if (! editorShown_ || ! editor_.powerOn || selectedSlot_ < 0 || selectedSlot_ >= numCards())
            return;
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        const int p = editor_.memberControl (editor_.activeRow(), knobIndex);
        const int idx = p >= 0 ? paramIndexOf (item, p) : -1;
        const synthyboy::ParamInfo* pi = editor_.infoOf (p);
        if (idx < 0 || pi == nullptr)
            return;
        const float plain = plainOfControl (item, inst, p);
        if (editor_.isChoice (p) || editor_.baseKind (p) == FxEditorModel::Kind::Number)
        {
            const bool toggle = editor_.baseKind (p) == FxEditorModel::Kind::Toggle;
            const long step = toggle ? (delta > 0.0 ? 1 : (delta < 0.0 ? -1 : 0)) : std::clamp<long> (std::lround (delta), -100000, 100000);
            if (step == 0)
                return;
            if (editor_.isChoice (p))
            {
                int count = pi->numChoices;
                if (std::strcmp (pi->key, "fxfilter.style") == 0)
                    count = synthyboy::filters::filterModelStyleCount (static_cast<int> (std::lround (plainOfKey (item, kindOfItem (item), inst, "fxfilter.model", 0.0f))));
                const int next = binding::turnChoice (static_cast<int> (std::lround (plain)), static_cast<int> (step), std::max (1, count));
                writeChoice (inst, item, p, next);
            }
            else
            {
                const double next = std::clamp (std::round (static_cast<double> (plain)) + static_cast<double> (step), static_cast<double> (pi->min), static_cast<double> (pi->max));
                inst.writeParam (idx, static_cast<float> (synthyboy::toNormalised (*pi, static_cast<float> (next))));
            }
            return;
        }
        const double cur = synthyboy::toNormalised (*pi, plain);
        const double next = binding::turnNorm (cur, delta);
        if (std::fabs (next - cur) >= 1.0e-12)
            uibind::writeNorm (inst, idx, next);
    }

    /** The table index of control p of the effect on the page (-1 none): the parameter of the slot of the pool for a control that is one of the type's own, else the engine's key of the control itself (the splitters,
        the modules of the fixed chain, the force enable of the reverb). The page is the one of `item` (the selected effect). */
    int paramIndexOf (const synthyboy::FxRackItem& item, int p) const noexcept
    {
        const synthyboy::ParamInfo* pi = editor_.infoOf (p);
        if (pi == nullptr)
            return -1;
        const int kind = kindOfItem (item);
        if (item.pool && kind < synthyboy::kNumFxInstanceTypes && p < synthyboy::fxTypeDescriptor (kind).count)
            return synthyboy::fxInstanceKeys (item.index).p[p];
        return static_cast<int> (pi - synthyboy::paramTable());
    }

    // ---- the commands of the native header (power, rack, panel, remove, band) and of the lanes of a splitter ------------------------------------------------------------------------------------------------
    /** POWER of the effect on the page. */
    void setPower (IInstanceView& inst, bool on) { if (selectedItem_.index >= 0) powerCard (inst, selectedItem_, on); }
    /** The rack switch of the page: the effect moves to rack `target` (the page follows it into a band or back to the buses). */
    void moveToRack (IInstanceView& inst, int target)
    {
        if (cardItems_.empty() || selectedSlot_ < 0 || selectedSlot_ >= numCards())
            return;
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        const synthyboy::FxRacks racks = synthyboy::fxRacks (plain_.data());
        target = std::clamp (target, 0, rackLimit (item));
        int count = 0;
        for (const Item& o : racks.rack[static_cast<size_t> (target)])
            count += ! (o == item);
        std::vector<synthyboy::FxWrite> writes;
        if (synthyboy::fxMove (plain_.data(), item, target, count, writes))
        {
            applyWrites (inst, writes);
            selectedItem_ = item;
            selectionChanged_ = true;
            scope_ = target >= ui::fxl::kFirstBandRack ? target : 0;   // the page follows the effect: into the band it went to, or back to the chain of the buses
            if (target < synthyboy::kNumPoolRacks)
                activeRack_ = target;   // the rack view follows it too
            windowStart_ = 0;
        }
    }
    /** The `<` / `>` of the header: the selected effect moves one place earlier (delta -1) or later (+1) in its rack, past the next effect of the chain row (a bypassed effect moves too). The effect stays selected and in the window. */
    void moveSelected (IInstanceView& inst, int delta)
    {
        if (delta != -1 && delta != 1)
            return;
        if (cardItems_.empty() || selectedSlot_ < 0 || selectedSlot_ >= numCards())
            return;
        const int neighbour = selectedSlot_ + delta;
        if (neighbour < 0 || neighbour >= numCards())
            return;
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        const Item at = cardItems_[static_cast<size_t> (neighbour)];
        const synthyboy::FxRacks racks = synthyboy::fxRacks (plain_.data());
        const int rack = std::clamp (synthyboy::fxItemRack (plain_.data(), item), 0, ui::fxl::kNumRacks - 1);
        int index = -1;   // the final place of the effect: where the neighbour stands in the whole rack (the effects the chain row does not show stay in their places)
        for (size_t i = 0; i < racks.rack[static_cast<size_t> (rack)].size(); ++i)
            if (racks.rack[static_cast<size_t> (rack)][i] == at)
                index = static_cast<int> (i);
        if (index < 0)
            return;
        std::vector<synthyboy::FxWrite> writes;
        if (synthyboy::fxMove (plain_.data(), item, rack, index, writes))
        {
            applyWrites (inst, writes);
            selectedItem_ = item;
            selectionChanged_ = true;
        }
    }
    /** REMOVE: a slot of the pool is freed, a module of instance 0 is switched off and leaves its band. */
    void removeSelected (IInstanceView& inst)
    {
        if (cardItems_.empty() || selectedSlot_ < 0 || selectedSlot_ >= numCards())
            return;
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        std::vector<synthyboy::FxWrite> writes;
        bool removed = false;
        if (item.pool)
        {
            readSlotParameters (inst, item.index);
            removed = synthyboy::fxRemoveSlot (plain_.data(), item.index, writes);
        }
        else
        {   // a module of instance 0 is switched off and leaves its band (an off module in a bus is not on the page)
            synthyboy::fxSetOn (plain_.data(), item, false, writes);
            if (synthyboy::fxItemRack (plain_.data(), item) >= ui::fxl::kFirstBandRack && item.index < 13)
                writes.push_back ({ synthyboy::fxTypeDescriptor (item.index + 1).rackIndex, 0.0f });
            removed = ! writes.empty();
        }
        if (removed)
        {
            applyWrites (inst, writes);
            selectedItem_ = { false, -1 };
            selectedSlot_ = std::max (0, selectedSlot_ - 1);
            selectionChanged_ = true;
        }
    }
    /** A cell of an effect wrote the plain value `index` of a choice (a model change of the FX filter clamps the style to the styles of the model). */
    void writeChoice (IInstanceView& inst, const synthyboy::FxRackItem& item, int p, int index)
    {
        const synthyboy::ParamInfo* pi = editor_.infoOf (p);
        const int idx = paramIndexOf (item, p);
        if (idx < 0 || pi == nullptr)
            return;
        inst.writeParam (idx, static_cast<float> (synthyboy::toNormalised (*pi, static_cast<float> (index))));
        if (std::strcmp (pi->key, "fxfilter.model") == 0)
            clampStyle (inst, item, filtersStyleCount (index));
    }

    /** The lane of band `band` of the splitter on the page: the chain of the band opens. */
    void openBand (int band)
    {
        const int rack = bandRackOfSelected (band);
        if (rack >= 0)
            enterBand (rack, { false, -1 });
    }
    /** + ADD of a lane: the chain of the band opens; its + tile (the native list of the types it can still take) adds the effect. */
    void bandAdd (int band)
    {
        const int rack = bandRackOfSelected (band);
        if (rack < 0)
            return;
        enterBand (rack, { false, -1 });
    }
    /** A tap on card `card` of a lane: the band opens with that effect selected. */
    void bandSelect (int band, int card)
    {
        const int rack = bandRackOfSelected (band);
        if (rack < 0)
            return;
        const std::vector<Item>& items = bandItems_[static_cast<size_t> (rack - ui::fxl::kFirstBandRack)];
        if (card >= 0 && card < static_cast<int> (items.size()))
            enterBand (rack, items[static_cast<size_t> (card)]);
    }
    /** The power of card `card` of a lane. */
    void bandPower (IInstanceView& inst, int band, int card, bool on)
    {
        const int rack = bandRackOfSelected (band);
        if (rack < 0)
            return;
        const std::vector<Item>& items = bandItems_[static_cast<size_t> (rack - ui::fxl::kFirstBandRack)];
        if (card >= 0 && card < static_cast<int> (items.size()))
        {
            std::vector<synthyboy::FxWrite> writes;
            synthyboy::fxSetOn (plain_.data(), items[static_cast<size_t> (card)], on, writes);
            applyWrites (inst, writes);
        }
    }
    /** A card of a lane dropped on position `target` of the same lane. */
    void bandMove (IInstanceView& inst, int band, int card, int target)
    {
        const int rack = bandRackOfSelected (band);
        if (rack < 0)
            return;
        const std::vector<Item>& items = bandItems_[static_cast<size_t> (rack - ui::fxl::kFirstBandRack)];
        if (card < 0 || card >= static_cast<int> (items.size()) || ! canMoveCard (inst, items[static_cast<size_t> (card)]))
            return;
        std::vector<synthyboy::FxWrite> writes;
        if (synthyboy::fxMove (plain_.data(), items[static_cast<size_t> (card)], rack, std::clamp (target, 0, static_cast<int> (items.size()) - 1), writes))
            applyWrites (inst, writes);
    }


private:
    using Item = synthyboy::FxRackItem;
    static constexpr int kMaxItems = nativeui::fxheader::kItems;   // the effects a chain can hold: the 16 slots of the pool and the 16 modules of the fixed chain
    int firstCard() const noexcept { return windowStart_; }
    int visibleCards() const noexcept { return std::clamp (numCards() - firstCard(), 0, kVisibleTiles); }
    /** The window of eight tiles slides with the selection: the selected effect is always in it, and an effect on the edge of the window shows its neighbour beyond (so every effect of a long chain can be reached by taps). */
    void slideWindow() noexcept
    {
        const int n = numCards();
        windowStart_ = std::clamp (windowStart_, 0, std::max (0, n - kVisibleTiles));
        if (selectedSlot_ < 0 || selectedSlot_ >= n)
            return;
        if (selectedSlot_ < windowStart_)
            windowStart_ = selectedSlot_;
        else if (selectedSlot_ >= windowStart_ + kVisibleTiles)
            windowStart_ = selectedSlot_ - kVisibleTiles + 1;
        if (selectedSlot_ == windowStart_ + kVisibleTiles - 1 && selectedSlot_ < n - 1)
            ++windowStart_;
        else if (selectedSlot_ == windowStart_ && windowStart_ > 0)
            --windowStart_;
        windowStart_ = std::clamp (windowStart_, 0, std::max (0, n - kVisibleTiles));
    }

    uint32_t structureSignature() const noexcept
    {
        uint32_t h = 2166136261u ^ static_cast<uint32_t> (scope_ * 7919 + activeRack_ * 104729);
        for (int index : synthyboy::fxRackStructureIndices())
        {
            uint32_t bits;
            const float value = plain_[static_cast<size_t> (index)];
            std::memcpy (&bits, &value, sizeof bits);
            h = (h ^ bits) * 16777619u;
        }
        return h;
    }

    /** The page of an item: the type of a slot or of a module of the chain, or the kind of a splitter (modules 13 .. 15 of the fixed chain have no type of the pool). */
    int kindOfItem (const Item& item) const noexcept
    {
        const int type = synthyboy::fxItemType (plain_.data(), item);
        if (type != synthyboy::kFxTypeNone)
            return type;
        return ! item.pool && item.index >= 13 && item.index <= 15 ? ui::fxl::kKindSplitterLh + (item.index - 13) : synthyboy::kFxTypeNone;
    }

    /** The cards of the chain row: every effect of the pool in the viewed rack and the modules of the fixed chain that are on (or selected) there, in processing order; in a band the modules of that band rack. */
    void rebuildChain()
    {
        const synthyboy::FxRacks racks = synthyboy::fxRacks (plain_.data());
        cardItems_.clear();
        for (int r = ui::fxl::kFirstBandRack; r < ui::fxl::kNumRacks; ++r)
            bandItems_[static_cast<size_t> (r - ui::fxl::kFirstBandRack)] = racks.rack[static_cast<size_t> (r)];
        if (scope_ != 0)   // the chain of a band: every module that sits in the rack (a bypassed one stays on the page, its power is off)
        {
            for (const synthyboy::FxRackItem& item : racks.rack[static_cast<size_t> (scope_)])
                if (numCards() < kMaxItems)
                    cardItems_.push_back (item);
        }
        else
        {
            for (const synthyboy::FxRackItem& item : racks.rack[static_cast<size_t> (activeRack_)])
            {
                if (numCards() >= kMaxItems)
                    break;
                if (item.pool)
                {
                    if (kindOfItem (item) != synthyboy::kFxTypeNone)
                        cardItems_.push_back (item);
                }
                else if (synthyboy::fxItemOn (plain_.data(), item) || (selectedItem_.index >= 0 && selectedItem_ == item))
                    cardItems_.push_back (item);
            }
        }
        if (cardItems_.empty())
        {
            selectedSlot_ = 0;
            selectedItem_ = { false, -1 };
            windowStart_ = 0;
            return;
        }
        int found = -1;
        for (size_t i = 0; i < cardItems_.size(); ++i)
            if (selectedItem_.index >= 0 && cardItems_[i] == selectedItem_)
                found = static_cast<int> (i);
        if (found >= 0)
            selectedSlot_ = found;
        else
        {
            selectedSlot_ = std::clamp (selectedSlot_, 0, static_cast<int> (cardItems_.size()) - 1);
            selectedItem_ = cardItems_[static_cast<size_t> (selectedSlot_)];
        }
    }

    static void upper (char* out, size_t cap, const char* in)
    {
        size_t i = 0;
        for (; in != nullptr && in[i] != '\0' && i + 1 < cap; ++i)
            out[i] = static_cast<char> (std::toupper (static_cast<unsigned char> (in[i])));
        out[i] = '\0';
    }

    /** The types a band can still take: a module of instance 0 that is no splitter, off, and not parked in a band (a module that sits in a band is a card there). */
    bool moduleFree (int module) const noexcept
    {
        const Item item { false, module };
        return module >= 0 && module < 13 && ! synthyboy::fxItemOn (plain_.data(), item) && synthyboy::fxItemRack (plain_.data(), item) < ui::fxl::kFirstBandRack;
    }
    int numFreeModules() const noexcept
    {
        int n = 0;
        for (int m = 0; m < 13; ++m)
            n += moduleFree (m) ? 1 : 0;
        return n;
    }
    /** The kinds the + tile list offers: every type and splitter in the Main chain, the free types in a band. */
    int offeredKinds (int* out) const noexcept
    {
        int n = 0;
        const bool limited = scope_ == 0 && poolFull();
        for (int k = 1; k < ui::fxl::kNumKinds; ++k)
        {
            bool offered = true;
            if (scope_ != 0)
                offered = k < ui::fxl::kKindSplitterLh && moduleFree (k - 1);
            else if (limited)
                offered = k >= ui::fxl::kKindSplitterLh && ! synthyboy::fxItemOn (plain_.data(), { false, k - 1 });
            if (offered)
                out[n++] = k;
        }
        return n;
    }

    /** The value (plain) of control p of the item, from the instance: a slot of the pool stores the normalised value of the type's own parameters (fxInstancePlain turns it into the plain value of its source), the other
        controls (the modules of the fixed chain, the splitters, the force enable of the reverb) are engine keys of their own. */
    float plainOfControl (const Item& item, IInstanceView& inst, int p) const
    {
        const synthyboy::ParamInfo* pi = editor_.infoOf (p);
        const int idx = paramIndexOf (item, p);
        if (pi == nullptr || idx < 0)
            return 0.0f;
        const float v = inst.param (idx);
        const int kind = kindOfItem (item);
        const bool own = item.pool && kind < synthyboy::kNumFxInstanceTypes && p < synthyboy::fxTypeDescriptor (kind).count;
        return own ? synthyboy::fxInstancePlain (kind, p, v) : v;
    }

    /** The value of the parameter with the key `key` of the selected effect (plain), or `def` when the effect has no such control. */
    float plainOfKey (const Item& item, int, IInstanceView& inst, const char* key, float def) const
    {
        const int p = editor_.controlOfKey (key);
        return p >= 0 && paramIndexOf (item, p) >= 0 ? plainOfControl (item, inst, p) : def;
    }

    // Graph models also need imported-law flags that have no native control.
    // Read the selected instance's source descriptor, never the fixed module's flags for a pool slot.
    float displayParamOfKey (const Item& item, int type, IInstanceView& inst, const char* key, float def) const
    {
        const auto* info = synthyboy::findParamByKey (key);
        if (info == nullptr)
            return def;
        const int index = static_cast<int> (info - synthyboy::paramTable());
        if (!item.pool)
            return inst.param (index);
        const auto& desc = synthyboy::fxTypeDescriptor (type);
        for (int p = 0; p < desc.count; ++p)
            if (desc.source[p] == index)
                return synthyboy::fxInstancePlain (type, p, inst.param (synthyboy::fxInstanceKeys (item.index).p[p]));
        return def;
    }

    // Keep table indexing for the rack helpers. The editor reads its live controls directly.
    void readRackStructure (const IInstanceView& inst)
    {
        for (int index : synthyboy::fxRackStructureIndices())
            plain_[static_cast<size_t> (index)] = inst.param (index);
    }

    // ADD and REMOVE compare the slot payload and targeting modulation routes to their defaults before emitting writes.
    void readSlotParameters (const IInstanceView& inst, int slot)
    {
        for (int index : synthyboy::fxInstanceKeys (slot).p)
            plain_[static_cast<size_t> (index)] = inst.param (index);
        for (int route = 0; route < synthyboy::kNumModSlots; ++route)
            for (int index : synthyboy::modSlotParams (route).indices())
                if (index >= 0)
                    plain_[static_cast<size_t> (index)] = inst.param (index);
    }

    void refreshEditor (IInstanceView& inst, uint32_t signature)
    {
        if (signature != chainSig_ || selectionChanged_)
        {
            chainSig_ = signature;
            selectionChanged_ = false;
            rebuildChain();
            slideWindow();
        }
        pullEditor (inst);
        if (numCards() > kVisibleTiles)
            std::snprintf (chainPath_, sizeof chainPath_, "%s%sFX %d-%d / %d",
                           scope_ != 0 ? editor_.path() : "", scope_ != 0 ? "   |   " : "",
                           firstCard() + 1, firstCard() + visibleCards(), numCards());
        else
            ui::setText (chainPath_, sizeof chainPath_, scope_ != 0 ? editor_.path() : "");
        editorShown_ = ! cardItems_.empty();
        renderedItem_ = editorShown_ ? selectedItem_ : Item { false, -1 };
    }

    bool nativeAddAvailable() const noexcept
    {
        if (scope_ == 0 && ! poolFull())
            return true;
        int kinds[ui::fxl::kNumKinds];
        return offeredKinds (kinds) > 0;
    }
    bool poolFull() const noexcept { return synthyboy::fxFirstFreeSlot (plain_.data()) < 0; }

    /** The rectangles of the native controls of the header, the chain row and the band lanes (the plugin leaves them open and takes no touch there). */
    template <typename Visit>
    void visitNativeChainControls (Visit&& visit) const
    {
        visit (headerRect());
        visit (chainAddRect (visibleCards()));
        for (int i = 0; i < visibleCards(); ++i)
            visit (chainTileRect (i));
        if (bandsShown())
            for (int l = 0; l < editor_.bands.numBands; ++l)
            {
                const FxBandData::Lane& lane = editor_.bands.lane[l];
                visit (bandTileRect (l));
                if (lane.addEnabled)
                    visit (bandAddRect (l));
                for (int i = 0; i < std::min (lane.numCards, nativeui::fxbands::kVisibleCards); ++i)
                {
                    visit (bandPowerRect (l, i));
                    visit (bandSelectRect (l, i));
                }
            }
    }

    nativeui::fxbands::State nativeBands() const noexcept
    {
        namespace b = nativeui::fxbands;
        b::State state;
        if (! bandsShown())
            return state;
        state.shown = true;
        state.bands = editor_.bands.numBands;
        state.structure = chainSig_ ^ 0x5bd1e995u;
        for (int l = 0; l < state.bands; ++l)
        {
            const FxBandData::Lane& in = editor_.bands.lane[l];
            b::Lane& out = state.lane[static_cast<size_t> (l)];
            out.kind = in.kind;
            out.band = in.band;
            out.colour = in.colour;
            out.count = std::min (in.numCards, b::kVisibleCards);   // the lane shows eight cards
            out.low = in.low;
            out.high = in.high;
            out.bypassed = in.bypassed;
            out.idle = in.idle;
            out.addAvail = in.addEnabled;
            for (int i = 0; i < out.count; ++i)
                out.cards[static_cast<size_t> (i)] = { in.cards[i].item, in.cards[i].type, in.cards[i].on };
        }
        return state;
    }

    /** The presses of the native lanes: the tile and ADD open the band, a card selects it or switches its power. */
    bool syncNativeBands (IInstanceView& inst)
    {
        namespace b = nativeui::fxbands;
        const auto state = nativeBands();
        if (! state.shown)
            return false;
        for (int handle = 0; handle < b::kHandles; ++handle)
        {
            float value;
            if (! inst.takeNativeFxBands (handle, state, value))
                continue;
            const int lane = handle / b::kLaneHandles, field = handle % b::kLaneHandles;
            bool applied = false;
            if (field == b::Open && value >= 0.5f)
            {
                openBand (lane);
                applied = true;
            }
            else if (field == b::Add && value >= 0.5f)
            {
                bandAdd (lane);
                applied = true;
            }
            else if (field >= b::Select && field < b::Power && value >= 0.5f)
            {
                bandSelect (lane, field - b::Select);
                applied = true;
            }
            else if (field >= b::Power && field < b::Power + b::kVisibleCards && field - b::Power < state.lane[static_cast<size_t> (lane)].count
                     && state.lane[static_cast<size_t> (lane)].cards[static_cast<size_t> (field - b::Power)].on != (value >= 0.5f))
            {
                bandPower (inst, lane, field - b::Power, value >= 0.5f);
                applied = true;
            }
            if (applied)
            {
                dropGesture();
                return true;
            }
        }
        return false;
    }

    /** The chain row: eight tiles of the viewed rack (the window), the + tile when something can still be added. */
    nativeui::fxchain::State nativeChain() const noexcept
    {
        namespace c = nativeui::fxchain;
        c::State state;
        int kinds[ui::fxl::kNumKinds];
        const int offered = offeredKinds (kinds);
        state.mode = nativeAddAvailable() ? c::CanAdd : c::Full;
        state.scope = scope_;
        state.structure = chainSig_ ^ (static_cast<uint32_t> (windowStart_) * 2654435761u);
        state.count = visibleCards();
        const int selected = selectedSlot_ - firstCard();
        state.selected = ! cardItems_.empty() && selected >= 0 && selected < state.count ? selected + 1 : 0;
        for (int i = 0; i < offered; ++i)
            state.offered |= 1u << (kinds[i] - 1);
        for (int i = 0; i < state.count; ++i)
        {
            const auto& item = cardItem (firstCard() + i);
            state.cards[static_cast<size_t> (i)] = { item.index + (item.pool ? synthyboy::kNumFxSlots : 0),
                kindOfItem (item), synthyboy::fxItemRack (plain_.data(), item), synthyboy::fxItemOn (plain_.data(), item) };
        }
        return state;
    }

    /** The presses of the chain row: a tap on a tile selects it (the window slides), the + tile adds the type the native list chose. */
    bool syncNativeChain (IInstanceView& inst)
    {
        namespace c = nativeui::fxchain;
        const auto state = nativeChain();
        for (int action = c::Select; action <= c::Menu; ++action)
        {
            if (action >= c::Select + c::kVisibleSlots && action < c::Menu)
                continue;
            float value;
            if (! inst.takeNativeFxChain (action, state, value))
                continue;
            bool applied = false;
            if (action < c::Select + c::kVisibleSlots)
            {
                const int slot = action - c::Select;
                if (value >= 0.5f && slot < state.count && firstCard() + slot != selectedSlot_)
                {
                    selectCard (firstCard() + slot);
                    applied = true;
                }
            }
            else
            {
                const int type = static_cast<int> (std::lround (value * c::kTypes));
                applied = type > 0 && state.available (type - 1) && addEffect (inst, type);
            }
            if (applied)
            {
                dropGesture();
                return true;
            }
        }
        return false;
    }

    /** The header of the page: the rack view and the way up from a band are always there; the rest belongs to the selected effect. */
    nativeui::fxheader::State nativeHeader() const noexcept
    {
        namespace h = nativeui::fxheader;
        h::State state;
        state.activeRack = std::clamp (activeRack_, 0, synthyboy::kNumPoolRacks - 1);
        state.inBand = scope_ != 0;
        state.path = chainPath_;
        state.hasSelection = editorShown_ && selectedItem_.index >= 0 && editor_.nativeLayout() != 0;
        if (! state.hasSelection)
            return state;
        const auto& ed = editor_;
        state.item = selectedItem_.index + (selectedItem_.pool ? synthyboy::kNumFxSlots : 0);
        state.kind = kindOfItem (selectedItem_);
        state.layout = ed.nativeLayout() == 2 ? h::SplitterLanes : h::EffectPanel;
        state.rack = ed.rackIndex;
        const int mask = ed.bandDisabledMask();
        state.bandMode = ! ed.nativeBandShown() ? h::NoBand : mask == 4 ? h::LowAndMid : mask == 1 ? h::MidAndHigh : h::AllBands;
        state.band = state.bandMode != h::NoBand ? ed.effectiveBand() : -1;
        state.tab = ed.pageIndex();
        state.panelCount = ed.numPages();
        state.powerOn = ed.powerOn;
        state.canMoveLeft = selectedSlot_ > 0;
        state.canMoveRight = selectedSlot_ >= 0 && selectedSlot_ < numCards() - 1;
        for (int i = 0; i < nativeui::kFxChoices; ++i)
            state.choiceGate[i] = nativeChoice (i).live();
        state.title = ed.title();
        state.notice = ed.notice;
        for (int i = 0; i < 3 && i < ed.numPages(); ++i)
            state.tabLabels[i] = ed.pageName (i);
        return state;
    }

    /** The presses of the header: the rack view, the way up from a band, the move arrows, the power, the trash, the rack move dropdown and the panel tabs. */
    bool syncNativeHeader (IInstanceView& inst)
    {
        namespace h = nativeui::fxheader;
        const auto state = nativeHeader();
        for (int field = h::Power; field < h::kFields; ++field)
        {
            float value;
            if (! inst.takeNativeFxHeader (field, state, value))
                continue;
            bool applied = false;
            if (field == h::ActiveRack)
            {
                const int rack = std::clamp (static_cast<int> (std::lround (value * 2.0f)), 0, synthyboy::kNumPoolRacks - 1);
                if (rack != activeRack_ && scope_ == 0)
                {
                    viewRack (rack);
                    applied = true;
                }
            }
            else if (field == h::ExitBand)
            {
                if (value >= 0.5f && scope_ != 0)
                {
                    leaveBand();
                    applied = true;
                }
            }
            else if (field == h::Power)
            {
                if ((value >= 0.5f) != state.on())
                {
                    setPower (inst, value >= 0.5f);
                    applied = true;
                }
            }
            else if (field == h::Rack)
            {
                const int rack = static_cast<int> (std::lround (value * (state.rackCount() - 1)));
                if (rack != state.rack)
                {
                    moveToRack (inst, rack);
                    applied = true;
                }
            }
            else if (field == h::Page)
            {
                const int panel = static_cast<int> (std::lround (value * 2.0f));
                if (panel >= 0 && panel < state.tabCount() && panel != state.tabIndex())
                {
                    editor_.setPage (panel);
                    applied = true;
                }
            }
            else if (field == h::Remove)
            {
                if (value >= 0.5f)
                {
                    removeSelected (inst);
                    applied = true;
                }
            }
            else if (field == h::MoveLeft || field == h::MoveRight)
            {
                if (value >= 0.5f)
                {
                    moveSelected (inst, field == h::MoveLeft ? -1 : 1);
                    applied = true;
                }
            }
            if (applied)
            {
                dropGesture();
                return true;
            }
        }
        return false;
    }

    /** The four choice dropdowns of the panel (Choice 0 .. 3): the live control of each slot of the table of the effect, or the view-local BAND selector of the compressor. */
    nativeui::ChoiceSlot nativeChoice (int index) const noexcept
    {
        nativeui::ChoiceSlot slot;
        const auto& ed = editor_;
        if (! editorShown_ || ed.nativeLayout() != 1)
            return slot;
        const int p = ed.choiceControl (index);
        if (p < 0)
            return slot;
        ed.nameOf (p, slot.label, sizeof slot.label);
        if (p == FxEditorModel::kSel)
        {
            slot.target = nativeui::ChoiceSlot::kBandTarget;
            slot.kind = nativeui::kFxDial;
            return slot;
        }
        const auto* source = ed.infoOf (p);
        if (source == nullptr)
            return slot;
        slot.target = paramIndexOf (selectedItem_, p);
        slot.source = synthyboy::findParamIndex (source->id);
        slot.kind = ed.nativeKindOf (p);
        return slot;
    }

    /** The presses of the choice dropdowns: a choice is written to the engine at once (a model change of the FX filter clamps the style); BAND selects the band the Q groups and the display follow. */
    bool syncNativeChoices (IInstanceView& inst)
    {
        auto& ed = editor_;
        for (int index = 0; index < nativeui::kFxChoices; ++index)
        {
            const nativeui::ChoiceSlot slot = nativeChoice (index);
            float value;
            if (! slot.live() || ! inst.takeNativeFxChoice (index, slot, value))
                continue;
            if (slot.isBand())
            {
                const int band = std::clamp (static_cast<int> (std::lround (value * 2.0f)), 0, 2);
                if (nativeHeader().permitsBand (band))
                {
                    ed.setBand (band);   // a view-local choice, no parameter: the next refresh publishes the Q groups of the band
                    return true;
                }
                continue;
            }
            if (slot.target < 0 || slot.source < 0 || ! ed.powerOn)
                continue;
            const nativeui::FxCell cell { slot.target, slot.source, slot.kind };
            if (std::strcmp (synthyboy::paramTable()[slot.source].key, "fxfilter.style") == 0)
            {
                // the grouped list: the row is a (model, style) pair, both parameters of the effect are written together
                int model = 0, style = 0;
                const int modelP = ed.controlOfKey ("fxfilter.model");
                const int modelIdx = modelP >= 0 ? paramIndexOf (selectedItem_, modelP) : -1;
                if (modelIdx < 0 || ! nativeui::filterstyles::decode (value, model, style))
                    continue;
                const auto& modelInfo = *ed.infoOf (modelP);
                const auto& styleInfo = synthyboy::paramTable()[cell.source];
                const float modelNorm = synthyboy::toNormalised (modelInfo, static_cast<float> (model));
                const float styleNorm = synthyboy::toNormalised (styleInfo, static_cast<float> (style));
                if (std::fabs (synthyboy::toNormalised (modelInfo, inst.param (modelIdx)) - modelNorm) <= 1.0e-6f
                    && std::fabs (synthyboy::toNormalised (styleInfo, inst.param (cell.target)) - styleNorm) <= 1.0e-6f)
                    continue;
                ed.setActiveRow (std::max (0, ed.rowOfControl (ed.choiceControl (index))));
                inst.writeParam (modelIdx, modelNorm);
                inst.writeParam (cell.target, styleNorm);
                pullEditor (inst);
                return true;
            }
            const float norm = nativeui::fxEngineValue (cell, value);
            const auto& real = synthyboy::paramTable()[cell.target];
            if (std::fabs (synthyboy::toNormalised (real, inst.param (cell.target)) - norm) > 1.0e-6f)
            {
                const int p = ed.choiceControl (index);
                const int row = ed.rowOfControl (p);
                if (row >= 0)
                    ed.setActiveRow (row);
                inst.writeParam (cell.target, norm);
                pullEditor (inst);
                return true;
            }
        }
        return false;
    }

    /** Publishes the four banks and the choices (the cells follow in syncNativeCells): the values and texts first, the gates and the layout last. */
    void publishNative (IInstanceView& inst) const
    {
        nativeui::ChoiceSlot choices[nativeui::kFxChoices];
        for (int i = 0; i < nativeui::kFxChoices; ++i)
            choices[i] = nativeChoice (i);
        inst.setNativeFxChoices (choices, nativeui::kFxChoices);
        inst.setNativeFxChain (nativeChain());
        inst.setNativeFxBands (nativeBands());
        inst.setNativeFxHeader (nativeHeader());
        inst.setNativeFxCpu (cpuMarkers());
    }

    /** The flags of the FX tab the skin gates on (native_fx_cpu.h): bit `fxcpu::kOneRow` = the page of the open panel has one row of controls; the CPU markers: bit i = the effect in chain tile i is bypassed by the tier-low 35% FX CPU budget, bit `fxcpu::kDisplay` = the effect of the open
        panel is (only while the panel shows a display: the pill sits under it). */
    uint32_t cpuMarkers() const noexcept
    {
        uint32_t bits = editorShown_ && editor_.oneRow() ? 1u << nativeui::fxcpu::kOneRow : 0u;
        if (fxBudget_.overModules == 0u && fxBudget_.overSlots == 0u)
            return bits;
        const int n = std::min (visibleCards(), nativeui::fxcpu::kTiles);
        for (int i = 0; i < n; ++i)
            if (itemOverBudget (cardItem (firstCard() + i)))
                bits |= 1u << i;
        if (editorShown_ && editor_.hasDisplay() && editor_.display.kind != ui::FxDisplay::Kind::None && itemOverBudget (selectedItem_))
            bits |= 1u << nativeui::fxcpu::kDisplay;
        return bits;
    }

    void clearNativeApertures (gpu::SceneBuilder& sb) const
    {
        const auto clear = [&] (ui::Rect area) { ui::clearNativeCell (sb, area); };
        visitNativeChainControls (clear);
        if (editorShown_)
            editor_.visitNativeControls (clear);
    }

    /** The control of slot `slot` (0 .. 9) of the grid of the panel: the engine parameter behind it, the format of its source and the kind of cell. */
    nativeui::FxCell nativeCell (int slot) const noexcept
    {
        const auto& ed = editor_;
        if (! editorShown_)
            return {};
        const int p = ed.slotControl (slot);
        const int kind = ed.nativeKindOf (p);
        if (kind == nativeui::kFxHidden)
            return {};
        const auto* source = ed.infoOf (p);
        return { paramIndexOf (selectedItem_, p), synthyboy::findParamIndex (source->id), kind };
    }

    /** The cells of the grid: the presses of the dials and toggles are written to the engine, then the cells of the (possibly changed) page are published. A page, rack or power change swaps the cells in one publish: no empty pass. */
    void syncNativeCells (IInstanceView& inst)
    {
        auto& ed = editor_;
        const int layout = editorShown_ ? ed.nativeLayout() : 0;
        if (layout == 0)
        {
            nativeui::FxCell none[nativeui::kFxSlotCount];
            inst.setNativeFxCells (0, none);
            return;
        }
        for (int slot = 0; slot < nativeui::kFxSlotCount; ++slot)
        {
            const auto cell = nativeCell (slot);
            float value;
            if (inst.takeNativeFxCell (slot, cell, value) && cell.target >= 0 && ed.powerOn)
            {
                const float norm = nativeui::fxEngineValue (cell, value);
                const auto& real = synthyboy::paramTable()[cell.target];
                const float before = synthyboy::toNormalised (real, inst.param (cell.target));
                if (std::fabs (before - norm) > 1.0e-6f)
                {
                    const int row = ed.rowOfControl (ed.slotControl (slot));
                    if (row >= 0)
                        ed.setActiveRow (row);
                    inst.writeParam (cell.target, norm);
                    // A change to SYNC, BAND MODE or MODEL can replace cells;
                    // the following queued writes see only that updated layout.
                    pullEditor (inst);
                    if (ed.nativeLayout() != layout)
                        break;
                }
            }
        }
        syncNativeCellsPublishOnly (inst);
    }
    void syncNativeCellsPublishOnly (IInstanceView& inst) const
    {
        const int layout = editorShown_ ? editor_.nativeLayout() : 0;
        nativeui::FxCell cells[nativeui::kFxSlotCount];
        if (layout != 0)
            for (int slot = 0; slot < nativeui::kFxSlotCount; ++slot)
                cells[slot] = nativeCell (slot);
        inst.setNativeFxCells (layout, cells);
    }

    /** The rack view of the header: the chain row shows rack `rack` (0 Main, 1 Bus 1, 2 Bus 2), its first effect is selected. */
    void viewRack (int rack) noexcept
    {
        activeRack_ = std::clamp (rack, 0, synthyboy::kNumPoolRacks - 1);
        selectedItem_ = { false, -1 };
        selectedSlot_ = 0;
        windowStart_ = 0;
        selectionChanged_ = true;
        editor_.setActiveRow (0);
        qSlots_.forget();
    }

    /** The style count of a model of the FX filter. */
    static int filtersStyleCount (int model) noexcept { return synthyboy::filters::filterModelStyleCount (model); }

    /** A style beyond the styles of the model is written back to the last one of them. */
    void clampStyle (IInstanceView& inst, const Item& item, int count)
    {
        const int styleP = editor_.controlOfKey ("fxfilter.style");
        const int styleIdx = styleP >= 0 ? paramIndexOf (item, styleP) : -1;
        if (styleIdx < 0 || count <= 0)
            return;
        if (static_cast<int> (std::lround (plainOfControl (item, inst, styleP))) >= count)
        {
            const synthyboy::ParamInfo* spi = editor_.infoOf (styleP);
            if (spi != nullptr)
                inst.writeParam (styleIdx, static_cast<float> (synthyboy::toNormalised (*spi, static_cast<float> (count - 1))));
        }
    }

    /** The page of the selected effect from the instance: the table of its controls, which ones are live, the header facts, the display. The values of the cells are the host's own (the native bridge reads the engine). */
    void pullEditor (IInstanceView& inst)
    {
        if (cardItems_.empty() || selectedSlot_ >= static_cast<int> (cardItems_.size()))
        {
            // An empty band still has a route and a way back to its splitter.
            pullPath (editor_, scope_ != 0 ? scope_ : activeRack_);
            return;
        }
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        const int kind = kindOfItem (item);
        FxEditorModel& ed = editor_;
        ed.notice[0] = '\0';
        if (kind == synthyboy::kFxTypeConvolve && (inst.missingContent() & (1u << 6)) != 0)   // the impulse of Convolve is not there: the effect is bypassed, the page says which file it wants
        {
            std::string nm;
            const std::shared_ptr<const synthyboy::StateContent> c = inst.content();
            if (c != nullptr && ! c->impulses.empty())
                nm = ui::contentname::display (c->impulses[0].name, c->impulses[0].file);
            if (nm.empty())
                std::snprintf (ed.notice, sizeof ed.notice, "content missing");
            else
                std::snprintf (ed.notice, sizeof ed.notice, "content missing: %s", nm.c_str());
        }
        ed.setType (kind, true);   // every effect can be removed: a slot of the pool is freed, a module of instance 0 is switched off and leaves its band
        // the state of the effect decides which controls are live (the table of the effect, ui/fx_layout.h): the rows that have nothing live close up
        ed.setState ([&] (const char* key) { return plainOfKey (item, kind, inst, key, 0.0f); });
        const int styleP = ed.controlOfKey ("fxfilter.style");
        if (styleP >= 0 && paramIndexOf (item, styleP) >= 0)   // a model with fewer styles than the stored one: the style is the last of the model
            clampStyle (inst, item, filtersStyleCount (static_cast<int> (std::lround (plainOfKey (item, kind, inst, "fxfilter.model", 0.0f)))));
        // the power, the rack
        ed.powerOn = synthyboy::fxItemOn (plain_.data(), item);
        ed.setModuleEnabled (ed.powerOn);
        const int rack = synthyboy::fxItemRack (plain_.data(), item);
        ed.rackCount = rackChoices (item);
        ed.rackIndex = std::clamp (rack, 0, ed.rackCount - 1);
        pullPath (ed, rack);
        if (ed.hasBands())
            pullBands (inst, item, kind);
        pullDisplay (inst, item, kind, ed.display);
    }

    /** The racks an item can be moved to: the ten of the engine for a module of instance 0 that is no splitter (Main, Bus 1, Bus 2 and the seven band racks), else the three buses. */
    static int rackChoices (const Item& item) noexcept { return ! item.pool && item.index < 13 ? ui::fxl::kNumRacks : synthyboy::kNumPoolRacks; }

    /** The place of the effect over its name: "MAIN CHAIN", "BUS 1 CHAIN", or for an effect of a band "MAIN CHAIN > SPLITTER L/M/H > MID BAND" (the chain the splitter sits in). */
    void pullPath (FxEditorModel& ed, int rack)
    {
        char path[72];
        int kind = 0, band = 0;
        if (rack >= ui::fxl::kFirstBandRack && ui::fxl::bandOfRack (rack, kind, band))
        {
            char sp[24];
            upper (sp, sizeof sp, ui::fxl::layoutOf (kind).name);
            const int splitterRack = synthyboy::fxItemRack (plain_.data(), { false, 13 + (kind - ui::fxl::kKindSplitterLh) });
            std::snprintf (path, sizeof path, "%s CHAIN  >  %s  >  %s BAND", ui::fxl::rackName (splitterRack), sp, ui::fxl::bandName (kind, band));
        }
        else
            std::snprintf (path, sizeof path, "%s CHAIN", ui::fxl::rackName (rack));
        ed.setPath (path);
    }

    /** The lanes of the page of a splitter: per band the facts of the tile and the cards of its rack. */
    void pullBands (IInstanceView& inst, const Item& item, int kind)
    {
        FxBandData& board = editor_.bands;
        const int nb = ui::fxl::bandsOfSplitter (kind);
        const bool splitterOn = synthyboy::fxItemOn (plain_.data(), item);
        const char* const pre = kind == ui::fxl::kKindSplitterLh ? "splitter_lh." : (kind == ui::fxl::kKindSplitterLmh ? "splitter_lmh." : "splitter_ms.");
        auto val = [&] (const char* suffix, float def) { return plainOfKey (item, kind, inst, (std::string (pre) + suffix).c_str(), def); };
        float f1 = 0.0f, f2 = 0.0f;
        if (kind == ui::fxl::kKindSplitterLh)
            f1 = val ("freq", 500.0f);
        else if (kind == ui::fxl::kKindSplitterLmh)
        {
            f1 = val ("freq_low", 200.0f);
            f2 = val ("freq_high", 3000.0f);
        }
        board.numBands = std::min (nb, FxBandData::kMaxBands);
        for (int b = 0; b < board.numBands; ++b)
        {
            const int rack = ui::fxl::bandRack (kind, b);
            const std::vector<Item>& items = bandItems_[static_cast<size_t> (rack - ui::fxl::kFirstBandRack)];
            const int n = std::min (static_cast<int> (items.size()), FxBandData::kMaxCards);
            FxBandData::Lane& lane = board.lane[b];
            lane.kind = kind;
            lane.band = b;
            lane.numCards = n;
            for (int i = 0; i < n; ++i)
            {
                FxBandData::Card& card = lane.cards[i];
                card.item = items[static_cast<size_t> (i)].index;
                card.type = kindOfItem (items[static_cast<size_t> (i)]);
                card.on = synthyboy::fxItemOn (plain_.data(), items[static_cast<size_t> (i)]);
            }
            lane.addEnabled = numFreeModules() > 0 && n < FxBandData::kMaxCards;
            lane.idle = ! splitterOn;
            lane.low = f1;
            lane.high = f2;
            lane.colour = kind == ui::fxl::kKindSplitterMs ? (b == 0 ? 0 : 3) : (b == 0 ? 0 : (b == nb - 1 ? 3 : 1));
            if (kind == ui::fxl::kKindSplitterMs)
                lane.bypassed = val (b == 0 ? "mid_bypass" : "side_bypass", 0.0f) > 0.5f;
            else
                lane.bypassed = val (b == 0 ? "low_bypass" : (b == nb - 1 ? "high_bypass" : "mid_bypass"), 0.0f) > 0.5f;
        }
    }


    static float beatsOfDivision (int d) noexcept
    {
        static const float kBeats[9] = { 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 0.0625f };
        return kBeats[std::clamp (d, 0, 8)];
    }
    /** The delay time in milliseconds: free, or a note value at the tempo of the host (straight, dotted, triplet). */
    float delayMs (const Item& item, int type, IInstanceView& inst, const char* timeKey, const char* divKey) const
    {
        const int sync = static_cast<int> (std::lround (plainOfKey (item, type, inst, "delay.sync", 1.0f)));
        if (sync <= 0)
            return plainOfKey (item, type, inst, timeKey, 300.0f);
        const float factor = sync == 2 ? 1.5f : (sync == 3 ? 2.0f / 3.0f : 1.0f);
        return beatsOfDivision (static_cast<int> (std::lround (plainOfKey (item, type, inst, divKey, 5.0f)))) * factor * static_cast<float> (60000.0 / std::max (20.0, inst.bpm()));
    }

    void pullDisplay (IInstanceView& inst, const Item& item, int type, ui::FxDisplay& d)
    {
        using K = ui::FxDisplay::Kind;
        switch (d.kind)
        {
            case K::Eq:
            {
                auto band = [&] (ui::FxDisplay::EqBand& b, const char* base, bool optional)
                {
                    char key[40];
                    std::snprintf (key, sizeof key, "%s.mode", base);
                    const int mode = static_cast<int> (std::lround (plainOfKey (item, type, inst, key, 0.0f)));
                    b.used = ! optional || mode > 0;
                    b.mode = optional ? std::max (0, mode - 1) : mode;
                    std::snprintf (key, sizeof key, "%s.cutoff", base);
                    b.freq = plainOfKey (item, type, inst, key, 1000.0f);
                    std::snprintf (key, sizeof key, "%s.gain", base);
                    b.gainDb = plainOfKey (item, type, inst, key, 0.0f);
                    std::snprintf (key, sizeof key, "%s.resonance", base);
                    b.resonance = plainOfKey (item, type, inst, key, 30.0f);
                };
                band (d.eq.low, "eq.low", false);
                band (d.eq.mid, "eq.mid", false);
                band (d.eq.mid2, "eq.mid2", true);
                band (d.eq.high, "eq.high", false);
                d.eq.law = static_cast<int> (std::lround (plainOfKey (item, type, inst, "eq.law", 0.0f)));
                d.eq.sampleRate = inst.sampleRate() > 0.0 ? static_cast<float> (inst.sampleRate()) : 48000.0f;
                break;
            }
            case K::Compressor:
            {
                static const char* const kBand[3] = { "low", "mid", "high" };
                for (int b = 0; b < 3; ++b)
                {
                    char key[48];
                    ui::FxDisplay::CompBand& cb = d.comp.band[b];
                    std::snprintf (key, sizeof key, "compressor.%s.lower_threshold", kBand[b]); cb.lowerThr = plainOfKey (item, type, inst, key, -40.0f);
                    std::snprintf (key, sizeof key, "compressor.%s.upper_threshold", kBand[b]); cb.upperThr = plainOfKey (item, type, inst, key, -20.0f);
                    std::snprintf (key, sizeof key, "compressor.%s.lower_ratio", kBand[b]); cb.lowerRatio = plainOfKey (item, type, inst, key, 0.0f) * 0.01f;
                    std::snprintf (key, sizeof key, "compressor.%s.upper_ratio", kBand[b]); cb.upperRatio = plainOfKey (item, type, inst, key, 50.0f) * 0.01f;
                    std::snprintf (key, sizeof key, "compressor.%s.gain", kBand[b]); cb.gainDb = plainOfKey (item, type, inst, key, 0.0f);
                }
                d.comp.bands = static_cast<int> (std::lround (plainOfKey (item, type, inst, "compressor.bands", 0.0f)));
                d.comp.mode = static_cast<int> (std::lround (plainOfKey (item, type, inst, "compressor.limit", 0.0f)));
                d.comp.mix = plainOfKey (item, type, inst, "compressor.mix", 100.0f) * 0.01f;
                // the band of the row of knobs that is on screen (the first live member of the active row names it)
                {
                    const FxEditorModel& ed = editor_;
                    const int first = ed.activeRow();
                    int pm = -1;
                    for (int c = 0; c < 4 && pm < 0; ++c)
                        pm = ed.controlInCell (first, c);
                    const char* k = pm >= 0 && ed.infoOf (pm) != nullptr ? ed.infoOf (pm)->key : "";
                    d.comp.activeBand = std::strstr (k, ".low.") != nullptr ? 0 : (std::strstr (k, ".high.") != nullptr ? 2 : ed.effectiveBand());   // a row of one band's values names it, else the band the BAND selector has
                }
                break;
            }
            case K::Delay:
            {
                d.delay.timeMs1 = delayMs (item, type, inst, "delay.time", "delay.division");
                d.delay.timeMs2 = delayMs (item, type, inst, "delay.time2", "delay.division2");
                d.delay.feedback = plainOfKey (item, type, inst, "delay.feedback", 40.0f) * 0.01f;
                d.delay.style = static_cast<int> (std::lround (plainOfKey (item, type, inst, "delay.style", 1.0f)));
                d.delay.offsetL = plainOfKey (item, type, inst, "delay.offset_left", 1.0f);
                d.delay.offsetR = plainOfKey (item, type, inst, "delay.offset", 1.0f);
                break;
            }
            case K::Filter:
                pullFilter (inst, item, type, d);
                break;
            case K::Distortion:
                d.dist.type = static_cast<int> (std::lround (plainOfKey (item, type, inst, "distortion.type", 0.0f)));
                d.dist.driveDb = plainOfKey (item, type, inst, "distortion.drive", 0.0f);
                d.dist.mix = plainOfKey (item, type, inst, "distortion.mix", 100.0f) * 0.01f;
                {   // where the signal is now: the meter of the rack's input (the bus meters are before their racks; the main rack: the master meter, after it), 0 = -60 dBFS .. 1 = full scale
                    const int rk = std::clamp (synthyboy::fxItemRack (plain_.data(), item), 0, 2);
                    const float pk = live_ != nullptr ? live_->stripPeak[rk == 0 ? 9 : 6 + rk] : 0.0f;
                    d.dist.inLevel = pk > 0.005f ? std::pow (10.0f, (pk * 60.0f - 60.0f) / 20.0f) : -1.0f;
                }
                break;
            case K::Reverb:
                d.reverb.sampleRate = inst.sampleRate() > 0.0 ? static_cast<float> (inst.sampleRate()) : 48000.0f;
                d.reverb.type = static_cast<int> (std::lround (plainOfKey (item, type, inst, "reverb.type", 0.0f)));
                d.reverb.room = static_cast<int> (std::lround (plainOfKey (item, type, inst, "reverb.room", 2.0f)));
                d.reverb.erSize = plainOfKey (item, type, inst, "reverb.er_size", 50.0f) * 0.01f;
                d.reverb.feedback = plainOfKey (item, type, inst, "reverb.feedback", 50.0f) * 0.01f;
                d.reverb.lowDampDb = plainOfKey (item, type, inst, "reverb.low_shelf_gain", 0.0f);
                d.reverb.lowCutHz = plainOfKey (item, type, inst, "reverb.pre_low_cut", 20.0f);
                d.reverb.classic = displayParamOfKey (item, type, inst, "reverb.classic_mix", 0.0f) > 0.5f;
                d.reverb.predelayMs = plainOfKey (item, type, inst, "reverb.predelay", 0.0f);
                d.reverb.decayMs = plainOfKey (item, type, inst, "reverb.decay", 1500.0f);
                d.reverb.dampDb = plainOfKey (item, type, inst, "reverb.high_shelf_gain", -1.0f);
                d.reverb.size = plainOfKey (item, type, inst, "reverb.size", 50.0f) * 0.01f;
                d.reverb.mix = plainOfKey (item, type, inst, "reverb.mix", 25.0f) * 0.01f;
                break;
            case K::Chorus:
                d.chorus.classic = displayParamOfKey (item, type, inst, "chorus.classic_phase", -1.0f) >= 0.0f;
                d.chorus.sampleRate = inst.sampleRate() > 0.0 ? static_cast<float> (inst.sampleRate()) : 48000.0f;
                d.chorus.voices = static_cast<int> (std::lround (plainOfKey (item, type, inst, "chorus.voices", 4.0f)));
                d.chorus.rateHz = ui::fxdisp::chorusRateHz (
                    plainOfKey (item, type, inst, "chorus.rate", 0.4f),
                    static_cast<int> (std::lround (plainOfKey (item, type, inst, "chorus.sync", 0.0f))),
                    static_cast<int> (std::lround (plainOfKey (item, type, inst, "chorus.division", 8.0f))), inst.bpm());
                d.chorus.depth = plainOfKey (item, type, inst, "chorus.depth", 50.0f) * 0.01f;
                d.chorus.feedback = plainOfKey (item, type, inst, "chorus.feedback", 40.0f) * 0.01f;
                d.chorus.delay1Ms = plainOfKey (item, type, inst, "chorus.delay1", 2.0f);
                d.chorus.delay2Ms = plainOfKey (item, type, inst, "chorus.delay2", 8.0f);
                d.chorus.cutoffHz = plainOfKey (item, type, inst, "chorus.filter_cutoff", 260.0f);
                d.chorus.spread = plainOfKey (item, type, inst, "chorus.filter_spread", 100.0f) * 0.01f;
                d.chorus.mix = plainOfKey (item, type, inst, "chorus.mix", 50.0f) * 0.01f;
                break;
            case K::Flanger:
                d.flanger.sampleRate = inst.sampleRate() > 0.0 ? static_cast<float> (inst.sampleRate()) : 48000.0f;
                d.flanger.centerHz = plainOfKey (item, type, inst, "flanger.center", 330.0f);
                d.flanger.depth = plainOfKey (item, type, inst, "flanger.depth", 50.0f) * 0.01f;
                d.flanger.feedback = plainOfKey (item, type, inst, "flanger.feedback", 50.0f) * 0.01f;
                d.flanger.phaseDeg = plainOfKey (item, type, inst, "flanger.phase_offset", 120.0f);
                d.flanger.mix = plainOfKey (item, type, inst, "flanger.mix", 50.0f) * 0.01f;
                break;
            case K::Phaser:
                d.phaser.sampleRate = inst.sampleRate() > 0.0 ? static_cast<float> (inst.sampleRate()) : 48000.0f;
                d.phaser.centerHz = plainOfKey (item, type, inst, "phaser.center", 2000.0f);
                d.phaser.depthSt = plainOfKey (item, type, inst, "phaser.depth", 24.0f);
                d.phaser.depth2St = plainOfKey (item, type, inst, "phaser.depth2", 0.0f);
                d.phaser.blend = plainOfKey (item, type, inst, "phaser.blend", 50.0f) * 0.01f;
                d.phaser.feedback = plainOfKey (item, type, inst, "phaser.feedback", 50.0f) * 0.01f;
                d.phaser.phaseDeg = plainOfKey (item, type, inst, "phaser.phase_offset", 120.0f);
                d.phaser.mix = plainOfKey (item, type, inst, "phaser.mix", 50.0f) * 0.01f;
                break;
            case K::HyperDim:
                d.hyperDim.classic = displayParamOfKey (item, type, inst, "hyperdim.classic_mode", 0.0f) > 0.5f;
                d.hyperDim.unison = static_cast<int> (std::lround (plainOfKey (item, type, inst, "hyperdim.unison", 4.0f)));
                d.hyperDim.detune = plainOfKey (item, type, inst, "hyperdim.detune", 50.0f) * 0.01f;
                d.hyperDim.hyperMix = plainOfKey (item, type, inst, "hyperdim.mix", 50.0f) * 0.01f;
                d.hyperDim.dimSize = plainOfKey (item, type, inst, "hyperdim.dim_size", 50.0f) * 0.01f;
                d.hyperDim.dimMix = plainOfKey (item, type, inst, "hyperdim.dim_mix", 0.0f) * 0.01f;
                break;
            case K::Utility:
                d.utility.sampleRate = inst.sampleRate() > 0.0 ? static_cast<float> (inst.sampleRate()) : 48000.0f;
                d.utility.width = plainOfKey (item, type, inst, "utility.width", 100.0f) * 0.01f;
                d.utility.pan = plainOfKey (item, type, inst, "utility.pan", 0.0f) * 0.01f;
                d.utility.hpfHz = plainOfKey (item, type, inst, "utility.hpf", 20.0f);
                d.utility.lpfHz = plainOfKey (item, type, inst, "utility.lpf", 20000.0f);
                d.utility.monoFreqHz = plainOfKey (item, type, inst, "utility.mono_freq", 120.0f);
                d.utility.mix = plainOfKey (item, type, inst, "utility.mix", 100.0f) * 0.01f;
                d.utility.monoBass = plainOfKey (item, type, inst, "utility.mono_bass", 0.0f) > 0.5f;
                d.utility.polL = plainOfKey (item, type, inst, "utility.polarity_l", 0.0f) > 0.5f;
                d.utility.polR = plainOfKey (item, type, inst, "utility.polarity_r", 0.0f) > 0.5f;
                break;
            case K::Bode:
                d.bode.shift = plainOfKey (item, type, inst, "bode.shift", 0.0f) * 0.01f;
                d.bode.rangeHz = plainOfKey (item, type, inst, "bode.range", 100.0f);
                d.bode.dir = plainOfKey (item, type, inst, "bode.dir", 100.0f) * 0.01f;
                d.bode.balance = plainOfKey (item, type, inst, "bode.balance", 0.0f) * 0.01f;
                d.bode.feedback = plainOfKey (item, type, inst, "bode.feed", 0.0f) * 0.01f;
                d.bode.width = plainOfKey (item, type, inst, "bode.width", 100.0f) * 0.01f;
                d.bode.mix = plainOfKey (item, type, inst, "bode.mix", 50.0f) * 0.01f;
                break;
            case K::Convolve:
            {
                const int sync = static_cast<int> (std::lround (plainOfKey (item, type, inst, "convolve.sync", 0.0f)));
                const double bpm = inst.bpm();
                d.convolve.predelayMs = sync > 0 && bpm > 10.0
                    ? beatsOfDivision (static_cast<int> (std::lround (plainOfKey (item, type, inst, "convolve.division", 5.0f))))
                        * (sync == 2 ? 1.5f : (sync == 3 ? 2.0f / 3.0f : 1.0f)) * static_cast<float> (60000.0 / bpm)
                    : plainOfKey (item, type, inst, "convolve.predelay", 0.0f);
                d.convolve.attackMs = plainOfKey (item, type, inst, "convolve.attack", 0.0f);
                d.convolve.decay = plainOfKey (item, type, inst, "convolve.decay", 100.0f) * 0.01f;
                d.convolve.size = plainOfKey (item, type, inst, "convolve.size", 50.0f) * 0.01f;
                d.convolve.mix = plainOfKey (item, type, inst, "convolve.mix", 30.0f) * 0.01f;
                d.convolve.irGainDb = std::round (plainOfKey (item, type, inst, "convolve.ir_gain", 0.0f) * 10.0f) / 10.0f;
                d.convolve.sampleRate = inst.sampleRate();
                d.convolve.classicLaw = displayParamOfKey (item, type, inst, "convolve.law", 0.0f) >= 0.5f;
                d.convolve.classicMix = displayParamOfKey (item, type, inst, "convolve.classic_mix", 0.0f) >= 0.5f;
                d.convolve.irSelected = plainOfKey (item, type, inst, "convolve.ir", 0.0f) >= 0.5f;
                d.convolve.sourceFrames = 0;
                d.convolve.sourceRate = 0.0;
                if (d.convolve.irSelected && (inst.missingContent() & (1u << 6)) == 0)
                {
                    const auto snapshot = inst.oscContent();
                    int frames = 0;
                    double rate = 0.0;
                    if (snapshot.prepared && synthyboy::contentImpulse (*snapshot.prepared, frames, rate))
                    {
                        d.convolve.sourceFrames = frames;
                        d.convolve.sourceRate = rate;
                    }
                }
                break;
            }
            default: break;
        }
    }
    /** The response of the FX filter: the engine's own filter code on an impulse (FilterResponse), with the parameters of the effect put into the slots of filter 1; computed again only when they changed. */
    void pullFilter (IInstanceView& inst, const Item& item, int type, ui::FxDisplay& d)
    {
        static const char* const kKeys[] = { "model", "style", "cutoff", "resonance", "drive", "blend", "mix", "keytrack", "comb_offset", "formant.x", "formant.y", "formant.resonance", "formant.spread", "formant.transpose", "var", "pan", "clean_mode" };
        constexpr int kN = sizeof kKeys / sizeof kKeys[0];
        float vals[kN];
        bool changed = ! haveFilter_;
        for (int i = 0; i < kN; ++i)
        {
            char key[40];
            std::snprintf (key, sizeof key, "fxfilter.%s", kKeys[i]);
            vals[i] = plainOfKey (item, type, inst, key, 0.0f);
            changed = changed || vals[i] != filterVals_[i];
        }
        if (changed)
        {
            if (! response_ || inst.sampleRate() != filterRate_)
            {
                filterRate_ = inst.sampleRate();
                response_ = std::make_unique<synthyboy::FilterResponse> (filterRate_);
                filterValues_ = synthyboy::ParamValues::defaults();
            }
            std::memcpy (filterVals_, vals, sizeof vals);
            auto put = [&] (const char* suffix, float v)
            {
                const int idx = uibind::indexOfKey (std::string ("filter1.") + suffix);
                if (idx >= 0)
                    filterValues_.plain[idx] = v;
            };
            put ("on", 1.0f);
            for (int i = 0; i < kN; ++i)
                put (kKeys[i], vals[i]);
            synthyboy::FilterResponse::Request req;
            req.filter = 1;
            response_->compute (filterValues_, req, filterDb_, 256);
            haveFilter_ = true;
        }
        d.filter.db = haveFilter_ ? filterDb_ : nullptr;
        d.filter.n = 256;
        d.filter.cutoffHz = filterVals_[2];
    }

    /** The groups of the page are ALL the rows (blocks) of the open effect, the functional panels in tab order, in reading order: the active row is on Q 1 .. 4, the other rows (wrapping) on 5 .. 16 (the XL keeps up to
        four rows where they are). */
    void publishQGroup (IInstanceView& inst)
    {
        const char* name = "";
        FxEditorModel& ed = editor_;
        if (editorShown_ && selectedSlot_ >= 0 && selectedSlot_ < static_cast<int> (cardItems_.size()))
        {
            const int row = ed.activeRow();
            name = ed.rowTitle (row);
            const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
            // Keep the selected editor and the page navigable while OFF, but
            // never publish parameter targets that could be turned accidentally.
            if (! ed.powerOn)
            {
                qSlots_.publish (inst, 0, 0, [] (int, int*) {});
                ui::setText (qName_, sizeof qName_, name);
                return;
            }
            // ALL the rows of the effect are groups, the functional panels in tab order (the same physical routing is retained across panel selection): a row of the other view has no
            // control on the screen but its knobs work and the XL's knob displays show its names. The rows are in the order of the page (QRouter rule: more than four rows are paged).
            const int n = std::max (0, ed.numRows());
            const int count = std::max (1, n), active = std::clamp (row, 0, count - 1);
            qSlots_.publish (inst, count, active, [&] (int k, int* t)
            {
                for (int c = 0; c < 4; ++c)   // the live controls of the row: a dim control has no knob
                {
                    const int p = ed.memberControl (k, c);
                    t[c] = p >= 0 ? paramIndexOf (item, p) : -1;
                }
            });
        }
        else
            qSlots_.publish (inst, 0, 0, [] (int, int*) {});
        ui::setText (qName_, sizeof qName_, name);
    }


    void applyWrites (IInstanceView& inst, const std::vector<synthyboy::FxWrite>& writes)
    {
        for (const auto& w : writes)
        {
            const synthyboy::ParamInfo& pi = synthyboy::paramTable()[w.param];
            inst.writeParam (w.param, static_cast<float> (synthyboy::toNormalised (pi, w.value)));
        }
    }

    /** A new effect of `kind` (a type of the pool, synthyboy::FxInstanceType, or a splitter, ui::fxl::kKindSplitter*) at the end of the viewed rack (activeRack_: Main, Bus 1 or Bus 2; an effect of a band goes to the end of the
        band); it becomes the selected one. A type of the pool takes a free slot (false: the pool is full); a splitter is a module of the fixed chain that is switched on and moved to the end of the viewed rack (one that
        is on already is selected, and the rack view follows it). */
    bool addEffect (IInstanceView& inst, int kind)
    {
        if (kind <= synthyboy::kFxTypeNone || kind >= ui::fxl::kNumKinds)
            return false;
        std::vector<synthyboy::FxWrite> writes;
        if (scope_ != 0)
            return addToBand (inst, kind);
        if (kind >= ui::fxl::kKindSplitterLh)
        {
            const Item item { false, 13 + (kind - ui::fxl::kKindSplitterLh) };
            if (! synthyboy::fxItemOn (plain_.data(), item))
            {
                synthyboy::fxSetOn (plain_.data(), item, true, writes);
                int inRack = 0;
                const synthyboy::FxRacks racks = synthyboy::fxRacks (plain_.data());
                for (const Item& o : racks.rack[static_cast<size_t> (activeRack_)])
                    inRack += ! (o == item);
                synthyboy::fxMove (plain_.data(), item, activeRack_, inRack, writes);
                applyWrites (inst, writes);
            }
            else
                activeRack_ = std::clamp (synthyboy::fxItemRack (plain_.data(), item), 0, synthyboy::kNumPoolRacks - 1);
            selectedItem_ = item;
            selectionChanged_ = true;
            return true;
        }
        const int freeSlot = synthyboy::fxFirstFreeSlot (plain_.data());
        if (freeSlot < 0)
            return false;
        readSlotParameters (inst, freeSlot);
        const int newSlot = synthyboy::fxAddModule (plain_.data(), kind, activeRack_, writes);
        if (newSlot < 0)
            return false;
        selectedItem_ = { true, newSlot };
        selectionChanged_ = true;
        applyWrites (inst, writes);
        return true;
    }

    /** A new effect of the type `kind` (1 .. 13) at the end of the band rack of the page: the module of instance 0 of that type (it is free: off, in no band) is moved into the rack, switched on and selected. */
    bool addToBand (IInstanceView& inst, int kind)
    {
        if (scope_ == 0 || kind <= synthyboy::kFxTypeNone || kind >= ui::fxl::kKindSplitterLh || ! moduleFree (kind - 1))
            return false;
        const Item item { false, kind - 1 };
        std::vector<synthyboy::FxWrite> writes;
        synthyboy::fxSetOn (plain_.data(), item, true, writes);
        synthyboy::fxMove (plain_.data(), item, scope_, static_cast<int> (synthyboy::fxRacks (plain_.data()).rack[static_cast<size_t> (scope_)].size()), writes);
        applyWrites (inst, writes);
        selectedItem_ = item;
        selectionChanged_ = true;
        return true;
    }

    /** Opens the chain of a band rack (3 .. 9): the chain bar then holds its cards; `item` is selected (none: the first one). */
    void enterBand (int rack, const Item& item)
    {
        scope_ = rack;
        selectedItem_ = item;
        selectedSlot_ = 0;
        windowStart_ = 0;
        selectionChanged_ = true;
        editor_.setActiveRow (0);
        qSlots_.forget();
    }
    /** The way up from a band: the chain of the splitter's rack, with the splitter selected (its page shows the lanes). */
    void leaveBand()
    {
        int kind = 0, band = 0;
        if (! ui::fxl::bandOfRack (scope_, kind, band))
            return;
        scope_ = 0;
        selectedItem_ = { false, 13 + (kind - ui::fxl::kKindSplitterLh) };
        activeRack_ = std::clamp (synthyboy::fxItemRack (plain_.data(), selectedItem_), 0, synthyboy::kNumPoolRacks - 1);   // the rack view shows the chain the splitter sits in
        selectedSlot_ = 0;
        windowStart_ = 0;
        selectionChanged_ = true;
        editor_.setActiveRow (0);
        qSlots_.forget();
    }
    /** The highest rack an item can be moved to: the ten racks for a module of instance 0 that is no splitter, else the buses. */
    static int rackLimit (const Item& item) noexcept { return rackChoices (item) - 1; }

    /** The engine rack of band `band` of the splitter that is on the page (-1: the page is no splitter's or the band does not exist). */
    int bandRackOfSelected (int band) const noexcept
    {
        if (cardItems_.empty() || selectedSlot_ < 0 || selectedSlot_ >= static_cast<int> (cardItems_.size()))
            return -1;
        return ui::fxl::bandRack (kindOfItem (cardItems_[static_cast<size_t> (selectedSlot_)]), band);
    }

    bool renderedEditorStillLive() const noexcept
    {
        // Card releases may refresh plain_ before the display tick. The
        // editor and renderedItem_ keep the last published type and power.
        return renderedItem_.index >= 0 && editor_.powerOn
            && synthyboy::fxItemOn (plain_.data(), renderedItem_)
            && kindOfItem (renderedItem_) == editor_.currentType();
    }


    /** A card of a lane may be dragged while the chain is the one the finger went down on (a bypassed effect moves too). */
    bool canMoveCard (IInstanceView& inst, const Item&)
    {
        readRackStructure (inst);
        return inst.stateGeneration() == stateGeneration_ && structureSignature() == dragSignature_;
    }

    void selectCard (int slot) noexcept
    {
        selectedSlot_ = slot;
        selectedItem_ = cardItem (slot);
        slideWindow();
        editor_.setActiveRow (0);
        qSlots_.forget();
    }

    void powerCard (IInstanceView& inst, const Item& item, bool on)
    {
        std::vector<synthyboy::FxWrite> writes;
        synthyboy::fxSetOn (plain_.data(), item, on, writes);
        applyWrites (inst, writes);
    }

    int w_ = kCanvasW, h_ = kCanvasH;
    FxEditorModel editor_;
    DrawPass drawPass_ = DrawPass::All;
    bool selectionChanged_ = true, editorShown_ = false;
    int selectedSlot_ = 0;
    int activeRack_ = 0;                                    // the rack the chain row shows: 0 Main, 1 Bus 1, 2 Bus 2 (the rack view of the header)
    char chainPath_[128] = {};                             // band breadcrumb and visible range of a long chain
    int windowStart_ = 0;                                   // the first of the eight visible tiles of the viewed chain
    Item selectedItem_ { false, -1 }, renderedItem_ { false, -1 };
    std::vector<Item> cardItems_;
    std::vector<Item> bandItems_[ui::fxl::kNumBandRacks];   // the modules of the band racks 3 .. 9 (the lanes of the page of a splitter)
    bool nativeControls_ = false;
    const IInstanceView* lastInstance_ = nullptr;
    int scope_ = 0;                                         // 0: the chain of the viewed bus; 3 .. 9: the chain of a band rack
    std::vector<float> plain_;
    const synthyboy::LiveValues* live_ = nullptr;   // the readout of the last update (the meters)
    synthyboy::FxBudgetStatus fxBudget_ {};
    uint32_t chainSig_ = 0;

    bool itemOverBudget (const Item& item) const noexcept
    {
        if (item.index < 0 || item.index >= 32)
            return false;
        const uint32_t bit = 1u << item.index;
        return item.pool ? (fxBudget_.overSlots & bit) != 0u : (fxBudget_.overModules & bit) != 0u;
    }
    uint64_t stateGeneration_ = 0;

    // the response of the FX filter
    std::unique_ptr<synthyboy::FilterResponse> response_;
    synthyboy::ParamValues filterValues_ = synthyboy::ParamValues::defaults();
    float filterDb_[256] = {}, filterVals_[17] = {};
    double filterRate_ = 0.0;
    bool haveFilter_ = false;

    void writePlainOfKey (IInstanceView& inst, const char* key, float plain) const
    {
        if (selectedSlot_ < 0 || selectedSlot_ >= numCards())
            return;
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        const int p = editor_.controlOfKey (key);
        const int idx = p >= 0 ? paramIndexOf (item, p) : -1;
        if (idx < 0)
            return;
        const synthyboy::ParamInfo& pi = uibind::info (idx);
        inst.writeParam (idx, static_cast<float> (synthyboy::toNormalised (pi, plain)));
    }

    void writeNormOfKey (IInstanceView& inst, const char* key, float norm) const
    {
        if (selectedSlot_ < 0 || selectedSlot_ >= numCards())
            return;
        const Item item = cardItems_[static_cast<size_t> (selectedSlot_)];
        const int p = editor_.controlOfKey (key);
        const int idx = p >= 0 ? paramIndexOf (item, p) : -1;
        if (idx >= 0)
            inst.writeParam (idx, std::clamp (norm, 0.0f, 1.0f));
    }

    void beginDisplayDrag (const TouchEvent& ev, IInstanceView& inst)
    {
        if (! editorShown_ || ! editor_.powerOn || ! editor_.hasDisplay())
            return;
        const ui::FxDisplay& d = editor_.display;
        if (d.kind == ui::FxDisplay::Kind::None)
            return;
        const ui::Rect plot = ui::fxdisp::innerRect (d.rect(), 12, 12);
        if (plot.w < 40 || plot.h < 30 || ! d.rect().contains (ev.x, ev.y))
            return;
        using K = ui::FxDisplay::Kind;
        switch (d.kind)
        {
            case K::Eq:
            {
                const ui::fxdisp::EqBand* bands[4] = { &d.eq.low, &d.eq.mid, &d.eq.mid2, &d.eq.high };
                int best = -1;
                float bestD2 = 1.0e12f;
                for (int b = 0; b < 4; ++b)
                {
                    if (! bands[b]->used)
                        continue;
                    const float x = ui::fxdisp::xOfHz (std::clamp (bands[b]->freq, 20.0f, 20000.0f), plot);
                    const float y = static_cast<float> (plot.y) + (0.5f - std::clamp (bands[b]->gainDb, -24.0f, 24.0f) / 48.0f) * static_cast<float> (plot.h);
                    const float dx = static_cast<float> (ev.x) - x, dy = static_cast<float> (ev.y) - y;
                    const float d2 = dx * dx + dy * dy;
                    if (d2 < bestD2) { bestD2 = d2; best = b; }
                }
                if (best >= 0)
                {
                    displayDrag_ = { true, d.kind, best, 0 };
                    applyDisplayDrag (ev, inst);
                }
                break;
            }
            case K::Compressor:
            {
                const ui::Rect sq { plot.x, plot.y + 18, plot.w, std::max (30, plot.h - 18) };
                const int b = std::clamp (d.comp.activeBand, 0, 2);
                const float lo = -72.0f, hi = 0.0f;
                const float xu = static_cast<float> (sq.x) + std::clamp ((d.comp.band[b].upperThr - lo) / (hi - lo), 0.0f, 1.0f) * static_cast<float> (sq.w);
                const float xl = static_cast<float> (sq.x) + std::clamp ((d.comp.band[b].lowerThr - lo) / (hi - lo), 0.0f, 1.0f) * static_cast<float> (sq.w);
                const int thrKind = std::fabs (static_cast<float> (ev.x) - xu) <= std::fabs (static_cast<float> (ev.x) - xl) ? 0 : 1;
                displayDrag_ = { true, d.kind, b, thrKind };
                applyDisplayDrag (ev, inst);
                break;
            }
            case K::Delay:
            {
                const float yL = static_cast<float> (plot.y) + static_cast<float> (plot.h) * 0.34f;
                const float yR = static_cast<float> (plot.y) + static_cast<float> (plot.h) * 0.68f;
                const int rail = (d.delay.style == 0 || std::fabs (static_cast<float> (ev.y) - yL) <= std::fabs (static_cast<float> (ev.y) - yR)) ? 0 : 1;
                displayDrag_ = { true, d.kind, rail, 0 };
                applyDisplayDrag (ev, inst);
                break;
            }
            case K::Filter:
            case K::Distortion:
                displayDrag_ = { true, d.kind, 0, 0 };
                applyDisplayDrag (ev, inst);
                break;
            default:
                break;
        }
    }

    void applyDisplayDrag (const TouchEvent& ev, IInstanceView& inst) const
    {
        if (! displayDrag_.active || ! editorShown_ || ! editor_.powerOn)
            return;
        const ui::Rect plot = ui::fxdisp::innerRect (editor_.display.rect(), 12, 12);
        if (plot.w < 40 || plot.h < 30)
            return;
        using K = ui::FxDisplay::Kind;
        switch (displayDrag_.kind)
        {
            case K::Eq:
            {
                static const char* const kBase[4] = { "eq.low", "eq.mid", "eq.mid2", "eq.high" };
                const int b = std::clamp (displayDrag_.part, 0, 3);
                const float u = std::clamp (static_cast<float> (ev.x - plot.x) / static_cast<float> (plot.w), 0.0f, 1.0f);
                const float hz = 20.0f * std::pow (1000.0f, u);
                const float v = std::clamp (0.5f - static_cast<float> (ev.y - plot.y) / static_cast<float> (plot.h), -0.5f, 0.5f);
                const float db = v * 48.0f;
                char key[40];
                std::snprintf (key, sizeof key, "%s.cutoff", kBase[b]);
                writePlainOfKey (inst, key, hz);
                std::snprintf (key, sizeof key, "%s.gain", kBase[b]);
                writePlainOfKey (inst, key, db);
                break;
            }
            case K::Compressor:
            {
                static const char* const kBand[3] = { "low", "mid", "high" };
                const int b = std::clamp (displayDrag_.part, 0, 2);
                const ui::Rect sq { plot.x, plot.y + 18, plot.w, std::max (30, plot.h - 18) };
                const float u = std::clamp (static_cast<float> (ev.x - sq.x) / static_cast<float> (sq.w), 0.0f, 1.0f);
                const float thrDb = -72.0f + u * 72.0f;
                char key[48];
                std::snprintf (key, sizeof key, "compressor.%s.%s", kBand[b], displayDrag_.sub == 0 ? "upper_threshold" : "lower_threshold");
                writePlainOfKey (inst, key, thrDb);
                break;
            }
            case K::Delay:
            {
                const float railX0 = static_cast<float> (plot.x + 24);
                const float railW = std::max (20.0f, static_cast<float> (plot.right() - 6) - railX0);
                const float u = std::clamp ((static_cast<float> (ev.x) - railX0) / railW, 0.0f, 1.0f);
                writeNormOfKey (inst, displayDrag_.part == 0 ? "delay.time" : "delay.time2", u);
                break;
            }
            case K::Filter:
            {
                const float u = std::clamp (static_cast<float> (ev.x - plot.x) / static_cast<float> (plot.w), 0.0f, 1.0f);
                const float hz = 20.0f * std::pow (1000.0f, u);
                const float v = std::clamp (1.0f - static_cast<float> (ev.y - plot.y) / static_cast<float> (plot.h), 0.0f, 1.0f);
                writePlainOfKey (inst, "fxfilter.cutoff", hz);
                writeNormOfKey (inst, "fxfilter.resonance", v);
                break;
            }
            case K::Distortion:
            {
                const float v = std::clamp (1.0f - static_cast<float> (ev.y - plot.y) / static_cast<float> (plot.h), 0.0f, 1.0f);
                writeNormOfKey (inst, "distortion.drive", v);
                break;
            }
            default:
                break;
        }
    }

    struct DisplayDrag { bool active = false; ui::FxDisplay::Kind kind = ui::FxDisplay::Kind::None; int part = 0; int sub = 0; } displayDrag_;
    struct BandDrag { int lane = -1, card = -1; } bandDrag_;   // the card of a lane whose MOVE grip the finger holds
    uint32_t dragSignature_ = 0;
    bool gestureDown_ = false;
    QSlots qSlots_;
    char qName_[24] = {};
};

}} // namespace synthyboy_mpc::overlay



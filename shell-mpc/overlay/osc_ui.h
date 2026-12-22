// SynthyBoy - MPC overlay: the oscillator UI of the Play page and of the oscillator tabs, wired to the real engine parameters.: the C++ layer has no UI elements; every control of
// the oscillator is a native cell of the host skin. This object holds what the plugin knows about them: the rows (`Item`: id, engine key, kind, the state read from the parameter and the rectangle of the cell, osc_model.h), the Q-Link groups
// (tables of item ids), the native bridge (compact, settings, detail), the displays and the picture rectangles, the pages above the full screen. One object per (Play view, plugin instance). Pure: no OS headers, no threads of its own; the overlay
// thread calls update () / touch () / tick () / describe (), with the instance as IInstanceView.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it shows (UiStack, ui_stack.h): main = the compact view in the oscillator third of the Play page; full = the page of an Osc tab; detail pages above it (unison settings, grain
// window, multisample envelope, the modulations of a control) and the route popup. The picture of the oscillator cycle goes into the display rectangle (displayRect (); the Play view draws it).
// What it does with a touch: the host's native cell writes the value (native bridge: applyNativeSetting / applyNativeDetail, the id of the cell says which parameter and how the value converts); the write goes through
// IInstanceView::writeParam (normalised; the plugin tells the host). Every update () reads every parameter back into the cells, so host automation, presets and the host's own widgets show on the next frame.
// Controls whose engine parameter does not exist or is not read by the engine are DISABLED (WARP Var, phase memory, the source list of the sample types, the source dropdown).
// The lists (the ONE source list of an oscillator: the types, the wavetable categories / content roots / Sub waveforms, the tables / files; the source of a new modulation) are the native cells of the modulation picker (nativeui::modboard, names through IInstanceView::setNativeListText) and the mask of the transpose snap is
// twelve native toggle cells (nativeui::kNoteMask): the plugin holds the data of both (listData_, maskItem_) and takes their gestures (publishNativeLists, publishNativeNoteMask).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "../list_end.h"
#include "../native_choice_list.h"
#include "../native_osc_controls.h"
#include "../play_osc_native_contract.h"
#include "../ui/choice_names.h"
#include "../ui/content_name.h"
#include "../ui/core.h"
#include "../ui/display.h"
#include "../ui/native_apertures.h"
#include "../ui/play_rows.h"
#include "../ui/qgroup.h"
#include "content_browser.h"
#include "wavetable_browser.h"
#include "osc_spec_page.h"
#include "modulation_window.h"
#include "mod_model.h"
#include "mod_rows_controller.h"
#include "mod_rows_loader.h"
#include "mod_rows_page.h"
#include "native_mod_targets_ui.h"
#include "osc_model.h"
#include "instance_view.h"
#include "../native_osc_detail.h"
#include "../q_router.h"
#include "play_osc.h"
#include "q_publish.h"
#include "q_publish_mod.h"
#include "ui_bind.h"
#include "../ui/env_graph.h"
#include "touch_decoder.h"
#include "ui_stack.h"
#include "synthyboy/modulation.h"
#include "synthyboy/params.h"
#include "synthyboy/wavetable_catalogue.h"

namespace synthyboy_mpc { namespace overlay {

/** The state and the geometry of the full screen of an oscillator instance (plain data, osc_model.h): which instance and type it is for, which parts the host's native controls take (the instance selector, the routing, the power, the tune
    card), whether the oscillator is switched off, and the rectangles that follow from it. Nothing is drawn here and nothing takes a touch: the controls are the host's. */
class OscFullView
{
public:
    static constexpr int kMaxGroups = oscmodel::kMaxGroups;
    static constexpr size_t kNativePanelCells = oscmodel::kNativePanelCells;
    using NativeCells = oscmodel::NativeCells;
    static constexpr ui::Rect tuneAreaAt (int x, int y) noexcept { return oscmodel::tuneAreaAt (x, y); }

    void place (const ui::Rect& r) { rect_ = r; relayout(); }
    ui::Rect rect() const noexcept { return rect_; }
    /** The instance and the type of A, B, C, the noise mode: the top row, the bottom band and the warps change. */
    void setInstance (oscmodel::Instance inst, oscmodel::Kind kind, bool noiseSample = false)
    {
        s_.inst = inst;
        s_.kind = kind;
        s_.noiseSample = inst == oscmodel::Instance::Noise && noiseSample;
        warpApplies_[0] = warpApplies_[1] = true;
        relayout();
    }
    oscmodel::Instance instance() const noexcept { return s_.inst; }
    oscmodel::Kind kind() const noexcept { return s_.kind; }
    bool noiseSample() const noexcept { return s_.noiseSample; }
    /** The screen is a PAGE of a tab (the tab names the oscillator and nothing closes it). */
    void setPageTab (bool page) { s_.pageTab = page; relayout(); }
    bool isPage() const noexcept { return s_.pageTab; }
    void setNativeInstanceSelector (bool shown) { if (s_.nativeSelector != shown) { s_.nativeSelector = shown; relayout(); } }
    bool hasNativeInstanceSelector() const noexcept { return s_.nativeSelector; }
    ui::Rect selectorArea() const noexcept { return L_.selectorArea; }
    void setNativeRouting (bool shown) { if (s_.nativeRouting != shown) { s_.nativeRouting = shown; relayout(); } }
    bool hasNativeRouting() const noexcept { return s_.nativeRouting; }
    bool isNativeRoutingActive() const noexcept { return s_.nativeRouting && ! inactive_; }
    ui::Rect routingArea() const noexcept { return L_.routingArea; }
    void setNativePower (bool on) noexcept { s_.nativePower = on; }
    bool hasNativePower() const noexcept { return s_.nativePower; }
    bool hasNativeTune() const noexcept { return oscmodel::hasNativeTune (s_); }
    ui::Rect tuneArea() const noexcept { return tuneAreaAt (rect_.x, rect_.y); }
    /** LEVEL and PAN, from left to right in the oscillator output area or at the bottom right of Noise. */
    ui::Rect panArea() const noexcept { return oscmodel::panAreaOf (s_, rect_); }
    ui::Rect levelArea() const noexcept { return oscmodel::levelAreaOf (s_, rect_); }
    bool isNativeRouting (int x, int y) const noexcept
    {
        return isNativeRoutingActive() && (panArea().contains (x, y) || levelArea().contains (x, y) || L_.routingArea.contains (x, y));
    }
    /** The oscillator is switched off: dimmed and read-only except POWER, navigation and viewing. */
    void setInactive (bool off) noexcept { inactive_ = off; }
    bool inactive() const noexcept { return inactive_; }
    /** Hide what does not apply: the amount of warp `slot` (0, 1) while its type is Off. */
    void setWarpApplies (int slot, bool applies)
    {
        if (slot < 0 || slot > 1 || warpApplies_[slot] == applies)
            return;
        warpApplies_[slot] = applies;
        relayout();
    }
    bool warpApplies (int slot) const noexcept { return slot >= 0 && slot <= 1 && warpApplies_[slot]; }
    /** Is the part of this slot on the screen (FIN is the tune card's while the host shows it). */
    bool partShown (oscmodel::PanelSlot slot) const noexcept { return slot != oscmodel::PanelSlot::Fin || ! hasNativeTune(); }

    const oscmodel::FullLayout& layout() const noexcept { return L_; }
    ui::Rect displayRect() const noexcept { return L_.display; }
    ui::Rect powerRect() const noexcept { return L_.power; }
    ui::Rect subBlendRect() const noexcept { return L_.subBlend; }
    /** The rectangle of the item of `slot` in the bottom band (empty: the preset has none). */
    ui::Rect slotRect (oscmodel::PanelSlot slot) const noexcept
    {
        const int i = indexOf (slot);
        return i >= 0 ? L_.cells.item[i] : ui::Rect {};
    }
    int indexOf (oscmodel::PanelSlot slot) const noexcept
    {
        for (int i = 0; L_.preset != nullptr && i < L_.preset->numItems && i < oscmodel::kMaxItems; ++i)
            if (L_.preset->items[i].slot == slot)
                return i;
        return -1;
    }

private:
    void relayout() { if (rect_.w > 0) L_ = oscmodel::layoutFull (rect_, s_, warpApplies_); }
    ui::Rect rect_ {};
    oscmodel::FullState s_ {};
    oscmodel::FullLayout L_ {};
    bool warpApplies_[2] = { true, true };
    bool inactive_ = false;
};

class OscUi
{
public:
    // ---- the pages (UiStack ids)
    static constexpr int kElementOsc = 1;                                     // the page of an Osc tab
    enum Page { kPageGrain = 11, kPageEnvelope = 12, kPageMods = 14, kPageList = 15, kPageSetup = 23 };   // 16 .. 22: the detail pages of osc_spec_page.h (oscspec::PageId)

    // ---- the id spaces of the controls (a Change comes out with the id the owner gave)
    enum Id : int
    {
        kPower = 2, kRoute, kInstances,
        kBasic = 100,                       // the first Q group's parts: selector, source (102 reserved: was BROWSE), OCT (Sub), FILTER, SOUND of the noise, PAN, LEVEL (compact view) = 100 .. 107
        kTuneOct = 110, kTuneSem = 111, kTuneFin = 112, kTuneCrs = 113, kTuneTrack = 114, /* 115 reserved: removed MORE */ kWavePhase = 116, kWaveRandom, kWaveMap,   // OCT, SEM, FIN, CRS, TRACK of the full screen
        kSpecLoad = 790, kSpec = 800,       // the LOAD button of an empty sample type; 800 + i: the controls of a detail page of osc_spec_page.h
        kPanel = 200,                       // 200 + PanelSlot: the parts of the full screen's bottom band (and the position knob, the Sub's CRS and PHASE, the noise's KIND and STEREO of its top row)
        kWarp1Type = 300, kWarp1Amount, kWarp1Var, kWarp2Type, kWarp2Amount, kWarp2Var, kUnisonGear = 310, kUnisonCount,   // (the Var ids: the warp PHASE dials of the WARP blocks)
        kPageBtn = 320,                     // 320 + AbcExtra (0 .. 7): the page buttons of the page of A / B / C (ENV, REGION, SLICE, FILTER, SCAN, GRAIN, WINDOW, SETUP)
        kBlend = 330, kVelOverride, kVelTrack, kGranVoices, kLenRand, kPanRand, kLvlRand, kLoopGrains, kSubMono,   // the controls of the right column and the bottom row blocks that the removed page / Sub type hold
        kEnvelopeFit = 397, kEnvelopeGraph = 398, kDetailBack = 399, kDetail = 400,   // 400 + PanelSlot: the parts of a detail page
        kSetup = 450,   // 450 + 0..32: unified Setup page controls
        kList = 700, kListBackdrop, kListHeader,   // the native list (source, warp types, the content browser: its header is the way up)
        kModsBack = 600, kModsRow = 610,    // 610 + 4 * row + (0 depth, 1 polarity, 2 bypass, 3 remove)
        kModsAddStep = 660, kModsAdd, kModsPage
    };

    /** What a value is and how it converts to the engine's plain value. */
    enum class T : uint8_t
    {
        Dial,        // normalised 0 .. 1 of the parameter
        Number,      // a whole-number field in the units of the parameter
        NumberOct,   // transpose: OCT = steps of 12 semitones
        NumberSem,   // transpose: SEM = the remainder
        NumberDeg,   // a percent parameter shown as degrees (0 .. 100 % = 0 .. 360)
        Choice,      // a choice parameter
        Toggle,
        UpDown,
        Picto,       // the type pictograms of A, B, C
        PictoPlain,  // the waveform pictograms of the sub oscillator
        Route,       // the route button: the destination choice
        List,        // a short choice parameter (all options visible)
        Mask,        // the notes of the transpose snap (NoteMask): bits 0 .. 11 of the parameter
        SnapBit,     // the toggle for bit 12 of the same parameter (snap the played note, not the transpose)
        Source,      // the source of a granular / multisample oscillator: the name of the file that is loaded; a tap opens the content browser
        Table,       // the table of a wavetable oscillator: a built-in table (the choice parameter) or a table FILE (content); a tap opens the wavetable browser
        Inert        // no value: a button
    };

    struct Item
    {
        int id = 0;
        oscmodel::Cell cell;       // the native cell of the row: its rectangle and what the parameter says now
        bool hasCell = true;       // false: a row with no cell of its own (the rows of the route popup)
        T type = T::Inert;
        std::string key;           // the key of the engine parameter ("" = none: the control is disabled)
        int param = -1;            // its table index (-1: none)
        bool alwaysOff = false;    // drawn disabled whatever the engine says (nothing behind it)
        int row = -1;              // a control of the modulations page: the row
        bool full = false;         // a part of the full screen (rebuilt when the noise changes its mode)
    };

    using NativeCellsArray = oscmodel::NativeCells;
    OscUi() { setCanvas (kCanvasW, kCanvasH); configure (nullptr, 2, true); }

    // ----------------------------------------------------------------------------------------------------------------------------------------------------------------------
    /** The canvas is the whole screen (1280 x 800: the Play view's region; every coordinate is a screen pixel); the pages live in the tab (y kTabY .. kTabY + kTabH). */
    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kCompactX = 8, kCompactW = 420;                // the left third of the Play page
    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        const ui::Rect tab { 0, kTabY, w, kTabH };
        compactRect_ = { kCompactX, kTabY + 4, kCompactW, kTabH - 8 };
        tabRect_ = tab;
        full_.place (tab);
        spec_.place (tab);
        mods_.place (tab);
        mods_.setIds (kModsBack, kModsAdd, kModsPage, kModsRow);
        relayout();
    }

    /** Reads the instance: the selected oscillator, the type of A, B, C, every value of the visible controls, the modulations of the knobs, the pages of the stack, the Q group. */
    void update (IInstanceView& inst, int highlight, UiStack& stack, double /*nowMs*/, int selectedEnv, int selectedLfo)
    {
        highlight_ = highlight;
        const int sel = pageSel_ > 0 ? pageSel_ : std::clamp (inst.playSelection (0), 1, playosc::kInstances);
        const int typeIdx = typeParam (sel);
        const int raw = typeIdx >= 0 ? static_cast<int> (std::lround (inst.param (typeIdx))) : 0;
        if (sel != sel_ || raw != typeRaw_ || ! configured_)
            configure (&inst, sel, false, raw);
        if (stack.top() == kPageMods && modsCtx_.param >= 0)
        {
            if (sel_ != modsSource_ || raw != modsType_ || ! modsModulePowered (inst))
            {
                dropGesture();
                stack.openFull (kElementOsc);
            }
            else if (modsCtx_.generation != inst.stateGeneration())
            {
                dropGesture();
                modsCtx_.generation = inst.stateGeneration();
                modsDirty_ = true;
                modsAdd_.close();
            }
        }
        stackDepth_ = stack.depth();
        syncPages (stack, inst);
        const int lastSel = inst.playLastSelector();
        selectedSource_ = lastSel == 1 ? envSource (selectedEnv) : lfoSource (selectedLfo);
        const uint64_t modsSig = uibind::modsSignature (inst);
        if (modsSig != modsSig_ || modsDirty_)
        {
            refreshMods (inst);
            modsSig_ = modsSig;
            modsDirty_ = false;
        }
        if (sel_ == playosc::kNoise)
        {
            const int ti = indexOfKey ("noise.type");
            const bool sample = ti >= 0 && inst.param (ti) >= 0.5f;
            updateNoiseType (sample, inst);
        }
        updateMissing (inst);
        publishTexts (inst);
        updateWavetable (inst);
        updateSource (inst);
        pull (inst, main_);
        pull (inst, page_);

        applyInactive();
        updateSetupContext (inst);
        updateSpecVisibility (inst);
        updateLoadButton (inst);
        if (pageTop_ == kPageEnvelope)
            updateEnvelope (inst);
        const bool standaloneNative = isPage() && (nativeSelector_ || nativeRouting_);
        inst.setUiFullOpen (standaloneNative ? (pageTop_ != 0 && pageTop_ != kPageList) : ! stack.isMain());   // a list is the panel over the page: the page keeps its ordinary frame, or its markers would not be back when the list ends
        publishNativeLists (inst, stack);
        publishQGroup (inst);
    }

    /** On standalone tabs OscPageUi supplies the active source independently of Play.
        `sel`: 1 Sub, 2 A, 3 B, 4 C, 5 Noise. 0 selects the Play layout. */
    void setPage (int sel) noexcept { pageSel_ = sel >= 1 && sel <= playosc::kInstances ? sel : 0; configured_ = false; }
    bool isPage() const noexcept { return pageSel_ > 0; }

    /** The rectangle (canvas coordinates) the picture of the oscillator goes into now; empty when the current page shows none. */
    ui::Rect displayRect() const noexcept
    {
        if (nativeDetail_ >= nativeui::oscdetail::Graph && nativeDetailState_.page == pageTop_ && pageTop_ != kPageEnvelope)
            return nativeDetailGraphRect();
        if (stackDepth_ == 0)
            return cl_.display;
        if (stackDepth_ == 1)
            return full_.displayRect();
        if (oscspec::isSpecPage (pageTop_))
            return spec_.displayRect();
        if (pageTop_ == kPageGrain)
            return detailLayout_.display;   // the same picture of the oscillator over the page (the grain window on the sample)
        return {};
    }
    bool canKeepDetailOnRecall (const IInstanceView& inst, int source) const
    {
        if (source != sel_)
            return false;
        const int type = typeParam (source);
        if (type < 0 || static_cast<int> (std::lround (inst.param (type))) != typeRaw_)
            return false;
        return pageTop_ == kPageSetup || pageTop_ == kPageEnvelope || pageTop_ == kPageMods
            || ((pageTop_ == kPageGrain || oscspec::isSpecPage (pageTop_)) && ! displayRect().empty());
    }

    /** The rectangle the picture is drawn in: the plot area of the compact view (below the header band with the buttons, ui::playrows::plotRect); empty in every other state (the picture has its display rectangle). */
    ui::Rect plotArea() const noexcept
    {
        if (stackDepth_ == 0)
            return cl_.plot();
        if (pageTop_ == 0 && (full_.hasNativeTune() || sel_ == playosc::kNoise) && full_.hasNativePower())   // the power button stands in the header above the display (Noise too): no header band inside it
        {
            const auto r = full_.displayRect();
            return { r.x + ui::playrows::kPlotPadX, r.y + ui::playrows::kPlotPadTop,
                     r.w - 2 * ui::playrows::kPlotPadX, r.h - ui::playrows::kPlotPadTop - ui::playrows::kPlotPadBottom };
        }
        return pageTop_ == 0 && full_.hasNativePower() ? ui::playrows::plotRect (full_.displayRect()) : ui::Rect {};
    }
    /** The curve window of the map page: the area right of the display (the output / tune panel and the position column of the oscillator page). */
    ui::Rect mapCurveRect() const noexcept
    {
        return pageTop_ == oscspec::kWtMap
            ? ui::Rect { oscmodel::abcpage::kOutputTune.x, kTabY + oscmodel::abcpage::kDisplay.y, oscmodel::abcpage::kRight.right() - oscmodel::abcpage::kOutputTune.x, oscmodel::abcpage::kDisplay.h }
            : ui::Rect {};
    }
    bool isMain() const noexcept { return stackDepth_ == 0; }
    /** The instance (1 A .. 4 D, 5 Noise) and the type of the oscillator it shows (0 wavetable, 1 sample, 2 granular, 3 spectral, 4 multisample, 5 sub; -1 for Noise). */
    int selection() const noexcept { return sel_; }
    int typeRaw() const noexcept { return sel_ == playosc::kNoise ? -1 : typeRaw_; }
    /** The list of the targets of the active Q group (table indices, -1 none) and the name of the group. */
    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }

    void draw (gpu::SceneBuilder& sb) const { drawPage (sb); }
    /** The page without its popups (the picture of the oscillator goes on it, then the popups): the native detail pages' title, block names and note mask; the controls are the host's. */
    void drawPage (gpu::SceneBuilder& sb) const
    {
        if (nativeDetail_ >= nativeui::oscdetail::Setup)
        {
            drawNativeDetail (sb);
            if (pageTop_ == kPageEnvelope)
                drawEnvelope (sb);
        }
        if (pageTop_ == kPageMods)
            mods_.draw (sb);   // the cut-outs of the native cells and the texts of the modulations page
    }
    /** The envelope of the multisample oscillator: the graph of the Env page (ui::EnvGraph) in the graph area of its page. */
    void drawEnvelope (gpu::SceneBuilder& sb) const { envGraph_.draw (sb); }
    /** What goes on top of the picture in the display rectangle: the line of the content that is missing. */
    void drawOnDisplay (gpu::SceneBuilder&) const {}
    const oscspec::OscSpecPage& specPage() const noexcept { return spec_; }
    oscspec::OscSpecPage& specPage() noexcept { return spec_; }
    /** The modulation page stays visible when it has no routes. ADD SOURCE opens the host picker. */
    bool listOpen() const noexcept { return pageTop_ == kPageList || (pageTop_ == kPageMods && modsAdd_.picking); }
    void closeOwnedList (UiStack& stack, IInstanceView& inst)
    {
        if (pageTop_ == kPageMods && modsAdd_.picking)
            modsAdd_.close();
        else if (pageTop_ == kPageList)
            stack.back();
        hideNativeLists (inst);
    }
    /** The touch hit this view's drawing (the main state: the oscillator third; any other state: everything). */
    bool covers (int x, int y) const noexcept
    {
        if (stackDepth_ > 0)
        {
            if (pageTop_ == kPageMods && ! modsAdd_.picking && modsNativeHit (x, y))
                return false;
            if (pageTop_ == 0)
            {
                if (nativeRootLoad() && loadRect_.contains (x, y))
                    return false;
                if (nativeSelector_ && selectorArea().contains (x, y))
                    return false;
                if (full_.isNativeRouting (x, y))
                    return false;
            }
            return tabRect_.contains (x, y);
        }
        for (const auto& rect : compactNativeCells_)
            if (rect.contains (x, y))
                return false;
        if (cl_.pan.contains (x, y) || cl_.level.contains (x, y))
            return false;
        return compactRect_.contains (x, y);
    }

    // ----------------------------------------------------------------------------------------------------------------------------------------------------------------------
    /** One touch event in UI pixels (the whole screen), `stack` is the instance's stack (the caller holds its lock). A touch on a row of the modulations page makes it the active one; every control of the pages is a native cell of
        the host (the gestures arrive through the native bridge), so nothing here takes a touch: false. */
    bool touch (const TouchEvent& ev, UiStack&, IInstanceView& inst, double nowMs)
    {
        if (pageTop_ == kPageEnvelope && nativeDetail_ >= nativeui::oscdetail::Graph)   // the graph of the envelope page is the plugin's: its handles are dragged here
        {
            if (ev.kind == TouchEvent::Down)
            {
                if (! nativeDetailGraphRect().contains (ev.x, ev.y))
                    return false;
                envGestureDown_ = true;
                applyEnvelopeGraph (envGraph_.touchDown (ev.x, ev.y, nowMs), inst);
                return true;
            }
            if (! envGestureDown_)
                return false;
            if (ev.kind == TouchEvent::Move)
                applyEnvelopeGraph (envGraph_.touchMove (ev.x, ev.y), inst);
            else
            {
                applyEnvelopeGraph (envGraph_.touchUp (ev.x, ev.y), inst);
                envGestureDown_ = false;
            }
            return true;
        }
        if (ev.kind != TouchEvent::Down || pageTop_ != kPageMods)
            return false;
        bool rowSelected = false;
        if (modsNativeActive() && uibind::nativeRowTouch (mods_, ev.x, ev.y, rowSelected))
        {
            if (rowSelected)
                publishQGroup (inst);
            return false;
        }
        if (! listOpen() && uibind::selectRowAt (mods_, ev.x, ev.y))   // a touch on a row makes it the active one
            publishQGroup (inst);
        return false;
    }
    /** The mouse wheel: nothing of this page takes it (the cells are the host's). */
    bool wheel (int, int, int, UiStack&, IInstanceView&, double) { return false; }
    /** The clock: the gesture on the graph of the envelope page (its long press and double tap). */
    void tick (double nowMs, UiStack&, IInstanceView& inst)
    {
        if (envGestureDown_)
            applyEnvelopeGraph (envGraph_.tick (nowMs), inst);
    }

    bool fingerDown() const noexcept { return envGestureDown_; }
    /** The stack changed behind the UI's back (the page left, another instance): the gesture on the envelope graph is dropped (the others are the host's). */
    void dropGesture() noexcept
    {
        envGraph_.cancelGesture();
        envGestureDown_ = false;
    }
    /** The page went off the screen (a host dialog over it): nothing of ours stays open on the third. */
    void closePopups() {}
    /** Another element's page opened or closed: the Q group is published again at the next update (the router keeps what the last page set). */
    void forgetQGroup() noexcept { qSlots_.forget(); }

    // ---- access for the tests
    /** The graph of the envelope page (the Env page's component). */
    const ui::EnvGraph& envelopeGraph() const noexcept { return envGraph_; }
    /** The oscillator is ON (the power parameter of the instance on screen). */
    bool powerOn() const noexcept { const Item* it = item (kPower); return it != nullptr && it->cell.on; }
    /** The cells of the power and the route button of the display band of the compact view (empty while the host does not show them). */
    std::array<ui::Rect, 2> compactNativeHeader() const noexcept
    {
        namespace n = nativeui::playoscui;
        return { compactNativeCells_[n::Power], compactNativeCells_[n::Route] };
    }
    /** Standalone oscillator tabs expose the instance choice to the host; the
        page wrapper owns the aperture and touch pass-through. */
    void setNativeInstanceSelector (bool shown) noexcept
    {
        nativeSelector_ = shown;
        full_.setNativeInstanceSelector (shown);
        relayout();
    }
    bool hasNativeInstanceSelector() const noexcept { return nativeSelector_; }
    ui::Rect selectorArea() const noexcept { return nativeSelector_ ? full_.selectorArea() : ui::Rect {}; }
    /** Standalone oscillator tabs expose the destination routing choice to the host while ON; modals and OFF state close this aperture. */
    void setNativeRouting (bool shown) noexcept
    {
        nativeRouting_ = shown;
        full_.setNativeRouting (shown);
        relayout();
    }
    bool hasNativeRouting() const noexcept { return nativeRouting_; }
    bool isNativeRoutingActive() const noexcept { return nativeRouting_ && full_.isNativeRoutingActive(); }
    ui::Rect routingArea() const noexcept { return nativeRouting_ ? full_.routingArea() : ui::Rect {}; }
    void focusNativeTune (bool track, IInstanceView& inst)
    {
        tuneFocus_ = track ? 1 : 0;
        fullActive_ = -1;
        publishQGroup (inst);
    }
    void focusNativeMix (IInstanceView& inst)
    {
        tuneFocus_ = -1;
        fullActive_ = -1;
        publishQGroup (inst);
    }
    OscFullView& full() noexcept { return full_; }
    const OscFullView& full() const noexcept { return full_; }
    ModRowsPage& modsPage() noexcept { return mods_; }
    const ModRowsPage& modsPage() const noexcept { return mods_; }
    void syncNativeModulations (IInstanceView& inst, UiStack& stack, nativeui::targets::Owner owner)
    {
        const auto destination = synthyboy::modDestinationChoiceOf (static_cast<size_t> (modsCtx_.param));
        const bool shown = stack.element() == kElementOsc && stack.top() == kPageMods && ! modsAdd_.picking
            && modsContextValid (inst);
        nativeModulations_.update (inst, mods_, shown, owner, static_cast<int> (destination), modRows_,
            [&] (ui::Change c)
            {
                handle (c, stack, inst);
                stackDepth_ = stack.depth();
                syncPages (stack, inst);
                publishQGroup (inst);
            }, nativeui::targets::Modulations);
    }
    void hideNativeModulations (IInstanceView& inst)
    {
        nativeModulations_.hide (inst, mods_);
        hideNativeLists (inst);
    }

    // ---- the lists and the note mask as native cells
    /** The list on the screen as the cells of the modulation picker (nativeui::modboard, the skin of 72_osc_lists.py): ten rows a page (nine below the back arrow row of a deeper level), BACK, the way UP (the header of a browser) or the groups of the sources, PREVIOUS and NEXT.
        The names are the plugin's (IInstanceView::setNativeListText), the taps come back through takeNativeModBoard and make the same changes the overlay list made (kList, kListBackdrop, kListHeader). */
    void publishNativeLists (IInstanceView& inst, UiStack& stack)
    {
        if (! listOpen())
        {
            hideNativeLists (inst);
            return;
        }
        nativeui::choicelist::ChoiceList::Data data;
        data.header = listData_.header;
        data.fallbackTitle = pageTop_ == kPageList && sourceListOpen() ? "" : "SELECT MODULATION SOURCE";
        data.items = listData_.items;
        data.count = listData_.count;
        data.current = listData_.current;
        data.hasCurrent = listData_.hasCurrent;
        data.headerBack = listData_.headerBack;
        data.allRowsOpenLevel = listData_.allRowsOpenLevel;
        data.rowOpensLevel = listData_.rowOpensLevel;
        data.markOpenRows = listData_.markOpenRows;
        listCells_.publish (inst, data,
            [&] (int index) { handle (ui::Change::indexed (kList, index, 1.0), stack, inst); },
            [&] { handle (ui::Change::request (kListBackdrop), stack, inst); },
            [&] { handle (ui::Change::request (kListHeader), stack, inst); });
    }
    void hideNativeLists (IInstanceView& inst)
    {
        listCells_.hide (inst);
    }
    void hideNativeNoteMask (IInstanceView& inst)
    {
        maskItem_ = nullptr;
        inst.bindOscSnapInput (-1);
        if (! maskPublished_)
            return;
        inst.setNativeNoteMask (false, nullptr);
        maskPublished_ = false;
    }
    /** The native piano keys edit the twelve note bits and preserve the Snap Note bit. */
    void publishNativeNoteMask (IInstanceView& inst, bool consume)
    {
        if (maskItem_ == nullptr || ! maskItem_->hasCell || maskItem_->param < 0)
        {
            inst.bindOscSnapInput (-1);
            if (maskPublished_)
            {
                inst.setNativeNoteMask (false, nullptr);
                maskPublished_ = false;
            }
            return;
        }
        std::array<nativeui::FxCell, nativeui::kNoteMaskHandles> fields {};
        fields.fill ({ maskItem_->param, maskItem_->id, nativeui::kFxToggle });
        inst.setNativeNoteMask (true, fields.data());
        maskPublished_ = true;
        const bool setup = pageTop_ == kPageSetup;
        const int target = maskItem_->param;
        inst.bindOscSnapInput (setup ? target : -1);
        if (! consume)
            return;
        const int current = static_cast<int> (std::lround (inst.param (target)));
        int mask = current ^ (setup ? inst.takeOscSnapInput (target) : 0);
        for (int note = 0; note < 12; ++note)
        {
            float value = 0.0f;
            if (! inst.takeNativeNoteMask (note, fields[note], value))
                continue;
            focusNativeDetail (*maskItem_, inst);
            const int bit = 1 << note;
            mask = value >= 0.5f ? (mask | bit) : (mask & ~bit);
            break;
        }
        if (mask != current)
        {
            if (setup)
                snapCustom_[std::clamp (sel_ - 1, 0, playosc::kInstances - 1)] = (mask & 4095) != 0;
            writePlain (inst, target, mask);
        }
    }
    const std::vector<Item>& items() const noexcept { return main_; }
    using CompactNativeCells = std::array<ui::Rect, nativeui::playoscui::kFields>;

    std::array<const Item*, nativeui::playoscui::kFields> compactNativeItems() const noexcept
    {
        const bool noise = sel_ == playosc::kNoise;
        return { item (kPower), item (kRoute),
                 item (kBasic + (noise ? 5 : 0)), item (kBasic + (noise ? 4 : 1)),
                 item (kBasic + 6), item (kBasic + 7) };
    }

    nativeui::playoscui::State compactNativeState (const IInstanceView& inst) const noexcept
    {
        namespace n = nativeui::playoscui;
        n::State state;
        state.source = sel_;
        state.layout = sel_ == playosc::kNoise ? n::Noise
                     : typeRaw_ == 0 ? n::AbcWave : n::AbcContent;
        state.variant = sel_ == playosc::kNoise ? noiseSample_ : typeRaw_;
        state.powered = powerOn();
        state.preset = inst.stateGeneration();
        state.selection = inst.playOscSelectionRevision();
        const auto items = compactNativeItems();
        for (int field = 0; field < n::kFields; ++field)
            if (items[field] != nullptr)
                state.fields[field] = nativeSettingsBinding (*items[field]);
        if (state.fields[n::Route].target >= 0)
            state.fields[n::Route].kind = nativeui::osc::SettingsMenu;
        return state;
    }

    // Prepare only the compact bindings and display values. Running update() here would also
    // publish Q bindings and consume pending wavetable gestures before this page owns input.
    nativeui::playoscui::State prepareCompactPresentation (IInstanceView& inst, std::string& sourceName)
    {
        const int source = std::clamp (inst.playSelection (0), 1, playosc::kInstances);
        const int type = typeParam (source);
        configure (&inst, source, false, type >= 0 ? static_cast<int> (std::lround (inst.param (type))) : 0);
        pull (inst, main_);
        const auto state = compactNativeState (inst);
        if ((state.layout == nativeui::playoscui::AbcWave || state.layout == nativeui::playoscui::AbcContent) && state.powered)
            sourceName = compactSourceText();
        return state;
    }

    struct StandaloneRoot
    {
        nativeui::osc::SettingsView settingsView = nativeui::osc::SettingsHidden;
        std::array<nativeui::FxCell, nativeui::osc::kSettingsAll> settingsFields {};
        int warpMask = 0;
        std::string sourceLabel;
        nativeui::oscdetail::State detail;
    };

    // Prepare only the standalone root bindings and display state. Running update() here
    // would also publish Q bindings and consume pending wavetable gestures before owning input.
    StandaloneRoot prepareStandaloneRoot (IInstanceView& inst, int source, uint64_t preset)
    {
        setPage (source);
        setNativeInstanceSelector (true);
        setNativeRouting (true);
        full_.setNativePower (true);
        const int type = typeParam (source);
        const int raw = type >= 0 ? static_cast<int> (std::lround (inst.param (type))) : 0;
        configure (&inst, source, false, raw);
        stackDepth_ = 1;
        pageTop_ = 0;
        if (sel_ == playosc::kNoise)
        {
            const int ti = indexOfKey ("noise.type");
            updateNoiseType (ti >= 0 && inst.param (ti) >= 0.5f, inst);
        }
        pull (inst, main_);
        applyInactive();
        updateLoadButton (inst);
        StandaloneRoot out;
        out.settingsView = nativeSettingsView();
        if (out.settingsView != nativeui::osc::SettingsHidden)
        {
            const auto items = nativeSettingsItems();
            for (int slot = 0; slot < nativeui::osc::kSettingsAll; ++slot)
                if (const auto* item = items[slot])
                    out.settingsFields[slot] = nativeSettingsBinding (*item);
            if (out.settingsView >= nativeui::osc::SettingsWavetable || out.settingsView == nativeui::osc::SettingsNoiseSample)
            {
                out.warpMask = nativeWarpMask();
                out.sourceLabel = nativeSourceLabel();
            }
        }
        out.detail = prepareNativeDetail (true, preset);
        return out;
    }

    void publishCompactNative (IInstanceView& inst, bool shown, bool leavingTab = false)
    {
        namespace n = nativeui::playoscui;
        const auto state = shown ? compactNativeState (inst) : n::State {};
        const auto items = compactNativeItems();
        compactNativeCells_.fill ({});
        for (int field = 0; field < n::kFields; ++field)
            if (shown && items[field] != nullptr)
            {
                const auto cr = n::contractRect (state.layout, field);
                compactNativeCells_[field] = cr.w > 0 && cr.h > 0
                    ? ui::Rect { cr.x, kTabY + cr.y, cr.w, cr.h }
                    : items[field]->cell.rect;
            }
        const bool abc = state.layout == n::AbcWave || state.layout == n::AbcContent;
        if (leavingTab)
            inst.suspendNativePlayOsc();
        else
            inst.setNativePlayOsc (state, abc && state.powered ? compactSourceText() : "");
    }

    bool syncCompactNative (IInstanceView& inst, UiStack& stack)
    {
        namespace n = nativeui::playoscui;
        const auto state = compactNativeState (inst);
        const auto items = compactNativeItems();
        bool changed = false;
        for (int field = 0; field < n::kFields; ++field)
        {
            const auto* target = items[field];
            float value;
            if (target == nullptr || ! inst.takeNativePlayOsc (state, field, value)
                || state.preset != inst.stateGeneration() || state.selection != inst.playOscSelectionRevision())
                continue;
            changed = true;
            if (applyCompactField (*target, field, inst, stack, value))
                break;
        }
        return changed;
    }

    /** The parameter of the compact field `field` (nativeui::playoscui::Field) of the shown oscillator while its native cell is active (the skin's NativeActive gate: the oscillator is on; the power
        field always), -1 when the shown oscillator has no such field or it is inactive. The Play page's lists of a compact field (play_view.h) open only for such a field. */
    int compactFieldParam (int field) const noexcept
    {
        namespace n = nativeui::playoscui;
        if (field < 0 || field >= n::kFields || (field != n::Power && ! powerOn()))
            return -1;
        const Item* it = compactNativeItems()[field];
        return it != nullptr && it->param >= 0 ? it->param : -1;
    }
    /** Writes `value` (normalised, what the host writes into the field's native handle) into the compact field `field` of the shown oscillator through the same path as a host write
        (syncCompactNative): the route as its destination index, every other field through applyNativeSetting. false: the field is not active (compactFieldParam). */
    bool applyCompactNativeField (IInstanceView& inst, UiStack& stack, int field, float value)
    {
        if (compactFieldParam (field) < 0)
            return false;
        applyCompactField (*compactNativeItems()[field], field, inst, stack, value);
        return true;
    }

    /** One host value of a compact field applied (syncCompactNative, applyCompactNativeField). true: the binding changed (power, type or waveform, a full screen opened): the published compact state
        is withdrawn until the next publish and the gesture dropped, so no further value of the old binding is taken. */
    bool applyCompactField (const Item& target, int field, IInstanceView& inst, UiStack& stack, float value)
    {
        namespace n = nativeui::playoscui;
        if (field == n::Route)
        {
            const int route = static_cast<int> (std::lround (value * nativeui::osc::kLastRoute));
            if (inst.param (target.param) != static_cast<float> (route))
                writePlain (inst, target.param, static_cast<float> (route));
        }
        else
            applyNativeSetting (target, inst, stack, value);
        if (field == n::Power || field == n::First || ! stack.isMain())
        {
            inst.setNativePlayOsc ({}, "");
            dropGesture();
            return true;
        }
        return false;
    }

    // ---- the ONE source list of an oscillator A .. D (the TYPE and the SOURCE dropdown are one). Three levels, shown by the Play page (play_view.h, nativeui::playlist: no stack page, its own nativeui::choicelist::ChoiceList)
    // and by the list page of the standalone Osc tabs (publishNativeLists):
    //   level 1  the six TYPES (every row opens a level; the current type is marked),
    //   level 2  what the type browses: Wavetable the categories, Multisample / Sample / Granular / Spectral the roots and folders of the content, Sub the six waveforms (a final level),
    //   level 3  the tables of a category, the files of a folder (a final level; a folder may hold folders: the browser goes on one level a folder).
    // Moving through the levels (a type row, a category or folder row, the back arrow) writes nothing. A FINAL row writes the type (when it is not the oscillator's now) and then the source, in one gesture
    // (selectPickedType, then the table / the file request / the Sub waveform): the engine keeps every source of every type, so the source ends up as the row touched, and "LOADING ..." is the text of a file
    // that was asked for in the same call. The list opens at the level of the parent of the current leaf (the category of the current table), the back arrow climbs to the type list.
    /** What a row of the source list did. */
    enum class PickResult { None, Navigated, Leaf };
    /** What the Play page's source list shows: the header (the level's name), the rows, whether the header is a way up, the current row (-1: none; marked also on a row that opens a level), the row whose page opens (-1: the current). */
    struct CompactList
    {
        const char* header = nullptr;
        const char* const* items = nullptr;
        int count = 0, current = -1;
        bool headerBack = false;
        bool allRowsOpenLevel = false;
        const uint8_t* rowOpensLevel = nullptr;
        bool markOpenRows = false;
        int focus = -1;
    };
    /** Opens the source list of the shown oscillator A .. D (the Play page's list; the standalone page's list page opens the same list) at the level of the current leaf's parent. false: the oscillator has no
        source list (Noise). A type with nothing to browse (no content root) opens the type list instead. */
    bool openCompactSourceList (IInstanceView& v)
    {
        if (sel_ == playosc::kNoise || ! nativeui::osc::isAbcSource (sel_))
            return false;
        if (! startPicker (typeRaw_, true, v))
            showTypeList();
        return true;
    }
    CompactList compactSourceList() const noexcept
    {
        if (! sourceListOpen())
            return {};
        return { listData_.header, listData_.items, listData_.count, listData_.current, listData_.headerBack, listData_.allRowsOpenLevel, listData_.rowOpensLevel, listData_.markOpenRows, listData_.focus };
    }
    /** A row of the Play page's source list (the rows of the list as shown). Leaf: a final choice was written (the type and the source); that row is the current one then. */
    PickResult chooseCompactSourceRow (int row, IInstanceView& v)
    {
        const PickResult result = pickRow (row, v);
        if (result == PickResult::Leaf)
        {
            listData_.current = row;
            listend::request();   // a final row (never a level, never a refused file): the list ends (list_end.h); also the standalone list page (kList below)
        }
        return result;
    }
    /** The way up of the Play page's source list: one level up, the type list over the roots. false at the type list. */
    bool compactSourceUp (IInstanceView&) { return pickerUp(); }
    /** The Play page closed its source list (a list page of the standalone tabs keeps its own state). */
    void closeCompactSourceList() noexcept
    {
        if (pageTop_ != kPageList)
            wtMode_ = browseMode_ = subWaveMode_ = typesMode_ = false;
    }
    bool sourceListOpen() const noexcept { return wtMode_ || browseMode_ || subWaveMode_ || typesMode_; }

    nativeui::osc::SettingsView nativeSettingsView() const noexcept
    {
        namespace n = nativeui::osc;
        if (sel_ == playosc::kNoise)
            return noiseSample_ == 1 ? n::SettingsNoiseSample : n::SettingsNoise;
        if (n::isAbcSource (sel_))
        {
            if (typeRaw_ == synthyboy::kOscTypeSub)
                return n::SettingsSubType;
            return typeRaw_ == synthyboy::kOscTypeSample ? n::SettingsSample
                 : typeRaw_ == synthyboy::kOscTypeSpectral ? n::SettingsSpectral
                 : typeRaw_ == synthyboy::kOscTypeMultisample ? n::SettingsMultisample
                 : typeRaw_ == synthyboy::kOscTypeGranular ? n::SettingsGranular
                 : n::SettingsWavetable;
        }
        return n::SettingsHidden;
    }

    int nativeWarpMask() const noexcept
    {
        if (full_.indexOf (oscmodel::PanelSlot::Warp) < 0)
            return 0;
        return (full_.warpApplies (0) ? 1 : 0) | (! full_.layout().warpSingle && full_.warpApplies (1) ? 2 : 0);
    }

    /** Stable full-screen field order. The generated skin uses these live bound
        items, skipping a cell when the current mode's layout hides it. */
    std::array<Item*, nativeui::osc::kSettingsAll> nativeSettingsItems()
    {
        namespace n = nativeui::osc;
        std::array<Item*, n::kSettingsAll> fields {};
        const auto view = nativeSettingsView();
        if (view == n::SettingsHidden)
            return fields;
        const bool abc = view >= n::SettingsWavetable;
        int next = n::kSubSettings;
        const int limit = n::kSettings;
        for (auto& it : main_)
        {
            if (! it.full || it.id == kPower || ! it.hasCell || it.alwaysOff)
                continue;
            // The sample view does not bind FILTER and STEREO (the engine ignores them there); their two slots stay reserved so every later cell keeps the handle the skin gives it.
            if (! abc && noiseSampleMode() && it.id == kTuneCrs)
                next += 2;
            const bool noiseSampleSource = noiseSampleMode() && it.id == kBasic + 1;
            const int abcSlot = (abc || noiseSampleSource) ? abcNativeField (it) : -1;
            const int slot = (abc || noiseSampleSource) ? (abcSlot >= 0 ? n::abcSettingIndex (abcSlot) : -1)
                                                        : (it.param >= 0 && next < limit ? next++ : -1);
            const bool cardTune = full_.hasNativeTune()
                && (it.id == kTuneOct || it.id == kTuneSem || (abc && (it.id == kTuneFin || it.id == kTuneCrs || it.id == kTuneTrack)));
            if (slot >= 0 && ! it.cell.rect.empty() && (cardTune || it.cell.shown))
                fields[slot] = &it;
        }
        return fields;
    }

    /** The cells the host's controls stand in on the full screen (the apertures of the page's ground), in the order of the fields; the fields of the tune card are the card's. */
    void setNativeSettingsPaint (const std::array<Item*, nativeui::osc::kSettingsAll>& fields)
    {
        nativeSettingsCells_.fill ({});
        nativeSettingsPaint_.fill (-1);
        const bool abc = nativeui::osc::isAbcSource (sel_);
        for (size_t slot = 0; slot < fields.size(); ++slot)
        {
            const Item* field = fields[slot];
            const bool cardTune = field && full_.hasNativeTune()
                && (field->id == kTuneOct || field->id == kTuneSem || (abc && (field->id == kTuneFin || field->id == kTuneCrs || field->id == kTuneTrack)));
            nativeSettingsPaint_[slot] = field && ! cardTune ? field->id : -1;
        }
        size_t next = 0;
        for (size_t slot = 0; slot < fields.size(); ++slot)
            if (nativeSettingsPaint_[slot] >= 0 && next < nativeSettingsCells_.size())
                nativeSettingsCells_[next++] = fields[slot]->cell.rect;
    }

    const NativeCellsArray& nativeSettingsCells() const noexcept { return nativeSettingsCells_; }

    void focusNativeSetting (int x, int y, IInstanceView& inst)
    {
        for (int i = 0; i < nFullGroups_; ++i)
            if (groupRect (fullGroups_[i]).contains (x, y))
            {
                fullActive_ = i;
                publishQGroup (inst);
                return;
            }
    }

    static nativeui::FxCell nativeSettingsBinding (const Item& item) noexcept
    {
        namespace n = nativeui::osc;
        int kind;
        switch (item.type)
        {
            case T::Number: kind = n::SettingsNumber; break;
            case T::NumberOct: kind = n::SettingsOctave; break;
            case T::Toggle: kind = n::SettingsToggle; break;
            case T::Picto: kind = n::SettingsType; break;
            case T::Choice: case T::PictoPlain: kind = n::SettingsMenu; break;
            case T::Table: case T::Source: kind = n::SettingsSource; break;
            case T::Inert: kind = item.param >= 0 ? n::SettingsMenu : n::SettingsAction; break;
            default: kind = n::SettingsDial; break;
        }
        const int target = std::max (0, item.param);
        return { target, target, kind };
    }

    static float nativeSettingsValue (nativeui::FxCell cell, float plain) noexcept
    {
        namespace n = nativeui::osc;
        if (cell.target < 0 || n::settingsAction (cell.kind))
            return 0.0f;
        if (cell.kind == n::SettingsOctave)
            return static_cast<float> (octOf (static_cast<int> (std::lround (plain))) + 4) / 8;
        if (cell.kind == n::SettingsType)
        {
            const auto end = std::end (n::kTypeChoices);
            const auto choice = std::find (std::begin (n::kTypeChoices), end, static_cast<int> (std::lround (plain)));
            return choice == end ? 0.0f : static_cast<float> (choice - std::begin (n::kTypeChoices)) / (std::size (n::kTypeChoices) - 1);
        }
        return synthyboy::toNormalised (synthyboy::paramTable()[cell.target], plain);
    }

    bool applyNativeSetting (const Item& item, IInstanceView& inst, UiStack& stack, float value)
    {
        namespace n = nativeui::osc;
        const auto cell = nativeSettingsBinding (item);
        if (n::settingsAction (cell.kind))
        {
            if (value < 0.5f)
                return false;
            handle (ui::Change::request (item.id), stack, inst);
            return stack.depth() > 1;
        }

        if (! item.cell.enabled)
            return false;   // read-only: the warp amount of a slot whose type is None (its dial stays on the page of A / B / C, a write would not be applied by the screen either)
        const auto& info = synthyboy::paramTable()[item.param];
        const auto previous = inst.param (item.param);
        float plain = synthyboy::fromNormalised (info, value);
        if (item.type == T::Number)
        {
            const auto& range = item.cell;
            plain = static_cast<float> (range.min + std::round ((plain - range.min) / range.step) * range.step);
        }
        else if (item.type == T::NumberOct)
        {
            const int octave = static_cast<int> (std::lround (value * 8.0f)) - 4;
            plain = static_cast<float> (replaceOctave (static_cast<int> (std::lround (previous)), octave));
        }
        else if (item.type == T::Picto)
        {
            constexpr int lastType = static_cast<int> (std::size (n::kTypeChoices)) - 1;
            plain = static_cast<float> (n::kTypeChoices[std::clamp (static_cast<int> (std::lround (value * lastType)), 0, lastType)]);
        }
        plain = synthyboy::constrainValue (info, plain);
        if (std::fabs (plain - previous) <= 1.0e-6f)
            return false;
        writePlain (inst, item.param, plain);
        return item.type == T::Picto || item.id == kWarp1Type || item.id == kWarp2Type
            || item.id == kPanel + static_cast<int> (oscmodel::PanelSlot::NoiseType);
    }

    static ui::Rect nativeDetailCell (int slot) noexcept
    {
        namespace n = nativeui::oscdetail;
        return { n::kLeft + (slot / n::kRows) * n::kWidth,
                 kTabY + n::kTop + (slot % n::kRows) * n::kRowStep,
                 n::kWidth, n::kHeight };
    }

    ui::Rect nativeDetailRect (int field) const noexcept
    {
        namespace n = nativeui::oscdetail;
        if (field == 0 && pageTop_ == 0)
        {
            if (sel_ == playosc::kNoise)
                if (const ui::Rect blend = full_.slotRect (oscmodel::PanelSlot::FilterBlend); ! blend.empty()) return blend;
        }
        if (field == n::kBack) return { n::kBackX, kTabY + n::kBackY, n::kBackW, n::kBackH };
        if (field == n::kLoad) return { n::kLoadX, kTabY + n::kLoadY, n::kLoadW, n::kLoadH };
        if (field >= n::kRootLoad) return loadRect_;
        if (pageTop_ == kPageSetup && field < n::kCells)
        {
            constexpr ui::Rect cells[] {
                { 30, 108, 136, 84 }, { 30, 232, 196, 56 }, { 172, 108, 88, 56 }, { 166, 108, 125, 56 },
                { 318, 108, 136, 84 }, { 318, 200, 104, 56 }, { 494, 108, 96, 144 }, { 494, 252, 104, 56 },
                { 20, 322, 124, 168 }, { 148, 322, 124, 168 }, { 276, 322, 124, 168 }, { 404, 322, 124, 168 },
                { 544, 352, 80, 56 }, { 544, 412, 80, 56 }, { 670, 428, 125, 56 }, { 805, 436, 448, 50 },
                { 860, 394, 112, 48 }, {}, { 676, 112, 140, 60 }, { 1068, 112, 182, 84 },
                { 1068, 200, 182, 84 }, { 676, 184, 196, 60 }, { 884, 200, 96, 84 }, { 1068, 288, 182, 84 },
                { 830, 296, 182, 84 }, { 676, 312, 136, 54 }, { 30, 526, 182, 84 }, { 238, 526, 182, 84 },
                { 446, 526, 182, 84 }, { 30, 526, 182, 84 }, { 238, 526, 182, 84 }, { 1118, 394, 140, 40 },
            };
            static_assert (std::size (cells) == n::kCells);
            ui::Rect bounds = cells[field];
            if (field == 6 && typeRaw_ != synthyboy::kOscTypeWavetable)
            {
                bounds.x = typeRaw_ == synthyboy::kOscTypeSub ? 30 : 318;   // without a Phase panel the Oscillator panel moves left; Sub has no Pitch panel either
            }
            bounds.y += kTabY;
            return bounds;
        }
        if (pageTop_ == kPageEnvelope && field < n::kCells)   // the cells of the Env band (the gate slot has none)
        {
            if (field == n::kEnvelopeFit)
                return { n::kEnvelopeFitX, kTabY + n::kEnvelopeFitY, n::kEnvelopeFitSize, n::kEnvelopeFitSize };   // the fit button of the header
            for (const auto& cell : n::kEnvelopeCells)
                if (cell.field == field)
                    return { cell.x, kTabY + cell.y, cell.w, cell.h };
            return {};
        }
        return nativeDetailCell (field);
    }


    const nativeui::oscdetail::State& prepareNativeDetail (bool enabled, uint64_t preset)
    {
        namespace n = nativeui::oscdetail;
        nativeDetailItems_.fill (nullptr);
        nativeDetailBlocks_.fill (nullptr);
        maskItem_ = nullptr;
        nativeDetailTitle_ = "";
        nativeDetailState_ = {};
        nativeDetailState_.preset = preset;
        const bool spec = oscspec::isSpecPage (pageTop_);
        const bool setup = pageTop_ == kPageSetup;
        const bool detail = pageTop_ == kPageGrain || pageTop_ == kPageEnvelope;
        const bool root = stackDepth_ == 1 && pageTop_ == 0;
        if (! enabled || full_.inactive() || (! root && ! spec && ! detail && ! setup))
        {
            if (nativeDetail_ >= n::Setup && spec)
                spec_.relayoutNow();
            nativeDetail_ = n::Hidden;
            return nativeDetailState_;
        }
        const bool graph = ! root && ! setup && (spec ? spec_.spec()->display : true);
        const bool load = graph && loadShown_;
        if (graph)
            marksRect_ = nativeDetailGraphRect();
        nativeDetail_ = root ? (sel_ == playosc::kNoise ? n::RootSmall : n::Root)
                             : setup ? n::Setup
                             : graph ? (load ? n::GraphWithLoad : n::Graph) : n::Setup;
        auto& state = nativeDetailState_;
        state.frame = nativeDetail_;
        state.source = sel_;
        state.page = pageTop_;
        state.type = typeRaw_;
        const auto action = [&] (int field, int id, const char* label)
        {
            state.fields[field] = { id, id, n::Action };
            state.labels[field] = label;
        };
        if (root)
        {
            if (sel_ == playosc::kNoise)
            {
                // Reuse a value cell on the root; no new host parameter/ABI slot.
                if (auto* blend = find (kPanel + static_cast<int> (oscmodel::PanelSlot::FilterBlend)))
                {
                    state.fields[0] = { blend->param, blend->id, n::Uni };
                    state.labels[0] = "BLEND";
                    nativeDetailItems_[0] = blend;
                }
            }
            if (loadShown_ && nativeDetail_ == n::Root && playosc::oscNumber (sel_) > 0)
            {
                state.fields[n::kRootLoad] = { kSpecLoad, kSpecLoad + sel_, n::Action };
                state.labels[n::kRootLoad] = loadLabel();
            }
            return state;
        }
        action (n::kBack, kDetailBack, "BACK");
        if (setup)
            return prepareNativeSetup (state);
        if (load)
            action (n::kLoad, kSpecLoad, loadLabel());
        const auto add = [&] (int block, int cell, Item* item, const char* label, int headerField = -1)
        {
            const int rows = graph ? n::kRows - 1 : n::kRows;
            if (item == nullptr || ! item->hasCell || item->alwaysOff || cell >= 4 || block >= rows * 2)
                return;
            const int field = headerField >= 0 ? headerField : n::slot ((block % 2) * 4 + cell, block / 2 + (graph ? 1 : 0));
            nativeDetailItems_[field] = item;
            if (item->type == T::Mask)
            {
                // the twelve notes: three cells wide, two rows of kMaskRowH and a gap (the native cells of the skin, components/native/note_mask)
                maskItem_ = item;
                maskArea_ = nativeDetailRect (field);
                maskArea_.w *= 3;
                maskArea_.h = kMaskHeight;
                return;
            }
            const int target = item->param;
            if (item->type == T::Inert)
                action (field, item->id, label);
            else if (target >= 0)
            {
                const auto& pi = info (target);
                const int kind = nativeDetailKind (*item, pi);
                const int shown = kind == n::Number ? n::GridNumber : kind;   // the graph pages show a number field with the Uni dial
                state.fields[field] = { target, item->id, shown };
                state.labels[field] = label != nullptr ? label : pi.name;
            }
        };
        if (const auto* definition = spec ? spec_.spec() : nullptr)
        {
            nativeDetailTitle_ = definition->title;
            for (int b = 0; b < definition->numBlocks; ++b)
            {
                const auto& block = definition->blocks[b];
                int cell = 0;
                const int place = pageTop_ == oscspec::kWtMap ? b + 2 : b;   // the map page stands in the third row of the grid, under its display (the bottom row of the oscillator page)
                for (int i = block.first; i < block.first + block.n; ++i)
                    if (spec_.visible (i))
                    {
                        nativeDetailBlocks_[place] = block.title;
                        add (place, cell, find (kSpec + i), definition->ctls[i].label, -1);
                        cell += definition->ctls[i].kind == oscspec::K::Mask ? 3 : 1;
                    }
            }
        }
        else if (const auto* panel = detailPreset_)
        {
            nativeDetailTitle_ = pageTop_ == kPageGrain ? "GRAIN WINDOW" : "ENVELOPE";
            const bool band = pageTop_ == kPageEnvelope;   // the Env band of the skin: its own group captions, its fields in the slots of n::kEnvelopeFields
            if (band)
            {
                action (n::kEnvelopeBand, kDetailBack, "");
                action (n::kEnvelopeFit, kEnvelopeFit, "");   // the fit button of the header
            }
            for (int g = 0; g < nDetailGroups_; ++g)
            {
                if (g < panel->numBlocks && ! band)
                    nativeDetailBlocks_[g] = panel->blocks[g].title;
                for (int cell = 0; cell < 4; ++cell)
                    if (detailGroups_[g].id[cell] >= 0)
                    {
                        const auto* partInfo = std::find_if (panel->items, panel->items + panel->numItems,
                            [&] (const oscmodel::PanelItem& pi) { return pi.slot == panel->q[g].slot[cell]; });
                        add (g, cell, find (detailGroups_[g].id[cell]), partInfo != panel->items + panel->numItems ? partInfo->label : nullptr,
                             band && g < 2 ? n::kEnvelopeFields[g][cell] : -1);
                    }
            }
        }
        return state;
    }

    int nativeDetailFieldAt (int x, int y) const noexcept
    {
        namespace n = nativeui::oscdetail;
        for (int field = 0; field < n::kBindings; ++field)
            if (nativeDetailState_.fields[field].target >= 0 && nativeDetailRect (field).contains (x, y))
                return field;
        return -1;
    }

    int nativeDetailMenu (int field) const noexcept
    {
        namespace n = nativeui::oscdetail;
        return field >= 0 && field < n::kCells && nativeDetailState_.fields[field].kind >= n::kFirstMenuKind
            ? nativeDetailState_.fields[field].kind - n::kFirstMenuKind : -1;
    }

    void focusNativeDetail (int field, IInstanceView& v)
    {
        namespace n = nativeui::oscdetail;
        if (field >= 0 && field < n::kCells && nativeDetailItems_[field] && nativeDetailItems_[field]->hasCell)
            focusNativeDetail (*nativeDetailItems_[field], v);
    }

    bool nativeDetailCanModulate (int field) const noexcept
    {
        namespace n = nativeui::oscdetail;
        if (field < 0 || field >= n::kCells)
            return false;
        const int kind = n::kind (nativeDetailState_.fields[field].kind);
        return kind == n::Uni || kind == n::Bi || kind == n::Number;
    }

    std::pair<int, int> nativeModTarget (int x, int y) const noexcept
    {
        const int field = nativeDetailFieldAt (x, y);
        if (nativeDetailCanModulate (field) && nativeDetailItems_[field] != nullptr)
            return { nativeDetailItems_[field]->id, nativeDetailItems_[field]->param };
        if (pageTop_ == 0 && ! full_.inactive())
        {
            const auto modParam = [] (int id, int param) noexcept -> std::pair<int, int>
            {
                if (param >= 0 && synthyboy::modDestinationChoiceOf (static_cast<size_t> (param)) != 0)
                    return { id, param };
                return { -1, -1 };
            };
            if (isNativeRoutingActive())
            {
                if (full_.panArea().contains (x, y))
                    if (const auto* it = item (kBasic + 6))
                        return modParam (kBasic + 6, it->param);
                if (full_.levelArea().contains (x, y))
                    if (const auto* it = item (kBasic + 7))
                        return modParam (kBasic + 7, it->param);
                if (full_.hasNativeTune() && full_.tuneArea().contains (x, y))
                {
                    const auto r = full_.tuneArea();
                    if (y >= r.y + 96)
                        return { -1, -1 };
                    const bool left = x < r.x + r.w / 2;
                    if (y < r.y + 59)
                        return modParam (kTuneOct, tuneTargets_[1]);
                    return left ? modParam (kTuneFin, tuneTargets_[2])
                                : modParam (kTuneCrs, tuneTargets_[3]);
                }
            }
            for (const auto& item : main_)
                if (item.param >= 0 && item.full && item.hasCell && item.cell.rect.contains (x, y)
                    && (item.type == T::Dial || item.type == T::Number || item.type == T::NumberOct || item.type == T::UpDown)
                    && synthyboy::modDestinationChoiceOf (static_cast<size_t> (item.param)) != 0
                    && std::find (nativeSettingsPaint_.begin(), nativeSettingsPaint_.end(), item.id) != nativeSettingsPaint_.end())
                    return { item.id, item.param };
        }
        return { -1, -1 };
    }

    void openNativeMods (int id, UiStack& stack, IInstanceView& v) { handle (ui::Change::modsRequest (id), stack, v); }

    bool applyNativeDetail (int field, float value, IInstanceView& v, UiStack& stack)
    {
        namespace n = nativeui::oscdetail;
        if (pageTop_ == kPageSetup && field == n::kSetupSpreadPanelSlot)
            return false;
        const auto cell = nativeDetailState_.fields[field];
        if (cell.target < 0 || full_.inactive())
            return false;
        if (cell.kind == n::SnapHardware)
        {
            v.armOscSnapInput (cell.target, value >= 0.5f);
            return false;
        }
        if (cell.kind == n::Action)
        {
            if (value < 0.5f)
                return false;
            if (cell.target == kSpecLoad)
                openSourceListPage (stack, v);
            else
                handle (ui::Change::request (cell.source), stack, v);
            return true;
        }
        auto* item = field < n::kCells ? nativeDetailItems_[field] : nullptr;
        if (! item)
            return false;
        const auto& pi = info (cell.target);
        const float old = v.param (cell.target);
        float plain = synthyboy::fromNormalised (pi, value);
        if (cell.kind == n::SnapRoot)
        {
            const int oscIdx = std::clamp (sel_ - 1, 0, playosc::kInstances - 1);
            const int root = std::clamp (static_cast<int> (std::lround (value * 11.0f)), 0, 11);
            snapRoot_[oscIdx] = root;
            const int cur = static_cast<int> (std::lround (old));
            const bool snapNote = (cur & 4096) != 0;
            int dummy = root;
            const auto sc = snapCustom_[oscIdx] ? n::snap::Custom : n::snap::matchScale (static_cast<uint16_t> (cur & 0xfff), dummy);
            if (sc >= n::snap::Major && sc <= n::snap::MinorPentatonic && snapNote)
            {
                const uint16_t mask = n::snap::rotateMask (n::snap::kPresetMasks[sc], root);
                writePlain (v, cell.target, static_cast<float> ((cur & 4096) | mask));
            }
            return true;
        }
        if (cell.kind == n::SnapScale)
        {
            const int oscIdx = std::clamp (sel_ - 1, 0, playosc::kInstances - 1);
            const int sc = std::clamp (static_cast<int> (std::lround (value * static_cast<float> (n::snap::kScales - 1))), 0, n::snap::kScales - 1);
            const int cur = static_cast<int> (std::lround (old));
            const bool snapNote = (cur & 4096) != 0;
            if (sc == n::snap::Off)
            {
                snapCustom_[oscIdx] = false;
                writePlain (v, cell.target, static_cast<float> (cur & 4096));
            }
            else if (sc == n::snap::Custom)
            {
                snapCustom_[oscIdx] = true;
                if ((cur & 0xfff) == 0)
                    writePlain (v, cell.target, static_cast<float> ((cur & 4096) | 0xfff));
            }
            else
            {
                snapCustom_[oscIdx] = false;
                const int root = snapNote ? snapRoot_[oscIdx] : 0;
                const uint16_t mask = n::snap::rotateMask (n::snap::kPresetMasks[sc], root);
                writePlain (v, cell.target, static_cast<float> ((cur & 4096) | mask));
            }
            return true;
        }
        switch (cell.kind)
        {
            case n::Choice:
                return false;
            case n::RadioPitchMode:
                plain = std::round (2.0f * value);
                break;
            case n::Semitone:
                plain = static_cast<float> (transposeFrom (octOf (static_cast<int> (std::lround (old))), static_cast<int> (std::lround (22.0f * value)) - 11));
                break;
            case n::Snap:
            {
                const int cur = static_cast<int> (std::lround (old));
                const bool nextSnapNote = value >= 0.5f;
                int newMask = cur & 0xfff;
                const int oscIdx = std::clamp (sel_ - 1, 0, playosc::kInstances - 1);
                if (! snapCustom_[oscIdx])
                {
                    int matchedRoot = snapRoot_[oscIdx];
                    const auto sc = n::snap::matchScale (static_cast<uint16_t> (newMask), matchedRoot);
                    if (sc >= n::snap::Major && sc <= n::snap::MinorPentatonic)
                        newMask = n::snap::rotateMask (n::snap::kPresetMasks[sc], nextSnapNote ? snapRoot_[oscIdx] : 0);
                }
                plain = static_cast<float> (newMask | (nextSnapNote ? 4096 : 0));
                break;
            }
            case n::Number: case n::GridNumber:
            {
                const auto& range = item->cell;
                plain = static_cast<float> (range.min + std::round ((plain - range.min) / range.step) * range.step);
                break;
            }
            default: break;
        }
        plain = synthyboy::constrainValue (pi, plain);
        if (plain == old)
            return false;
        writePlain (v, cell.target, plain);
        return true;
    }

    const char* nativeSourceLabel() const noexcept
    {
        for (const Item& it : main_)
            if (it.full && it.id == kBasic + 1)
                return it.cell.text;
        return "";
    }


    void setMultiFrame (bool multi) noexcept { multiFrame_ = multi; }
    int topPage() const noexcept { return pageTop_; }
    int activeQ() const noexcept { return qActive_; }
    /** Finds the item (main or page) of an id; null when there is none. */
    const Item* item (int id) const noexcept { for (const Item& it : main_) if (it.id == id) return &it; for (const Item& it : page_) if (it.id == id) return &it; return nullptr; }

    // ---- the modulation source ids of the matrix (modSourceChoice: env n = n, lfo n = 6 + n for n <= 8, lfo 9 = 33, lfo 10 = 34)
    static int envSource (int n) noexcept { return n >= 1 && n <= 6 ? n : ui::kNoSource; }
    static int lfoSource (int n) noexcept { return n >= 1 && n <= 8 ? 6 + n : (n == 9 ? 33 : (n == 10 ? 34 : ui::kNoSource)); }

    /** Converts a value of the OCT / SEM number fields into the transpose in semitones (the other field keeps its part). */
    int abcNativeField (const Item& item) const noexcept
    {
        namespace n = nativeui::osc;
        using oscmodel::PanelSlot;
        if (item.full && item.id == kPanel + static_cast<int> (positionSlot (kindOfRaw (typeRaw_))))
            return n::AbcPosition;
        switch (item.id)
        {
            // These three granular slots are available on the wavetable layout.
            case kWavePhase: return n::AbcDensity;
            case kWaveRandom: return n::AbcLength;
            case kWaveMap: return n::AbcOffset;
            case kBasic: return n::AbcType;
            case kBasic + 1: return n::AbcSource;
            case kTuneOct: return n::AbcOctave;
            case kTuneSem: return n::AbcTuneSem;
            case kTuneFin: return full_.hasNativeTune() && item.full && item.id == kTuneFin ? n::AbcTuneFin : n::AbcFine;
            case kTuneCrs: return n::AbcTuneCrs;
            case kTuneTrack: return n::AbcTuneTrack;
            case kUnisonGear: return n::AbcUnisonDetail;
            case kUnisonCount: return n::AbcUnisonCount;
            case kPanel + static_cast<int> (PanelSlot::Detune): return n::AbcDetune;
            case kPanel + static_cast<int> (PanelSlot::WarpMenu): case kWarp1Type: return n::AbcWarp1Type;
            case kWarp1Amount: return n::AbcWarp1Amount;
            case kWarp2Type: return n::AbcWarp2Type;
            case kWarp2Amount: return n::AbcWarp2Amount;
            case kWarp1Var: return n::kAbcExtraBase + n::ExtraWarp1Phase;
            case kWarp2Var: return n::kAbcExtraBase + n::ExtraWarp2Phase;
            case kBlend: return n::kAbcExtraBase + n::ExtraBlend;
            case kVelOverride: return n::kAbcExtraBase + n::ExtraVelOverride;
            case kVelTrack: return n::kAbcExtraBase + n::ExtraVelTrack;
            case kGranVoices: return n::kAbcExtraBase + n::ExtraVoices;
            case kLenRand: return n::kAbcExtraBase + n::ExtraLenRand;
            case kPanRand: return n::kAbcExtraBase + n::ExtraPanRand;
            case kLvlRand: return n::kAbcExtraBase + n::ExtraLvlRand;
            case kLoopGrains: return n::kAbcExtraBase + n::ExtraLoop;
            case kSubMono: return n::kAbcExtraBase + n::ExtraMono;
            case kPanel + static_cast<int> (PanelSlot::Dens): return n::AbcDensity;
            case kPanel + static_cast<int> (PanelSlot::Length): return n::AbcLength;
            case kPanel + static_cast<int> (PanelSlot::Offset): return n::AbcOffset;
            case kPanel + static_cast<int> (PanelSlot::Dir): return n::AbcDirection;
            case kPanel + static_cast<int> (PanelSlot::Pitch): return n::AbcPitch;
            default: return item.id >= kPageBtn && item.id <= kPageBtn + n::ExtraOptions ? n::kAbcExtraBase + (item.id - kPageBtn) : -1;
        }
    }
    static int transposeFrom (int oct, int sem) noexcept { return std::clamp (oct * 12 + sem, -48, 48); }
    static int octOf (int transpose) noexcept { return transpose / 12; }
    static int semOf (int transpose) noexcept { return transpose - 12 * (transpose / 12); }
    static int replaceOctave (int transpose, int octave) noexcept { return transposeFrom (octave, semOf (transpose)); }

private:
    static int nativeDetailKind (const Item& item, const synthyboy::ParamInfo& pi) noexcept
    {
        namespace n = nativeui::oscdetail;
        switch (item.type)
        {
            case T::Number: return item.cell.format == oscmodel::NumberFormat::Degrees ? n::Phase : n::Number;
            case T::NumberDeg: return n::Phase;
            case T::NumberSem: return n::Semitone;
            case T::Toggle: return n::Toggle;
            case T::SnapBit: return n::Snap;
            case T::Choice: case T::List:
            {
                const std::string_view key (pi.key);
                const auto suffix = key.substr (key.find ('.') + 1);
                if (suffix == "remap.slot") return n::RadioCurve;
                if (suffix == "sample.slice_mode") return n::RadioSliceMode;
                if (suffix == "sample.scan_range") return n::RadioScanRange;
                if (suffix == "gran.spawn_pattern") return n::RadioSpawnPattern;
                if (suffix == "sample.slice_play") return n::RadioSlicePlay;
                if (suffix == "gran.density_mode") return n::RadioDensityMode;
                if (suffix == "gran.length_mode") return n::RadioLengthMode;
                const auto end = std::end (n::kMenuSuffixes);
                const auto menu = std::find (std::begin (n::kMenuSuffixes), end, suffix);
                return menu != end ? n::kFirstMenuKind + static_cast<int> (menu - std::begin (n::kMenuSuffixes)) : n::Choice;
            }
            default: return pi.min < 0.0f && pi.max > 0.0f ? n::Bi : n::Uni;
        }
    }

    /** The graph of a detail page; the envelope page has the height of the Env page's graph. */
    ui::Rect nativeDetailGraphRect() const noexcept
    {
        namespace n = nativeui::oscdetail;
        if (pageTop_ == kPageEnvelope)
            return { n::kEnvelopeGraphX, kTabY + n::kGraphY, kCanvasW - 2 * n::kEnvelopeGraphX, n::kEnvelopeGraphHeight };   // the rectangle of the Env page's graph
        if (pageTop_ == oscspec::kWtMap)   // the map page keeps the display of the oscillator page where it stands (the remap curve and its controls take the places of the panels)
            return { oscmodel::abcpage::kDisplay.x, kTabY + oscmodel::abcpage::kDisplay.y, oscmodel::abcpage::kDisplay.w, oscmodel::abcpage::kDisplay.h };
        return { 4, kTabY + n::kGraphY, kCanvasW - 8, n::kGraphHeight };
    }

    /** The Q group of the page on screen that holds the item, and its slot there ({ -1, -1 }: none). */
    std::pair<int, int> nativeDetailQ (const Item* member) const noexcept
    {
        if (member == nullptr)
            return { -1, -1 };
        if (oscspec::isSpecPage (pageTop_))
        {
            int slot = 0;
            const int g = member->id >= kSpec ? spec_.groupOf (member->id - kSpec, &slot) : -1;
            return g >= 0 ? std::pair<int, int> { g, slot } : std::pair<int, int> { -1, -1 };
        }
        const QGroupIds* groups = pageTop_ == 0 ? fullGroups_ : detailGroups_;
        const int count = pageTop_ == 0 ? nFullGroups_ : nDetailGroups_;
        for (int g = 0; g < count; ++g)
            for (int key = 0; key < 4; ++key)
                if (groups[g].id[key] == member->id && member->id >= 0)
                    return { g, key };
        return { -1, -1 };
    }

    void focusNativeDetail (const Item& part, IInstanceView& v)
    {
        const int group = nativeDetailQ (&part).first;
        if (group < 0)
            return;
        if (pageTop_ == 0)
            fullActive_ = group;
        else if (oscspec::isSpecPage (pageTop_))
            spec_.setActiveGroup (group);
        else
            detailActive_ = group;
        publishQGroup (v);
    }
    void drawNativeDetail (gpu::SceneBuilder& sb) const { drawNativeDetailQFrame (sb); }   // the title, the block titles, the header line and the graph frame are native cells of the skin (publishTexts)

    /** The texts of the detail pages and the "content missing" line for the native Labels (an empty text hides a Label); published at every update, a line changes its value only when its text does. */
    void publishTexts (IInstanceView& v) const
    {
        namespace t = nativeui::nativetext;
        namespace n = nativeui::oscdetail;
        const bool detailUp = nativeDetail_ >= n::Setup;
        v.setNativeText (t::OscDetailTitle, detailUp ? nativeDetailTitle_ : "");
        for (int b = 0; b < static_cast<int> (nativeDetailBlocks_.size()); ++b)
        {
            const bool graph = nativeDetail_ >= n::Graph;
            const int src = graph ? b - 2 : b;
            const char* title = detailUp && src >= 0 && nativeDetailBlocks_[src] != nullptr ? nativeDetailBlocks_[src] : "";
            v.setNativeText (t::OscDetailBlock0 + b, title);
        }
        v.setNativeText (t::OscDetailGraph, detailUp && nativeDetail_ >= n::Graph && pageTop_ != kPageEnvelope && pageTop_ != oscspec::kWtMap ? "1" : "");   // the map page draws its own frame around the display and the curve window   // the envelope page draws its own graph (the Env graph, frame included)
        const std::string missing = missingText_;
        v.setNativeText (t::OscMissingCompact, stackDepth_ == 0 ? missing.c_str() : "");
        v.setNativeText (t::OscMissingPage, stackDepth_ == 1 ? missing.c_str() : "");   // the root page only (the detail pages have other display rectangles)
    }

    void drawNativeDetailQFrame (gpu::SceneBuilder& sb) const
    {
#if SYNTHYBOY_MPC_QFRAME_ENABLED
        if (ui::QGroup::wideDevice())
            return;
        namespace n = nativeui::oscdetail;
        ui::Pen pen (sb, true);
        const bool spec = oscspec::isSpecPage (pageTop_);
        const int active = spec ? spec_.activeGroup() : detailActive_;
        ui::Rect frame;
        for (int i = 0; i < n::kCells; ++i)
            if (const auto* part = nativeDetailItems_[i])
                if (nativeDetailQ (part).first == active)
                {
                    const auto rect = part->type == T::Mask ? maskArea_ : nativeDetailRect (i);
                    frame = frame.empty() ? rect : ui::Rect::unite (frame, rect);
                }
        if (! frame.empty())
        {
            frame = { frame.x - 3, frame.y - 1, frame.w + 6, frame.h + 4 };
            ui::Cell cell (sb, ui::Rect::unite (frame, ui::Pen::qMarkerRect (frame)));
            pen.qFocus (frame);
        }
#else
        (void) sb;
#endif
    }

    // ======================================================================================================================================================================
    // the parameters
    static int indexOfKey (const std::string& key) noexcept
    {
        if (key.empty())
            return -1;
        const synthyboy::ParamInfo* p = synthyboy::findParamByKey (key.c_str());
        return p != nullptr ? static_cast<int> (p - synthyboy::paramTable()) : -1;
    }
    int typeParam (int sel) const noexcept
    {
        if (sel == playosc::kNoise) return indexOfKey ("noise.sample");
        return indexOfKey (std::string ("osc") + std::to_string (playosc::oscNumber (sel)) + ".type");
    }
    static const synthyboy::ParamInfo& info (int idx) noexcept { return synthyboy::paramTable()[idx]; }
    static double normOf (int idx, float plain) noexcept { return synthyboy::toNormalised (info (idx), plain); }
    static void writePlain (IInstanceView& v, int idx, double plain) noexcept
    {
        const synthyboy::ParamInfo& i = info (idx);
        v.writeParam (idx, static_cast<float> (synthyboy::toNormalised (i, synthyboy::constrainValue (i, static_cast<float> (plain)))));
    }
    static void writeNorm (IInstanceView& v, int idx, double norm) noexcept { v.writeParam (idx, static_cast<float> (std::clamp (norm, 0.0, 1.0))); }

    // ======================================================================================================================================================================
    // building: the instance (and the type) decides the components, the ids and the bindings
    oscmodel::Instance instance() const noexcept { return static_cast<oscmodel::Instance> (std::clamp (sel_ - 1, 0, 4)); }
    static oscmodel::Kind kindOfRaw (int raw) noexcept { return raw == 5 ? oscmodel::Kind::Sub : raw == 4 ? oscmodel::Kind::Multisample : raw == 2 ? oscmodel::Kind::Granular : raw == 1 ? oscmodel::Kind::Sample : raw == 3 ? oscmodel::Kind::Spectral : oscmodel::Kind::Wavetable; }
    /** The panel slot of the position knob of the top row: WT POS, TIMBRE, SCAN (sample), POSITION (spectral), SCAN (granular). */
    static oscmodel::PanelSlot positionSlot (oscmodel::Kind kind) noexcept
    {
        using oscmodel::PanelSlot;
        return kind == oscmodel::Kind::Wavetable ? PanelSlot::WtPos : kind == oscmodel::Kind::Multisample ? PanelSlot::Timbre : kind == oscmodel::Kind::Sample ? PanelSlot::SampleScan
             : kind == oscmodel::Kind::Spectral ? PanelSlot::SpecPos : PanelSlot::Scan;
    }

    /** One row: the id, the type of the value, the key of the parameter (the prefix of the instance is put before it) and the name of the cell. */
    void bind (std::vector<Item>& list, int id, T type, const std::string& suffix, const char* label = "", bool hasCell = true)
    {
        Item it;
        it.id = id; it.type = type; it.hasCell = hasCell; it.full = bindingFull_;
        it.key = suffix.empty() ? std::string() : prefix_ + suffix;
        it.param = indexOfKey (it.key);
        oscmodel::setLabel (it.cell, label);
        list.push_back (it);
    }

    void configure (IInstanceView* inst, int sel, bool first, int raw = 0)
    {
        (void) first;
        sel_ = sel;
        typeRaw_ = raw;
        configured_ = true;
        const bool noise = sel == playosc::kNoise, abc = ! noise;
        prefix_ = noise ? "noise." : std::string ("osc") + std::to_string (playosc::oscNumber (sel)) + ".";
        const oscmodel::Kind kind = kindOfRaw (raw);
        noiseSample_ = -1;
        if (noise)
        {
            const int ni = indexOfKey ("noise.type");
            noiseSample_ = inst != nullptr && ni >= 0 && inst->param (ni) >= 0.5f ? 1 : 0;
        }
        full_.setInstance (instance(), kind, noiseSample_ == 1);
        full_.setPageTab (pageSel_ > 0);
        fullActive_ = 0;
        main_.clear();
        // ---- the compact view
        {
            bind (main_, kInstances, T::Inert, "");
            bind (main_, kPower, T::Toggle, "on");
            bind (main_, kRoute, T::Route, "destination");
            if (! noise)
                bind (main_, kBasic + 0, T::Picto, "type");
            if (noise)
                bind (main_, kBasic + 5, T::Choice, "sample", "SOUND");
            if (abc)
                bindSource (kind);
            if (noise)
                bind (main_, kBasic + 4, T::Dial, "filter", "FILTER");
            bind (main_, kBasic + 6, T::Dial, "pan", "PAN");
            bind (main_, kBasic + 7, T::Dial, "level", "LEVEL");
        }
        tuneFocus_ = -1;
        if (abc)
        {
            const int transpose = indexOfKey (prefix_ + "transpose");
            tuneTargets_ = { QRouter::encode (transpose, QRouter::kOct), transpose, indexOfKey (prefix_ + "tune"),
                             indexOfKey (prefix_ + "pitch_coarse"), indexOfKey (prefix_ + "pitch_track") };
        }
        bindFull (kind);
        if (inst != nullptr)
            resolveQ (*inst);
        configureNumberRanges (main_);
        page_.clear();
        detailPreset_ = nullptr;
        nDetailGroups_ = 0;
        pageLoaded_ = 0;
        pageTop_ = 0;
        modsDirty_ = true;
        qSlots_.clear();
        qSlots_.forget();
        relayout();
    }

    /** The source of a granular / multisample / sample / spectral oscillator is content (a file); the wavetable's source is the table (wavetable browser);
        the sub type's source is the six Sub waveforms (oscN.frame at 0, 20 .. 100 %). */
    void bindSource (oscmodel::Kind kind)
    {
        const bool tableType = kind == oscmodel::Kind::Wavetable;
        bind (main_, kBasic + 1, tableType ? T::Table : T::Source, tableType ? "wavetable" : "", "SOURCE");
    }

    /** The full screen's rows and their bindings: the top row (the first Q group) and the bottom band. Level, pan and destination are not here (read-only indicator, the Mixer is their home). */
    void bindFull (oscmodel::Kind kind)
    {
        using oscmodel::PanelSlot;
        const bool noise = sel_ == playosc::kNoise, abc = ! noise;
        bindingFull_ = true;
        bind (main_, kPower, T::Toggle, "on");
        if (! noise)
            bind (main_, kBasic + 0, T::Picto, "type");
        if (abc)
        {
            bindSource (kind);
            if (kind == oscmodel::Kind::Wavetable || kind == oscmodel::Kind::Sample || kind == oscmodel::Kind::Spectral || kind == oscmodel::Kind::Sub)
                bind (main_, kWavePhase, T::Dial, "phase", "PHASE");
            if (kind == oscmodel::Kind::Wavetable || kind == oscmodel::Kind::Multisample)
                bind (main_, kWaveRandom, T::Dial, "random_phase", "RAND");
            if (kind == oscmodel::Kind::Wavetable)
                bind (main_, kWaveMap, T::Inert, "", "MAP");
            if (kind != oscmodel::Kind::Sub)
            {
                const PanelSlot ps = positionSlot (kind);
                bind (main_, kPanel + static_cast<int> (ps), T::Dial, slotKey (ps),
                      kind == oscmodel::Kind::Wavetable ? "WT POS" : kind == oscmodel::Kind::Multisample ? "TIMBRE" : kind == oscmodel::Kind::Spectral ? "POSITION" : "SCAN");
            }
            bind (main_, kTuneOct, T::NumberOct, "transpose", "OCT");
            if (full_.hasNativeTune())
            {
                bind (main_, kTuneSem, T::Dial, "transpose");
                if (kind == oscmodel::Kind::Spectral || kind == oscmodel::Kind::Sub)
                    bind (main_, kTuneFin, T::Dial, "tune");
                bind (main_, kTuneCrs, T::Dial, "pitch_coarse");
                bind (main_, kTuneTrack, T::Toggle, "pitch_track");
            }
        }
        else
        {
            bind (main_, kPanel + static_cast<int> (PanelSlot::NoiseType), T::Choice, "type", "KIND");
            bind (main_, kBasic + 5, T::Choice, "sample", "SOUND");
            if (noiseSample_ == 1)
                bindSource (oscmodel::Kind::Sample);
            if (noiseSample_ != 1)   // the engine applies the generator filter and stereo only to the generated noise
            {
                bind (main_, kBasic + 4, T::Dial, "filter", "FILTER");
                bind (main_, kPanel + static_cast<int> (PanelSlot::NoiseStereo), T::Dial, "stereo", "STEREO");
            }
        }
        if (kind != oscmodel::Kind::Sub)
            bindPanel (main_, full_.layout().preset, kPanel, kind, abc);
        if (abc)
            bindExtras (kind);
        bindingFull_ = false;
    }
    /** The controls of the page of A .. D that stand beside the preset: the UNISON block's BLEND (or MONO when Sub), the page buttons of the type (the OPTIONS button of every type), the controls the removed page held. */
    void bindExtras (oscmodel::Kind kind)
    {
        using K = oscmodel::Kind;
        const auto page = [&] (int extra, const char* label) { bind (main_, kPageBtn + extra, T::Inert, "", label); };
        if (kind == K::Sub)
        {
            bind (main_, kSubMono, T::Toggle, "lowest_only", "MONO");
            page (nativeui::osc::ExtraOptions, "SETUP");
            return;
        }
        if (kind != K::Granular)
            bind (main_, kBlend, T::Dial, "unison.blend", "BLEND");
        switch (kind)
        {
            case K::Multisample:
                page (nativeui::osc::ExtraEnv, "ENV");
                bind (main_, kVelOverride, T::Toggle, "multi.vel_override", "OVERRIDE");
                bind (main_, kVelTrack, T::Number, "multi.vel_track", "VEL TRACK");
                break;
            case K::Sample: page (nativeui::osc::ExtraRegion, "REGION"); page (nativeui::osc::ExtraSlice, "SLICE"); break;
            case K::Spectral: page (nativeui::osc::ExtraFilter, "FILTER"); page (nativeui::osc::ExtraScan, "SCAN"); break;
            case K::Granular:
                page (nativeui::osc::ExtraGrain, "GRAIN");
                page (nativeui::osc::ExtraWindow, "WINDOW");
                bind (main_, kGranVoices, T::Number, "unison.voices", "VOICES");
                bind (main_, kLenRand, T::Dial, "gran.rand_length", "LEN RAND");
                bind (main_, kPanRand, T::Dial, "gran.rand_pan", "PAN RAND");
                bind (main_, kLvlRand, T::Dial, "gran.rand_level", "LVL RAND");
                bind (main_, kLoopGrains, T::Toggle, "gran.loop_grains", "LOOP");
                break;
            default: break;
        }
        page (nativeui::osc::ExtraOptions, "SETUP");
    }
    /** The full screen again (the noise changed its mode: another bottom band): its rows are dropped and bound anew. */
    void rebindFull()
    {
        main_.erase (std::remove_if (main_.begin(), main_.end(), [] (const Item& it) { return it.full; }), main_.end());
        bindFull (kindOfRaw (typeRaw_));
        configureNumberRanges (main_);
        relayout();
    }

    /** The rows of the parts of a preset with their ids (base + slot) and bindings; `abc`: the panel belongs to A, B or C. */
    void bindPanel (std::vector<Item>& list, const oscmodel::PanelPreset* pp, int base, oscmodel::Kind kind, bool abc)
    {
        using oscmodel::PanelSlot;
        if (pp == nullptr)
            return;
        for (int i = 0; i < pp->numItems; ++i)
        {
            const oscmodel::PanelItem& it = pp->items[i];
            if (bindingFull_ && sel_ == playosc::kNoise && (it.slot == PanelSlot::Filter || it.slot == PanelSlot::NoiseStereo))
                continue;
            int id = base + static_cast<int> (it.slot);
            const std::string k = slotKey (it.slot);
            switch (it.kind)
            {
                case oscmodel::PartKind::Number:   // FIN, the noise's PITCH and FINE: the ids of the tuning column (their ranges and formats are set by id in configureNumberRanges)
                    id = it.slot == PanelSlot::NoisePitch ? kTuneCrs : kTuneFin;
                    if (base == kPanel)
                        bind (list, id, T::Number, k, it.label);
                    break;
                case oscmodel::PartKind::Dial: bind (list, id, T::Dial, k, it.label); break;
                case oscmodel::PartKind::Choice: bind (list, id, T::Choice, k, it.label); break;
                case oscmodel::PartKind::Toggle: bind (list, id, T::Toggle, k, it.label); break;
                case oscmodel::PartKind::Menu: bind (list, id, T::Inert, k, it.label); break;   // the WARP menu of the granular oscillator: a tap steps through the warp types
                case oscmodel::PartKind::Unison:
                    bind (list, kUnisonCount, T::Number, "unison.voices", "VOICES");
                    break;
                case oscmodel::PartKind::WarpPair:
                    bind (list, kWarp1Type, T::Choice, "warp.type");
                    bind (list, kWarp1Amount, T::Dial, "warp.amount", "WARP 1");
                    bind (list, kWarp1Var, T::Dial, "warp.phase", "PHASE");
                    bind (list, kWarp2Type, T::Choice, "warp2.type");
                    bind (list, kWarp2Amount, T::Dial, "warp2.amount", "WARP 2");
                    bind (list, kWarp2Var, T::Dial, "warp2.phase", "PHASE");
                    break;
            }
        }
        (void) kind; (void) abc;
    }
    void updateNoiseType (bool sample, IInstanceView& inst)
    {
        const int sInt = sample ? 1 : 0;
        if (noiseSample_ == sInt)
            return;
        noiseSample_ = sInt;
        full_.setInstance (instance(), oscmodel::Kind::Wavetable, sample);
        rebindFull();
        resolveQ (inst);
    }
    static const char* slotKey (oscmodel::PanelSlot s) noexcept
    {
        using oscmodel::PanelSlot;
        switch (s)
        {
            case PanelSlot::WtPos: return "frame";
            case PanelSlot::Unison: return "unison.voices";
            case PanelSlot::Detune: return "unison.detune";
            case PanelSlot::Warp: return "warp.type";
            case PanelSlot::WarpMenu: return "warp.type";
            case PanelSlot::Scan: return "gran.position";
            case PanelSlot::Dens: return "gran.density";
            case PanelSlot::Length: return "gran.length";
            case PanelSlot::Offset: return "gran.rand_offset";
            case PanelSlot::Dir: return "gran.rand_dir";
            case PanelSlot::Pitch: return "gran.rand_pitch";
            case PanelSlot::Filter: return "filter";
            case PanelSlot::Mode: return "unison.mode";
            case PanelSlot::Stack: return "unison.stack";
            case PanelSlot::Width: return "unison.spread";
            case PanelSlot::Range: return "unison.range";
            case PanelSlot::WtSpread: return "frame_spread";
            case PanelSlot::Warp1Spread: return "warp.spread";
            case PanelSlot::Warp2Spread: return "warp2.spread";
            case PanelSlot::Amount: return "gran.window_amount";
            case PanelSlot::AmountRand: return "gran.rand_window";
            case PanelSlot::Skew: return "gran.window_skew";
            case PanelSlot::SkewRand: return "gran.rand_skew";
            case PanelSlot::Shape: return "gran.window_shape";
            case PanelSlot::Timbre: return "multi.timbre";
            case PanelSlot::Start: return "sample.uni_start";
            case PanelSlot::Delay: return "multi.delay";
            case PanelSlot::Attack: return "multi.attack";
            case PanelSlot::Hold: return "multi.hold";
            case PanelSlot::Decay: return "multi.decay";
            case PanelSlot::Sustain: return "multi.sustain";
            case PanelSlot::Release: return "multi.release";
            case PanelSlot::Override: return "multi.override";
            case PanelSlot::NoiseType: return "type";
            case PanelSlot::NoiseStart: return "phase";
            case PanelSlot::NoiseRand: return "random_phase";
            case PanelSlot::NoiseLoop: return "loop";
            case PanelSlot::NoiseBounce: return "bounce";
            case PanelSlot::NoiseStereo: return "stereo";
            case PanelSlot::NoiseEnvelope: return "env";
            case PanelSlot::Fin: return "tune";
            case PanelSlot::NoisePitch: return "pitch";
            case PanelSlot::NoiseFine: return "fine";
            case PanelSlot::NoiseKey: return "keytrack";
            case PanelSlot::FilterBlend: return "filter_blend";
            case PanelSlot::SampleScan: return "sample.scan";
            case PanelSlot::SpecPos: return "spec.position";
            case PanelSlot::Span: return "sample.uni_span";
            default: return "";
        }
    }

    /** The ranges of the number fields come from the parameters (once per configuration; a detail page's after its load). */
    void configureNumberRanges (std::vector<Item>& list)
    {
        for (Item& it : list)
        {
            if (! it.hasCell || it.param < 0)
                continue;
            const synthyboy::ParamInfo& pi = info (it.param);
            oscmodel::Cell& c = it.cell;
            if (it.type == T::Number)
            {
                c.min = pi.min; c.max = pi.max; c.def = pi.def;
                const bool fine = (it.id == kTuneCrs && sel_ != playosc::kNoise) || it.key == prefix_ + "pitch_coarse";   // CRS: hundredths of a semitone; the noise's PITCH: whole semitones
                c.step = fine ? 0.01 : (pi.max - pi.min > 200.0f ? 10.0 : 1.0);
                if (fine) c.format = oscmodel::NumberFormat::Decimal2;
                else if (it.id == kTuneCrs) c.format = oscmodel::NumberFormat::IntSigned;
                if (it.id == kTuneFin) c.format = oscmodel::NumberFormat::IntSigned;
            }
            else if (it.type == T::NumberDeg) { c.min = 0; c.max = 360; c.step = 1; c.def = 0; }
            else if (it.type == T::NumberOct) { c.min = -4; c.max = 4; c.step = 1; c.def = 0; }
            else if (it.type == T::NumberSem) { c.min = -11; c.max = 11; c.step = 1; c.def = 0; }
            else if (it.type == T::Dial)
            {
                c.bipolar = pi.min < 0.0f && pi.max > 0.0f;
                c.def = synthyboy::toNormalised (pi, pi.def);
            }
            else if (it.type == T::UpDown) { c.min = static_cast<int> (pi.min); c.max = static_cast<int> (pi.max); }
        }
    }

    // ======================================================================================================================================================================
    // the geometry: the cells of the rows are placed into the rectangles the model (osc_model.h) lays out
    /** The compact view, the full screen and the detail page are laid out again (the canvas, the instance, the type, the native parts changed) and every row gets its rectangle. */
    void relayout()
    {
        cl_ = oscmodel::layoutCompact (compactRect_, instance());
        if (detailPreset_ != nullptr)
            detailLayout_ = oscmodel::layoutDetail (*detailPreset_, tabRect_);
        for (Item& it : main_)
            placeItem (it, it.full);
        for (Item& it : page_)
            placeDetailItem (it);
        buildFullGroups();
    }
    static int slotOfId (int id) noexcept { return id >= kPanel && id < kPanel + static_cast<int> (oscmodel::PanelSlot::Count) ? id - kPanel : -1; }
    void placeItem (Item& it, bool full)
    {
        using oscmodel::PanelSlot;
        oscmodel::Cell& c = it.cell;
        const bool noise = sel_ == playosc::kNoise, abc = ! noise;
        c.rect = {};
        c.shown = true;
        if (! it.hasCell)
            return;
        if (! full)
        {
            switch (it.id)
            {
                case kInstances: c.rect = cl_.instances; c.shown = false; break;   // the host's own selector
                case kPower: c.rect = cl_.power; break;
                case kRoute: c.rect = cl_.route; break;
                case kBasic + 0: case kBasic + 5: c.rect = cl_.first; break;
                case kBasic + 1: case kBasic + 3: case kBasic + 4: c.rect = cl_.second; break;
                case kBasic + 6: c.rect = cl_.pan; break;
                case kBasic + 7: c.rect = cl_.level; break;
                default: break;
            }
            return;
        }
        const oscmodel::FullLayout& L = full_.layout();
        const bool tune = full_.hasNativeTune();
        const bool waveTools = full_.hasNativeInstanceSelector() && tune && full_.layout().preset != nullptr && typeRaw_ == 0 && abc;
        const bool pageTools = full_.hasNativeInstanceSelector() && tune && full_.layout().preset != nullptr && abc;
        const bool phaseTools = pageTools && (typeRaw_ == 1 || typeRaw_ == 3 || typeRaw_ == synthyboy::kOscTypeSub), randTools = pageTools && typeRaw_ == 4;
        switch (it.id)
        {
            case kPower: c.rect = L.power; c.shown = ! full_.hasNativePower(); return;
            case kBasic + 0: c.rect = L.tSelector; c.shown = ! noise; return;
            case kBasic + 1: c.rect = L.tSource; return;
            case kWavePhase: c.rect = L.tStartPhase; c.shown = waveTools || phaseTools; return;   // the PHASE block: PHASE (wavetable, sample, spectral, sub), RAND (wavetable, multisample)
            case kWaveRandom: c.rect = L.tRandomPhase; c.shown = waveTools || randTools; return;
            case kWaveMap: c.rect = L.tWaveMap; c.shown = waveTools; return;
            case kTuneOct: c.rect = L.tOct; c.shown = ! tune; return;
            case kTuneSem: case kTuneTrack: c.rect = full_.tuneArea(); c.shown = false; return;
            case kBasic + 3: c.rect = L.tOct; return;
            case kBasic + 5: c.rect = L.tSound; c.shown = ! full_.noiseSample(); return;
            case kBasic + 4: c.rect = full_.slotRect (PanelSlot::Filter); return;
            case kTuneFin:
                c.rect = full_.slotRect (noise ? PanelSlot::NoiseFine : PanelSlot::Fin);
                if (c.rect.empty() && tune)
                    c.rect = full_.tuneArea();
                c.shown = noise || ! tune;
                return;
            case kTuneCrs: c.rect = noise ? full_.slotRect (PanelSlot::NoisePitch) : full_.tuneArea(); c.shown = noise; return;
            case kUnisonGear: c.rect = L.cells.unisonGear; return;
            case kUnisonCount: c.rect = L.cells.unisonCount; return;
            case kWarp1Type: c.rect = L.cells.warpType[0]; return;
            case kWarp1Var: c.rect = L.cells.warpPhase[0]; c.shown = ! c.rect.empty(); return;
            case kWarp2Var: c.rect = L.cells.warpPhase[1]; c.shown = ! L.warpSingle && ! c.rect.empty(); return;
            case kBlend: c.rect = L.cells.blend; return;
            case kVelOverride: c.rect = L.extra[oscmodel::abcpage::ExVelOverride]; return;
            case kVelTrack: c.rect = L.extra[oscmodel::abcpage::ExVelTrack]; return;
            case kGranVoices: c.rect = L.extra[oscmodel::abcpage::ExVoices]; return;
            case kLenRand: c.rect = L.extra[oscmodel::abcpage::ExLenRand]; return;
            case kPanRand: c.rect = L.extra[oscmodel::abcpage::ExPanRand]; return;
            case kLvlRand: c.rect = L.extra[oscmodel::abcpage::ExLvlRand]; return;
            case kLoopGrains: c.rect = L.extra[oscmodel::abcpage::ExLoop]; return;
            case kSubMono: c.rect = L.extra[oscmodel::abcpage::ExMono]; return;
            case kWarp1Amount: c.rect = L.cells.warpAmount[0]; c.shown = ! c.rect.empty(); return;   // the page of A / B / C keeps the dial while the type is None (read-only: enabled below), the old screens give it no rectangle
            case kWarp2Type: c.rect = L.cells.warpType[1]; c.shown = ! L.warpSingle; return;
            case kWarp2Amount: c.rect = L.cells.warpAmount[1]; c.shown = ! L.warpSingle && ! c.rect.empty(); return;
            default: break;
        }
        if (it.id >= kPageBtn && it.id <= kPageBtn + oscmodel::abcpage::ExOptions)
        {
            c.rect = L.extra[it.id - kPageBtn];
            return;
        }
        const int slot = slotOfId (it.id);
        if (slot < 0)
            return;
        const PanelSlot ps = static_cast<PanelSlot> (slot);
        if (ps == PanelSlot::NoiseType) { c.rect = L.tKind; return; }
        if (abc && ps == positionSlot (kindOfRaw (typeRaw_))) { c.rect = L.tPos; return; }
        c.rect = full_.slotRect (ps);
        c.shown = full_.partShown (ps);
    }
    void placeDetailItem (Item& it)
    {
        oscmodel::Cell& c = it.cell;
        c.rect = {};
        c.shown = true;
        if (! it.hasCell || detailPreset_ == nullptr)
            return;
        const oscmodel::PanelCells& cells = detailLayout_.cells;
        if (it.id == kUnisonGear) { c.rect = cells.unisonGear; return; }
        if (it.id == kUnisonCount) { c.rect = cells.unisonCount; return; }
        const int slot = it.id >= kDetail && it.id < kDetail + static_cast<int> (oscmodel::PanelSlot::Count) ? it.id - kDetail : -1;
        for (int i = 0; slot >= 0 && i < detailPreset_->numItems; ++i)
            if (static_cast<int> (detailPreset_->items[i].slot) == slot)
                c.rect = cells.item[i];
    }

    // ---- the Q groups of the pages (tables of item ids; the member ids of the full screen are the ids of the rows with `full`)
    struct QGroupIds { int id[4] = { -1, -1, -1, -1 }; char name[20] = {}; };
    /** The item with `id` of a list (a full screen row when `full`, else the first of that id). */
    static const Item* lookup (const std::vector<Item>& list, int id, bool full) noexcept
    {
        for (const Item& it : list)
            if (it.id == id && (it.full == full || ! full))
                return &it;
        return nullptr;
    }
    ui::Rect groupRect (const QGroupIds& g) const noexcept
    {
        ui::Rect u;
        for (int id : g.id)
            if (const Item* it = lookup (main_, id, true))
                u = ui::Rect::unite (u, it->cell.rect);
        return u;
    }
    /** The id of the row a preset slot of the full screen is. */
    int idOfFullSlot (oscmodel::PanelSlot s) const noexcept
    {
        using oscmodel::PanelSlot;
        switch (s)
        {
            case PanelSlot::Unison: return kUnisonCount;
            case PanelSlot::Fin: return kTuneFin;
            case PanelSlot::NoiseFine: return kTuneFin;
            case PanelSlot::NoisePitch: return kTuneCrs;
            case PanelSlot::Filter: return kBasic + 4;
            default: return kPanel + static_cast<int> (s);
        }
    }
    void addFullGroup (const char* name, const int* ids)
    {
        int live[4] = { -1, -1, -1, -1 }, n = 0;
        for (int i = 0; i < 4; ++i)
            if (ids[i] >= 0)
                live[n++] = ids[i];
        if (n == 0 || nFullGroups_ >= oscmodel::kMaxGroups)
            return;
        QGroupIds& g = fullGroups_[nFullGroups_++];
        ui::setText (g.name, sizeof g.name, name);
        for (int i = 0; i < 4; ++i)
            g.id[i] = live[i];
    }
    /** The groups of the full screen: Basic (the top row), then the blocks of the bottom band (the WARP group right after the first block of A, B, C), closed up from slot 1; a group with no live member is not made. */
    void buildFullGroups()
    {
        using oscmodel::PanelSlot;
        nFullGroups_ = 0;
        const oscmodel::FullLayout& L = full_.layout();
        if (L.preset == nullptr)
            return;
        const bool noise = sel_ == playosc::kNoise, abc = ! noise;
        const bool subType = abc && typeRaw_ == synthyboy::kOscTypeSub;
        {
            const int ids[4] = { kBasic + 7, kBasic + 6, kPower, noise ? kBasic + 5 : kBasic + 1 };
            addFullGroup ("Basic", ids);
        }
        if (subType)
        {
            int mono[4] = { kSubMono, kWavePhase, -1, -1 };
            addFullGroup ("Sub", mono);
            if (fullActive_ >= nFullGroups_)
                fullActive_ = nFullGroups_ > 0 ? 0 : -1;
            return;
        }
        const oscmodel::PanelPreset& pp = *L.preset;
        static const char* const kUnused = "";
        (void) kUnused;
        for (int i = 0; i < pp.numQ; ++i)
        {
            int ids[4];
            for (int k = 0; k < 4; ++k)
            {
                const PanelSlot s = pp.q[i].slot[k];
                ids[k] = s == PanelSlot::Count || ! full_.partShown (s) || full_.indexOf (s) < 0 ? -1 : idOfFullSlot (s);
            }
            char name[20];
            const char* t = i < pp.numBlocks ? pp.blocks[i].title : "Group";
            std::snprintf (name, sizeof name, "%c%s", t[0], t + 1);
            for (char* c = name + 1; *c; ++c)
                *c = static_cast<char> (std::tolower (static_cast<unsigned char> (*c)));
            addFullGroup (name, ids);
            if (i == 0 && full_.indexOf (PanelSlot::Warp) >= 0 && abc)
            {
                // the WARP group right after the unison group: [WARP 1 TYPE, WARP 1 AMOUNT, WARP 2 TYPE, WARP 2 AMOUNT]; the warp 2 members only when the screen shows the second slot, an amount only while its type is not Off
                int wm[4] = { kWarp1Type, full_.warpApplies (0) ? kWarp1Amount : -1, -1, -1 };
                if (! L.warpSingle)
                {
                    wm[2] = kWarp2Type;
                    wm[3] = full_.warpApplies (1) ? kWarp2Amount : -1;
                }
                addFullGroup ("Warp", wm);
            }
        }
        if (abc)
        {
            // the controls beside the preset, in groups of four (the removed page's groups): BLEND and the warp phases / OVERRIDE and VEL TRACK / the random grain values and LOOP / the granular VOICES
            const auto live = [&] (int id) { const Item* it = item (id); return it != nullptr && it->hasCell && it->cell.shown && ! it->cell.rect.empty() ? id : -1; };
            int ph[4] = { live (kBlend), full_.warpApplies (0) ? live (kWarp1Var) : -1, full_.warpApplies (1) ? live (kWarp2Var) : -1, -1 };
            addFullGroup ("Phase", ph);
            int vel[4] = { live (kVelOverride), live (kVelTrack), live (kGranVoices), -1 };
            addFullGroup ("Velocity", vel);
            int rnd[4] = { live (kLenRand), live (kPanRand), live (kLvlRand), live (kLoopGrains) };
            addFullGroup ("Random", rnd);
        }
        if (fullActive_ >= nFullGroups_)   // (-1 stays: the Mix or the popup's group is the active one)
            fullActive_ = nFullGroups_ > 0 ? 0 : -1;
    }
    /** The groups of a detail page: the Q specs of its preset, the members are the rows of the page. */
    void buildDetailGroups()
    {
        nDetailGroups_ = 0;
        if (detailPreset_ == nullptr)
            return;
        nDetailGroups_ = std::min (detailPreset_->numQ, kMaxDetailGroups);
        for (int gi = 0; gi < nDetailGroups_; ++gi)
            for (int i = 0; i < 4; ++i)
            {
                const oscmodel::PanelSlot s = detailPreset_->q[gi].slot[i];
                const int id = s == oscmodel::PanelSlot::Count ? -1 : kDetail + static_cast<int> (s);
                detailGroups_[gi].id[i] = id >= 0 && lookup (page_, id, false) != nullptr ? id : -1;
            }
        detailActive_ = 0;
    }

    // ======================================================================================================================================================================
    // the pages above the full screen
    void syncPages (const UiStack& stack, IInstanceView& inst)
    {
        const int top = stack.depth() >= 2 ? stack.top() : 0;
        const int sig = top * 16 + (top == kPageMods ? modsTarget_ & 0xff : 0);
        if (top != pageTop_ || sig != pageSig_)
        {
            pageTop_ = top;
            pageSig_ = sig;
            if (top != kPageList)
                browseMode_ = wtMode_ = subWaveMode_ = typesMode_ = false;
            if (top != kPageMods)
                modsAdd_.close();
            loadPage (inst);
        }
    }
    void loadPage (IInstanceView& inst)
    {
        page_.clear();
        pageLoaded_ = pageTop_;
        detailPreset_ = nullptr;
        nDetailGroups_ = 0;
        switch (pageTop_)
        {
            case kPageSetup: bindSetup (inst); break;
            case kPageGrain: loadDetail (oscmodel::presets::kGrainDetail); break;
            case kPageEnvelope: loadDetail (oscmodel::presets::kEnvelopeDetail); break;
            case kPageMods: loadMods (inst); break;
            case oscspec::kWtMap: case oscspec::kSampleRegion: case oscspec::kSampleSlice: case oscspec::kGrain: case oscspec::kSpecFilter: case oscspec::kSpecScan:
                bindSpec (pageTop_);
                break;
            case kPageList:
                if (typesMode_)
                    showTypeList();
                else if (wtMode_)
                    fillWavetableList();
                else if (browseMode_)
                    fillBrowserList();
                break;
            default: break;
        }
        configureNumberRanges (page_);
        modsDirty_ = true;
        qSlots_.forget();
    }
    /** A detail page of osc_spec_page.h: its controls are bound to the parameters of this oscillator (ids kSpec + index). */
    void bindSpec (int page)
    {
        const oscspec::Spec* sp = oscspec::specOf (page);
        if (sp == nullptr)
            return;
        spec_.loadSpec (*sp);
        for (int i = 0; i < sp->numCtls; ++i)
        {
            const oscspec::Ctl& c = sp->ctls[i];
            T t = T::Dial;
            std::string key = c.key;
            oscmodel::NumberFormat format = oscmodel::NumberFormat::IntPlain;
            if (c.kind == oscspec::K::Choice) t = T::Choice;
            else if (c.kind == oscspec::K::Toggle) t = std::strcmp (c.key, "transpose_snap") == 0 ? T::SnapBit : T::Toggle;
            else if (c.kind == oscspec::K::Number)
            {
                t = T::Number;
                if (std::strcmp (c.key, "transpose_sem") == 0) { t = T::NumberSem; key = "transpose"; }   // the semitones of the transpose (OCT of the default view is its octaves)
                else if (std::strcmp (c.key, "phase") == 0) format = oscmodel::NumberFormat::Degrees;
            }
            else if (c.kind == oscspec::K::List) t = T::List;
            else if (c.kind == oscspec::K::Mask) t = T::Mask;
            else if (c.kind == oscspec::K::Page) { t = T::Inert; key.clear(); }
            bind (page_, kSpec + i, t, key, c.label);
            Item& it = page_.back();
            it.cell.format = format;
            if (c.kind == oscspec::K::List)
            {
                const int pi = indexOfKey (prefix_ + c.key);
                if (pi >= 0 && info (pi).choices != nullptr)
                    it.cell.count = std::min (static_cast<int> (info (pi).numChoices), 8);
            }
        }
        spec_.relayoutNow();
    }
    bool condHolds (oscspec::Cond c, const IInstanceView& v) const
    {
        auto val = [&] (const char* suffix) { const int i = indexOfKey (prefix_ + suffix); return i >= 0 ? static_cast<int> (std::lround (v.param (i))) : 0; };
        using C = oscspec::Cond;
        switch (c)
        {
            case C::Always: return true;
            case C::LoopOn: return val ("sample.loop_mode") != 0;
            case C::SliceAuto: return val ("sample.slice_mode") == 1;
            case C::SliceManual: return val ("sample.slice_mode") == 2;
            case C::SliceAny: return val ("sample.slice_mode") != 0;
            case C::KeytrackOn: return val ("sample.keytrack") != 0;
            case C::DensSync: return val ("gran.density_mode") == 1;
            case C::DensGrains: return val ("gran.density_mode") == 2;
            case C::LenSync: return val ("gran.length_mode") == 1;
            case C::LenPercent: return val ("gran.length_mode") == 2;
            case C::RemapOn: return val ("remap.on") != 0;
            case C::FltOn: return val ("spec.flt_use") != 0;
            case C::SpecYAxis: return val ("spec.y_axis") != 0;
            case C::GranYAxis: return val ("gran.y_axis") != 0;
            case C::TrackOff: return val ("pitch_track") == 0;
            case C::TempoLen: return val ("sample.scan_lock_tempo") != 0 || val ("sample.scan_to_bpm") != 0;
            case C::NotSub: return typeRaw_ != synthyboy::kOscTypeSub;
            case C::TrackOffNotSub: return typeRaw_ != synthyboy::kOscTypeSub && val ("pitch_track") == 0;
            default: return true;
        }
    }
    /** Which controls of the detail page apply in the state of the parameters (a loop mode of one shot has no loop points ...). */
    void updateSpecVisibility (const IInstanceView& v)
    {
        const oscspec::Spec* sp = spec_.spec();
        if (sp == nullptr || ! oscspec::isSpecPage (pageTop_))
            return;
        bool vis[oscspec::OscSpecPage::kMaxCtl] = {};
        for (int i = 0; i < sp->numCtls; ++i)
            vis[i] = condHolds (sp->ctls[i].cond, v);
        spec_.setVisible (vis);
    }
    /** The detail page of a preset (the unison settings, the grain window, the multisample envelope): the rows of its parts (ids kDetail + slot), the Q groups of the preset. */
    void loadDetail (const oscmodel::PanelPreset& preset)
    {
        detailPreset_ = &preset;
        detailLayout_ = oscmodel::layoutDetail (preset, tabRect_);
        bindPanel (page_, &preset, kDetail, kindOfRaw (typeRaw_), true);
        for (Item& it : page_)
            placeDetailItem (it);
        buildDetailGroups();
    }

    void updateSetupContext (const IInstanceView& v)
    {
        auto pval = [&] (const char* suffix, double def = 0.0)
        {
            const int i = indexOfKey (prefix_ + suffix);
            return i >= 0 ? static_cast<double> (v.param (i)) : def;
        };
        setupCtx_.pitchMode = static_cast<int> (std::lround (pval ("pitch_mode")));
        setupCtx_.ratioSource = static_cast<int> (std::lround (pval ("ratio_src")));
        setupCtx_.phaseMemory = static_cast<int> (std::lround (pval ("phase_memory")));
        setupCtx_.snap = static_cast<int> (std::lround (pval ("transpose_snap")));
        setupCtx_.stack = static_cast<int> (std::lround (pval ("unison.stack")));
        setupCtx_.law = static_cast<int> (std::lround (pval ("unison.law")));
        setupCtx_.pitchTrack = pval ("pitch_track", 1.0) >= 0.5;
        setupCtx_.sampleKeytrack = pval ("sample.keytrack", 1.0) >= 0.5;
        setupCtx_.sampleSliced = static_cast<int> (std::lround (pval ("sample.slice_mode", 0.0))) != 0;
        setupCtx_.unisonVoices = std::max (1, static_cast<int> (std::lround (pval ("unison.voices", 1.0))));
        setupCtx_.warp1On = static_cast<int> (std::lround (pval ("warp.type", 0.0))) != 0;
        setupCtx_.warp2On = static_cast<int> (std::lround (pval ("warp2.type", 0.0))) != 0;
        const int mpl = indexOfKey ("voice.phase_legato");
        setupCtx_.masterPhaseLegato = mpl >= 0 && v.param (mpl) >= 0.5f;
        if (pageTop_ == kPageSetup)
            buildSetupGroups();
    }

    void bindSetup (const IInstanceView& v)
    {
        struct SlotSpec { T type; const char* key; const char* label; };
        static constexpr SlotSpec kSlots[32] = {
            { T::Choice, "pitch_mode", "MODE" },
            { T::Choice, "ratio_src", "RATIO SOURCE" },
            { T::Toggle, "pitch_bend_track", "BEND" },
            { T::Dial, "fixed_pitch", "FIXED" },
            { T::Choice, "phase_memory", "MEMORY" },
            { T::Toggle, "phase_legato", "LEGATO" },
            { T::Choice, "env", "ENVELOPE" },
            { T::Toggle, "smooth_interp", "SMOOTH" },
            { T::Number, "map.key_low", "KEY LOW" },
            { T::Number, "map.key_high", "KEY HIGH" },
            { T::Number, "map.vel_low", "VEL LOW" },
            { T::Number, "map.vel_high", "VEL HIGH" },
            { T::Toggle, "map.key_fold", "FOLD" },
            { T::Toggle, "map.key_warp", "WARP" },
            { T::Choice, "transpose_snap", "ROOT" },
            { T::Choice, "transpose_snap", "SCALE" },
            { T::SnapBit, "transpose_snap", "SNAP NOTE" },
            {},
            { T::Choice, "unison.mode", "DETUNE MODE" },
            { T::Dial, "unison.range", "RANGE" },
            { T::Dial, "unison.detune_curve", "CURVE" },
            { T::Choice, "unison.stack", "STACK INTERVALS" },
            { T::Number, "unison.stack_repeat", "STACK REPEAT" },
            { T::Dial, "unison.spread", "WIDTH" },
            { T::Dial, "unison.blend_shape", "SHAPE" },
            { T::Choice, "unison.law", "LAW" },
            { T::Dial, "frame_spread", "FRAME" },
            { T::Dial, "warp.spread", "WARP 1" },
            { T::Dial, "warp2.spread", "WARP 2" },
            { T::Dial, "sample.uni_start", "START" },
            { T::Dial, "sample.uni_span", "SPAN" },
            {},
        };
        for (int i = 0; i < 32; ++i)
            if (kSlots[i].key != nullptr)
                bind (page_, kSetup + i, kSlots[i].type, kSlots[i].key, kSlots[i].label);
        bind (page_, kSetup + 32, T::Mask, "transpose_snap", "NOTES");
        updateSetupContext (v);
    }

    bool setupSlotVisible (int slot, int& snapRootOut, int& snapScaleOut) const noexcept
    {
        const bool wave = typeRaw_ == synthyboy::kOscTypeWavetable;
        const bool sub = typeRaw_ == synthyboy::kOscTypeSub;
        const bool sample = typeRaw_ == synthyboy::kOscTypeSample;
        const bool multi = typeRaw_ == synthyboy::kOscTypeMultisample;
        const bool sgs = sample || typeRaw_ == synthyboy::kOscTypeGranular || typeRaw_ == synthyboy::kOscTypeSpectral;
        const int pmode = setupCtx_.pitchMode;
        const int ratioSrc = setupCtx_.ratioSource;
        const bool hasRatio = wave && pmode == 2;
        const bool externalRatio = hasRatio && ratioSrc != 0;
        const bool tracking = setupCtx_.pitchTrack;
        const bool fileTracks = tracking && (multi || setupCtx_.sampleKeytrack);
        const int mem = setupCtx_.phaseMemory;
        const int stackStyle = setupCtx_.stack;
        const int law = setupCtx_.law;
        const int voices = setupCtx_.unisonVoices;
        const int oscIdx = std::clamp (sel_ - 1, 0, playosc::kInstances - 1);
        const int snapRaw = setupCtx_.snap;
        const uint16_t snapMask = static_cast<uint16_t> (snapRaw & 0xfff);
        const bool snapNote = (snapRaw & 4096) != 0;
        snapRootOut = snapRoot_[oscIdx];
        snapScaleOut = snapMask == 0 ? nativeui::oscdetail::snap::Off
                     : snapCustom_[oscIdx] ? nativeui::oscdetail::snap::Custom
                     : static_cast<int> (nativeui::oscdetail::snap::matchScale (snapMask, snapRootOut));
        switch (slot)
        {
            case 0: return wave;
            case 1: return hasRatio;
            case 2: return ! sub && (wave ? (tracking && ! externalRatio) : (! fileTracks && ! (sample && setupCtx_.sampleSliced)));
            case 3: return wave && ! tracking && ! externalRatio;
            case 4: return wave;
            case 5: return wave && mem == 0 && ! setupCtx_.masterPhaseLegato;
            case 6: return true;
            case 7: return wave && multiFrame_;
            case 8: case 9: case 10: case 11: return ! sub;
            case 12: return wave;
            case 13: return ! sub;
            case 14: return wave && snapScaleOut != nativeui::oscdetail::snap::Off && snapScaleOut != nativeui::oscdetail::snap::Custom && snapNote;
            case 15: return wave;
            case 16: return wave && snapScaleOut != nativeui::oscdetail::snap::Off;
            case 32: return wave;
            case 18: return wave;
            case 19: case 20: case 23: return ! sub;
            case 21: return wave;
            case 22: return wave && ((stackStyle == 3 && voices >= 5) || (stackStyle == 5 && voices >= 7));
            case 24: return wave && law != 1 && voices >= 3;
            case 25: return wave;
            // Frame spread needs separate frames for the voices. Warp spread distributes across voice pairs.
            case 26: return wave && multiFrame_ && voices >= 2;
            case 27: return wave && setupCtx_.warp1On && voices >= 3;
            case 28: return wave && setupCtx_.warp2On && voices >= 3;
            // Start randomizes the first voice too. Span distributes only across multiple voices.
            case 29: return sgs;
            case 30: return sgs && voices >= 2;
            default: return false;
        }
    }

    void buildSetupGroups()
    {
        static constexpr int kGroupSlots[6][4] = {
            { 0, 1, 2, 3 },
            { 4, 5, 6, 7 },
            { 8, 9, 10, 11 },
            { 18, 19, 20, 23 },
            { 21, 22, 24, 25 },
            { 26, 27, 28, 29 }
        };
        int r = 0, s = 0;
        nSetupGroups_ = 0;
        for (int g = 0; g < 6; ++g)
        {
            QGroupIds out {};
            int n = 0;
            for (int k = 0; k < 4; ++k)
            {
                const int slot = kGroupSlots[g][k];
                if (slot == 5 && setupCtx_.masterPhaseLegato)
                    continue;
                if (setupSlotVisible (slot, r, s))
                    out.id[n++] = kSetup + slot;
            }
            if (g == 5 && setupSlotVisible (30, r, s) && n < 4)
                out.id[n++] = kSetup + 30;
            if (n > 0)
                setupGroups_[nSetupGroups_++] = out;
        }
    }

    const nativeui::oscdetail::State& prepareNativeSetup (nativeui::oscdetail::State& state)
    {
        namespace n = nativeui::oscdetail;
        const int oscN = playosc::oscNumber (sel_);
        static constexpr const char* kSetupTitles[] = { "OSC A Setup", "OSC B Setup", "OSC C Setup", "OSC D Setup" };
        nativeDetailTitle_ = oscN >= 1 && oscN <= 4 ? kSetupTitles[oscN - 1] : "OSC Setup";
        int snapRoot = 0, snapScale = 0;
        for (int i = 0; i < 32; ++i)
        {
            if (! setupSlotVisible (i, snapRoot, snapScale))
                continue;
            Item* it = const_cast<Item*> (item (kSetup + i));
            if (it == nullptr || ! it->hasCell)
                continue;
            nativeDetailItems_[i] = it;
            if (i == 0)
                state.fields[i] = { it->param, it->id, n::RadioPitchMode };
            else if (i == 4 || i == 6 || i == 25)
                state.fields[i] = { it->param, it->id, n::RadioSetup };
            else if (i == 14)
                state.fields[i] = { it->param, snapRoot, n::SnapRoot };
            else if (i == 15)
                state.fields[i] = { it->param, snapScale, n::SnapScale };
            else if (it->param >= 0)
                state.fields[i] = { it->param, it->id, it->type == T::Choice ? n::Choice : nativeDetailKind (*it, info (it->param)) };
            state.labels[i] = it->cell.label;
        }
        for (int i = 26; i <= 30; ++i)
            if (state.fields[i].target >= 0)
            {
                state.fields[n::kSetupSpreadPanelSlot] = { state.fields[i].target, kSetup + n::kSetupSpreadPanelSlot, n::Action };
                break;
            }
        if (setupSlotVisible (32, snapRoot, snapScale))
        {
            maskItem_ = const_cast<Item*> (item (kSetup + 32));
            if (maskItem_ != nullptr && maskItem_->param >= 0)
            {
                state.fields[n::kSetupHardwareSlot] = { maskItem_->param, maskItem_->id, n::SnapHardware };
                state.labels[n::kSetupHardwareSlot] = "From Akai Hardware";
            }
            constexpr ui::Rect setupPiano { 660, 494, 600, 108 };
            maskArea_ = { setupPiano.x, kTabY + setupPiano.y, setupPiano.w, setupPiano.h };
        }
        return state;
    }
    // ---- the modulations page
    static constexpr int kModsPerPage = ModRowsPage::kPerPage;
    uibind::ModRow modRows_[kModsPerPage];
    NativeModTargets nativeModulations_;
    uibind::ModsContext modsCtx_;
    uibind::AddState modsAdd_;   // the add-source choice of the modulations page (the list of the source groups below)
    int modsSource_ = 0, modsType_ = -1;
    int modsTarget_ = 0;     // the id of the control whose modulations the page shows
    bool modsModulePowered (const IInstanceView& inst) const noexcept
    {
        const auto* power = item (kPower);
        return power != nullptr && power->param >= 0 && inst.param (power->param) >= 0.5f;
    }
    bool modsContextValid (const IInstanceView& inst) const noexcept
    {
        return modsCtx_.valid (inst, pageTop_ == kPageMods)
            && modsSource_ == sel_ && (isPage() || inst.playSelection (0) == sel_) && modsModulePowered (inst);
    }
    bool modsNativeActive() const noexcept { return nativeModulations_.active() && ! modsAdd_.picking; }   // the skin owns the cells of the rows
    bool modsNativeHit (int x, int y) const noexcept { return modsNativeActive() && mods_.nativeHit (x, y); }

    void loadMods (const IInstanceView& inst, int focusSlot = -1)
    {
        const int shownPage = mods_.pageIndex();
        const uibind::RowsWindow w = uibind::loadModulations (mods_, modRows_, modsCtx_, inst, selectedSource_, modsTitle_, focusSlot);
        const bool switchedPage = shownPage != w.page;
        if (switchedPage && w.focusRow < 0)
            mods_.selectRow (w.count == 0 ? -1 : 0);   // a new page starts on its first row
    }
    /** The list of the sources a new modulation can come from: the groups, then the sources of one group (the header is the way up). */
    void fillModsSources (int focusGroup = -1)
    {
        modsListNames_.clear();
        modsListChoices_.clear();
        if (modsAdd_.group < 0)
        {
            for (int g = 1; g <= uibind::kSourceGroups; ++g)
            {
                modsListNames_.push_back (uibind::sourceGroupName (g));
                modsListChoices_.push_back (-g);
            }
            listData_.header = nullptr;
            listData_.headerBack = false;
            listData_.allRowsOpenLevel = true;
            listData_.rowOpensLevel = nullptr;
            listData_.markOpenRows = false;
            listData_.focus = -1;
            listData_.hasCurrent = false;   // ADD MODULATION: a command list
            listData_.current = focusGroup > 0 && focusGroup <= uibind::kSourceGroups ? focusGroup - 1 : -1;
        }
        else
        {
            for (int c = 1; c <= static_cast<int> (synthyboy::modSourceCount()); ++c)
                if (uibind::sourceGroup (c) == modsAdd_.group)
                {
                    modsListNames_.push_back (uibind::sourceName (c));
                    modsListChoices_.push_back (c);
                }
            listData_.header = uibind::sourceGroupName (modsAdd_.group);
            listData_.headerBack = true;
            listData_.allRowsOpenLevel = false;
            listData_.rowOpensLevel = nullptr;
            listData_.markOpenRows = false;
            listData_.focus = -1;
            listData_.hasCurrent = false;   // ADD MODULATION: a command list
            listData_.current = -1;
        }
        listData_.items = modsListNames_.data();
        listData_.count = static_cast<int> (modsListNames_.size());
        showCurrentRow();
    }
    char modsTitle_[32] = "MODULATIONS";
    static const char* sourceName (int choice) noexcept { return uibind::sourceName (choice); }   // a macro answers with its name (macro_names.h)
    void refreshMods (const IInstanceView& v)
    {
        if (pageTop_ == kPageMods && modsCtx_.param >= 0)
            loadMods (v);
    }

    // ======================================================================================================================================================================
    // reading: the states of the components from the parameters
    void pull (IInstanceView& v, std::vector<Item>& list)
    {
        for (Item& it : list)
        {
            if (! it.hasCell)
                continue;
            oscmodel::Cell& c = it.cell;
            if (it.alwaysOff)
            {
                c.enabled = false;
                if (it.type == T::Choice && it.param >= 0)
                    showStepper (c, it.param, v.param (it.param));
                else if (it.type == T::Choice)
                {
                    c.count = 0;
                    oscmodel::setText (c, "-");
                }
                continue;
            }
            if (it.type == T::Inert)
            {
                c.enabled = true;
                if (it.id == kPanel + static_cast<int> (oscmodel::PanelSlot::WarpMenu) && it.param >= 0)   // the WARP menu of the granular oscillator says which warp it has now
                {
                    const synthyboy::ParamInfo& wp = info (it.param);
                    const int wi = std::clamp (static_cast<int> (std::lround (v.param (it.param) - wp.min)), 0, std::max (0, wp.numChoices - 1));
                    oscmodel::setText (c, wp.choices != nullptr ? wp.choices[wi] : "");
                }
                continue;
            }
            if (it.type == T::Table && it.param >= 0)
            {
                showTable (c, it, v.param (it.param), v);
                c.enabled = true;
                continue;
            }
            if (it.type == T::Source)
            {
                ensureSourceFiles (v);
                c.count = static_cast<int> (sourceFiles_.size());
                c.index = c.count > 0 ? std::clamp (sourceIndex_, 0, c.count - 1) : 0;
                c.wrap = false;
                sourceText (v, c);
                c.enabled = true;
                continue;
            }
            if (it.param < 0)
            {
                c.enabled = false;
                continue;
            }
            const float plain = v.param (it.param);
            const synthyboy::ParamInfo& pi = info (it.param);
            switch (it.type)
            {
                case T::Dial:
                {
                    c.value = normOf (it.param, plain);
                    const bool isPan = ! it.full && it.id == kBasic + 6, isLevel = ! it.full && it.id == kBasic + 7;
                    const bool isFilter = it.id == kBasic + 4;
                    if (isPan)
                    {
                        const int whole = static_cast<int> (std::lround (plain));
                        std::snprintf (c.text, sizeof c.text, whole == 0 ? "C" : (whole < 0 ? "L %d" : "R %d"), std::abs (whole));
                    }
                    else if (isLevel)
                        std::snprintf (c.text, sizeof c.text, "%.1f", static_cast<double> (plain));
                    else if (isFilter)
                        std::snprintf (c.text, sizeof c.text, "%.0f", static_cast<double> (plain));
                    else
                        formatValue (pi, plain, c.text, sizeof c.text);   // every other knob says its value too (with the unit)
                    break;
                }
                case T::Number: c.value = plain; break;
                case T::NumberOct: c.value = octOf (static_cast<int> (std::lround (plain))); break;
                case T::NumberSem: c.value = semOf (static_cast<int> (std::lround (plain))); break;
                case T::NumberDeg: c.value = std::round (static_cast<double> (plain) * 3.6); break;
                case T::Choice:
                {
                    showStepper (c, it.param, plain);
                    if (it.id == kWarp1Type || it.id == kWarp2Type)
                        warpOff (it.id, c.index == 0);
                    break;
                }
                case T::Toggle: c.on = plain >= 0.5f; break;
                case T::SnapBit: c.on = (static_cast<int> (std::lround (plain)) & 4096) != 0; break;
                case T::Mask: break;   // the host reads the mask from the parameter (nativeui::kNoteMask)
                case T::List: c.index = std::clamp (static_cast<int> (std::lround (plain - pi.min)), 0, std::max (0, c.count - 1)); break;
                case T::UpDown: c.value = static_cast<int> (std::lround (plain)); break;
                case T::Picto:
                {
                    const int raw = static_cast<int> (std::lround (plain));
                    const auto end = std::end (nativeui::osc::kTypeChoices);
                    const auto itChoice = std::find (std::begin (nativeui::osc::kTypeChoices), end, raw);
                    c.index = itChoice == end ? -1 : static_cast<int> (itChoice - std::begin (nativeui::osc::kTypeChoices));
                    break;
                }
                case T::PictoPlain: c.index = static_cast<int> (std::lround (plain)); break;
                case T::Route:
                {
                    static const char* const kTarget[7] = { "F1", "F2", "F12", "M", "DIR", "BAL", "OFF" };
                    c.index = std::clamp (static_cast<int> (std::lround (plain)), 0, 6);
                    oscmodel::setText (c, kTarget[c.index]);
                    break;
                }
                default: break;
            }
            // a cell never gets a state when its parameter is read only by nothing: enabled stays as the model says (a warp slot with the type Off takes no amount)
            c.enabled = true;
            if (it.type == T::Dial && (it.id == kWarp1Amount || it.id == kWarp2Amount || it.id == kWarp1Var || it.id == kWarp2Var))
                c.enabled = ! warpIsOff (it.id);
            if (typeRaw_ == synthyboy::kOscTypeSub && (it.id == kTuneSem || it.id == kTuneFin || it.id == kTuneTrack))
                c.enabled = false;
        }
    }
    /** A value of a parameter as text with its unit: "35%", "+12 ct", "420 Hz", "1.20 s", "-6.0 dB" (at most 15 characters). */
    static void formatValue (const synthyboy::ParamInfo& pi, float plain, char* out, size_t cap)
    {
        using synthyboy::Unit;
        const double v = static_cast<double> (plain);
        const int dec = std::min<int> (pi.decimals, 2);
        switch (pi.unit)
        {
            case Unit::percent: if (std::fabs (v) >= 99.995) std::snprintf (out, cap, pi.min < 0.0f ? "%+.0f%%" : "%.0f%%", v); else std::snprintf (out, cap, pi.min < 0.0f ? "%+.*f%%" : "%.*f%%", dec, v); break;
            case Unit::cents: std::snprintf (out, cap, "%+.0f ct", v); break;
            case Unit::semitone: std::snprintf (out, cap, "%+.*f st", dec, v); break;
            case Unit::Hz: if (v >= 1000.0) std::snprintf (out, cap, "%.2f kHz", v / 1000.0); else std::snprintf (out, cap, "%.0f Hz", v); break;
            case Unit::ms: if (v >= 1000.0) std::snprintf (out, cap, "%.2f s", v / 1000.0); else std::snprintf (out, cap, v < 10.0 ? "%.1f ms" : "%.0f ms", v); break;
            case Unit::dB: std::snprintf (out, cap, "%+.1f dB", v); break;
            case Unit::degrees: std::snprintf (out, cap, "%.0f\xc2\xb0", v); break;
            case Unit::beats: std::snprintf (out, cap, "%.2f", v); break;
            default: std::snprintf (out, cap, "%.*f", dec, v); break;
        }
    }
    /** The engine parameter of a value of the envelope page (-1: the page is not loaded). */
    int envelopeParam (oscmodel::PanelSlot slot) const noexcept
    {
        const Item* k = lookup (page_, kDetail + static_cast<int> (slot), false);
        return k != nullptr ? k->param : -1;
    }
    /** The graph of the envelope page: the Env page's graph with the ranges of the multi.* parameters. The engine runs the stages as straight lines and has no curve parameters: no curve handles. */
    void updateEnvelope (const IInstanceView& v)
    {
        using oscmodel::PanelSlot;
        static constexpr PanelSlot kTime[5] = { PanelSlot::Delay, PanelSlot::Attack, PanelSlot::Hold, PanelSlot::Decay, PanelSlot::Release };
        envGraph_.place (nativeDetailGraphRect());
        envGraph_.setId (kEnvelopeGraph);
        auto& st = envGraph_.state;
        st.selected = envView_.selected;   // the view state of the graph is the page's: the graph stores none of it
        st.fill = envView_.fill;
        st.zoom = envView_.zoom;
        st.curves = false;
        st.beats = false;
        st.ghost = false;
        st.numDots = 0;
        ui::envgraph::Shape s, d;
        for (int i = 0; i < 3; ++i)
            s.curve[i] = d.curve[i] = 0.0;
        const int sustain = envelopeParam (PanelSlot::Sustain);
        if (sustain < 0)
            return;
        for (int i = 0; i < 5; ++i)
        {
            const int p = envelopeParam (kTime[i]);
            if (p < 0)
                return;
            const synthyboy::ParamInfo& pi = info (p);
            const float plain = v.param (p);
            s.maxMs[i] = d.maxMs[i] = static_cast<double> (pi.max);
            s.skew[i] = d.skew[i] = static_cast<double> (pi.skew);
            s.t[i] = static_cast<double> (synthyboy::toNormalised (pi, plain));
            s.timeMs[i] = static_cast<double> (plain);
            d.t[i] = static_cast<double> (synthyboy::toNormalised (pi, pi.def));
            d.timeMs[i] = static_cast<double> (pi.def);
            if (i == 3)
                formatValue (pi, plain, st.decayTime, sizeof st.decayTime);   // under the axis: the time under DECAY, the level under SUSTAIN
        }
        s.sustain = std::clamp (static_cast<double> (v.param (sustain)) / 100.0, 0.0, 1.0);
        d.sustain = static_cast<double> (info (sustain).def) / 100.0;
        std::snprintf (st.sustainText, sizeof st.sustainText, "%.0f%%", static_cast<double> (v.param (sustain)));
        st.shape = s;
        st.defaults = d;
    }
    /** What the graph of the envelope page reported: a view change (selection, fill, zoom) or a moved handle, written to its parameter. */
    void applyEnvelopeGraph (const ui::Change& c, IInstanceView& v)
    {
        if (! c || c.id != kEnvelopeGraph)
            return;
        using namespace ui::envgraph;
        using oscmodel::PanelSlot;
        const ui::EnvGraph::Edit& e = envGraph_.edit();
        if (c.kind == ui::ChangeKind::Request)
        {
            if (e.handle == ui::EnvGraph::kSelect)
                envView_.selected = e.touched;
            else if (e.handle == ui::EnvGraph::kZoom)
            {
                envView_.fill = false;   // a drag along the ruler leaves the filled picture
                envView_.zoom = e.level;
            }
            return;
        }
        if (e.handle < Delay || e.handle > Release)
            return;
        static constexpr PanelSlot kTime[5] = { PanelSlot::Delay, PanelSlot::Attack, PanelSlot::Hold, PanelSlot::Decay, PanelSlot::Release };
        envView_.selected = e.handle;   // a handle that is dragged (or reset) is the selected one
        if (const int p = envelopeParam (kTime[e.handle]); p >= 0)
            writeNorm (v, p, e.t);
        if (e.handle == Decay)
            if (const int p = envelopeParam (PanelSlot::Sustain); p >= 0)
                writeNorm (v, p, e.level);
    }
    struct EnvelopeGraphView { int selected = ui::envgraph::None; bool fill = true; double zoom = 0.0; };
    ui::EnvGraph envGraph_;
    EnvelopeGraphView envView_;
    bool envGestureDown_ = false;
    static std::string stemOf (const std::string& path)
    {
        const size_t slash = path.rfind ('/');
        std::string s = slash == std::string::npos ? path : path.substr (slash + 1);
        const size_t dot = s.rfind ('.');
        return dot == std::string::npos || dot == 0 ? s : s.substr (0, dot);
    }
    static constexpr const char* kSubWaveformNames[6] = { "Sine", "Rounded Rect", "Triangle", "Saw", "Square", "Pulse" };
    int subWaveformIndex (const IInstanceView& v) const noexcept
    {
        const int fi = indexOfKey (prefix_ + "frame");
        return fi >= 0 ? std::clamp (static_cast<int> (std::lround (v.param (fi) * 0.05f)), 0, 5) : 0;
    }

    /** The text of the source stepper of a granular / multisample / Sub-type oscillator. */
    void sourceText (const IInstanceView& v, oscmodel::Cell& st) const
    {
        if (sel_ != playosc::kNoise && typeRaw_ == synthyboy::kOscTypeSub)
        {
            oscmodel::setText (st, kSubWaveformNames[subWaveformIndex (v)]);
            return;
        }
        const int osc = contentOsc();
        std::string msg;
        const int state = v.contentLoad (&msg);
        if (state == 1) { oscmodel::setText (st, "LOADING ..."); return; }
        if (state == 3) { oscmodel::setText (st, "LOAD FAILED"); return; }
        const std::shared_ptr<const synthyboy::StateContent> c = v.content();
        std::string name;
        if (c != nullptr)
        {
            if (sel_ != playosc::kNoise && typeRaw_ == 4)
            {
                for (const synthyboy::ContentInstrument& i : c->instruments)
                    if (i.osc == osc) name = ui::contentname::display (i.ref.name, i.ref.file);
            }
            else
                for (const synthyboy::ContentSample& s : c->samples)
                    if (s.osc == osc) name = ui::contentname::display (s.ref.name, s.ref.file);
        }
        oscmodel::setText (st, name.empty() ? "NO SAMPLE" : name.c_str());
    }
    bool warpOff_[2] = { false, false };
    bool warpIsOff (int id) const noexcept { return warpOff_[id == kWarp1Amount || id == kWarp1Var ? 0 : 1]; }
    void warpOff (int typeId, bool off)
    {
        const int slot = typeId == kWarp1Type ? 0 : 1;
        warpOff_[slot] = off;
        if (full_.warpApplies (slot) == off)   // hide what does not apply: the amount of a warp that is Off is not on the screen and is no Q member
        {
            full_.setWarpApplies (slot, ! off);
            relayout();
        }
    }
    static void showStepper (oscmodel::Cell& st, int param, float plain)
    {
        const synthyboy::ParamInfo& pi = info (param);
        const int n = pi.numChoices > 0 ? pi.numChoices : static_cast<int> (pi.max - pi.min) + 1;
        const int idx = std::clamp (static_cast<int> (std::lround (plain - pi.min)), 0, std::max (0, n - 1));
        st.count = n;
        st.index = idx;
        st.wrap = pi.numChoices <= 12;
        if (pi.choices != nullptr && idx < pi.numChoices)
            oscmodel::setText (st, ui::shownChoice (pi.key, idx, pi.choices[idx]));
        else
        {
            char t[13];
            std::snprintf (t, sizeof t, "%d", idx);
            oscmodel::setText (st, t);
        }
    }

    // ======================================================================================================================================================================
    // writing: a Change of a component to a parameter
    Item* find (int id) noexcept
    {
        for (Item& it : page_) if (it.id == id) return &it;
        for (Item& it : main_) if (it.id == id) return &it;
        return nullptr;
    }
    void handle (const ui::Change& c, UiStack& stack, IInstanceView& v)
    {
        if (! c)
            return;
        using K = ui::ChangeKind;
        const int id = c.id;
        if (modsRowCommand (c, v))
            return;
        // ---- navigation
        if (c.kind == K::Request)
        {
            switch (id)
            {
                case kModsBack:
                    if (modsAdd_.picking)
                        modsAdd_.close();
                    else
                        stack.back();
                    return;
                case kModsAdd:
                    if (modsContextValid (v))
                    {
                        modsAdd_.open();
                        fillModsSources();
                    }
                    return;
                case kDetailBack: stack.back(); return;
                case kEnvelopeFit: envView_.fill = true; return;   // the envelope fills its graph again
                case kWaveMap: stack.openDetail (oscspec::kWtMap); return;
                case kListBackdrop:
                    if (pageTop_ == kPageMods && modsAdd_.picking)
                        modsAdd_.close();
                    else
                        stack.back();
                    return;
                case kListHeader:
                    if (pageTop_ == kPageMods)
                    {
                        if (modsAdd_.group >= 0)
                        {
                            const int leftGroup = modsAdd_.group;
                            modsAdd_.group = -1;
                            fillModsSources (leftGroup);
                        }
                    }
                    else
                        pickerUp();
                    return;
                case kBasic + 1:
                    openSourceListPage (stack, v);   // the one SOURCE list: the types, what a type browses, the leaves
                    return;
                default: break;
            }
            if (id == kUnisonGear) { stack.openDetail (kPageSetup); return; }
            if (id >= kPageBtn && id <= kPageBtn + nativeui::osc::ExtraOptions)
            {
                // the page buttons of the page of A / B / C: each opens its detail page; BACK returns to this page
                namespace n = nativeui::osc;
                static const int kPages[] = { kPageEnvelope, oscspec::kSampleRegion, oscspec::kSampleSlice, oscspec::kSpecFilter, oscspec::kSpecScan, oscspec::kGrain, kPageGrain, kPageSetup };
                static_assert (sizeof kPages / sizeof kPages[0] == n::ExtraOptions + 1, "one page per page button");
                stack.openDetail (kPages[id - kPageBtn]);
                return;
            }
            const Item* it = item (id);
            if (it != nullptr && id >= kSpec && id < kSpec + oscspec::OscSpecPage::kMaxCtl)
            {
                // a button of a detail page that opens another page (none of the pages has one now: the page buttons stand on the page of A / B / C)
                const oscspec::Spec* sp = spec_.spec();
                const int ci = id - kSpec;
                if (sp != nullptr && ci < sp->numCtls && sp->ctls[ci].kind == oscspec::K::Page)
                {
                    const int pg = pageOfToken (sp->ctls[ci].key);
                    if (pg > 0)
                        stack.openDetail (pg);
                }
                return;
            }
            return;
        }
        if (c.kind == K::ModsRequest)
        {
            const auto* target = item (id);
            const int targetParam = target != nullptr ? target->param : (id == kTuneCrs ? tuneTargets_[3] : -1);
            if (targetParam >= 0 && synthyboy::modDestinationChoiceOf (static_cast<size_t> (targetParam)) != 0
                && stack.openDetail (kPageMods))
            {
                modsTarget_ = id;
                modsCtx_.param = targetParam;
                modsSource_ = sel_;
                modsType_ = typeRaw_;
                modsCtx_.begin (v.stateGeneration());
                modsAdd_.close();
                const char* name = target != nullptr && target->hasCell && target->type == T::Dial && target->cell.label[0] != '\0'
                    ? target->cell.label
                    : info (targetParam).name;
                ui::setText (modsTitle_, sizeof modsTitle_, name);
            }
            return;
        }
        if (id == kList && c.kind == K::Index)
        {
            if (pageTop_ == kPageMods)
            {
                chooseModsSource (c.index, v);
                return;
            }
            if (sourceListOpen())
            {
                chooseCompactSourceRow (c.index, v);
                return;
            }
            stack.back();
            return;
        }
        // ---- the modulation rows (the native cells of the modulations page)
        if (id == kModsPage && c.kind == K::Index && modsContextValid (v))
        {
            modsCtx_.pageIndex = c.index;
            loadMods (v);
            return;
        }
    }
    /** A change of a cell of a row of the modulations page (the native cells of the skin). */
    bool modsRowCommand (const ui::Change& c, IInstanceView& v)
    {
        const uibind::RowCell rc = uibind::rowCellOf (c.id, kModsRow);
        if (rc.row < 0)
            return false;
        const uibind::ModRow row = modRows_[rc.row];
        if (! modsContextValid (v) || ! uibind::modulationMatches (v, modsCtx_.param, row))
            return true;
        switch (uibind::editRow (v, row.slot, rc.cell, c))
        {
            case uibind::RowEdit::Written: modsDirty_ = true; break;
            case uibind::RowEdit::Removed: loadMods (v); break;
            default: break;
        }
        return true;
    }
    /** A row of the list of the sources of a new modulation: a group opens its sources, a source makes the modulation. */
    void chooseModsSource (int row, IInstanceView& v)
    {
        const int sel = row >= 0 && row < static_cast<int> (modsListChoices_.size()) ? modsListChoices_[static_cast<size_t> (row)] : 0;
        if (sel < 0)
        {
            modsAdd_.group = -sel;
            fillModsSources();
        }
        else if (sel > 0)
        {
            addModulation (v, sel);
            modsAdd_.close();
            listend::request();
        }
    }

    /** The name of the file the type plays, "" when none is loaded. */
    std::string loadedName (const IInstanceView& v) const
    {
        const int osc = contentOsc();
        const std::shared_ptr<const synthyboy::StateContent> c = v.content();
        std::string name;
        if (c != nullptr)
        {
            if (sel_ != playosc::kNoise && typeRaw_ == 4)
            {
                for (const synthyboy::ContentInstrument& i : c->instruments)
                    if (i.osc == osc) name = ui::contentname::display (i.ref.name, i.ref.file);
            }
            else
                for (const synthyboy::ContentSample& s : c->samples)
                    if (s.osc == osc) name = ui::contentname::display (s.ref.name, s.ref.file);
        }
        return name;
    }
    // ---- the content the sound needs and does not have (IInstanceView::missingContent: bits 0 .. 2 the file of oscillator 1 .. 3, 3 .. 5 the user wavetable of oscillator 1 .. 3, 6 the impulse of Convolve, 7 the sample of the noise, 8 the file of oscillator 4, 9 the user wavetable of oscillator 4)
    /** A switched-off oscillator is read-only: only POWER remains usable; every other control, Q route and display decoration is dimmed. */
    void applyInactive()
    {
        const bool off = ! powerOn();
        full_.setInactive (off);
        // POWER and the instance selector stay usable; every other cell takes no edit while the oscillator is off
        for (Item& it : main_)
            if (it.hasCell && off && it.id != kInstances && it.id != kPower)
                it.cell.enabled = false;
    }
    /** The text "content missing: <name>" for the oscillator on screen ("" when it misses nothing); the name is taken from the state's content reference (the pack's title, else the file name; the reference is there although the file is not). */
    void updateMissing (const IInstanceView& v)
    {
        missingText_.clear();
        const unsigned bits = v.missingContent();
        if (bits == 0)
            return;
        const int osc = playosc::oscNumber (sel_);
        bool missing = false;
        std::string name;
        const std::shared_ptr<const synthyboy::StateContent> c = v.content();
        if (sel_ == playosc::kNoise)
        {
            missing = (bits & (1u << 7)) != 0;
            if (missing && c != nullptr)
                for (const synthyboy::ContentSample& s : c->samples)
                    if (s.osc == synthyboy::kNoiseSampleOsc)
                        name = ui::contentname::display (s.ref.name, s.ref.file);
        }
        else if (osc >= 1 && osc <= 4)
        {
            const bool fileType = typeRaw_ == 1 || typeRaw_ == 2 || typeRaw_ == 3 || typeRaw_ == 4;
            if (fileType)
            {
                const unsigned bit = osc <= 3 ? static_cast<unsigned> (osc - 1) : 8u;
                missing = (bits & (1u << bit)) != 0;
                if (missing)
                    name = loadedName (v);
            }
            else if (typeRaw_ == synthyboy::kOscTypeWavetable)
            {
                const unsigned bit = osc <= 3 ? static_cast<unsigned> (3 + osc - 1) : 9u;
                missing = (bits & (1u << bit)) != 0;
                if (missing && c != nullptr)
                    for (const synthyboy::ContentWavetable& w : c->wavetables)
                        if (w.osc == osc)
                            name = ui::contentname::display (w.ref.name, w.ref.file);
            }
        }
        if (missing)
            missingText_ = name.empty() ? std::string ("content missing") : "content missing: " + name;
    }
public:
    bool isNativeRootLoadShown() const noexcept { return loadShown_ || nativeRootLoad(); }
private:
    std::string missingText_;

    bool nativeRootLoad() const noexcept
    {
        namespace n = nativeui::oscdetail;
        return nativeDetailState_.fields[n::kRootLoad].target >= 0;
    }
    const char* loadLabel() const noexcept { return typeRaw_ == 4 ? "LOAD INSTRUMENT" : "LOAD SAMPLE"; }

    /** The empty state: a type that plays a file with no file loaded gets one button over its display (the page of the type and the full screen). */
    void updateLoadButton (const IInstanceView& v)
    {
        const bool fileType = sel_ != playosc::kNoise && (typeRaw_ == 1 || typeRaw_ == 2 || typeRaw_ == 3 || typeRaw_ == 4);
        const bool onPage = stackDepth_ >= 1 && (pageTop_ == 0 || oscspec::isSpecPage (pageTop_));
        const ui::Rect r = onPage ? displayRect() : ui::Rect {};
        loadShown_ = fileType && onPage && ! full_.inactive() && ! r.empty() && v.contentLoad (nullptr) != 1 && loadedName (v).empty();
        loadRect_ = r.empty() ? ui::Rect {} : ui::Rect { r.x + r.w / 2 - 150, r.y + r.h * 2 / 3 - 8, 300, 64 };
        marksRect_ = r;
    }

    // ======================================================================================================================================================================
    // the wavetable browser and the stepping of the table
    /** The content reference of the table FILE oscillator `sel_` has (pack, file, shown name); false when its content has none. */
    bool contentTable (const IInstanceView& v, std::string& pack, std::string& file, std::string& title) const
    {
        const std::shared_ptr<const synthyboy::StateContent> c = v.content();
        const int osc = playosc::oscNumber (sel_);
        if (c == nullptr)
            return false;
        for (const synthyboy::ContentWavetable& w : c->wavetables)
            if (w.osc == osc)
            {
                pack = w.ref.pack;
                file = w.ref.file;
                title = ui::contentname::display (w.ref.name, w.ref.file);
                return true;
            }
        return false;
    }
    /** The table stepper: the name of the built-in table, or the title of the file when the oscillator plays one (the parameter is "Preset table" and the content has the file). The stepper has three positions
        (previous, this, next: the arrows step the whole catalogue across the categories, dimmed only at its global first / last entry once the catalogue says where the table is); a table the catalogue cannot
        place steps the 15 choices of the parameter. */
    void showTable (oscmodel::Cell& st, const Item& it, float plain, const IInstanceView& v) const
    {
        const synthyboy::ParamInfo& pi = info (it.param);
        const int choice = std::clamp (static_cast<int> (std::lround (plain - pi.min)), 0, std::max (0, pi.numChoices - 1));
        std::string pack, file, title;
        const bool have = contentTable (v, pack, file, title);
        showStepper (st, it.param, plain);
        const bool fileTable = choice == synthyboy::kWavetablePresetTable && have;
        if (choice == synthyboy::kWavetablePresetTable && ! have)
            return;   // "Preset table" without a file: the catalogue has no place for it, the choices step
        if (fileTable)
            oscmodel::setText (st, title.c_str());
        if (! stepValid_)
        {
            st.count = 3; st.index = 1; st.wrap = false;   // the catalogue is read at the first step: both arrows are lit until then
            return;
        }
        int entry = -1;
        const int category = fileTable ? stepCat_.findFile (pack, file, entry) : stepCat_.findBuiltin (choice, entry);   // where the table stands in the catalogue we have
        if (category >= 0)
        {
            // the position in the whole catalogue as three places: the global first (no previous), in the middle, the global last (no next); a catalogue of one table has no arrow
            int c = -1, e = -1;
            const bool prev = synthyboy::neighbourEntry (stepCat_, category, entry, -1, c, e);
            const bool next = synthyboy::neighbourEntry (stepCat_, category, entry, 1, c, e);
            st.wrap = false;
            st.count = prev || next ? 3 : 1;
            st.index = prev || next ? (! prev ? 0 : (! next ? 2 : 1)) : 0;
        }
        // a table that is in no category: the arrows step the 15 choices (showStepper's state)
    }
    /** The catalogue and the place of the file `pack` / `file` in it, read once per file (a file that is loaded now, or the one a step asked for): the directory listing happens at the first step, not at every frame. */
    void ensureStepInfo (IInstanceView& v, const std::string& pack, const std::string& file)
    {
        if (stepValid_ && stepPack_ == pack && stepFile_ == file)
            return;
        if (stepValid_ && v.contentLoad (nullptr) == 1)
            return;   // a file we asked for is still loading: the content is the old one, our position is the new one
        synthyboy::CatalogueSources src;
        v.wavetableSources (src);
        stepCat_ = synthyboy::buildWavetableCatalogue (synthyboy::StdCatalogueFs {}, src);
        stepCategory_ = stepCat_.findFile (pack, file, stepEntry_);
        stepPack_ = pack;
        stepFile_ = file;
        stepValid_ = true;
    }
    /** Writes the built-in table (the plain value `plain` of the choice parameter `param`) of the shown oscillator; a file request still loading is withdrawn first, so that it cannot override this newer choice when its decode ends. */
    void writeBuiltinTable (IInstanceView& v, int param, double plain)
    {
        v.cancelWavetable (playosc::oscNumber (sel_));
        if (pendingOsc_ == playosc::oscNumber (sel_))
            pendingOsc_ = 0;
        writePlain (v, param, plain);
    }
    void requestFile (IInstanceView& v, const synthyboy::WavetableEntry& e)
    {
        wtLastPack_ = e.ref.pack;
        wtLastFile_ = e.ref.file;
        v.requestWavetable (playosc::oscNumber (sel_), e.ref);
        pendingOsc_ = playosc::oscNumber (sel_);
    }
    /** Where the table the oscillator plays now stands in the step catalogue (stepCat_): the file `pack` / `file` when `fileTable`, else the built-in table `choice`. While a table we asked for is still loading
        our position is the one we asked for (the latest request wins). False when the catalogue cannot place the table. */
    bool stepStart (IInstanceView& v, bool fileTable, int choice, const std::string& pack, const std::string& file, int& category, int& entry)
    {
        if (fileTable)
        {
            ensureStepInfo (v, pack, file);
            category = stepCategory_;
            entry = stepEntry_;
            return category >= 0;
        }
        if (! stepValid_)
            ensureStepInfo (v, std::string(), std::string());   // a built-in table: the catalogue is read at the first step, no file is placed yet
        else if (v.contentLoad (nullptr) == 1 && stepCategory_ >= 0 && pendingOsc_ == playosc::oscNumber (sel_))
        {
            category = stepCategory_;   // a file we asked for THIS oscillator is still loading: the parameter is the old table, our position is the new one (contentLoad is instance-wide)
            entry = stepEntry_;
            return true;
        }
        category = stepCat_.findBuiltin (choice, entry);
        return category >= 0;
    }
    /** One step to the previous / next entry of the step catalogue from `category` / `entry`, across the categories (the last table of a category is followed by the first of the next one): false at the global
        first / last entry (nothing happens: no wrap). */
    bool stepFileBy (int& category, int& entry, int dir) const
    {
        int c = -1, e = -1;
        if (! synthyboy::neighbourEntry (stepCat_, category, entry, dir, c, e))
            return false;
        category = c;
        entry = e;
        return true;
    }
    /** A step of the table: `delta` positions (the arrows: -1 / +1, the wheel: more). A file table and a built-in table both step the whole catalogue as one sequence across the categories (only its global ends
        stop: no wrap); a resulting built-in table writes the choice parameter, a resulting file is asked for. A table the catalogue cannot place steps the choices (the "Preset table" entry is skipped while the
        oscillator has no file: it would play the saw). `target`: the choice the stepper asked for. */
    void stepTable (IInstanceView& v, const Item& it, int delta, int target)
    {
        const synthyboy::ParamInfo& pi = info (it.param);
        const int last = std::max (0, pi.numChoices - 1);
        const int cur = std::clamp (static_cast<int> (std::lround (v.param (it.param) - pi.min)), 0, last);
        std::string pack, file, title;
        const bool have = contentTable (v, pack, file, title);
        const bool fileTable = cur == synthyboy::kWavetablePresetTable && have;
        const int dir = delta > 0 ? 1 : -1;
        int category = -1, entry = -1;
        if ((fileTable || cur != synthyboy::kWavetablePresetTable) && stepStart (v, fileTable, cur, pack, file, category, entry))
        {
            int moved = 0;
            while (moved < std::min (std::abs (delta), 16) && stepFileBy (category, entry, dir))
                ++moved;
            if (moved == 0)
                return;   // the global first / last entry of the catalogue: nothing more happens
            const synthyboy::WavetableEntry& e = stepCat_.categories[static_cast<size_t> (category)].entries[static_cast<size_t> (entry)];
            if (e.isFile())
            {
                requestFile (v, e);
                stepPack_ = e.ref.pack;   // the next step starts from here, before the content shows the new file (the latest request wins in the plugin)
                stepFile_ = e.ref.file;
            }
            else
            {
                writeBuiltinTable (v, it.param, pi.min + std::clamp (e.builtinChoice, 0, last));   // the old table plays until the new one is built
                stepPack_.clear();   // no file is our position: a file shown later is placed again
                stepFile_.clear();
            }
            stepCategory_ = category;
            stepEntry_ = entry;
            return;
        }
        if (fileTable)
            target = std::clamp (cur + dir, 0, last);   // a file that is in no category: the built-in neighbour
        const int toward = target > cur ? 1 : -1;
        if (target == synthyboy::kWavetablePresetTable && ! have)
            target += toward;   // no file table: "Preset table" would play the saw
        writeBuiltinTable (v, it.param, pi.min + std::clamp (target, 0, last));
    }
    /** The arrows of the table cell (and the Q-Link): one position to the previous / next table or file; nothing at the ends of a list without wrap. */
    void turnTable (const Item& it, int d, IInstanceView& v)
    {
        const oscmodel::Cell& c = it.cell;
        if (! c.enabled || c.count <= 1 || it.param < 0)
            return;
        const int n = c.wrap ? ((c.index + d) % c.count + c.count) % c.count : std::clamp (c.index + d, 0, c.count - 1);
        if (n != c.index)
            stepTable (v, it, n - c.index, n);
    }
    /** Every frame: the steps the Q knob left (the table is a file: the knob does not move the parameter), and the message of a refused file (the line over the display, the row of the browser). */
    void updateWavetable (IInstanceView& v)
    {
        const int osc = playosc::oscNumber (sel_);
        if (osc < 1 || typeRaw_ != 0)
            return;
        int steps = std::clamp (v.takeWavetableSteps (osc), -8, 8);
        const Item* it = item (kBasic + 1);
        if (steps != 0 && it != nullptr && it->type == T::Table && it->param >= 0)
            stepTable (v, *it, steps, static_cast<int> (std::lround (v.param (it->param) - info (it->param).min)) + (steps > 0 ? 1 : -1));
        std::string message;
        static const char kPrefix[] = "not a wavetable file: ";
        if (v.contentLoad (&message) == 3 && message.compare (0, sizeof kPrefix - 1, kPrefix) == 0)
        {
            missingText_ = message;
            if (! wtLastFile_.empty())
            {
                wtBrowser_.markRefused (wtLastPack_, wtLastFile_, message.substr (sizeof kPrefix - 1));
                if (wtMode_)
                    fillWavetableList();   // the browser's strings were made again: the list points at the new ones
                wtLastFile_.clear();
                stepValid_ = false;   // our position was the file that failed: the content's file is where we are
            }
        }
    }
public:
    static constexpr int kVirtualSource = 0;

private:

    int contentOsc() const noexcept { return sel_ == playosc::kNoise ? synthyboy::kNoiseSampleOsc : playosc::oscNumber (sel_); }
    bool noiseSampleMode() const noexcept { return sel_ == playosc::kNoise && noiseSample_ == 1; }

    std::string currentSourcePath (const IInstanceView& v) const
    {
        const int kind = sel_ != playosc::kNoise && typeRaw_ == synthyboy::kOscTypeMultisample ? 2 : 1;
        const int osc = contentOsc();
        if (const std::shared_ptr<const synthyboy::StateContent> c = v.content(); c != nullptr)
        {
            if (kind == 2)
            {
                for (const synthyboy::ContentInstrument& i : c->instruments)
                    if (i.osc == osc && ! i.ref.file.empty())
                        return i.origin.empty() ? i.ref.file : i.origin;
            }
            else
            {
                for (const synthyboy::ContentSample& s : c->samples)
                    if (s.osc == osc && ! s.ref.file.empty())
                        return s.origin.empty() ? s.ref.file : s.origin;
            }
        }
        return sel_ == playosc::kNoise ? lastChosenNoise_ : lastChosen_[kind - 1];
    }

    /** The file the content browser opens at: the file chosen last names the folder it was picked from, while the loaded file may be the store's copy.
        The chosen file is used while it is still the loaded one (same file name), else the loaded file. */
    std::string browseTarget (int kind, const std::string& current) const
    {
        auto leaf = [] (const std::string& p) { const size_t cut = p.rfind ('/'); return cut == std::string::npos ? p : p.substr (cut + 1); };
        const std::string& chosen = lastChosen_[kind - 1];
        return ! chosen.empty() && (current.empty() || leaf (chosen) == leaf (current)) ? chosen : current;
    }

    void ensureSourceFiles (const IInstanceView& v) const
    {
        const int kind = typeRaw_ == synthyboy::kOscTypeMultisample ? 2 : 1;
        const std::string current = currentSourcePath (v);
        if (sourceValid_ && sourceKind_ == kind && sourceFile_ == current)
            return;
        sourceValid_ = true;
        sourceKind_ = kind;
        sourceFile_ = current;
        sourceFiles_.clear();
        sourceIndex_ = 0;
        if (current.empty())
            return;
        std::vector<IInstanceView::ContentRoot> roots;
        v.contentRoots (roots);
        if (roots.empty())
            return;
        ContentBrowser b;
        std::vector<ContentBrowser::Root> rs;
        for (const auto& r : roots)
            rs.push_back ({ r.label, r.path, r.hidden });
        b.setRoots (std::move (rs));
        const std::string target = browseTarget (kind, current);
        b.openAt (kind, target);
        for (const auto& row : b.rows())
            if (row.kind == 2)
                sourceFiles_.push_back (row.path);
        for (size_t i = 0; i < sourceFiles_.size(); ++i)
            if (sourceFiles_[i] == target)
            {
                sourceIndex_ = static_cast<int> (i);
                break;
            }
    }

    void updateSource (IInstanceView& v)
    {
        const Item* it = lookup (main_, kBasic + 1, true);
        if (it == nullptr || it->type != T::Source)
            return;
        float x = 0.0f;
        if (! v.takeQVirtual (kVirtualSource, x))
            return;
        ensureSourceFiles (v);
        const int n = static_cast<int> (sourceFiles_.size());
        if (n <= 1)
            return;
        const int next = std::clamp (static_cast<int> (std::lround (x * static_cast<float> (n - 1))), 0, n - 1);
        if (next == sourceIndex_)
            return;
        sourceIndex_ = next;
        sourceFile_ = sourceFiles_[static_cast<size_t> (next)];
        const int kind = sel_ != playosc::kNoise && typeRaw_ == synthyboy::kOscTypeMultisample ? 2 : 1;
        std::string& chosenPath = sel_ == playosc::kNoise ? lastChosenNoise_ : lastChosen_[kind - 1];
        chosenPath = sourceFile_;
        v.requestContent (contentOsc(), kind, sourceFile_);
        v.setQVirtual (kVirtualSource, static_cast<float> (next) / static_cast<float> (n - 1));
    }

    /** The source list on the list page of a standalone tab (over the full screen): the same list as the Play page's, opened at the level of the current leaf's parent. */
    void openSourceListPage (UiStack& stack, IInstanceView& v)
    {
        if (stack.depth() == 0)
            return;   // the compact Play view opens no list page; the Play page opens its own list through openCompactSourceList (play_view.h)
        if (noiseSampleMode())
        {
            if (startPicker (synthyboy::kOscTypeSample, true, v))
                stack.openDetail (kPageList);
            return;
        }
        if (openCompactSourceList (v))
            stack.openDetail (kPageList);
    }
    /** Starts the list of `type`: level 2 (the categories, the roots, the Sub waveforms), or with `atCurrent` the level of the current leaf's parent (the category of the current table, the folder of the file).
        Nothing is written. false: nothing to browse for that type (the list stays as it was). */
    bool startPicker (int type, bool atCurrent, IInstanceView& v)
    {
        const int before = pickType_;
        pickType_ = type;
        std::snprintf (pickTitle_, sizeof pickTitle_, "%s", sel_ == playosc::kNoise ? "Sample" : typeName (type));
        if (type == synthyboy::kOscTypeWavetable)
        {
            if (startWavetableBrowser (v, atCurrent))
            {
                fillWavetableList();
                return true;
            }
        }
        else if (type == synthyboy::kOscTypeSub)
        {
            startSubWaveformList (v);
            return true;
        }
        else if (startContentBrowser (v, type, atCurrent))
        {
            fillBrowserList();
            return true;
        }
        pickType_ = before;
        return false;
    }
    /** The name of an oscillator type as the type parameter shows it. */
    const char* typeName (int type) const noexcept
    {
        const int ti = typeParam (sel_);
        if (ti < 0 || type < 0 || type >= info (ti).numChoices)
            return "";
        return ui::shownChoice (info (ti).key, type, info (ti).choices[type]);
    }
    /** Level 1: the six types, the current one marked; every row opens a level. */
    void showTypeList() noexcept
    {
        namespace osc = nativeui::osc;
        typesMode_ = true;
        wtMode_ = browseMode_ = subWaveMode_ = false;
        int current = -1;
        for (size_t i = 0; i < std::size (osc::kTypeChoices); ++i)
        {
            typeNames_[i] = typeName (osc::kTypeChoices[i]);
            if (osc::kTypeChoices[i] == typeRaw_)
                current = static_cast<int> (i);
        }
        listData_.header = "TYPE";
        listData_.hasCurrent = true;
        listData_.headerBack = false;
        listData_.allRowsOpenLevel = true;
        listData_.rowOpensLevel = nullptr;
        listData_.markOpenRows = true;
        listData_.focus = -1;
        listData_.items = typeNames_.data();
        listData_.count = static_cast<int> (typeNames_.size());
        listData_.current = current;
        showCurrentRow();
    }
    /** A row of the source list, whatever level is on: a type row opens that type's level 2 (nothing is written), a category or folder row opens it, a final row writes the type and the source. */
    PickResult pickRow (int row, IInstanceView& v)
    {
        if (typesMode_)
        {
            if (row < 0 || row >= static_cast<int> (typeNames_.size()))
                return PickResult::None;
            return startPicker (nativeui::osc::kTypeChoices[row], false, v) ? PickResult::Navigated : PickResult::None;
        }
        if (wtMode_)
            return applyWavetableRow (row, v);
        if (subWaveMode_)
            return applySubWaveformRow (row, v) ? PickResult::Leaf : PickResult::None;
        if (browseMode_)
            return applyBrowserRow (row, v);
        return PickResult::None;
    }
    /** The way up (the header's back arrow): one level, the type list over the roots; false at the type list (the back arrow is not shown there). */
    bool pickerUp()
    {
        if (typesMode_)
            return false;
        if (wtMode_ && wtBrowser_.up() == WavetableBrowser::Action::Changed)
        {
            fillWavetableList();
            return true;
        }
        if (browseMode_)
        {
            const std::string leftFolder = browser_.folder();
            if (browser_.tap (0) == ContentBrowser::Action::Changed)
            {
                fillBrowserList (leftFolder);
                return true;
            }
            if (sel_ == playosc::kNoise)
                return false;
        }
        showTypeList();   // the roots, the categories and the Sub waveforms are level 2: one more up is the type list
        return true;
    }
    /** The type the list is showing the levels of is the oscillator's now (its marks are the oscillator's own). */
    bool pickIsCurrentType() const noexcept { return sel_ == playosc::kNoise ? noiseSample_ == 1 : pickType_ == typeRaw_; }
    /** A final row: the type first (when the list is of another type than the oscillator's), then the source of the row, so the source the oscillator ends with is the row touched. The type parameter is
        written; the oscillator's items follow it at the next update (typeRaw_). */
    void selectPickedType (IInstanceView& v)
    {
        if (sel_ == playosc::kNoise || pickIsCurrentType())
            return;
        if (const int ti = typeParam (sel_); ti >= 0)
            writePlain (v, ti, pickType_);
    }

    /** Starts the wavetable browser (level 2 = the categories, `atCurrent`: the category of the current table) on the catalogue of the instance. The oscillator needs no table field now: the table of the
        oscillator is `oscN.wavetable` whatever its type is. false when there is none. */
    bool startWavetableBrowser (IInstanceView& v, bool atCurrent)
    {
        const int param = indexOfKey (prefix_ + "wavetable");
        if (param < 0)
            return false;
        synthyboy::CatalogueSources src;
        v.wavetableSources (src);
        synthyboy::WavetableCatalogue cat = synthyboy::buildWavetableCatalogue (synthyboy::StdCatalogueFs {}, src);
        const synthyboy::ParamInfo& pi = info (param);
        const int choice = std::clamp (static_cast<int> (std::lround (v.param (param) - pi.min)), 0, std::max (0, pi.numChoices - 1));
        std::string pack, file, title;
        const bool playsTable = typeRaw_ == synthyboy::kOscTypeWavetable;   // the marks are the oscillator's own only while it plays tables
        const bool fileTable = playsTable && choice == synthyboy::kWavetablePresetTable && contentTable (v, pack, file, title);
        if (fileTable)
        {
            stepCat_ = cat;
            stepCategory_ = stepCat_.findFile (pack, file, stepEntry_);
            stepPack_ = pack;
            stepFile_ = file;
            stepValid_ = true;
        }
        wtBrowser_.setRootTitle (pickTitle_);
        if (playsTable)
            wtBrowser_.open (std::move (cat), fileTable ? -1 : choice, pack, file, atCurrent);
        else
            wtBrowser_.open (std::move (cat), -1, std::string(), std::string(), false);
        wtMode_ = true;
        browseMode_ = false;
        subWaveMode_ = false;
        typesMode_ = false;
        return true;
    }
    void fillWavetableList()
    {
        // the header is the list's own bar (the way up and the title), the rows are the categories or the tables
        listData_.header = wtBrowser_.title().c_str();
        listData_.hasCurrent = true;
        listData_.headerBack = true;   // over the categories the way up is the type list
        listData_.allRowsOpenLevel = wtBrowser_.atCategories();
        listData_.rowOpensLevel = nullptr;
        listData_.markOpenRows = true;
        listData_.focus = -1;
        listData_.items = wtBrowser_.items();
        listData_.count = wtBrowser_.count();
        listData_.current = wtBrowser_.currentRow();
        showCurrentRow();
    }
    /** A row of the wavetable browser: a category opens (Navigated), a table is chosen and loaded (Leaf: the type first, then the table), a refused file changes nothing (None). */
    PickResult applyWavetableRow (int row, IInstanceView& v)
    {
        using A = WavetableBrowser::Action;
        const int param = indexOfKey (prefix_ + "wavetable");
        const A a = wtBrowser_.tap (row);
        if (a == A::Changed)
        {
            fillWavetableList();
            return PickResult::Navigated;
        }
        if (a == A::ChoseBuiltin && param >= 0)
        {
            selectPickedType (v);
            writeBuiltinTable (v, param, info (param).min + wtBrowser_.chosenChoice());   // as the stepper did: the choice parameter, the old table plays until the new one is built
            wtBrowser_.setCurrent (wtBrowser_.chosenChoice(), std::string(), std::string());
            return PickResult::Leaf;
        }
        if (a == A::ChoseFile)
        {
            selectPickedType (v);
            requestFile (v, wtBrowser_.chosenEntry());
            stepCat_ = wtBrowser_.catalogue();
            stepCategory_ = wtBrowser_.chosenCategory();
            stepEntry_ = wtBrowser_.chosenIndex();
            stepPack_ = wtBrowser_.chosenEntry().ref.pack;
            stepFile_ = wtBrowser_.chosenEntry().ref.file;
            stepValid_ = true;
            wtBrowser_.setCurrent (-1, stepPack_, stepFile_);
            return PickResult::Leaf;
        }
        // A::Refused: the row says why, nothing changes
        return PickResult::None;
    }

    /** Level 2 of the Sub type: the six waveforms (a final level). */
    void startSubWaveformList (IInstanceView& v)
    {
        listData_.header = pickTitle_;
        listData_.hasCurrent = true;
        listData_.headerBack = true;
        listData_.allRowsOpenLevel = false;
        listData_.rowOpensLevel = nullptr;
        listData_.markOpenRows = false;
        listData_.focus = -1;
        listData_.items = kSubWaveformNames;
        listData_.count = 6;
        listData_.current = typeRaw_ == synthyboy::kOscTypeSub ? subWaveformIndex (v) : -1;
        subWaveMode_ = true;
        wtMode_ = false;
        browseMode_ = false;
        typesMode_ = false;
        showCurrentRow();
    }
    /** A Sub waveform: the type first, then oscN.frame (0, 20 .. 100 % = the six waveforms). */
    bool applySubWaveformRow (int row, IInstanceView& v)
    {
        if (row < 0 || row >= 6)
            return false;
        const int fi = indexOfKey (prefix_ + "frame");
        if (fi < 0)
            return false;
        selectPickedType (v);
        writePlain (v, fi, static_cast<double> (row * 20));
        return true;
    }

    /** Starts the content browser of `type` on the roots the instance offers (level 2), `atCurrent`: in the folder of the file loaded last; false when there is no root. */
    bool startContentBrowser (IInstanceView& v, int type, bool atCurrent)
    {
        std::vector<IInstanceView::ContentRoot> roots;
        v.contentRoots (roots);
        if (roots.empty())
            return false;
        std::vector<ContentBrowser::Root> rs;
        for (const auto& r : roots)
            rs.push_back ({ r.label, r.path, r.hidden });
        browser_.setRoots (std::move (rs));
        browser_.setRootTitle (pickTitle_);
        const int kind = type == synthyboy::kOscTypeMultisample ? 2 : 1;
        const std::string current = currentSourcePath (v);
        if (sel_ == playosc::kNoise && ! current.empty())
            lastChosenNoise_ = current;
        const std::string target = sel_ == playosc::kNoise ? lastChosenNoise_ : browseTarget (kind, current);
        if (atCurrent && ! target.empty())
            browser_.openAt (kind, target);
        else
            browser_.open (kind);
        browseMode_ = true;
        wtMode_ = false;
        subWaveMode_ = false;
        typesMode_ = false;
        return true;
    }
    /** A row of the content browser (the rows after its header): a folder opens (Navigated), a file is chosen and requested (Leaf: the type first, then the file). */
    PickResult applyBrowserRow (int row, IInstanceView& v)
    {
        const ContentBrowser::Action a = browser_.tap (row + 1);   // the list shows the rows after the header
        if (a == ContentBrowser::Action::Changed)
        {
            fillBrowserList();
            return PickResult::Navigated;
        }
        if (a == ContentBrowser::Action::Chosen)
        {
            selectPickedType (v);
            if (sel_ == playosc::kNoise)
                lastChosenNoise_ = browser_.chosen();
            else
                lastChosen_[browser_.kind() - 1] = browser_.chosen();
            v.requestContent (contentOsc(), browser_.kind(), browser_.chosen());
            return PickResult::Leaf;
        }
        return PickResult::None;
    }
    void fillBrowserList (const std::string& focusPath = {})
    {
        // the header (the way up and the path) is the list's own bar, the rows are the ones below the first
        browserTitle_ = browser_.title();
        listData_.header = browserTitle_.c_str();
        listData_.hasCurrent = true;
        listData_.headerBack = sel_ != playosc::kNoise || ! browser_.atRoots();   // Noise has no type list above its content roots
        listData_.allRowsOpenLevel = false;
        listData_.markOpenRows = true;
        listData_.items = browser_.items() + 1;
        listData_.count = std::max (0, browser_.count() - 1);
        browserRowOpens_.resize (static_cast<size_t> (listData_.count));
        const auto& rows = browser_.rows();
        for (int i = 0; i < listData_.count; ++i)
            browserRowOpens_[static_cast<size_t> (i)] = rows[static_cast<size_t> (i + 1)].kind == 1 ? 1 : 0;
        listData_.rowOpensLevel = browserRowOpens_.data();
        // the current path: the file loaded last (a file row) and the root or folder that holds it (a row that opens a level), marked only while the list is of the oscillator's own type
        const std::string& loaded = sel_ == playosc::kNoise ? lastChosenNoise_ : lastChosen_[browser_.kind() - 1];
        int mark = -1;
        if (pickIsCurrentType() && ! loaded.empty())
            for (int i = 0; i < listData_.count && mark < 0; ++i)
            {
                const ContentBrowser::Row& r = rows[static_cast<size_t> (i + 1)];
                if (r.path == loaded || (r.kind == 1 && loaded.size() > r.path.size() && loaded.compare (0, r.path.size(), r.path) == 0 && loaded[r.path.size()] == '/'))
                    mark = i;
            }
        listData_.current = mark;
        const int left = browser_.rowOf (focusPath);
        listData_.focus = left > 0 ? left - 1 : -1;
        showCurrentRow();
    }

    /** The page of the list that holds the current row (the list opens there). */
    void showCurrentRow() noexcept
    {
        const int row = listData_.focus >= 0 ? listData_.focus : listData_.current;
        listCells_.showRow (row);
    }

    /** The detail page a page button opens (by the token of its key in osc_spec_page.h). */
    static int pageOfToken (const char* token) noexcept
    {
        struct E { const char* t; int page; };
        static const E t[] = { { "map", oscspec::kWtMap }, { "region", oscspec::kSampleRegion }, { "slice", oscspec::kSampleSlice }, { "grain", oscspec::kGrain }, { "filter", oscspec::kSpecFilter }, { "scan", oscspec::kSpecScan },
                               { "options", kPageSetup }, { "setup", kPageSetup }, { "env", kPageEnvelope }, { "window", kPageGrain }, { "unison", kPageSetup } };
        for (const E& e : t)
            if (std::strcmp (e.t, token) == 0)
                return e.page;
        return 0;
    }

    void addModulation (IInstanceView& v, int source)
    {
        if (! modsContextValid (v))
            return;
        if (const int slot = uibind::ensureModulationSource (v, modsCtx_.param, source); slot >= 0)
        {
            for (size_t i = 0; i < modsListChoices_.size(); ++i)
                if (modsListChoices_[i] == source)
                {
                    listData_.current = static_cast<int> (i);
                    break;
                }
            loadMods (v, slot);
        }
    }

    // ======================================================================================================================================================================
    // the Q group: the four targets the hardware knobs are mapped to
    void resolveQ (IInstanceView&) {}
public:   // the Play view reads the targets of the compact group and sets its block
    /** The four targets of the Basic group of the compact view (table indices, -1 none): LEVEL, PAN, ON/OFF (power), SOURCE (FILTER of the noise). */
    void compactTargets (int* t) const noexcept
    {
        const bool noise = sel_ == playosc::kNoise;
        const int ids[4] = { kBasic + 7, kBasic + 6, kPower, noise ? kBasic + 4 : kBasic + 1 };
        for (int i = 0; i < 4; ++i)
            t[i] = paramOfId (ids[i], false);
    }
    /** The block of knobs the Basic group of the compact view has (the Play view maps the groups of the three thirds together). */
    void setCompactBlock (int block) noexcept { compactBlock_ = block; }
private:
    int paramOfId (int id, bool full) const noexcept
    {
        if (id < 0)
            return -1;
        if (const Item* it = lookup (page_, id, false))
            if (! full)
                return paramOfItem (*it);
        if (const Item* it = lookup (main_, id, full))
            return paramOfItem (*it);
        if (full)
            if (const Item* it = lookup (main_, id, false))
                return paramOfItem (*it);
        if (const Item* it = lookup (page_, id, false))
            return paramOfItem (*it);
        return -1;
    }
    int paramOfItem (const Item& it) const noexcept
    {
        if (! powerOn())
        {
            const Item* power = item (kPower);
            if (! power || it.param != power->param)
                return -1;
        }
        if (it.alwaysOff || (it.type == T::Inert && it.id != kPanel + static_cast<int> (oscmodel::PanelSlot::WarpMenu)))
            return -1;   // (the WARP menu of the granular oscillator is a button with a parameter: warp.type, a Q member of the GRAIN group)
        if (it.type == T::SnapBit)
            return -1;   // (SnapBit: bit 12 of the parameter the mask editor of its block already is the Q member of)
        if (it.type == T::Source)
            return QRouter::encode (kVirtualSource, QRouter::kVirtual);
        if (it.type == T::NumberOct && it.param >= 0)
            return QRouter::encode (it.param, QRouter::kOct);   // Q 1 of the Tune group: the octaves of the transpose
        if (it.type == T::NumberSem && it.param >= 0)
            return QRouter::encode (it.param, QRouter::kSem);   // Q 2: what is left inside the octave
        return it.param;
    }
    /** The groups of the page in reading order: the compact view has one (Basic), the full screen the blocks of its panel (Basic, Tune, ... Warp), the detail pages their blocks, the modulation list one per row; the active
        group is on Q 1 .. 4, the next three (wrapping) on 5 .. 16. */
    void publishQGroup (IInstanceView& v)
    {
        const char* name = "";
        auto members = [this] (const QGroupIds& g, bool full, int* t) { for (int i = 0; i < 4; ++i) t[i] = paramOfId (g.id[i], full); };
        if (stackDepth_ == 0)
        {
            qActive_ = 0;
            return;   // the main state: the Play view publishes the three groups of the page together (PlayView::publishQ), the oscillator's is the first
        }
        else if (pageTop_ == kPageSetup)
        {
            name = "Setup";
            qSlots_.publish (v, nSetupGroups_, detailActive_, [&] (int g, int* t) { members (setupGroups_[g], false, t); });
        }
        else if (pageTop_ == kPageGrain || pageTop_ == kPageEnvelope)
        {
            name = "Detail";
            qSlots_.publish (v, nDetailGroups_, detailActive_, [&] (int g, int* t) { members (detailGroups_[g], false, t); });
        }
        else if (oscspec::isSpecPage (pageTop_))
        {
            name = "Page";
            qSlots_.publish (v, spec_.numGroups(), spec_.activeGroup(), [&] (int g, int* t) {
                for (int i = 0; i < 4; ++i)
                {
                    const int ctl = spec_.member (g, i);
                    t[i] = ctl >= 0 ? paramOfId (kSpec + ctl, false) : -1;
                }
            });
        }
        else if (pageTop_ == kPageMods)
        {
            name = "Mods";
            qSlots_.publish (v, powerOn() && ! modsAdd_.picking ? mods_.numRows() : 0, mods_.activeRow(), [this] (int row, int* t) { modRowTargets (row < kModsPerPage ? modRows_[row].slot : -1, t); });
        }
        else if (pageTop_ == kPageList)
        {
            name = "List";
            qSlots_.publish (v, 0, 0, [] (int, int*) {});
        }
        else if (fullActive_ < 0 && tuneFocus_ >= 0 && full_.hasNativeTune() && isNativeRoutingActive())
        {
            name = "Tune";
            qSlots_.publish (v, 2, tuneFocus_, [this] (int g, int* t) {
                if (g == 0)
                    std::copy_n (tuneTargets_.begin(), 4, t);
                else
                    t[0] = tuneTargets_[4];
            });
            qActive_ = tuneFocus_;
        }
        else
        {
            const int mix = nFullGroups_;
            const bool hasMix = isNativeRoutingActive();
            const int count = mix + (hasMix ? 1 : 0);
            const int active = hasMix && fullActive_ < 0 ? mix : fullActive_;
            name = hasMix && active == mix ? "Mix" : (active >= 0 && active < mix ? fullGroups_[active].name : "");
            qSlots_.publish (v, count, active, [&] (int g, int* t) {
                if (g < mix)
                    members (fullGroups_[g], true, t);
                else
                {
                    t[0] = paramOfId (kBasic + 6, false);
                    t[1] = paramOfId (kBasic + 7, false);
                    t[2] = paramOfId (kRoute, false);
                }
            });
            qActive_ = active;
            if (const Item* src = lookup (main_, kBasic + 1, true); src != nullptr && src->type == T::Source)
                v.setQVirtual (kVirtualSource, src->cell.count > 1 ? static_cast<float> (src->cell.index) / static_cast<float> (src->cell.count - 1) : 0.0f);
        }
        if (pageTop_ != 0)
            qActive_ = 0;
        ui::setText (qName_, sizeof qName_, name);
    }

    // ======================================================================================================================================================================
    static constexpr int kMaxDetailGroups = 4;
    const char* compactSourceText() const noexcept { const Item* it = item (kBasic + 1); return it != nullptr ? it->cell.text : ""; }

    oscmodel::CompactLayout cl_;
    ui::Rect compactRect_ { kCompactX, kTabY + 4, kCompactW, kTabH - 8 }, tabRect_ { 0, kTabY, kCanvasW, kTabH };
    CompactNativeCells compactNativeCells_ {};
    OscFullView full_;
    QGroupIds fullGroups_[oscmodel::kMaxGroups];
    int nFullGroups_ = 0, fullActive_ = 0;
    const oscmodel::PanelPreset* detailPreset_ = nullptr;      // the preset of the detail page on screen (unison, grain window, envelope)
    oscmodel::DetailLayout detailLayout_;
    QGroupIds detailGroups_[kMaxDetailGroups];
    int nDetailGroups_ = 0, detailActive_ = 0;
    ModRowsPage mods_ { ModRowsPage::Kind::Modulations };
    /** The list on the screen (the content browser, the wavetable browser, the source of a new modulation): the header (the way up and the title), the rows. Plain data; the host skin shows it with the cells of the modulation picker. */
    struct ListData
    {
        const char* header = nullptr;
        bool headerBack = false;
        bool allRowsOpenLevel = false;
        const uint8_t* rowOpensLevel = nullptr;
        const char* const* items = nullptr;
        int count = 0, current = -1;
        bool markOpenRows = false;   // the current row is marked also when it opens a level (the one SOURCE list: the current type, category, folder)
        int focus = -1;              // the row whose page opens (-1: the current row's)
        bool hasCurrent = true;      // false for a command list (the modulation source picker): no row is marked, whatever `current` says
    };
    ListData listData_;
    std::vector<uint8_t> browserRowOpens_;
    nativeui::choicelist::ChoiceList listCells_;
    bool maskPublished_ = false;
    Item* maskItem_ = nullptr;           // the note mask of the transpose snap on the detail page now (the item holds the parameter)
    ui::Rect maskArea_;
    static constexpr int kMaskHeight = 120;   // two rows of 56 and a gap of 8 (components/native/note_mask)
    std::vector<const char*> modsListNames_;
    std::vector<int> modsListChoices_;                         // per row: a source (> 0) or a group (< 0) of the list of the sources
    int compactBlock_ = -1;
    bool nativeSelector_ = false;
    NativeCellsArray nativeSettingsCells_ {};
    std::array<int, nativeui::osc::kSettingsAll> nativeSettingsPaint_ = [] { std::array<int, nativeui::osc::kSettingsAll> a {}; a.fill (-1); return a; }();
    nativeui::oscdetail::Frame nativeDetail_ = nativeui::oscdetail::Hidden;
    nativeui::oscdetail::State nativeDetailState_;
    std::array<Item*, nativeui::oscdetail::kCells> nativeDetailItems_ {};
    std::array<const char*, oscspec::OscSpecPage::kMaxBlocks> nativeDetailBlocks_ {};
    const char* nativeDetailTitle_ = "";
    bool nativeRouting_ = false;
    oscspec::OscSpecPage spec_;
    ui::Rect loadRect_;
    ui::Rect marksRect_;
    bool loadShown_ = false;
    bool multiFrame_ = false;
    struct SetupContext
    {
        bool pitchTrack = true;
        bool sampleKeytrack = true;
        bool sampleSliced = false;
        int unisonVoices = 1;
        int pitchMode = 0, ratioSource = 0, phaseMemory = 0, snap = 0, stack = 0, law = 0;
        bool warp1On = false;
        bool warp2On = false;
        bool masterPhaseLegato = false;
    } setupCtx_;
    int snapRoot_[playosc::kInstances] = {};
    bool snapCustom_[playosc::kInstances] = {};
    std::array<QGroupIds, 6> setupGroups_ {};
    int nSetupGroups_ = 0;
    ContentBrowser browser_;
    std::string browserTitle_;
    bool browseMode_ = false;
    WavetableBrowser wtBrowser_;
    bool wtMode_ = false, subWaveMode_ = false, typesMode_ = false;  // the list is the wavetable browser, the Sub waveform picker or the type list (level 1)
    int pickType_ = 0;                                                  // the type whose levels 2 and 3 the source list shows (not written until a final row is touched)
    char pickTitle_[32] = {};                                           // its name: the title of level 2
    std::array<const char*, 6> typeNames_ {};                           // level 1: the six type names in the order of nativeui::osc::kTypeChoices
    // the stepping through the files of one category (the arrows of the table cell, the Q knob): the catalogue as it was when the file table was loaded or the browser opened, and where the table is in it
    synthyboy::WavetableCatalogue stepCat_;
    std::string stepPack_, stepFile_, wtLastPack_, wtLastFile_;
    int stepCategory_ = -1, stepEntry_ = -1;
    int pendingOsc_ = 0;   // the oscillator (1 .. 4) of the last wavetable file request (requestFile), 0 once a built-in choice withdrew it: the step cursor follows a loading file only for that oscillator
    bool stepValid_ = false;
    mutable std::vector<std::string> sourceFiles_;
    mutable std::string sourceFile_;
    mutable int sourceKind_ = 0, sourceIndex_ = 0;
    mutable bool sourceValid_ = false;
    std::string lastChosen_[2];   // the file that was loaded last for the granular (0) and multisample (1) type: the browser opens in its folder
    std::string lastChosenNoise_; // the sample loaded last for Noise in Sample mode
    std::vector<Item> main_, page_;
    bool bindingFull_ = false;   // bind () marks the rows of the full screen
    bool configured_ = false, modsDirty_ = true;
    int pageSel_ = 0;   // the oscillator of a page of the OSC tab (setPage), 0: the Play page's UI
    int noiseSample_ = -1;
    int w_ = 1280, h_ = 628, sel_ = 2, typeRaw_ = 0, highlight_ = 1, stackDepth_ = 0, pageTop_ = 0, pageSig_ = 0, pageLoaded_ = 0, qActive_ = 0;
    int selectedSource_ = ui::kNoSource;
    uint64_t modsSig_ = 0;   // the matrix signature the readout was built from (uibind::modsSignature)
    int tuneFocus_ = -1;
    std::array<int, 5> tuneTargets_ {{ -1, -1, -1, -1, -1 }};
    std::string prefix_ = "osc1.";
    char qName_[16] = {};
    QSlots qSlots_;
};

}} // namespace synthyboy_mpc::overlay

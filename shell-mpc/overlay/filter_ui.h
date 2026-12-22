// SynthyBoy - MPC overlay: the FILTER UI, the page of the ONE Filter tab: the parameter binding rows of the two filters (binding::Row, one table per filter), the Q-Link banks (binding::QTable), the geometry of the native
// cells of the host skin (filter_geometry.h), the native bridge, the response display (FilterDisplay: a display with its handle), the NOTE / VELO curve editor (ScalarCurveUi: canvas and data of its native cells), the PZ curve editor and the
// detail pages (the modulations of one control, the targets of NOTE / VELO: ModRowsPage data). The page holds no control (the C++ layer has no UI elements). One object per (page view, plugin instance).
// Pure: no OS headers, no threads of its own; the overlay thread calls update () / touch () / tick () / draw (), with the instance as IInstanceView. Docs: docs/ui-components/screens/filter.md.
// FOUR STATES (the hardware sub-tab names the state: the view's instance number 1 .. 4): 0 F1, 1 F2 (the controls edit that filter; the F1+F2 toggle is a VIEW only: both curves and the resultant are drawn),
// 2 NOTE, 3 VELO: the scalar curve editor of the source (ScalarCurveUi, ui/scalar_curve_editor.h) in the body under the top bar; its TARGETS cell opens the targets page of the source (23 velocity, 24 note).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it shows (UiStack, ui_stack.h; the element id of this UI is kElementFilter, the pages above it are ours): the page is always open; detail pages above it: the modulations of one control (a long press on a dial), the
// targets of NOTE / VELO and the list that picks a new target (the native picker cells, native_choice_list.h), the PZ curve editor. LEVEL, PAN, DEST, BUS 1 and BUS 2 are read-only here (the Mixer is their home); BLEND and ROUTING are editable.
// The display shows the response the filter really has: shell-mpc/overlay/curve_source.h runs the engine's own filter on an impulse (once per change, with the live, modulated cutoff and resonance of the voice that is
// heard); F1 + F2 shows both and the resultant by the routing. What it does with a touch: the display gives a Change { id, kind, value } (the finger on the handle); a native cell of the skin writes its value through the native
// bridge (updateNativeControls) into the row it stands for (row.key, the engine table); the write goes through IInstanceView::writeParam (normalised; the plugin tells the host). Every update () reads every parameter back, so
// host automation, presets and the host's own widgets show on the next frame.
// Q groups (one block each, q_router.h): MAIN CUTOFF RESO DRIVE MIX; TRACK KEYTRACK ENV 1 VAR BLEND (Comb model: COMB, and BLEND is the first member of OUT); OUT ROUTING MODEL STYLE (MODEL and STYLE are in the top bar; with the Comb model BLEND is the first
// member and the group has a Q frame around it, otherwise it holds no dial and has none);
// the Formant model has FORMANT X Y TRANSPOSE SPREAD and MAIN RESONANCE MIX instead of MAIN and TRACK (its filter reads no cutoff, RESO, DRIVE, key tracking, ENV 1 or BLEND: those are hidden). NOTE / VELO: EDIT [POINT X Y CURVE], LEGATO AND GRID [LEGATO GRID X GRID Y SNAP]. A tap on a member selects its block.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../list_end.h"
#include "../q_router.h"
#include "../ui/binding.h"
#include "../ui/choice_names.h"
#include "../ui/filter_display.h"
#include "../ui/play_rows.h"
#include "../ui/pz_curve_editor.h"
#include "../ui/scalar_curve_editor.h"
#include "backgrounds_manifest.h"
#include "curve_source.h"
#include "filter_geometry.h"
#include "mod_rows_controller.h"
#include "mod_rows_loader.h"
#include "mod_rows_page.h"
#include "../native_choice_list.h"
#include "native_marker_covers.h"
#include "page_view.h"
#include "q_publish.h"
#include "q_publish_mod.h"
#include "scalar_curve_ui.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "native_mod_targets_ui.h"
#include "modulation_window.h"
#include "ui_stack.h"
#include "synthyboy/filter_response.h"
#include "synthyboy/filters/filter_types.h"
#include "synthyboy/modulation.h"
#include "synthyboy/params.h"
#include "synthyboy/readout.h"


namespace synthyboy_mpc { namespace overlay {

class FilterUi
{
public:
    // ---- the pages (UiStack ids)
    static constexpr int kElementFilter = 4;      // the page of a filter tab (the oscillator is 1, the envelope 2, the LFO 3)
    static constexpr int kElementPage = kElementFilter;
    enum Page { kPageMods = 22, kPageTargets = 23, kPageDest = 24, kPagePz = 25 };

    // ---- control IDs (the values 40, 42, 47 and 48 are retired; the others keep their numbers)
    enum Id : int
    {
        kPower = 41, kBoth = 43, kModel, kStyle, kClean,
        kCutoff = 100, kResonance, kDrive, kMix,
        kRouting = 110, kBlend,
        kKeytrack = 120, kEnv1, kVar, kCombOffset,
        kFormantX = 130, kFormantY, kFormantTrans, kFormantRes, kFormantSpread,
        kDisplayCutoff = 150, kDisplayFormant, kDisplayReso, kDisplayFormantY,   // the ids of the display's changes: the cutoff (x) and the resonance (y) of the finger, the formant X and Y
        kDestList = 310, kDestBackdrop, kDestHeader,
        kModsBack = 400, kModsRow = 410, kModsAddStep = 460, kModsAdd, kModsPage,
        kTargetsBack = 500, kTargetsPage, kTargetsAdd, kTargetsRow = 510,   // 510 + 4 * row + (0 depth, 1 polarity, 2 bypass, 3 remove)
        kPzOpen = 600, kPzBack, kPzReset, kPzRemove, kPzApply, kPzCanvas
    };

    // ---- the parameter rows: nineteen per filter, in the order of nativeui::FilterSlot (row index = kRowsPerFilter * (filter - 1) + slot)
    /** Q-Link: MAIN [CUTOFF, RESO, DRIVE, MIX], TRACK [KEYTRACK, ENV 1, VAR (the Formant model: its RESONANCE), BLEND (the Comb model: COMB)], OUT [- (the Comb model: BLEND), ROUTING, MODEL, STYLE], FORMANT [X, Y, TRANSPOSE, SPREAD]; CLEAN and the
        power switch have no slot. ROUTING is the one shared parameter (`filter.routing`) of both filters. */
#define SB_FLT_C(ID, F, KEY, QG, QS) binding::Row { ID, "filter" #F "." KEY, binding::Kind::Continuous, 0, 0, 0, 0, binding::Format::Engine, nullptr, 0, QG, QS, false }
#define SB_FLT_T(ID, F, KEY, QG, QS) binding::Row { ID, "filter" #F "." KEY, binding::Kind::Toggle, 0, 0, 0, 0, binding::Format::Engine, nullptr, 0, QG, QS, false }
#define SB_FLT_H(ID, F, KEY, QG, QS) binding::Row { ID, "filter" #F "." KEY, binding::Kind::Choice, 0, 0, 0, 0, binding::Format::ChoiceName, nullptr, 0, QG, QS, false }
#define SB_FILTER(F) \
    SB_FLT_T (kPower, F, "on", -1, -1), SB_FLT_C (kCutoff, F, "cutoff", 0, 0), SB_FLT_C (kResonance, F, "resonance", 0, 1), SB_FLT_C (kDrive, F, "drive", 0, 2), SB_FLT_C (kMix, F, "mix", 0, 3), \
    SB_FLT_C (kKeytrack, F, "keytrack", 1, 0), SB_FLT_T (kEnv1, F, "env1", 1, 1), SB_FLT_C (kVar, F, "var", 1, 2), SB_FLT_C (kCombOffset, F, "comb_offset", 1, 3), SB_FLT_C (kBlend, F, "blend", 1, 3), \
    binding::Row { kRouting, "filter.routing", binding::Kind::Choice, 0, 0, 0, 0, binding::Format::ChoiceName, nullptr, 0, 2, 1, false }, \
    SB_FLT_C (kFormantX, F, "formant.x", 0, 0), SB_FLT_C (kFormantY, F, "formant.y", 0, 1), SB_FLT_C (kFormantTrans, F, "formant.transpose", 0, 2), SB_FLT_C (kFormantRes, F, "formant.resonance", 1, 0), \
    SB_FLT_C (kFormantSpread, F, "formant.spread", 0, 3), SB_FLT_T (kClean, F, "clean_mode", -1, -1), SB_FLT_H (kModel, F, "model", 2, 2), SB_FLT_H (kStyle, F, "style", 2, 3)
    static constexpr int kRowsPerFilter = nativeui::FilterPoint;
    static constexpr binding::Row kRows[2 * kRowsPerFilter] = { SB_FILTER (1), SB_FILTER (2) };
#undef SB_FILTER
#undef SB_FLT_H
#undef SB_FLT_T
#undef SB_FLT_C
    static constexpr int kGroups = 3;   // MAIN, TRACK, OUT (the Formant model: FORMANT, MAIN, OUT)
    /** The Q banks as slot numbers (add kRowsPerFilter * (filter - 1) for the row index); the Formant model has FORMANT [X, Y, TRANSPOSE, SPREAD] and MAIN [RESONANCE, MIX] in place of MAIN and TRACK, the Comb model puts COMB in the fourth place of TRACK and BLEND in the first place of OUT (qMember: the table holds the other models). */
    static constexpr binding::QTable<kGroups> kQ { { { nativeui::FilterCutoff, nativeui::FilterResonance, nativeui::FilterDrive, nativeui::FilterMix },
                                                  { nativeui::FilterKeytrack, nativeui::FilterEnv1, nativeui::FilterVar, nativeui::FilterBlend },
                                                  { -1, nativeui::FilterRouting, nativeui::FilterModel, nativeui::FilterStyle } } };
    static constexpr const binding::Row& rowOf (int filter, int slot) noexcept { return kRows[(filter - 1) * kRowsPerFilter + slot]; }
    /** The name of Q group g (the Formant model calls its first group FORMANT and its second MAIN). */
    const char* groupName (int g) const noexcept
    {
        static const char* const n[kGroups] = { "MAIN", "TRACK", "OUT" };
        if (geo_.formantMode() && g == 0)
            return "FORMANT";
        if (geo_.formantMode() && g == 1)
            return "MAIN";
        return g >= 0 && g < kGroups ? n[g] : "";
    }
    /** The slot of a control id (-1: none); the ids of the display's changes are the dials they stand for. */
    static constexpr int slotOfId (int id) noexcept
    {
        switch (id)
        {
            case kPower: return nativeui::FilterPower;
            case kCutoff: case kDisplayCutoff: return nativeui::FilterCutoff;
            case kResonance: case kDisplayReso: return nativeui::FilterResonance;
            case kDrive: return nativeui::FilterDrive;
            case kMix: return nativeui::FilterMix;
            case kKeytrack: return nativeui::FilterKeytrack;
            case kEnv1: return nativeui::FilterEnv1;
            case kVar: return nativeui::FilterVar;
            case kCombOffset: return nativeui::FilterCombOffset;
            case kBlend: return nativeui::FilterBlend;
            case kRouting: return nativeui::FilterRouting;
            case kFormantX: case kDisplayFormant: return nativeui::FilterFormantX;
            case kFormantY: case kDisplayFormantY: return nativeui::FilterFormantY;
            case kFormantTrans: return nativeui::FilterFormantTranspose;
            case kFormantRes: return nativeui::FilterFormantResonance;
            case kFormantSpread: return nativeui::FilterFormantSpread;
            case kClean: return nativeui::FilterClean;
            case kModel: return nativeui::FilterModel;
            case kStyle: return nativeui::FilterStyle;
            default: return -1;
        }
    }
    static constexpr int idOfSlot (int slot) noexcept { return slot >= 0 && slot < kRowsPerFilter ? kRows[slot].id : 0; }

    using ModRow = uibind::ModRow;
    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kModelFormant = 5, kModelComb = 6, kModelPz = 21;   // the model indices shared by the engine and the patch format
    static constexpr int kViewF2 = 1, kViewNote = 2, kViewVelo = 3;   // the states of the page (the selector's candidate id is the state + 1)

    FilterUi()
    {
        for (int f = 0; f < 2; ++f)
            for (int s = 0; s < kRowsPerFilter; ++s)
                params_[f][s] = kRows[f * kRowsPerFilter + s].hasParam() ? uibind::indexOfKey (kRows[f * kRowsPerFilter + s].key) : -1;
        curve_[0].configure (0);   // velocity (the state VELO)
        curve_[1].configure (1);   // note (the state NOTE)
        assignIds();
        geo_.setPageMode (true);
        geo_.setSubTabPage (true);
        setCanvas (kCanvasW, kCanvasH);
        adoptState (filterSel_, scalarSel_, false);
    }

    // The page of a hardware sub-tab (one tab page = one screen): Filter 1, Filter 2, Note or Velo (the view's instance number 1 .. 4). The state of the page is the sub-tab's: nothing is read from or written to the
    // chunk, there is no VIEW selector (F1 | F2 | NOTE | VELO), no split and no expand toggle. The F1+F2 curve view toggle stays (a view of the page, not a choice of what it shows).

    // Native controls are the only owner of the controls; there is no fallback switch.
    bool hasNativePower() const noexcept { return true; }
    void setHostBackground (bool on) noexcept { nativeGround_ = on; }
    bool hostBackground() const noexcept
    {
        return nativeGround_ && nativeControlsActive() && w_ == page::kW && h_ == page::kH
            && &ui::theme::L() == &ui::theme::kLook1;
    }

    int nativeViewFrame() const noexcept
    {
        if (! hasNativePower() || pageTop_ != 0)
            return 0;
        if (curveView())
            return scalarSel_ == 0 ? 3 : 4;
        return filterSel_ + 1;
    }

    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        const ui::Rect tab { 0, kTabY, w, kTabH };
        geo_.place (tab);
        syncLayoutMode();
        mods_.place (tab);
        targets_.place (tab);
        pzEditor_.place (tab);
        syncDisplayGeometry();
    }


    /** Reads the instance: the state of the page (F1, F2, NOTE, VELO: `mpcTabView.filter`), the real response curves, every value of the controls, the modulations of the knobs, the pages of the stack, the Q group.
        `in.targets` holds the cutoff/resonance pair for each filter, then the Formant X/Y pair for each. */
    void update (IInstanceView& inst, const UiStack& stack, double nowMs, const page::Input& in)
    {
        pzToolbarSupported_ = inst.nativePzToolbarSupported();
        nowMs_ = nowMs;
        const uint64_t generation = inst.stateGeneration();
        if (generation != stateGeneration_)
        {
            blockedNativeSlot_ = nativeTouchSlot_;
            hideNativeControls (inst);
            stateGeneration_ = generation;
            dropGesture();
            qSlots_.forget();
            modsDirty_ = true;

            if (pageTop_ == kPageTargets || pageTop_ == kPageDest)
            {
                modsCtx_.param = -1;
                while (stack.depth() > 1)
                    const_cast<UiStack&> (stack).back();
            }
            syncPages (stack);
        }
        int targetFilter, targetScalar = scalarSel_;
        bool targetCurve;
        if (in.instance >= 3)   // Note (3) or Velo (4): the scalar curve editor of the source, in the curve view
        {
            targetFilter = filterSel_;
            targetScalar = std::clamp (in.instance, 3, 4) - 3;
            targetCurve = true;
        }
        else   // Filter 1 (1) or Filter 2 (2)
        {
            targetFilter = std::clamp (in.instance, 1, 2) - 1;
            targetCurve = false;
        }
        adoptState (targetFilter, targetScalar, targetCurve);
        if (stack.top() == kPageMods)
        {
            if (! modsDestinationValid (inst))
                const_cast<UiStack&> (stack).back();
            else if (modsCtx_.generation != generation)
            {
                modsCtx_.generation = generation;
                addList_.close();
                loadMods (inst);
            }
        }
        stackDepth_ = stack.depth();
        syncPages (stack);
        if (pageTop_ == kPagePz)
        {
            if (! pzTargetAvailable (inst))
                closePz (const_cast<UiStack&> (stack));
            else if (pzGeneration_ != generation)
                reloadPz (inst);
            else if (nativePzToolbar())
                takeNativePzToolbar (inst, const_cast<UiStack&> (stack));
        }
        envSel_ = inst.playSelection (1);
        lfoSel_ = inst.playSelection (2);
        const int lastSel = inst.playLastSelector();
        selectedSource_ = lastSel == 1 ? uibind::envSource (envSel_) : uibind::lfoSource (lfoSel_);

        if (! curve1_ || ! curve2_ || inst.sampleRate() != sampleRate_)
        {
            sampleRate_ = inst.sampleRate();
            CurveSource::Config c1;
            c1.sampleRate = sampleRate_;
            c1.filter = 1;
            CurveSource::Config c2 = c1;
            c2.filter = 2;
            curve1_ = std::make_unique<CurveSource> (c1);
            curve2_ = std::make_unique<CurveSource> (c2);
        }
        if (! curveView())
        {
            const bool hasTargets = in.targets != nullptr;
            const bool c1Changed = curve1_->update (inst, hasTargets ? in.targets : nullptr, nowMs);
            const bool c2Changed = curve2_->update (inst, hasTargets ? in.targets + 2 : nullptr, nowMs);
            pullControls (inst);
            if (isDual())
                computeCombinedCurve (inst);
            updateDisplayData (inst, in.live, in.targets);
            const uint32_t sig = staticDisplaySig();
            if (! displayHotSeen_)
            {
                displayHotSeen_ = true;
                lastStaticDisplaySig_ = sig;
            }
            else if (c1Changed || c2Changed || sig != lastStaticDisplaySig_)
            {
                lastStaticDisplaySig_ = sig;
                displayChangedMs_ = nowMs;
            }
            displayHot_ = displayChangedMs_ >= 0.0 && (nowMs - displayChangedMs_ < 350.0);
        }
        else
            displayHot_ = false;
        if (curveView())
        {
            ScalarCurveUi& cu = curveUi();
            cu.pull (inst, nowMs);
            cu.updateVirtuals (inst, nowMs);
        }
        pzButtonShown_ = isPzModel (inst);
        pzOpen_.setEnabled (pzButtonShown_ && pzPowered (inst));
        if (pzButtonShown_)
            pzOpen_.place ({ geo_.rect().x + 1208, geo_.rect().y + 72, 56, 56 });
        const uint64_t modsSig = uibind::modsSignature (inst);
        if (modsSig != modsSig_ || modsDirty_)
        {
            refreshMods (inst);
            modsSig_ = modsSig;
            modsDirty_ = false;
        }

        auto& mutableStack = const_cast<UiStack&> (stack);
        updateNativeControls (inst, mutableStack);
        nativeTargets_.update (inst, targets_, pageTop_ == kPageTargets, nativeui::targets::Filter,
                               curveSource(), targetRows_, [&] (ui::Change change) { handle (change, mutableStack, inst); });
        const auto destination = modsCtx_.param >= 0
            ? synthyboy::modDestinationChoiceOf (static_cast<size_t> (modsCtx_.param)) : 0;
        const int pageBeforeMods = pageTop_;
        nativeModulations_.update (inst, mods_, ! addList_.picking && modsContextValid (inst),
            nativeui::targets::Filter, static_cast<int> (destination), modRows_,
            [&] (ui::Change change) { handle (change, mutableStack, inst); }, nativeui::targets::Modulations);
        publishNativeList (inst, mutableStack);
        syncPages (stack);
        publishNativeTexts (inst);
        if (pageBeforeMods == kPageMods && pageTop_ == 0)
            updateNativeControls (inst, mutableStack);
        const bool pzNative = nativePzToolbar();
        pzEditor_.setNativeToolbar (pzNative);
        inst.setNativePzToolbar (pzNative ? pzFilter_ : 0, pzNative ? pzToolbarAvailability() : nativeui::pz::None);
        syncDisplayGeometry();
        inst.setUiFullOpen (nativeViewFrame() == 0);
        publishQGroup (inst);
    }

    int view() const noexcept { return view_; }                       // 0 F1, 1 F2, 2 NOTE, 3 VELO (expanded compat)

    bool curveView() const noexcept { return curveMode_; }
    bool dualAvailable() const noexcept { return ! curveView() && ! geo_.formantMode(); }
    bool isDual() const noexcept { return dual_ && dualAvailable(); }   // the F1+F2 view toggle
    /** The scalar curve editor of the selected scalar source (NOTE when scalarSel_ == 0, VELO when scalarSel_ == 1). */
    ScalarCurveUi& curveUi() noexcept { return curve_[scalarSel_ == 0 ? 1 : 0]; }
    const ScalarCurveUi& curveUi() const noexcept { return curve_[scalarSel_ == 0 ? 1 : 0]; }
    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }
    int topPage() const noexcept { return pageTop_; }
    ui::Rect displayRect() const noexcept { return geo_.displayRect(); }
    void leftTab (IInstanceView& inst) noexcept
    {
        nativeTargets_.hide (inst, targets_);
        nativeModulations_.hide (inst, mods_);
        listCells_.hide (inst);
        clearNativeTexts (inst);
        pzOwner_ = nullptr;
        hideNativeControls (inst);
        inst.setNativePzToolbar (0, nativeui::pz::None);
        inst.setUiFullOpen (false);
    }

    // The Filter already owns its ground inside draw().
    void drawPageGround (gpu::SceneBuilder&) const noexcept {}

    /** The Filter foreground: the response display or the curve editor (their graphs), the Q focus, and the opaque ground under a page of the stack. Every text, list and control of the page is native. */
    void draw (gpu::SceneBuilder& sb) const
    {
        if (hostBackground())
            coverRootMarkers (sb);
        else if (nativePowerVisible() || nativeControlsActive())
        {
            const auto& look = ui::theme::L();
            ui::Pen p (sb, true, false);
            ui::outsideNativeCells ({ 0, kTabY, w_, kTabH }, nativeApertures (true), [&] (ui::Rect r)
            {
                ui::Cell cell (sb, r, 0);
                p.paintY2 (kTabY, kTabY + kTabH, look.bg0, look.bg1, 255);
                p.rect (r, p.c (look.bg1, 255));
                p.paintOff();
            });
        }
        else if (pageTop_ == 0 || pageTop_ == kPagePz)
            page::ground (sb);
        if (pageTop_ == kPageMods)
        {
            mods_.draw (sb);
            return;
        }
        if (pageTop_ == kPagePz)
        {
            pzEditor_.draw (sb);
            if (nativePzToolbar())
            {
                for (const auto area : pzEditor_.toolbarRects())
                    ui::clearNativeCell (sb, area);
                for (const auto area : pzEditor_.labelRects())
                    ui::clearNativeCell (sb, area);
            }
            return;
        }
        if (pageTop_ == kPageTargets)
        {
            targets_.draw (sb);
            return;
        }
        drawFilterPage (sb);
        if (! curveView())
        {
            if (displayHot_)
                display_.draw (sb, false, ui::FilterDisplay::Part::Data);
            display_.drawLive (sb);
        }
        if (pageTop_ == 0 && pzButtonShown_)
        {
            if (nativePzOpen())
            {
                const auto r = pzOpen_.rect();
                const gpu::ScopedClip clip (sb, r.x, r.y, r.right(), r.bottom());
                if (clip)
                    sb.clear (0u);
            }
        }
        if (curveView())
        {
            const ui::ScalarCurveEditor& ed = curveUi().screen;
            ed.draw (sb);
            if (pageTop_ == 0)
                ed.drawLive (sb);   // the live marker of the last note: the animated layer, nothing cached repaints with it
        }
    }

    bool covers (int x, int y) const noexcept
    {
        if (listShown())
            return false;   // the native list cells fill the tab
        if ((pageTop_ == kPageTargets && targets_.nativeHit (x, y))
            || (pageTop_ == kPageMods && mods_.nativeHit (x, y)))
            return false;
        if (nativePzToolbar())
            for (const auto& area : pzEditor_.toolbarRects())
                if (area.contains (x, y))
                    return false;
        for (const auto& area : nativeApertures())
            if (area.contains (x, y))
                return false;
        return ui::Rect { 0, kTabY, w_, kTabH }.contains (x, y);
    }

    bool touch (const TouchEvent& ev, UiStack& stack, IInstanceView& inst, double nowMs)
    {
        nowMs_ = nowMs;
        const int x = ev.x, y = ev.y;
        if (ev.kind == TouchEvent::Down)
        {
            bool rowSelected = false;
            if (pageTop_ == kPageMods ? uibind::nativeRowTouch (mods_, x, y, rowSelected)
                                      : pageTop_ == kPageTargets && uibind::nativeRowTouch (targets_, x, y, rowSelected))
            {
                dropGesture();
                if (rowSelected)
                    publishQGroup (inst);
                return false;
            }
            blockedNativeSlot_ = -1;
            gesture_ = nullptr;
            gestureDown_ = false;
            ui::Component* top = topComponent (x, y);
            if (! covers (x, y))
            {
                observeNativeTouch (x, y, nowMs);
                return false;
            }
            if (! top)
            {
                if (pageTop_ == kPageTargets || pageTop_ == kPageMods)
                {
                    // a touch on a row of the page makes it the active row (the Q group of the page); the cells themselves are the skin's
                    uibind::selectRowAt (pageTop_ == kPageMods ? mods_ : targets_, x, y);
                    publishQGroup (inst);
                    return true;
                }
                return false;
            }
            gesture_ = top;
            gestureDown_ = true;
            dispatch (top->touchDown (x, y, nowMs), stack, inst);
            handlePending (stack, inst);
            return true;
        }

        if (nativeTouchSlot_ >= 0 || blockedNativeSlot_ >= 0)
        {
            if (ev.kind == TouchEvent::Up)
            {
                float stale;
                if (blockedNativeSlot_ >= 0)
                    inst.takeNativeFilterSlot (blockedNativeSlot_, {}, stale);
                nativeTouchSlot_ = blockedNativeSlot_ = nativeModControl_ = -1;
            }
            else if (std::abs (x - nativeTouchX_) + std::abs (y - nativeTouchY_) > 6)
                nativeModControl_ = -1;
            return false;
        }
        if (! gesture_ || ! gestureDown_)
            return false;
        if (ev.kind == TouchEvent::Move)
        {
            dispatch (gesture_->touchMove (x, y), stack, inst);
            handlePending (stack, inst);
        }
        else
        {
            dispatch (gesture_->touchUp (x, y), stack, inst);
            gestureDown_ = false;
            gesture_ = nullptr;
        }
        return true;
    }

    void tick (double nowMs, UiStack& stack, IInstanceView& inst)
    {
        nowMs_ = nowMs;
        if (curveView() && pageTop_ == 0)
            curveUi().tick (inst, nowMs);   // the long press of the canvas, the throttled write that was left over
        if (gesture_ && gestureDown_)
            dispatch (gesture_->tick (nowMs), stack, inst);
        if (nativeTouchSlot_ >= 0 && nativeModControl_ >= 0 && nativeControlsActive() && nowMs - nativeTouchAt_ >= 500.0)
        {
            if (powerOn_)
            {
                blockedNativeSlot_ = nativeTouchSlot_;
                handle (ui::Change::modsRequest (nativeModControl_), stack, inst);
                hideNativeControls (inst);
            }
            nativeModControl_ = -1;
        }
        drainCurveRequests (stack, inst);
    }

    /** The hardware knob `slot` (0 .. 3) of the active group turned by `delta`: the dial / switch / choice of the member, as the group's row says (nothing while the filter is off; ROUTING while any filter is on). */
    void turnQ (int slot, double delta, UiStack& stack, IInstanceView& inst)
    {
        if (pageTop_ == kPagePz)
            return;
        if (pageTop_ == kPageMods || pageTop_ == kPageTargets)
        {
            // the three cells of the active row: depth, polarity, on / off
            ModRowsPage& pg = pageTop_ == kPageMods ? mods_ : targets_;
            const ModRow* rows = pageTop_ == kPageMods ? modRows_ : targetRows_;
            const int row = pg.activeRow();
            if (row < 0 || slot < 0 || slot > 2 || rows[row].slot < 0)
                return;
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (rows[row].slot);
            if (slot == 0)
            {
                const double cur = uibind::normOf (sp.amount, inst.param (sp.amount));
                const double next = binding::turnNorm (cur, delta);
                if (std::fabs (next - cur) >= 1.0e-12)
                    handle (ui::Change::normalised (pageTop_ == kPageMods ? kModsRow + 4 * row : kTargetsRow + 4 * row, next), stack, inst);
            }
            else
            {
                const int id = (pageTop_ == kPageMods ? kModsRow : kTargetsRow) + 4 * row + slot;
                const int p = slot == 1 ? sp.bipolar : sp.bypass;
                const bool on = slot == 1 ? inst.param (p) >= 0.5f : inst.param (p) < 0.5f;   // the shown state (the switch says ON: the opposite of bypassed)
                const bool next = delta > 0.0;
                if (next != on)
                    handle (ui::Change::indexed (id, next ? 1 : 0, next ? 1.0 : 0.0), stack, inst);
            }
        }
        else if (curveView())
        {
            ScalarCurveUi& cu = curveUi();
            const int g = cu.screen.activeGroup();
            if (g >= 0 && g < ui::ScalarCurveEditor::kMaxGroups)
                cu.handle (cu.screen.groups[g].turn (slot, delta), inst, nowMs_);
            drainCurveRequests (stack, inst);
        }
        else
            turnMember (activeGroup_, slot, delta, inst);
    }

    /** The mouse wheel at (x, y) (UI pixels, `notches` positive away from the user): the display or the editor under the pointer takes it as steps of its own. false: nothing of this page lies there, or a finger is down on it. */
    bool wheel (int x, int y, int notches, UiStack& stack, IInstanceView& inst, double nowMs)
    {
        ui::Component* top = topComponent (x, y);
        if (gestureDown_ || ! top || ! covers (x, y))
            return false;
        ui::Change ch;
        if (! top->wheelOver (x, y, notches, ch))
            return false;
        nowMs_ = nowMs;
        if (top == &curveUi().screen && curveView())
        {
            curveUi().handle (ch, inst, nowMs);
            drainCurveRequests (stack, inst);
        }
        else
            handle (ch, stack, inst);
        return true;
    }

    bool fingerDown() const noexcept { return gestureDown_ || nativeTouchSlot_ >= 0; }

    void dropGesture() noexcept
    {
        if (gesture_ != nullptr)
            gesture_->touchUp (-1, -1);
        gesture_ = nullptr;
        gestureDown_ = false;
        nativeTouchSlot_ = nativeModControl_ = -1;
    }
    /** Another element's page was open: the Q group is published again at the next update. */
    void forgetQGroup() noexcept { qSlots_.forget(); }

    const FilterGeometry& geometry() const noexcept { return geo_; }
    ModRowsPage& modsPage() noexcept { return mods_; }
    ModRowsPage& targetsPage() noexcept { return targets_; }
    ui::FilterDisplay& display() noexcept { return display_; }
    const CurveSource* curve (int filter) const noexcept { return filter == 2 ? curve2_.get() : curve1_.get(); }
    int paramOf (int id, int filter) const noexcept { return paramForId (id, filter); }
    bool formantMode() const noexcept { return geo_.formantMode(); }
    bool combMode() const noexcept { return geo_.combMode(); }
    int activeGroup() const noexcept { return activeGroup_; }
    /** The member of Q group g at slot k (a nativeui::FilterSlot; -1: none): the Formant model has FORMANT [X, Y, TRANSPOSE, SPREAD] and MAIN [RESONANCE, MIX] in place of MAIN and TRACK; the Comb model has COMB in the fourth place of TRACK and BLEND in the first place of OUT. */
    int qMember (int g, int k) const noexcept
    {
        int s = kQ.row (g, k);
        if (geo_.formantMode() && g < 2)
        {
            static constexpr int kFormant[2][4] = { { nativeui::FilterFormantX, nativeui::FilterFormantY, nativeui::FilterFormantTranspose, nativeui::FilterFormantSpread },
                                                    { nativeui::FilterFormantResonance, nativeui::FilterMix, -1, -1 } };
            return k >= 0 && k < 4 ? kFormant[g][k] : -1;
        }
        if (geo_.combMode())
        {
            if (g == 1 && k == 3)
                s = nativeui::FilterCombOffset;
            else if (g == 2 && k == 0)
                s = nativeui::FilterBlend;
        }
        return s;
    }
    void closeOwnedList (UiStack& stack, IInstanceView& inst)
    {
        listCells_.hide (inst);
        if (addList_.picking)
            addList_.close();
        else if (pageTop_ == kPageDest)
        {
            stack.back();
            syncPages (stack);
        }
    }

private:

    void coverRootMarkers (gpu::SceneBuilder& sb) const noexcept
    {
        const char* const viewName = view_ == kViewF2 ? "filter2"
            : view_ == kViewNote ? "filternote"
            : view_ == kViewVelo ? "filtervelo"
            : "filter1";
        drawNativeMarkerCovers (sb, viewName);
    }

    bool nativePzOpen() const noexcept { return pzButtonShown_ && powerOn_ && nativeControlsActive(); }
    bool nativePzToolbar() const noexcept
    {
        return pzToolbarSupported_ && hasNativePower() && pageTop_ == kPagePz && pzOwner_ != nullptr
            && w_ == page::kW && h_ == page::kH;
    }

    int pzToolbarAvailability() const noexcept
    {
        namespace pz = nativeui::pz;
        const bool remove = pzEditor_.remove.enabled(), apply = pzEditor_.apply.enabled();
        return remove ? (apply ? pz::Both : pz::RemoveOnly) : (apply ? pz::ApplyOnly : pz::None);
    }

    void takeNativePzToolbar (IInstanceView& inst, UiStack& stack)
    {
        namespace pz = nativeui::pz;
        int action;
        if (! inst.takeNativePzAction (pzFilter_, action))
            return;
        constexpr int ids[] {0, kPzBack, kPzReset, kPzRemove, kPzApply};
        if (action < pz::Back || action > pz::Apply || (action == pz::Remove && ! pzEditor_.remove.enabled())
            || (action == pz::Apply && ! pzEditor_.apply.enabled()))
            return;
        dropGesture();
        handlePz (ids[action], stack, inst);
    }

    bool nativePowerVisible() const noexcept { return nativeViewFrame() == 1 || nativeViewFrame() == 2; }
    bool nativeControlsActive() const noexcept { return nativeViewFrame() != 0; }


    void hideNativeControls (IInstanceView& inst) noexcept
    {
        inst.setNativeFilterControls (0, nullptr, nullptr, nullptr);
    }

    // ---- which native cells exist (the slots of the filter part, nativeui::FilterPower .. FilterStyle)
    bool hasNativeGeometry (int slot) const noexcept
    {
        using namespace nativeui;
        if (curveView())
            return false;
        switch (slot)
        {
            case FilterCutoff: case FilterResonance: case FilterDrive: case FilterKeytrack: case FilterEnv1: case FilterVar: case FilterBlend:
                return ! geo_.formantMode();   // the Formant model reads none of them (its filter has no cutoff, RESO, DRIVE, key tracking, ENV 1 or BLEND): hidden
            case FilterClean: return ! geo_.formantMode() && ! geo_.combMode();
            case FilterCombOffset: return geo_.combMode();
            case FilterFormantX: case FilterFormantY: case FilterFormantTranspose: case FilterFormantSpread:
                return geo_.formantMode();
            case FilterFormantResonance: return geo_.formantMode();
            default: return true;
        }
    }
    bool hasNativeControl (int slot) const noexcept
    {
        return hasNativeGeometry (slot) && (slot != nativeui::FilterStyle || styleCount_ > 1)
            && (slot == nativeui::FilterPower || (slot == nativeui::FilterRouting ? anyOn_ : powerOn_));
    }
    std::array<ui::Rect, nativeui::FilterPoint> nativeRects (bool includePassive = false) const noexcept
    {
        std::array<ui::Rect, nativeui::FilterPoint> out {};
        for (int slot = 0; slot < nativeui::FilterPoint; ++slot)
            if (slot != nativeui::FilterRouting && (includePassive ? hasNativeGeometry (slot) : hasNativeControl (slot)))
                out[slot] = geo_.cell (slot);
        return out;
    }
    ui::Rect nativeSingleStyleRect() const noexcept
    {
        return ! curveView() && powerOn_ && styleCount_ == 1 ? geo_.cell (nativeui::FilterStyle) : ui::Rect {};
    }
    ui::Rect nativeOutReadoutRect() const noexcept
    {
        return ! curveView() ? geo_.outReadout() : ui::Rect {};
    }
    void setActiveGroup (int g) noexcept { activeGroup_ = g >= 0 && g < kGroups ? g : -1; }

    void observeNativeTouch (int x, int y, double nowMs) noexcept
    {
        using namespace nativeui;
        nativeTouchSlot_ = nativeModControl_ = -1;
        if (! nativeControlsActive())
            return;
        nativeTouchX_ = x;
        nativeTouchY_ = y;
        nativeTouchAt_ = nowMs;
        if (curveView())
        {
            const auto areas = curveUi().screen.nativeRects();
            for (int s = 0; s < ui::ScalarCurveEditor::kNativeFields; ++s)
                if (areas[s].contains (x, y))
                {
                    nativeTouchSlot_ = FilterPoint + s;
                    curveUi().screen.setActiveGroup (s < 4 ? 0 : 1);
                    return;
                }
            if (curveView())
                return;
        }
        const auto areas = nativeRects();
        for (int s = 0; s < FilterPoint; ++s)
            if (areas[s].contains (x, y))
            {
                nativeTouchSlot_ = s == FilterModel || s == FilterStyle ? -1 : s;
                if (s != FilterPower && s != FilterClean && s != FilterModel && s != FilterStyle && s != FilterRouting && s != FilterEnv1)
                    nativeModControl_ = idOfSlot (s);
                for (int group = 0; group < kGroups; ++group)
                    for (int knob = 0; knob < binding::QTable<kGroups>::kSlots; ++knob)
                        if (qMember (group, knob) == s)
                        {
                            setActiveGroup (group);
                        }
                break;
            }
    }

    std::array<ui::Rect, nativeui::FilterSlots + 20> nativeApertures (bool includeReadouts = false) const noexcept
    {
        std::array<ui::Rect, nativeui::FilterSlots + 20> out {};
        if (nativeControlsActive())
        {
            int idx = 0;
            out[idx++] = geo_.view();
            if (! curveView())
                out[idx++] = geo_.both();
            if (! curveView())
            {
                const auto areas = nativeRects (includeReadouts);
                for (const auto& r : areas)
                    if (! r.empty() && idx < static_cast<int> (out.size()))
                        out[idx++] = r;
                if (nativePzOpen() && idx < static_cast<int> (out.size()))
                    out[idx++] = pzOpen_.rect();
                if (includeReadouts)
                {
                    if (idx < static_cast<int> (out.size())) out[idx++] = nativeOutReadoutRect();
                    if (idx < static_cast<int> (out.size())) out[idx++] = nativeSingleStyleRect();
                }
            }
            if (curveView())
            {
                const auto& editor = curveUi().screen;
                const auto areas = editor.nativeRects();
                for (const auto& r : areas)
                    if (! r.empty() && idx < static_cast<int> (out.size()))
                        out[idx++] = r;
                if (includeReadouts && idx < static_cast<int> (out.size()))
                    out[idx++] = editor.nativeGlideRect();
            }
        }
        else if (nativePowerVisible())
            out[0] = geo_.cell (nativeui::FilterPower);
        return out;
    }


    nativeui::FxCell nativeCell (int slot, IInstanceView& inst) const noexcept
    {
        using namespace nativeui;
        if (slot == FilterAction)
            return FxCell { 0, 0, kFxDial };
        if (slot >= FilterPoint && slot <= FilterLegato)
        {
            if (! curveView())
                return {};
            if (slot == FilterLegato)
            {
                const int target = curveUi().legatoParam();
                return { target, target, kFxToggle };
            }
            // The picker leaf must still address this curve and, for point edits, the selected point.
            if (slot <= FilterGridY)
            {
                const auto& canvas = curveUi().screen.canvas;
                const int target = scalarSel_ * ui::scurve::kMaxPoints + canvas.model.n;
                const int selection = slot >= FilterX && slot <= FilterCurve ? canvas.state.selected + 1 : 0;
                return { target, selection, kFxDial };
            }
            return { 0, 0, kFxDial };
        }
        if (slot < FilterPoint && ! curveView() && (hasNativeControl (slot) || (slot == FilterStyle && styleCount_ == 1)))
        {
            const bool selOn = isSelectedFilterOn (inst);
            const bool allow = slot == FilterPower
                || (slot == FilterRouting ? anyFilterOn (inst) : selOn);
            if (! allow)
                return {};
            const int target = params_[editFilter_ - 1][slot];
            const bool toggle = slot == FilterPower || slot == FilterEnv1 || slot == FilterClean;
            int kind = toggle ? kFxToggle : kFxDial;
            if (slot == FilterModel)
                kind = kFxFirstDomain + kFxModel;
            else if (slot == FilterStyle)
            {
                const int model = paramForId (kModel, editFilter_);
                kind = kFxFirstDomain + kFxStyleBase + static_cast<int> (std::lround (inst.param (model)));
            }
            return { target, target, kind };
        }
        return {};
    }

    void nativeAction (int action, IInstanceView& inst, UiStack& stack)
    {
        using namespace nativeui;
        if (action == FilterF1 || action == FilterF2 || action == FilterNote || action == FilterVelo)
            return;   // the hardware sub-tab names the state of the page: no view choice, no split, no expand
        if (action == FilterBoth && dualAvailable())
            handle (ui::Change::indexed (kBoth, ! dual_, 0.0), stack, inst);
        else if (action == FilterEditPz && ! curveView())
            handlePz (kPzOpen, stack, inst);
        else if (curveView() && action >= FilterInit && action <= FilterTargets)
        {
            using Editor = ui::ScalarCurveEditor;
            const int ids[] = { Editor::kIdInit, Editor::kIdUndo, Editor::kIdDelete, Editor::kIdTargets };
            curveUi().handle (ui::Change::request (ids[action - FilterInit]), inst, nowMs_);
            drainCurveRequests (stack, inst);
        }
    }

    void updateNativeControls (IInstanceView& inst, UiStack& stack)
    {
        using namespace nativeui;
        bool active = nativeControlsActive();
        if (! active)
        {
            hideNativeControls (inst);
            return;
        }

        const int modelParam = ! curveView() ? paramForId (kModel, editFilter_) : -1;
        const int model = modelParam >= 0 ? static_cast<int> (std::lround (inst.param (modelParam))) : -1;
        const bool on = ! curveView() && isSelectedFilterOn (inst);
        const bool anyOn = ! curveView() && anyFilterOn (inst);
        if (view_ != nativeLastView_ || scalarSel_ != nativeLastScalar_
            || model != nativeLastModel_ || on != nativeLastOn_ || anyOn != nativeLastAnyOn_)
        {
            if (nativeTouchSlot_ >= 0)
                blockedNativeSlot_ = nativeTouchSlot_;
            hideNativeControls (inst);
            nativeLastView_ = view_;
            nativeLastScalar_ = scalarSel_;
            nativeLastModel_ = model;
            nativeLastOn_ = on;
            nativeLastAnyOn_ = anyOn;
        }
        float value;
        if (inst.takeNativeFilterSlot (FilterAction, nativeCell (FilterAction, inst), value))
        {
            const int beforeV = view_, beforeS = scalarSel_;
            nativeAction (static_cast<int> (std::lround (value * FilterLastAction)), inst, stack);
            active = nativeControlsActive();
            if (view_ != beforeV || scalarSel_ != beforeS || ! active)
            {
                hideNativeControls (inst);
                return;
            }
        }
        const bool powerBefore = powerOn_;
        for (int slot = 0; slot < FilterAction; ++slot)
        {
            if (slot == blockedNativeSlot_)
            {
                inst.takeNativeFilterSlot (slot, {}, value);
                continue;
            }
            const auto cell = nativeCell (slot, inst);
            if (cell.target < 0 || ! inst.takeNativeFilterSlot (slot, cell, value))
                continue;
            if (slot >= FilterPoint && slot <= FilterGridY)
            {
                using Editor = ui::ScalarCurveEditor;
                constexpr int ids[] { Editor::kIdPoint, Editor::kIdX, Editor::kIdY, Editor::kIdCurve, Editor::kIdGridX, Editor::kIdGridY };
                const int field = slot - FilterPoint;
                const auto domain = ui::scurve::kNumericDomains[field];
                const float plain = domain.min + value * (domain.max - domain.min);
                const float stepped = domain.min + std::round ((plain - domain.min) / domain.step) * domain.step;
                curveUi().handle (ui::Change::indexed (ids[field], 0, stepped), inst, nowMs_);
            }
            else if (slot == FilterSnap)
                curveUi().applyVirtual (slot - FilterPoint, value, inst, nowMs_);
            else if (slot == FilterModel)
            {
                const auto& source = info (cell.source);
                const int newModel = static_cast<int> (std::lround (synthyboy::fromNormalised (source, value)));
                if (newModel != static_cast<int> (std::lround (inst.param (cell.target))))
                {
                    writeChoice (inst, cell.target, newModel);
                    pullControls (inst);
                    nativeLastModel_ = newModel;
                }
            }
            else
            {
                const float norm = slot == FilterStyle ? fxEngineValue (cell, value) : value;
                if (std::fabs (uibind::normOf (cell.target, inst.param (cell.target)) - norm) > 1.0e-6f)
                    uibind::writeNorm (inst, cell.target, norm);
            }
        }
        if (! curveView() && powerBefore != isSelectedFilterOn (inst))
        {
            pullControls (inst);
            nativeLastOn_ = powerOn_;
            nativeLastAnyOn_ = anyOn_;
        }
        FxCell cells[FilterSlots];
        float values[kFilterCurveStateValues] {};
        for (int slot = 0; slot < FilterSlots; ++slot)
            cells[slot] = nativeCell (slot, inst);
        if (curveView())
        {
            const auto& ed = curveUi().screen;
            const float plain[] = { static_cast<float> (ed.point.state.value), static_cast<float> (ed.xField.state.value),
                static_cast<float> (ed.yField.state.value), static_cast<float> (ed.curveField.state.value), static_cast<float> (ed.gridX.state.value),
                static_cast<float> (ed.gridY.state.value), ed.snap.state.on ? 1.0f : 0.0f };
            for (int i = 0; i <= FilterGridY - FilterPoint; ++i)
            {
                const auto domain = ui::scurve::kNumericDomains[i];
                values[i] = (plain[i] - domain.min) / (domain.max - domain.min);
            }
            values[FilterSnap - FilterPoint] = plain[FilterSnap - FilterPoint];
            std::copy (plain, plain + kFilterCurveFields, values + kFilterCurveFields);
            const auto& model = ed.canvas.model;
            const int point = ed.canvas.state.selected;
            values[kFilterCurvePointCount] = static_cast<float> (model.n);
            if (point > 0 && point + 1 < model.n)
            {
                values[kFilterCurveXMin] = std::ceil ((model.p[point - 1].x + ui::scurve::kMinGap) * ui::scurve::kKeys);
                values[kFilterCurveXMax] = std::floor ((model.p[point + 1].x - ui::scurve::kMinGap) * ui::scurve::kKeys);
            }
            else
                values[kFilterCurveXMin] = values[kFilterCurveXMax] = plain[FilterX - FilterPoint];
        }
        int indicators[kFilterIndicators] {};
        indicators[0] = (isDual() ? 1 : 0) | ((! curveView() && powerOn_) ? 2 : 0)
            | (dualAvailable() ? kFilterDualAvailableBit : 0);
        inst.setNativeFilterControls (nativeViewFrame(), cells, values, indicators);
    }
    static const synthyboy::ParamInfo& info (int idx) noexcept { return uibind::info (idx); }


    bool isSelectedFilterOn (const IInstanceView& inst) const noexcept
    {
        const int p = paramForId (kPower, editFilter_);
        return p >= 0 && inst.param (p) >= 0.5f;
    }

    bool anyFilterOn (const IInstanceView& inst) const noexcept
    {
        const int p1 = paramForId (kPower, 1), p2 = paramForId (kPower, 2);
        return (p1 >= 0 && inst.param (p1) >= 0.5f) || (p2 >= 0 && inst.param (p2) >= 0.5f);
    }

    /** The display follows the geometry (the page of a curve view has none). */
    void syncDisplayGeometry()
    {
        if (geo_.curveView())
            display_.place ({});
        else
            display_.placeGraph (geo_.displayRect(), ui::Rect {}, ui::Rect {});   // the power switch is in the header row, not in the display
    }

    void syncLayoutMode()
    {
        const int fv = curveView() ? (scalarSel_ == 0 ? kViewNote : kViewVelo) : filterSel_;
        geo_.setCurveView (fv >= kViewNote);
        syncDisplayGeometry();
        for (ScalarCurveUi& c : curve_)
        {
            c.screen.setCompact (false);
            c.screen.setOwnQFrames (true);
            c.screen.place (geo_.bodyRect());
        }
        view_ = fv;
    }


    void adoptState (int f, int s, bool curve)
    {
        f = std::clamp (f, 0, 1);
        s = std::clamp (s, 0, 1);
        const bool changed = (f != filterSel_ || s != scalarSel_ || curve != curveMode_ || ! started_);
        if (changed)
        {
            started_ = true;
            if (gesture_ != nullptr && (curve != curveMode_ || s != scalarSel_))
                dropGesture();
            qSlots_.forget();
            filterSel_ = f;
            scalarSel_ = s;
            curveMode_ = curve;
            editFilter_ = filterSel_ + 1;
            modsDirty_ = true;
            syncLayoutMode();
        }
        else
        {
            editFilter_ = filterSel_ + 1;
        }
    }


    void assignIds()
    {
        pzOpen_.setId (kPzOpen);
        pzEditor_.back.setId (kPzBack);
        pzEditor_.reset.setId (kPzReset);
        pzEditor_.remove.setId (kPzRemove);
        pzEditor_.apply.setId (kPzApply);
        pzEditor_.canvas.setId (kPzCanvas);
        display_.assignIds (kDisplayCutoff, kDisplayReso, kDisplayFormant, kDisplayFormantY);
        mods_.back.setId (kModsBack);
        mods_.page.setId (kModsPage);
        mods_.add.setId (kModsAdd);
        targets_.back.setId (kTargetsBack);
        targets_.page.setId (kTargetsPage);
        targets_.add.setId (kTargetsAdd);
        for (int r = 0; r < ModRowsPage::kPerPage; ++r)
        {
            mods_.setRowIds (r, kModsRow + 4 * r, kModsRow + 4 * r + 1, kModsRow + 4 * r + 2, kModsRow + 4 * r + 3);
            targets_.setRowIds (r, kTargetsRow + 4 * r, kTargetsRow + 4 * r + 1, kTargetsRow + 4 * r + 2, kTargetsRow + 4 * r + 3);
        }
    }

    /** The engine parameter behind a control id of filter `filterNum` (1 or 2; -1: none). */
    int paramForId (int id, int filterNum) const noexcept
    {
        const int s = slotOfId (id);
        return s >= 0 && filterNum >= 1 && filterNum <= 2 ? params_[filterNum - 1][s] : -1;
    }

    /** The part a touch at (x, y) starts on: a list above the tab, the PZ editor, in the NOTE / VELO states the editor under the top bar, else the response display (every other control is a native cell). */
    ui::Component* topComponent (int x, int y) noexcept
    {
        if (pageTop_ == kPageMods || pageTop_ == kPageTargets || pageTop_ == kPageDest) return nullptr;
        if (pageTop_ == kPagePz) return &pzEditor_;
        if (curveView() && curveUi().screen.rect().contains (x, y))
            return &curveUi().screen;
        if (curveView() && y >= geo_.bodyRect().y)
            return &curveUi().screen;
        return curveView() ? nullptr : &display_;
    }
    bool gestureOnCurve() noexcept { return curveView() && pageTop_ == 0 && gesture_ == &curveUi().screen; }


    void syncPages (const UiStack& stack)
    {
        const int top = stack.depth() > 1 ? stack.top() : 0;
        if (top != pageTop_ && gesture_ != nullptr)
            dropGesture();
        pageTop_ = top;
    }

    /** A change of the part that holds the finger: of the editor (NOTE / VELO) or of the page. */
    void dispatch (ui::Change c, UiStack& stack, IInstanceView& inst)
    {
        if (! c)
            return;
        if (gestureOnCurve())
        {
            curveUi().handle (c, inst, nowMs_);
            drainCurveRequests (stack, inst);
            return;
        }
        handle (c, stack, inst);
    }
    void drainCurveRequests (UiStack& stack, IInstanceView& inst)
    {
        openTargetsIfAsked (stack, inst);
    }
    /** TARGETS of the editor was tapped: the targets page of the source (23 velocity, 24 note) opens. */
    void openTargetsIfAsked (UiStack& stack, IInstanceView& inst)
    {
        for (ScalarCurveUi& cu : curve_)
            if (cu.targetsRequested)
            {
                cu.targetsRequested = false;
                if (curveView() && pageTop_ == 0)
                {
                    targetsPageIndex_ = 0;
                    stack.openDetail (kPageTargets);
                    syncPages (stack);
                    loadTargets (inst, true);
                }
            }
    }

    /** The second change of a touch on the display (the finger's Y: resonance or formant Y). */
    void handlePending (UiStack& stack, IInstanceView& inst)
    {
        ui::Change extra;
        while (gesture_ == &display_ && display_.takePending (extra))
            handle (extra, stack, inst);
    }

    bool isPzModel (const IInstanceView& inst) const noexcept
    {
        return ! curveView() && inst.param (paramForId (kModel, editFilter_)) == kModelPz;
    }

    bool pzPowered (const IInstanceView& inst) const noexcept
    {
        return inst.param (paramForId (kPower, editFilter_)) >= 0.5f;
    }

    bool pzTargetAvailable (const IInstanceView& inst) const noexcept
    {
        return pzOwner_ == &inst && pzFilter_ == editFilter_ && isPzModel (inst) && pzPowered (inst);
    }

    void reloadPz (IInstanceView& inst)
    {
        pzGeneration_ = inst.stateGeneration();
        const std::vector<ui::PzCurveCanvas::Point>* points = nullptr;
        const auto content = inst.content();
        if (content != nullptr)
            for (const auto& curve : content->filterCurves)
                if (curve.filter == (pzFilter_ == 2 ? "filter2" : "filter1"))
                {
                    points = &curve.points;
                    break;
                }
        pzEditor_.showFilter (pzFilter_, points);
    }

    void closePz (UiStack& stack)
    {
        pzOwner_ = nullptr;
        stack.back();
        syncPages (stack);
    }

    void handlePz (int id, UiStack& stack, IInstanceView& inst)
    {
        if (id == kPzOpen)
        {
            if (pageTop_ != 0 || ! isPzModel (inst) || ! pzPowered (inst) || ! stack.openDetail (kPagePz))
                return;
            pzOwner_ = &inst;
            pzFilter_ = editFilter_;
            reloadPz (inst);
            syncPages (stack);
            hideNativeControls (inst);
            return;
        }
        if (pageTop_ != kPagePz)
            return;
        if (id == kPzBack || ! pzTargetAvailable (inst))
        {
            closePz (stack);
            return;
        }
        if (pzGeneration_ != inst.stateGeneration())
        {
            // A release may be delivered before the first update of the new preset.
            // Discard the previous draft and the action that targeted it.
            dropGesture();
            reloadPz (inst);
            return;
        }
        if (id == kPzApply)
        {
            if (pzEditor_.apply.enabled())
                inst.setFilterCurve (pzFilter_, pzEditor_.canvas.points(), pzGeneration_);
            closePz (stack);
            return;
        }
        if (id == kPzReset)
            pzEditor_.canvas.reset();
        if (id == kPzRemove)
            pzEditor_.canvas.removeSelected();
        pzEditor_.refresh();
    }

    void handle (ui::Change c, UiStack& stack, IInstanceView& inst)
    {
        if (! c)
            return;
        using K = ui::ChangeKind;
        if (c.kind == K::Request && c.id >= kPzOpen && c.id <= kPzCanvas)
        {
            handlePz (c.id, stack, inst);
            return;
        }

        // a long press on a control asks for its modulations
        if (c.kind == K::ModsRequest)
        {
            if (! isSelectedFilterOn (inst))
                return;
            const int p = paramForId (c.id, editFilter_);
            if (p >= 0)
            {
                modsCtx_.param = p;
                modsTitle_ = c.id;
                modsCtx_.begin (inst.stateGeneration());
                modsFilterModel_ = static_cast<int> (std::lround (inst.param (paramForId (kModel, editFilter_))));
                addList_.close();
                modsDirty_ = true;
                loadMods (inst);
                stack.openDetail (kPageMods);
                syncPages (stack);
            }
            return;
        }
        if (c.kind == K::AddRequest)
        {
            addModulation (inst, c.index);
            return;
        }
        if (targetsRowCommand (c, inst) || modsRowCommand (c, inst))
            return;
        if (c.kind == K::Depth)
        {
            if (! isSelectedFilterOn (inst))
                return;
            const int p = activeParamOfControl (c.id);
            const int slot = p >= 0 ? uibind::slotOf (inst, p, c.index) : -1;
            if (slot >= 0)
                uibind::writeNorm (inst, synthyboy::modSlotParams (slot).amount, (c.value + 1.0) * 0.5);
            modsDirty_ = true;
            return;
        }
        if (c.id == kModsPage && c.kind == K::Index && modsContextValid (inst))
        {
            modsCtx_.pageIndex = c.index;
            loadMods (inst);
            return;
        }
        if (c.id == kTargetsPage && c.kind == K::Index)
        {
            targetsPageIndex_ = c.index;
            loadTargets (inst, true);
            return;
        }

        // navigation requests
        if (c.kind == K::Request)
        {
            switch (c.id)
            {
                case kModsBack:
                    if (addList_.picking)
                        addList_.close();
                    else
                        stack.back();
                    break;
                case kModsAdd:
                    if (modsContextValid (inst))
                        addList_.openSources (listCells_, selectedSource_);
                    break;
                case kDestBackdrop:
                    if (addList_.picking)
                    {
                        addList_.close();
                        break;
                    }
                    stack.back();
                    break;
                case kTargetsBack: stack.back(); break;
                case kTargetsAdd: openDestList (stack); break;
                case kDestHeader: addList_.leaveGroup (listCells_); break;
                default: break;
            }
            syncPages (stack);
            return;
        }

        // the list that picks a new target of NOTE / VELO: the groups of the destinations, then the parameters of a group
        if (c.id == kDestList && c.kind == K::Index)
        {
            addList_.choose (listCells_, c.index, [&] (int source) { addModulation (inst, source); }, [&] (int destChoice) { addTarget (inst, destChoice); });
            return;
        }

        // F1+F2: a view only (the curves of both filters and the resultant): nothing is written
        if (c.id == kBoth && c.kind == K::Index)
        {
            dual_ = dualAvailable() && c.index != 0;
            return;
        }

        // a choice of the list popup


        // the finger on the display: its X and Y come as two changes (ui::FilterDisplay: the cutoff on the log axis and the resonance, or the formant X and Y). In the dual view `index` is the filter whose handle the finger holds.
        if (c.id >= kDisplayCutoff && c.id <= kDisplayFormantY && c.kind == K::Value)
        {
            const bool cutoffOrReso = c.id == kDisplayCutoff || c.id == kDisplayReso;
            const int targetFilter = cutoffOrReso && isDual() && (c.index == 1 || c.index == 2) ? c.index : editFilter_;
            const int targetOn = paramForId (kPower, targetFilter);
            if (targetOn < 0 || inst.param (targetOn) < 0.5f)
                return;
            const int pd = paramForId (c.id, targetFilter);
            if (pd >= 0)
            {
                if (c.id == kDisplayCutoff)
                    uibind::writeNorm (inst, pd, static_cast<float> (uibind::normOf (pd, static_cast<float> (ui::FilterDisplay::hzOfNorm (c.value)))));
                else
                    uibind::writeNorm (inst, pd, static_cast<float> (c.value));
            }
            return;
        }

        if (c.id == kRouting)
        {
            if (! anyFilterOn (inst))
                return;
        }
        else if (c.id != kPower && ! isSelectedFilterOn (inst))
        {
            return;
        }

        const int p = paramForId (c.id, editFilter_);
        if (p < 0)
            return;
        if (c.kind == K::Value)
            uibind::writeNorm (inst, p, c.value);
        else if (c.kind == K::Index)
            writeChoice (inst, p, c.index);
    }

    /** Both the stepper arrows and the list change the model and limit its style in the same edit. */
    void writeChoice (IInstanceView& inst, int param, int choice)
    {
        uibind::writePlain (inst, param, choice);
        if (param != paramForId (kModel, editFilter_))
            return;
        const int count = synthyboy::filters::filterModelStyleCount (choice);
        const int style = paramForId (kStyle, editFilter_);
        if (style >= 0 && count > 0 && std::lround (inst.param (style)) >= count)
            uibind::writePlain (inst, style, count - 1);
    }

    /** The parameter of a control of the page (a dial, a choice, a switch). */
    int activeParamOfControl (int id) const noexcept { return paramForId (id, editFilter_); }

    /** One detent of the hardware knob `knob` of group `group`: the member's row decides (a dial steps 1 / 128, a switch goes on / off, a choice steps whole numbers); a filter that is off takes none, ROUTING needs any filter on. */
    void turnMember (int group, int knob, double delta, IInstanceView& inst)
    {
        if (group < 0 || curveView())
            return;
        const int slot = qMember (group, knob);
        if (slot < 0)
            return;
        const bool routing = slot == nativeui::FilterRouting;
        if (routing ? ! anyOn_ : ! powerOn_)
            return;
        const binding::Row& row = rowOf (editFilter_, slot);
        const int p = params_[editFilter_ - 1][slot];
        if (p < 0)
            return;
        switch (row.kind)
        {
            case binding::Kind::Continuous:
            {
                const double cur = uibind::normOf (p, inst.param (p));
                const double next = binding::turnNorm (cur, delta);
                if (std::fabs (next - cur) >= 1.0e-12)
                    uibind::writeNorm (inst, p, next);
                break;
            }
            case binding::Kind::Toggle:
            {
                const bool on = delta > 0.0;
                if (on != (inst.param (p) >= 0.5f))
                    uibind::writePlain (inst, p, on ? 1.0 : 0.0);
                break;
            }
            case binding::Kind::Choice:
            {
                const int n = info (p).numChoices;
                const int cur = static_cast<int> (std::lround (inst.param (p)));
                const int next = binding::turnChoice (cur, static_cast<int> (std::lround (delta)), n);
                if (next != cur)
                    writeChoice (inst, p, next);
                break;
            }
            default: break;
        }
    }

    // ---- the targets page of NOTE / VELO: the slots of the matrix whose source is the velocity (23) or the note (24)
    int curveSource() const noexcept { return scalarSel_ == 0 ? 24 : 23; }


    void loadTargets (const IInstanceView& v, bool fresh)
    {
        const int src = curveSource();
        uibind::loadTargets (targets_, targetRows_, targetsPageIndex_, v, src, src == 24 ? "NOTE" : "VELO", ui::theme::sourceColour (src == 24 ? "NOTE" : "VEL"), fresh);
    }

    void openDestList (UiStack& stack)
    {
        addList_.openGroups (listCells_);
        stack.openDetail (kPageDest);
    }
    /** The add-target / add-source list is on the screen as the native picker cells (nativeui::modboard; the list panel). */
    bool listShown() const noexcept { return pageTop_ == kPageDest || (pageTop_ == kPageMods && addList_.picking); }
    void publishNativeList (IInstanceView& inst, UiStack& stack)
    {
        if (! listShown())
        {
            listCells_.hide (inst);
            return;
        }
        nativeui::choicelist::ChoiceList::Data data;
        addList_.fill (data);
        listCells_.publish (inst, data,
            [&] (int index) { handle (ui::Change::indexed (kDestList, index, 1.0), stack, inst); },
            [&] { handle (ui::Change::request (kDestBackdrop), stack, inst); },
            [&] { if (! addList_.picking) handle (ui::Change::request (kDestHeader), stack, inst); });
    }

    void addTarget (IInstanceView& v, int destChoice)
    {
        if (uibind::addTarget (v, curveSource(), destChoice, targetsPageIndex_, targets_, [&] { loadTargets (v, true); }))
            modsDirty_ = true;
    }
    /** A change of a cell of a row of the targets page of NOTE / VELO. */
    bool targetsRowCommand (const ui::Change& c, IInstanceView& inst)
    {
        const uibind::RowCell rc = uibind::rowCellOf (c.id, kTargetsRow);
        if (rc.row < 0)
            return false;
        const uibind::RowEdit edit = uibind::editRow (inst, targetRows_[rc.row].slot, rc.cell, c);
        if (edit != uibind::RowEdit::None)
            modsDirty_ = true;
        if (edit == uibind::RowEdit::Removed)
            loadTargets (inst, true);
        return true;
    }
    /** A change of a cell of a row of the modulations page of a control. */
    bool modsRowCommand (const ui::Change& c, IInstanceView& inst)
    {
        const uibind::RowCell rc = uibind::rowCellOf (c.id, kModsRow);
        if (rc.row < 0)
            return false;
        const ModRow row = modRows_[rc.row];
        if (! modsContextValid (inst) || ! uibind::modulationMatches (inst, modsCtx_.param, row))
            return true;
        switch (uibind::editRow (inst, row.slot, rc.cell, c))
        {
            case uibind::RowEdit::Written: modsDirty_ = true; break;
            case uibind::RowEdit::Removed: loadMods (inst); break;
            default: break;
        }
        return true;
    }

    // ---- the modulations page of one control

    // ---- the modulations page of one control
    bool modsDestinationValid (const IInstanceView& inst) const noexcept
    {
        const int on = paramForId (kPower, editFilter_);
        const int model = paramForId (kModel, editFilter_);
        return ! curveView() && modsCtx_.param >= 0 && paramForId (modsTitle_, editFilter_) == modsCtx_.param
            && on >= 0 && inst.param (on) >= 0.5f
            && model >= 0 && static_cast<int> (std::lround (inst.param (model))) == modsFilterModel_;
    }

    bool modsContextValid (const IInstanceView& inst) const noexcept
    {
        return modsCtx_.valid (inst, pageTop_ == kPageMods) && modsDestinationValid (inst);
    }

    static const char* labelOfId (int id) noexcept
    {
        switch (id)
        {
            case kCutoff: return "CUTOFF";
            case kResonance: return "RESO";
            case kDrive: return "DRIVE";
            case kMix: return "MIX";
            case kKeytrack: return "KEYTRACK";
            case kVar: return "VAR";
            case kCombOffset: return "COMB";
            case kBlend: return "BLEND";
            case kFormantX: return "X";
            case kFormantY: return "Y";
            case kFormantTrans: return "TRANSPOSE";
            case kFormantRes: return "F RESO";
            case kFormantSpread: return "SPREAD";
            default: return nullptr;
        }
    }

    void loadMods (const IInstanceView& v, int focusSlot = -1)
    {
        char title[13] = "MODULATIONS";
        if (const char* label = labelOfId (modsTitle_))
            std::snprintf (title, sizeof title, "%.12s", label);
        uibind::loadModulations (mods_, modRows_, modsCtx_, v, selectedSource_, title, focusSlot);
        uibind::showTargetValue (mods_, v, modsCtx_.param);
    }
    void addModulation (IInstanceView& v, int source)
    {
        if (! modsContextValid (v))
            return;
        if (const int slot = uibind::ensureModulationSource (v, modsCtx_.param, source); slot >= 0)
            loadMods (v, slot);
    }
    void refreshMods (IInstanceView& inst)
    {
        if (pageTop_ == kPageTargets || pageTop_ == kPageDest)
            loadTargets (inst, false);
        if (pageTop_ == kPageMods && modsCtx_.param >= 0)
            loadMods (inst);
    }


    void computeCombinedCurve (IInstanceView& inst)
    {
        curveResult_.assign (CurveSource::kPoints, 0.0f);
        const float* c1 = curve1_->curve();
        const float* c2 = curve2_->curve();
        if (! c1 || ! c2)
            return;
        const int on1Idx = paramForId (kPower, 1);
        const int on2Idx = paramForId (kPower, 2);
        const bool on1 = on1Idx >= 0 && inst.param (on1Idx) >= 0.5f;
        const bool on2 = on2Idx >= 0 && inst.param (on2Idx) >= 0.5f;

        if (! on1 && ! on2)
            return;
        if (on1 && ! on2)
        {
            std::copy (c1, c1 + CurveSource::kPoints, curveResult_.data());
            return;
        }
        if (! on1 && on2)
        {
            std::copy (c2, c2 + CurveSource::kPoints, curveResult_.data());
            return;
        }

        const int rIdx = uibind::indexOfKey ("filter.routing");
        const int routing = rIdx >= 0 ? static_cast<int> (std::lround (inst.param (rIdx))) : 0;
        for (int i = 0; i < CurveSource::kPoints; ++i)
        {
            if (routing == 0)   // parallel: the linear magnitudes add
            {
                const double lin = std::pow (10.0, static_cast<double> (c1[i]) * 0.05) + std::pow (10.0, static_cast<double> (c2[i]) * 0.05);
                curveResult_[static_cast<size_t> (i)] = static_cast<float> (std::clamp (20.0 * std::log10 (std::max (1.0e-6, lin)), -120.0, 60.0));
            }
            else   // in series: the dB add
                curveResult_[static_cast<size_t> (i)] = static_cast<float> (std::clamp (static_cast<double> (c1[i]) + static_cast<double> (c2[i]), -120.0, 60.0));
        }
    }

    void updateDisplayData (IInstanceView& inst, const synthyboy::LiveValues* live, const float* targets)
    {
        ui::FilterDisplay& d = display_;
        d.state.dual = isDual();
        d.state.activeFilter = editFilter_;
        const int mIdx = paramForId (kModel, editFilter_);
        const int model = mIdx >= 0 ? static_cast<int> (std::lround (inst.param (mIdx))) : 0;
        d.state.isFormant = model == kModelFormant;
        d.state.curve1 = curve1_->curve();
        d.state.numPoints1 = curve1_->points();
        d.state.curve2 = curve2_->curve();
        d.state.numPoints2 = curve2_->points();
        if (isDual())
        {
            d.state.curveResult = curveResult_.data();
            d.state.numPointsResult = static_cast<int> (curveResult_.size());
        }
        else
        {
            d.state.curveResult = nullptr;
            d.state.numPointsResult = 0;
        }
        const int cut1Idx = paramForId (kCutoff, 1), res1Idx = paramForId (kResonance, 1);
        const int cut2Idx = paramForId (kCutoff, 2), res2Idx = paramForId (kResonance, 2);
        const int on1Idx = paramForId (kPower, 1), on2Idx = paramForId (kPower, 2);
        d.state.filter1On = on1Idx >= 0 && inst.param (on1Idx) >= 0.5f;
        d.state.filter2On = on2Idx >= 0 && inst.param (on2Idx) >= 0.5f;

        // every value comes from the parameters on every update, also under a finger: the display stores nothing, the point follows the parameter the finger wrote
        d.state.cutoffHz1 = cut1Idx >= 0 ? inst.param (cut1Idx) : 12000.0;
        d.state.resonancePct1 = res1Idx >= 0 ? inst.param (res1Idx) : 20.0;
        d.state.cutoffHz2 = cut2Idx >= 0 ? inst.param (cut2Idx) : 12000.0;
        d.state.resonancePct2 = res2Idx >= 0 ? inst.param (res2Idx) : 20.0;
        d.state.cutoffHz = editFilter_ == 2 ? d.state.cutoffHz2 : d.state.cutoffHz1;
        d.state.resonancePct = editFilter_ == 2 ? d.state.resonancePct2 : d.state.resonancePct1;
        d.state.liveFormantX = d.state.liveFormantY = -1.0;
        if (d.state.isFormant)
        {
            const int fxIdx = paramForId (kFormantX, editFilter_), fyIdx = paramForId (kFormantY, editFilter_);
            d.state.formantX = fxIdx >= 0 ? inst.param (fxIdx) : 50.0;
            d.state.formantY = fyIdx >= 0 ? inst.param (fyIdx) : 50.0;
            const bool enabled = editFilter_ == 2 ? d.state.filter2On : d.state.filter1On;
            if (enabled && targets != nullptr)
            {
                const int offset = 4 + 2 * (editFilter_ - 1);
                const float x = targets[offset], y = targets[offset + 1];
                if (std::isfinite (x) && std::isfinite (y)
                    && (std::fabs (x - d.state.formantX) > 0.001 || std::fabs (y - d.state.formantY) > 0.001))
                {
                    d.state.liveFormantX = std::clamp (x, 0.0f, 100.0f);
                    d.state.liveFormantY = std::clamp (y, 0.0f, 100.0f);
                }
            }
        }
        const CurveSource* active = editFilter_ == 2 ? curve2_.get() : curve1_.get();
        d.state.liveCutoffHz = active != nullptr ? active->stats().cutoffHz : -1.0;
        d.state.liveResoPct = active != nullptr ? active->stats().resonancePercent : -1.0;
        // A missing or bypassed filter reports zero and draws no voice line.
        d.state.numVoices = live == nullptr ? 0 : std::clamp (live->activeVoices, 0, synthyboy::LiveValues::kReadVoices);
        for (int v = 0; v < d.state.numVoices; ++v)
            d.state.voiceCutoffs[v] = live->filterVoiceCutoff[editFilter_ - 1][v];
    }

    /** The state of the page from the parameters: the model (the Formant / Comb layout), the number of styles, the switches (a filter that is off dims the display and takes no edit). */
    void pullControls (IInstanceView& inst)
    {
        const int f = editFilter_;
        const int mIdx = paramForId (kModel, f);
        const int model = mIdx >= 0 ? static_cast<int> (std::lround (inst.param (mIdx))) : 0;
        const bool formant = model == kModelFormant;
        if (geo_.formantMode() != formant)
        {
            dropGesture();
            if (formant)
                dual_ = false;
            geo_.setFormantMode (formant);
        }
        display_.state.isFormant = formant;
        geo_.setCombMode (model == kModelComb);   // COMB is shown for the Comb model only (hidden, not dimmed); VAR and CLEAN are hidden with the Formant model, CLEAN with the Comb model
        syncDisplayGeometry();
        styleCount_ = paramForId (kStyle, f) >= 0 ? synthyboy::filters::filterModelStyleCount (model) : 0;
        const int pIdx = paramForId (kPower, f);
        powerOn_ = pIdx >= 0 && inst.param (pIdx) >= 0.5f;
        anyOn_ = anyFilterOn (inst);
        display_.setEnabled (isDual() ? anyOn_ : powerOn_);
        display_.setInactive (isDual() ? ! anyOn_ : ! powerOn_);
    }

    /** The picture of the filter page: the cached static response display (and data when settled) and the frame of the active Q bank (the titles are native Labels). */
    void drawFilterPage (gpu::SceneBuilder& sb) const
    {
        if (curveView())
            return;   // the NOTE / VELO page is the curve editor
        display_.draw (sb, ! displayHot_, displayHot_ ? ui::FilterDisplay::Part::Ground : ui::FilterDisplay::Part::All);
        if (ui::QGroup::wideDevice() || activeGroup_ < 0 || activeGroup_ >= kGroups)
            return;
        const ui::Rect b = geo_.qFrame (activeGroup_);   // empty: the group holds no dial (OUT without the Comb model)
        if (b.empty())
            return;
                ui::Pen pen (sb, true, ! powerOn_);
        ui::Cell cell (sb, ui::Rect::unite (b, ui::Pen::qMarkerRect (b)));
        pen.qFocus (b);
    }
    /** The texts of the page the host skin shows with native Labels (nativeui::nativetext, native Labels of the Filter tabs): the page title and the names of the blocks of the filter page, the used-by list of the NOTE / VELO page. A
        line that does not apply is empty. */
    void publishNativeTexts (IInstanceView& inst) const noexcept
    {
        namespace t = nativeui::nativetext;
        const bool filterPage = pageTop_ == 0 && ! curveView() && nativeControlsActive();
        const bool curvePage = pageTop_ == 0 && curveView();
        char hdr[48] = {};
        if (filterPage && ! geo_.displayRect().empty())
            std::snprintf (hdr, sizeof hdr, "FILTER %d", view_ == kViewF2 ? 2 : 1);   // the power switch next to it shows on / off
        inst.setNativeText (t::FilterTitle, powerOn_ ? hdr : "");
        inst.setNativeText (t::FilterTitleOff, powerOn_ ? "" : hdr);
        for (int i = 0; i < kGroups; ++i)
        {
            const bool shown = filterPage && ! geo_.block (i).empty();
            const bool active = activeGroup_ == i && powerOn_;
            inst.setNativeText (t::FilterBlock0 + i, shown && ! active ? groupName (i) : "");
            inst.setNativeText (t::FilterBlockActive0 + i, shown && active ? groupName (i) : "");
        }
        const ui::ScalarCurveEditor::UsedBy empty;
        const ui::ScalarCurveEditor::UsedBy& used = curvePage ? curveUi().screen.used : empty;
        const int rows = std::min (used.count, ui::ScalarCurveEditor::kShownRows);
        for (int r = 0; r < ui::ScalarCurveEditor::kShownRows; ++r)
        {
            char amount[24] = {};
            if (r < rows)
                std::snprintf (amount, sizeof amount, "%s%+d%%%s", used.rows[r].aux ? "AUX " : "", used.rows[r].percent, used.rows[r].bipolar ? " BI" : "");
            inst.setNativeText (t::CurveUsed0 + r, r < rows && ! used.rows[r].bypass ? used.rows[r].dest : "");
            inst.setNativeText (t::CurveUsedFaint0 + r, r < rows && used.rows[r].bypass ? used.rows[r].dest : "");
            inst.setNativeText (t::CurveUsedAmount0 + r, amount);
        }
        char more[24] = {};
        if (used.total > rows)
            std::snprintf (more, sizeof more, "+ %d more", used.total - rows);
        inst.setNativeText (t::CurveUsedMore, more);
        inst.setNativeText (t::CurveUsedEmpty, curvePage && used.total <= 0 ? "NOT ROUTED: tap TARGETS to add" : "");
    }
    void clearNativeTexts (IInstanceView& inst) const noexcept
    {
        namespace t = nativeui::nativetext;
        for (int line = t::FilterTitle; line <= t::CurveUsedEmpty; ++line)
            inst.setNativeText (line, "");
    }

    /** The groups of the page in reading order: the filter screen has MAIN, TRACK, OUT (and FORMANT with the Formant model); the modulation list one per row. The active group is on Q 1 .. 4, the
        next three (wrapping) on 5 .. 16. */
    void publishQGroup (IInstanceView& v)
    {
        const char* name = "";
        if (pageTop_ == kPageMods || pageTop_ == kPageTargets)
        {
            const bool md = pageTop_ == kPageMods;
            name = md ? "Mods" : "Targets";
            ModRowsPage& pg = md ? mods_ : targets_;
            const ModRow* rows = md ? modRows_ : targetRows_;
            qSlots_.publish (v, pg.numRows(), pg.activeRow(), [rows] (int row, int* t) { modRowTargets (row >= 0 && row < ModRowsPage::kPerPage ? rows[row].slot : -1, t); });
        }
        else if (pageTop_ == 0 && curveView())
        {
            // NOTE / VELO: EDIT [POINT X Y CURVE] = virtual 0 .. 3, LEGATO AND GRID [LEGATO, GRID X, GRID Y, SNAP] = the legato parameter and virtual 4 .. 6 (the Filter page has no virtual target of its own)
            ScalarCurveUi& cu = curveUi();
            const int ag = std::clamp (cu.screen.activeGroup(), 0, ui::ScalarCurveEditor::kMaxGroups - 1);
            name = ui::ScalarCurveEditor::groupName (ag);
            qSlots_.publish (v, ui::ScalarCurveEditor::kMaxGroups, ag, [&cu] (int g, int* t) { cu.qTargets (g, t); });
        }
        else if (pageTop_ == 0)
        {
            const int ag = activeGroup_;
            name = groupName (ag);
            // When both filters are OFF, filter Q-Link exposes no targets. When only
            // one filter is OFF, shared filter.routing in OUT stays active/writable.
            if (! powerOn_ && ! anyOn_)
            {
                qSlots_.publish (v, 0, 0, [] (int, int*) {});
                ui::setText (qName_, sizeof qName_, name);
                return;
            }
            int ids[kGroups], pos = -1, used = 0;
            for (int g = 0; g < kGroups; ++g)
            {
                if (g == ag)
                    pos = used;
                ids[used++] = g;
            }
            qSlots_.publish (v, used, pos, [&] (int k, int* t) { memberTargets (ids[k], t); });
        }
        else
            qSlots_.publish (v, 0, 0, [] (int, int*) {});
        ui::setText (qName_, sizeof qName_, name);
    }
    /** The four targets of Q group g of the filter page (a filter that is off has none; ROUTING needs any filter on). */
    void memberTargets (int g, int* t) const noexcept
    {
        for (int i = 0; i < 4; ++i)
        {
            const int slot = qMember (g, i);
            const bool allow = (g == 2 && i == 1) ? anyOn_ : powerOn_;
            t[i] = (allow && slot >= 0) ? params_[editFilter_ - 1][slot] : -1;
        }
    }

    int w_ = kCanvasW, h_ = kCanvasH;
    ui::ControlModel pzOpen_;
    ui::PzCurveEditor pzEditor_;
    const IInstanceView* pzOwner_ = nullptr;
    uint64_t pzGeneration_ = 0;
    int pzFilter_ = 1;
    bool pzButtonShown_ = false;
    bool pzToolbarSupported_ = false;
    bool nativeGround_ = false;
    int nativeLastView_ = -1, nativeLastScalar_ = -1, nativeLastModel_ = -1;
    bool nativeLastOn_ = false, nativeLastAnyOn_ = true;
    int nativeTouchSlot_ = -1, blockedNativeSlot_ = -1, nativeModControl_ = -1, nativeTouchX_ = 0, nativeTouchY_ = 0;
    double nativeTouchAt_ = 0.0;
    int stackDepth_ = 0, pageTop_ = 0;
    int view_ = 0, filterSel_ = 0, scalarSel_ = 0, editFilter_ = 1, activeGroup_ = 0;
    bool curveMode_ = false;          // the NOTE / VELO sub-tab (the curve editor), else the filter response
    bool dual_ = false;               // the F1+F2 view toggle (view only)
    bool started_ = false;
    bool powerOn_ = false, anyOn_ = true;   // the selected filter is on; any filter is on
    int styleCount_ = 0;                    // the styles of the model shown
    double nowMs_ = 0.0;
    int params_[2][kRowsPerFilter] = {};    // the engine parameter index of every row of filter 1 and 2 (-1: none)

    double sampleRate_ = 48000.0;
    std::unique_ptr<CurveSource> curve1_, curve2_;
    std::vector<float> curveResult_;

    uint32_t staticDisplaySig() const noexcept
    {
        uint32_t h = 2166136261u;
        const auto& s = display_.state;
        auto mixU = [&] (uint32_t v) { h = (h ^ v) * 16777619u; };
        auto mixF = [&] (double v) { float f = static_cast<float> (v); uint32_t b; std::memcpy (&b, &f, 4); mixU (b); };
        mixU (static_cast<uint32_t> (s.dual));
        mixU (static_cast<uint32_t> (s.activeFilter));
        mixU (static_cast<uint32_t> (s.isFormant));
        mixU (static_cast<uint32_t> (s.filter1On));
        mixU (static_cast<uint32_t> (s.filter2On));
        mixU (static_cast<uint32_t> (powerOn_));
        mixF (s.cutoffHz); mixF (s.resonancePct);
        mixF (s.cutoffHz1); mixF (s.resonancePct1);
        mixF (s.cutoffHz2); mixF (s.resonancePct2);
        mixF (s.formantX); mixF (s.formantY);
        return h;
    }

    FilterGeometry geo_;
    ui::FilterDisplay display_;
    double displayChangedMs_ = -1000.0;
    uint32_t lastStaticDisplaySig_ = 0;
    bool displayHotSeen_ = false, displayHot_ = false;
    ScalarCurveUi curve_[2];   // [0] velocity (VELO), [1] note (NOTE)
    nativeui::choicelist::ChoiceList listCells_;
    ModRowsPage mods_ { ModRowsPage::Kind::Modulations };
    ModRowsPage targets_ { ModRowsPage::Kind::Targets };
    NativeModTargets nativeTargets_;
    ModRow targetRows_[ModRowsPage::kPerPage];
    int targetsPageIndex_ = 0;
    uibind::AddList addList_;   // the add-target list of NOTE / VELO and the add-source choice of the modulations page (the host list)

    ui::Component* gesture_ = nullptr;
    bool gestureDown_ = false;

    int modsTitle_ = 0;
    bool modsDirty_ = true;
    uint64_t modsSig_ = 0;   // the matrix signature the readout was built from (uibind::modsSignature)
    ModRow modRows_[ModRowsPage::kPerPage];
    NativeModTargets nativeModulations_;
    uibind::ModsContext modsCtx_;
    int modsFilterModel_ = -1;

    int envSel_ = 1, lfoSel_ = 1, selectedSource_ = ui::kNoSource;

    QSlots qSlots_;
    char qName_[20] = {};
    uint64_t stateGeneration_ = 0;
};

}} // namespace synthyboy_mpc::overlay

// SynthyBoy - MPC overlay: the MODULATION MATRIX page of the Mod tab (the plugin owns the page logic, the controls are native cells of the host skin: the C++ layer has no UI elements): the 64 slots of
// the matrix, the page of one slot and the targets page of a source wired to the engine parameters (modNN.* of the table, docs/ui-components/screens/mod.md). The plain data of the page (the slots with their filter and scroll window,
// the rectangles of the native cells, the Q members) is mod_model.h; the binding of the native cells is publishNative*. One object per (page view, plugin instance). Pure: no OS headers, no threads of its own; the overlay
// thread calls update () / touch () / tick () / draw (), with the instance as IInstanceView.
// While no slot is in use the matrix has no rows to show: the page is the quick-add BOARD instead (native, published by publishNativeBoard): every source the engine has. A tap on a chip opens the targets page of that source
// (the page of the envelope, the LFO and the macros: "where does this source go") with the grouped list of the targets; the target that is picked makes the slot, and the page shows it. BACK returns to the matrix, which lists
// the slot (the board is gone as soon as one slot is in use).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it shows (UiStack, ui_stack.h; the element id of this UI is kElementPage): the matrix is the page; above it the details of a slot (a page over the whole tab, BACK returns) and the native list that picks a source, a
// target or the auxiliary source of a slot. The lists are grouped like the ADD TARGET list of the envelope and the LFO (one source of the groups: ui_bind.h DestIndex): the first level has the groups, a tap on a group shows its
// entries (the header of the list is the way back). The Q group of the matrix is the selected row: ROW, SOURCE, TARGET and AMOUNT (the fourth Q-Link steps through the rows: a virtual Q target, q_router.h).
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../list_end.h"
#include "../native_mod_controls.h"
#include "../q_router.h"
#include "../ui/native_apertures.h"
#include "instance_view.h"
#include "mod_model.h"
#include "mod_rows_loader.h"
#include "mod_rows_page.h"
#include "../native_choice_list.h"
#include "native_mod_targets_ui.h"
#include "page_view.h"
#include "native_marker_covers.h"
#include "q_publish.h"
#include "q_publish_mod.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "ui_stack.h"
#include "synthyboy/modulation.h"
#include "synthyboy/params.h"
#include "synthyboy/readout.h"

namespace synthyboy_mpc { namespace overlay {

class ModUi
{
public:
    static constexpr int kElementPage = 7;          // the page of the Mod tab (the oscillator is 1, the envelope 2, the LFO 3, the filter 4)
    enum Page { kPageDetail = 20, kPageList = 21, kPageTargets = 22 };

    enum Id : int
    {
        kFilterAll = 20, kFilterSource = 21, kFilterDest = 22,
        kSourceFilterStep = 25, kDestFilterStep = 26,
        kAdd = 30, kBoard = 35,
        kDetailBack = 40, kDetailDelete = 41,
        kListRow = 60, kListBackdrop = 61, kListHeader = 62,
        // the rows of the matrix: kRowBase + window row * 10 + offset; the row of the details page: kDetailRowBase + offset
        kRowBase = 100,
        kOffsetSource = 1, kOffsetDest = 2, kOffsetAmount = 3, kOffsetBi = 4, kOffsetBypass = 5, kOffsetDetail = 6,
        kDetailRowBase = 300,
        kTargetsBack = 330, kTargetsPage, kTargetsAdd, kTargetsRow = 340,   // the targets page of a source: kTargetsRow + 4 * row + (0 depth, 1 polarity, 2 on / off, 3 remove)
        kDetailAuxSource = 800, kDetailAuxOutput, kDetailAuxInv, kDetailAuxPower, kDetailPower, kDetailStereo, kDetailRise, kDetailFall, kDetailDelay, kDetailDelaySync, kDetailDelayBeats
    };
    enum class ListKind : uint8_t { Source, Dest, Aux, NewTarget, BoardSource };   // NewTarget: the target of a new slot of the source on the targets page

    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kVirtualRow = 0;   // the virtual Q target that steps through the rows of the matrix

    ModUi()
    {
        setCanvas (kCanvasW, kCanvasH);
        setNativeControls (true);
        matrix_.setBoardSources (static_cast<int> (synthyboy::modSourceCount()));
        matrix_.rebuildVisibleList();
    }

    void setNativeControls (bool on) { nativeControls_ = on; }
    void setHostBackground (bool present) noexcept { nativeGround_ = present; }
    bool hostBackground() const noexcept
    {
        return nativeGround_ && nativeControls_ && (pageTop_ == 0 || pageTop_ == kPageDetail || pageTop_ == kPageTargets || pageTop_ == kPageList) && w_ == kCanvasW && h_ == kCanvasH
            && &ui::theme::L() == &ui::theme::kLook1;
    }


    nativeui::mod::View nativeView() const noexcept
    {
        using namespace nativeui::mod;
        if (! nativeControls_)
            return Hidden;
        if (pageTop_ == kPageDetail && openSlot_ >= 0 && openSlot_ < synthyboy::kNumModSlots)
            return detail_.delaySyncOn() ? DetailBeats : DetailDelay;
        if (pageTop_ == 0 && ! matrix_.boardShown() && matrix_.visibleSlotCount() > 0)
            return matrix_.scrolls() ? MatrixScroll : Matrix;
        return Hidden;
    }

    /** Cold pre-population (page-load pattern rule 7): the slots are read and the matrix and navigation bindings of the first page are published through `inst` BEFORE the tab is shown, then the three Mod banks
        are suspended (display values readable, no write armed). No gesture, no Q group, no full-open claim. Meant for a private ModUi. */
    void prepareSnapshot (IInstanceView& inst)
    {
        nativeControls_ = true;
        pageTop_ = 0;
        openSlot_ = -1;
        stateGeneration_ = inst.stateGeneration();
        for (int s = 0; s < synthyboy::kNumModSlots; ++s)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (s);
            if (sp.source < 0 || sp.destination < 0)
                continue;
            const int srcVal = static_cast<int> (std::lround (inst.param (sp.source)));
            const int dstVal = static_cast<int> (std::lround (inst.param (sp.destination)));
            const bool external=srcVal>0&&dstVal==0&&inst.externalTargetPresent(s);
            matrix_.setSlotData (s, sourceName (srcVal), external?"EXTERNAL":destName(dstVal), static_cast<double> (inst.param (sp.amount)) / 100.0,
                                 uibind::sourceGroup (srcVal), external ? nativeui::mod::kLastDestinationGroup-1 : destModuleOf (dstVal), inst.param (sp.bypass) >= 0.5f);
        }
        matrix_.refresh();
        UiStack stack;
        publishNativeNavigation (inst, stack, false);
        publishNativeMatrix (inst, false);
        inst.suspendNativeMod();
    }

    void leftTab (IInstanceView& inst) noexcept
    {
        dropGesture();
        suspendNative (inst);
        inst.suspendNativeMod();   // banks suspended, input revisions renewed: late writes are void; the last published values stay
    }

    bool isNativeControl (int x, int y) const noexcept
    {
        if (! nativeControls_)
            return false;
        if (pageTop_ == kPageList)
            return true;
        if (pageTop_ == kPageTargets)
            return targets_.nativeHit (x, y);
        if (pageTop_ == kPageDetail)
            return detail_.isNativeControl (x, y);
        if (pageTop_ == 0)
        {
            if (matrix_.isNativeNavigation (x, y))
                return true;
            if (matrix_.boardShown())
                return hostBackground() && (y >= kTabY + 44 && y <= kTabY + kTabH);
            return matrix_.isNativeControl (x, y);
        }
        return false;
    }

    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        const ui::Rect tab { 0, kTabY, w, kTabH };
        matrix_.place (tab);
        detail_.place (tab);
        targets_.place (tab);
        targets_.setIds (kTargetsBack, kTargetsAdd, kTargetsPage, kTargetsRow);
    }

    /** Reads the instance: the 64 slots, the page of the open slot, the live values of the sources, the pages of the stack, the Q group. */
    void update (IInstanceView& inst, UiStack& stack, double nowMs, const page::Input& in)
    {
        (void) nowMs;
        const uint64_t gen = inst.stateGeneration();
        if (gen != stateGeneration_)
        {
            stateGeneration_ = gen;
            if (nativeControls_)
                suspendNative (inst);
            while (stack.depth() >= 2)
                stack.back();
            detail_.cancelDeleteConfirmation();
            externalStage_ = 0;
            listParam_ = listSlot_ = -1;
            gestureDown_ = false;
            matrix_.scrollUp();
            nativeGestureBlocked_ = nativeGestureField_ >= 0;
            openSlot_ = -1;
            matrix_.rebuildVisibleList();
        }
        const bool resuming = suspended_;
        suspended_ = false;
        if (resuming)
            drainNativePending (inst);

        pageTop_ = stack.depth() >= 2 ? stack.id (stack.depth() - 1) : 0;
        if (pageTop_ != kPageDetail && pageTop_ != kPageList && pageTop_ != kPageTargets)
            pageTop_ = 0;
        if (pageTop_ == 0 && openSlot_ >= 0 && ! gestureDown_)
            openSlot_ = -1;

        const synthyboy::LiveValues* live = in.live;
        for (int s = 0; s < synthyboy::kNumModSlots; ++s)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (s);
            if (sp.source < 0 || sp.destination < 0)
                continue;
            const int srcVal = static_cast<int> (std::lround (inst.param (sp.source)));
            const int dstVal = static_cast<int> (std::lround (inst.param (sp.destination)));
            const double amount = static_cast<double> (inst.param (sp.amount)) / 100.0;
            const bool external=srcVal>0&&dstVal==0&&inst.externalTargetPresent(s);
            matrix_.setSlotData (s, sourceName (srcVal), external?"EXTERNAL":destName(dstVal), amount, uibind::sourceGroup (srcVal), external ? nativeui::mod::kLastDestinationGroup-1 : destModuleOf (dstVal), inst.param (sp.bypass) >= 0.5f);
        }
        matrix_.refresh();
        if (pageTop_ == kPageDetail && openSlot_ >= 0)
        {
            const auto sp = synthyboy::modSlotParams (openSlot_);
            if (inst.param (sp.source) == 0 || (inst.param (sp.destination) == 0 && ! inst.externalTargetPresent (openSlot_)))
            {
                detail_.cancelDeleteConfirmation();
                stack.back();
                syncTop (stack);
                openSlot_ = -1;
            }
        }

        if (openSlot_ >= 0 && openSlot_ < synthyboy::kNumModSlots && (pageTop_ == kPageDetail || (pageTop_ == kPageList && listKind_ != ListKind::NewTarget)))
            pullDetail (inst);
        if (pageTop_ == kPageTargets && targetsSource_ <= 0)
            targetsSource_ = 1;
        if (targetsShown())
            loadTargets (inst, false);
        nativeTargets_.update (inst, targets_, nativeControls_ && pageTop_ == kPageTargets, nativeui::targets::Mod, targetsSource_,
                               targetRows_,
                               [&] (ui::Change change) { handle (change, stack, inst); });

        // the virtual Q target of the rows: a write of the host moves the selected row
        float x;
        if (pageTop_ == 0 && inst.takeQVirtual (kVirtualRow, x) && ! resuming && matrix_.visibleSlotCount() > 0)
            matrix_.selectRow (static_cast<int> (std::lround (x * static_cast<float> (std::max (1, matrix_.visibleSlotCount() - 1)))));
        inst.setQVirtual (kVirtualRow, matrix_.visibleSlotCount() > 1 ? static_cast<float> (matrix_.selectedRow()) / static_cast<float> (matrix_.visibleSlotCount() - 1) : 0.0f);

        if(pageTop_==kPageList && externalStage_ && (externalStage_==1||externalStage_==4))
        {auto cat=inst.externalCatalog();if(cat!=externalCatalog_){externalCatalog_=std::move(cat);fillExternalList();listCells_.restart();}}
        const bool consume = ! resuming;
        publishNativeNavigation (inst, stack, consume);
        publishNativeMatrix (inst, consume);
        publishNativeLive (inst, live);
        publishNativeBoard (inst, stack, consume);
        publishNativeText (inst);
        const bool full = nativeView() == nativeui::mod::Hidden && (! nativeControls_ || (pageTop_ != 0 && pageTop_ != kPageTargets && pageTop_ != kPageList));
        inst.setUiFullOpen (full);
        publishQGroup (inst);
    }

    /** The whole picture: the marker covers and the Q frame of the targets page; everything else (the ground, the texts, the cells) is the host skin's. */
    void draw (gpu::SceneBuilder& sb) const
    {
        if (targetsShown())
            targets_.draw (sb);
        if (pageTop_ == 0 && ! matrix_.boardShown())
        {
            ui::Pen pen (sb, true);
            const auto& look = pen.look();
            for (int row = 0; row < matrix_.visibleRows(); ++row)
            {
                const int slot = matrix_.slotAtWindowIndex (row);
                if (slot < 0)
                    continue;
                const auto cells = matrix_.cells (row);
                const auto rr = matrix_.rowRect (row);
                const bool selected = row == matrix_.selectedWindowRow();
                const bool bypassed = matrix_.bypassedAtWindowIndex (row);
                ui::Cell cell (sb, rr);
                const ui::Rect number {rr.x + look.pad, cells.source.y, cells.source.x - rr.x - 2 * look.pad, cells.source.h};
                if (selected)
                {
                    pen.rrect (number, look.rChip, pen.c (look.flow[0], 38));
                    pen.rrect (number, look.rChip, pen.c (look.flow[0], 220), look.frame);
                }
                char label[16];
                std::snprintf (label, sizeof label, "%02d", slot + 1);
                pen.textCentered (number, label, look.fLabel, pen.c (selected ? look.flow[0] : bypassed ? look.textFaint : look.textDim, 255), look.fMin, look.faceLabel);
                if (bypassed)
                    for (const auto& area : {cells.source, cells.dest, cells.amount, cells.polarity})
                        pen.rrect (area, look.rControl, pen.c (look.bg0, 64));
            }
        }
        drawNativeMarkerCovers (sb, "mod");
    }

    /** The cells of the tab are the host's; the overlay claims the rest of the page (the gestures of the list: a tap on a row, a drag, the scroll zone, a tap on a block of the page of a slot). */
    bool covers (int x, int y) const noexcept
    {
        if (! ui::Rect { 0, kTabY, w_, kTabH }.contains (x, y))
            return false;
        if (pageTop_ == kPageList)
            return false;
        if (pageTop_ == kPageTargets)
            return ! (nativeControls_ && targets_.nativeHit (x, y));
        if (nativeControls_ && isNativeControl (x, y))
            return false;
        return true;
    }

    bool touch (const TouchEvent& ev, UiStack& stack, IInstanceView& inst, double)
    {
        if (suspended_)
            return false;
        const int x = ev.x, y = ev.y;
        (void) stack;
        if (inst.stateGeneration() != stateGeneration_)
        {
            dropGesture();
            return true;
        }
        if (ev.kind == TouchEvent::Down)
        {
            int targetRow = -1;
            if (pageTop_ == kPageTargets && targets_.nativeHit (x, y, &targetRow))
            {
                dropGesture();
                if (targetRow >= 0)
                {
                    targets_.selectRow (targetRow);
                    publishQGroup (inst);
                }
                return false;
            }
            nativeGestureField_ = nativeFieldAt (x, y);
            nativeGestureBlocked_ = false;
            nativeGestureTarget_ = nativeGestureField_ >= 0 ? nativeCells_[nativeGestureField_].target : -1;
            gestureDown_ = false;
            if (nativeGestureField_ >= 0)
            {
                if (pageTop_ == 0)
                    matrix_.selectRow (matrix_.firstRow() + nativeGestureField_ / nativeui::mod::kRowFields);
                else if (! ui::QGroup::wideDevice())
                    for (int b = 0; b < 3; ++b)
                        if (detail_.block (b).contains (x, y))
                            detail_.setActiveBlock (static_cast<modmodel::Detail::Block> (b));
                publishQGroup (inst);
                return false;
            }
            if (! covers (x, y))
                return false;
            if (pageTop_ == 0)
            {
                gestureDown_ = matrix_.scrollDown (x, y);
                if (gestureDown_)
                    publishQGroup (inst);
            }
            else if (pageTop_ == kPageDetail)
            {
                for (int b = 0; b < 3; ++b)
                    if (detail_.block (b).contains (x, y))
                    {
                        detail_.setActiveBlock (static_cast<modmodel::Detail::Block> (b));
                        publishQGroup (inst);
                        break;
                    }
                gestureDown_ = true;
            }
            else if (pageTop_ == kPageTargets)
            {
                for (int i = 0; i < targets_.numRows(); ++i)
                    if (y >= targets_.rowY (i) && y < targets_.rowY (i) + ModRowsPage::kRowH)
                    {
                        targets_.selectRow (i);
                        publishQGroup (inst);
                        break;
                    }
                gestureDown_ = true;
            }
            publishNativeNavigation (inst, stack, false);
            publishNativeMatrix (inst, false);
            publishNativeBoard (inst, stack, false);
            return true;
        }
        if (ev.kind == TouchEvent::Up && nativeGestureField_ >= 0)
        {
            nativeGestureField_ = -1;
            nativeGestureBlocked_ = false;
            publishNativeMatrix (inst, false);
        }
        if (! gestureDown_)
            return false;
        if (ev.kind == TouchEvent::Move)
        {
            if (pageTop_ == 0)
            {
                matrix_.scrollMove (x, y);
                publishQGroup (inst);
            }
        }
        else
        {
            matrix_.scrollUp();
            gestureDown_ = false;
        }
        publishNativeNavigation (inst, stack, false);
        publishNativeMatrix (inst, false);
        publishNativeBoard (inst, stack, false);
        return true;
    }

    void tick (double, UiStack&, IInstanceView&) {}

    /** The mouse wheel at (x, y) (UI pixels, `notches` positive away from the user): the list of the matrix scrolls a row a notch. false: nothing of this page lies there, or a finger is down on it. */
    bool wheel (int x, int y, int notches, UiStack& stack, IInstanceView& inst, double)
    {
        if (suspended_ || gestureDown_ || pageTop_ != 0 || ! covers (x, y) || ! matrix_.wheel (x, y, notches))
            return false;
        publishQGroup (inst);
        publishNativeNavigation (inst, stack, false);
        publishNativeMatrix (inst, false);
        publishNativeBoard (inst, stack, false);
        return true;
    }

    bool fingerDown() const noexcept { return gestureDown_; }
    void dropGesture() noexcept { matrix_.scrollUp(); gestureDown_ = false; nativeGestureField_ = -1; nativeGestureBlocked_ = false; }
    void forgetQGroup() noexcept { qSlots_.forget(); }

    void turnQ (int knobIndex, double delta, UiStack& stack, IInstanceView& inst)
    {
        if (suspended_ || inst.stateGeneration() != stateGeneration_)
            return;
        handle (turnChange (knobIndex, delta), stack, inst);
        publishNativeMatrix (inst, false);
    }

    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }
    int topPage() const noexcept { return pageTop_; }

    modmodel::Matrix& matrix() noexcept { return matrix_; }
    modmodel::Detail& detail() noexcept { return detail_; }

    void openSlotDetail (int slot, UiStack& stack)
    {
        openSlot_ = slot;
        detail_.cancelDeleteConfirmation();
        stack.openDetail (kPageDetail);
        pageTop_ = kPageDetail;
    }

    /** Names. The matrix shows "" for a slot that has no source or no target. */
    /** The name of a source as the matrix rows and the detail page write it: the engine's name, except "Note-On Rand (Discrete)" (choice 54), which does not fit a row ("Note-On Rand (Discret..." was cut with an ellipsis, a layout-lint finding) and is written "Note-On Rand Disc.". */
    static const char* sourceName (int choice) noexcept
    {
        if (choice < 1)
            return "";
        const char* n = uibind::sourceName (choice);
        return std::strcmp (n, "Note-On Rand (Discrete)") == 0 ? "Note-On Rand Disc." : n;
    }
    static const char* destName (int choice) noexcept
    {
        if (choice <= 0)
            return "";
        const int p = synthyboy::modDestinationParamIndex (static_cast<size_t> (choice));
        return p >= 0 ? uibind::info (p).name : "";
    }
    static int destModuleOf (int choice) noexcept
    {
        if (choice <= 0) return -1;
        const int p = synthyboy::modDestinationParamIndex (static_cast<size_t> (choice));
        if (p < 0) return -1;
        const auto& m = uibind::info (p);
        const char* grp = m.group;
        if (! grp) return -1;
        if (std::strstr (grp, "Osc 1") || std::strstr (grp, "Oscillator 1")) return 0;
        if (std::strstr (grp, "Osc 2") || std::strstr (grp, "Oscillator 2")) return 1;
        if (std::strstr (grp, "Osc 3") || std::strstr (grp, "Oscillator 3")) return 2;
        if (std::strstr (grp, "Osc 4") || std::strstr (grp, "Oscillator 4") || std::strstr (grp, "Noise")) return 3;
        if (std::strstr (grp, "Filter 1")) return 4;
        if (std::strstr (grp, "Filter 2")) return 5;
        if (std::strstr (grp, "Env")) return 6;
        if (std::strstr (grp, "LFO")) return 7;
        if (std::strstr (grp, "FX")) return 8;
        return 9;   // master and the others
    }
    void closeOwnedList (UiStack& stack, IInstanceView& inst)
    {
        listCells_.hide (inst);
        inst.setNativeModLive (nullptr);
        inst.suspendNativeMod();
        if (pageTop_ == kPageList)
        {
            stack.back();
            syncTop (stack);
        }
    }

private:
    int nativeFieldAt (int x, int y) const noexcept
    {
        namespace n = nativeui::mod;
        const auto view = nativeView();
        if (view == n::DetailDelay || view == n::DetailBeats)
        {
            const auto areas = detail_.nativeApertures();
            for (int field = 0; field < n::kDetailFields; ++field)
                if (areas[field].contains (x, y))
                    return n::kDetail + field;
        }
        else if (view != n::Hidden)
        {
            const int row = matrix_.nativeWindowRowAt (x, y);
            if (row >= 0 && row < n::kRows)
            {
                const auto areas = matrix_.cells (row).values();
                for (int field = 0; field < n::kRowFields; ++field)
                    if (areas[field].contains (x, y))
                        return row * n::kRowFields + field;
            }
        }
        return -1;
    }

    void publishNativeNavigation (IInstanceView& inst, UiStack& stack, bool consume)
    {
        namespace n = nativeui::mod;
        namespace nd = nativeui::moddetail;
        if (nativeControls_ && pageTop_ == kPageDetail && openSlot_ >= 0 && openSlot_ < synthyboy::kNumModSlots)
        {
            inst.setNativeModNavigation (0, 0, 0, nullptr);
            std::array<nativeui::FxCell, nd::kHandles> detailFields {};
            auto linkDetail = [&] (int field, int target = 0, int source = 0)
            {
                detailFields[field] = { target, source, nativeui::kFxToggle };
            };
            const bool armed = detail_.isDeleteConfirmed();
            linkDetail (nd::Back);
            linkDetail (nd::Delete, 0, armed ? 1 : 0);
            const auto sp = synthyboy::modSlotParams (openSlot_);
            linkDetail (nd::Source, sp.source);
            linkDetail (nd::Target, sp.destination);
            linkDetail (nd::AuxSource, sp.auxSource);
            linkDetail (nd::Confirm, 0, armed ? 1 : 0);

            inst.setNativeModDetailNavigation (detailFields.data());
            if (! consume)
                return;
            float value = 0.0f;
            auto take = [&] (int field) { return inst.takeNativeModDetailNavigation (field, detailFields[field], value); };
            if (take (nd::Back) && value >= 0.5f)
            {
                detail_.cancelDeleteConfirmation();
                handle (ui::Change::request (kDetailBack), stack, inst);
                inst.setNativeModDetailNavigation (nullptr);
                return;
            }
            if (take (nd::Delete) && value >= 0.5f)
            {
                if (! detail_.isDeleteConfirmed())
                {
                    detail_.confirmDelete();
                    detailFields[nd::Delete].source = 1;
                    detailFields[nd::Confirm].source = 1;
                    inst.setNativeModDetailNavigation (detailFields.data());
                }
                else
                {
                    detail_.cancelDeleteConfirmation();
                    handle (ui::Change::request (kDetailDelete), stack, inst);
                    inst.setNativeModDetailNavigation (nullptr);
                }
                return;
            }
            if (take (nd::Source) && value >= 0.5f)
            {
                detail_.cancelDeleteConfirmation();
                handle (ui::Change::request (kDetailRowBase + kOffsetSource), stack, inst);
                inst.setNativeModDetailNavigation (nullptr);
                return;
            }
            if (take (nd::Target) && value >= 0.5f)
            {
                detail_.cancelDeleteConfirmation();
                handle (ui::Change::request (kDetailRowBase + kOffsetDest), stack, inst);
                inst.setNativeModDetailNavigation (nullptr);
                return;
            }
            if (take (nd::AuxSource) && value >= 0.5f)
            {
                detail_.cancelDeleteConfirmation();
                handle (ui::Change::request (kDetailAuxSource), stack, inst);
                inst.setNativeModDetailNavigation (nullptr);
                return;
            }
            return;
        }

        inst.setNativeModDetailNavigation (nullptr);

        if (! nativeControls_ || pageTop_ != 0)
        {
            inst.setNativeModNavigation (0, 0, 0, nullptr);
            return;
        }

        std::array<nativeui::FxCell, n::kNavigation> fields {};
        const int mode = static_cast<int> (matrix_.filterMode()) + 1;
        auto link = [&] (int field, int target = 0)
        {
            fields[field] = {target, target, nativeui::kFxToggle};
        };
        link (n::Mode);
        if (matrix_.filterMode() == modmodel::Matrix::FilterSource)
            link (n::SourceGroup);
        if (matrix_.filterMode() == modmodel::Matrix::FilterDest)
            link (n::DestinationGroup);
        if (firstUnusedSlot (inst) >= 0)
            link (n::Add);
        for (int row = 0; row < n::kRows; ++row)
            if (const int slot = matrix_.slotAtWindowIndex (row); slot >= 0)
            {
                const auto sp = synthyboy::modSlotParams (slot);
                link (n::navigationField (row, n::OpenSource), sp.source);
                link (n::navigationField (row, n::OpenDestination), sp.destination);
                link (n::navigationField (row, n::OpenMore), sp.amount);
            }

        inst.setNativeModNavigation (mode, srcFilter_, dstFilter_, fields.data());
        if (! consume)
            return;
        float value = 0.0f;
        auto take = [&] (int field) { return inst.takeNativeModNavigation (field, fields[field], value); };
        if (take (n::Mode))
        {
            const int requested = static_cast<int> (std::lround (value * n::kLastMode));
            const int ids[] { kFilterAll, kFilterSource, kFilterDest };
            if (requested >= 1 && requested <= n::kLastMode)
            {
                handle (ui::Change::request (ids[requested - 1]), stack, inst);
                publishNativeNavigation (inst, stack, false);
            }
            return;
        }
        if (take (n::SourceGroup))
        {
            handle (ui::Change::indexed (kSourceFilterStep, static_cast<int> (std::lround (value * n::kLastSourceGroup)), value), stack, inst);
            publishNativeNavigation (inst, stack, false);
            return;
        }
        if (take (n::DestinationGroup))
        {
            handle (ui::Change::indexed (kDestFilterStep, static_cast<int> (std::lround (value * n::kLastDestinationGroup)), value), stack, inst);
            publishNativeNavigation (inst, stack, false);
            return;
        }
        if (take (n::Add) && value >= 0.5f)
        {
            handle (ui::Change::request (kAdd), stack, inst);
            inst.setNativeModNavigation (0, 0, 0, nullptr);
            return;
        }
        const int offsets[] { kOffsetSource, kOffsetDest, kOffsetDetail };
        for (int row = 0; row < n::kRows; ++row)
            for (int action = 0; action < n::kRowNavigation; ++action)
            {
                const int field = n::kHeaderNavigation + row * n::kRowNavigation + action;
                if (take (field) && value >= 0.5f)
                {
                    matrix_.selectRow (matrix_.firstRow() + row);
                    handle (ui::Change::request (kRowBase + 10 * row + offsets[action]), stack, inst);
                    inst.setNativeModNavigation (0, 0, 0, nullptr);
                    return;
                }
            }
    }

    /** The row dot shows actual evaluated contribution in either lane, or accepted external modulation. */
    void publishNativeLive (IInstanceView& inst, const synthyboy::LiveValues* live) const
    {
        namespace n = nativeui::mod;
        bool on[n::kRows] {};
        if (nativeView() != n::Hidden && nativeView() != n::DetailDelay && nativeView() != n::DetailBeats)
            for (int row = 0; row < n::kRows; ++row)
            {
                const int slot = matrix_.slotAtWindowIndex (row);
                if (slot < 0)
                    continue;
                const auto sp = synthyboy::modSlotParams (slot);
                if (inst.param (sp.source) < 1.0f || inst.param (sp.bypass) >= 0.5f)
                    continue;
                on[row] = inst.param (sp.destination) == 0.0f
                              ? inst.externalModActive (slot)
                              : live != nullptr && (live->activeModSlots() & (uint64_t (1) << slot)) != 0;
            }
        inst.setNativeModLive (on);
    }

    void publishNativeMatrix (IInstanceView& inst, bool consume)
    {
        namespace n = nativeui::mod;
        const auto view = nativeView();
        int rows[n::kRows] {};
        nativeCells_.fill ({});
        auto link = [&] (int field, int target, int kind)
        {
            nativeCells_[field] = { target, target, kind };
        };
        auto linkRow = [&] (int base, const synthyboy::ModSlotParams& sp)
        {
            link (base + n::Amount, sp.amount, nativeui::kFxBipolar);
            link (base + n::Polarity, sp.bipolar, nativeui::kFxToggle);
            link (base + n::Bypass, sp.bypass, nativeui::kFxToggle);
        };
        if (view == n::Matrix || view == n::MatrixScroll)
        {
            for (int row = 0; row < n::kRows; ++row)
            {
                const int slot = matrix_.slotAtWindowIndex (row);
                if (slot < 0)
                    continue;
                rows[row] = slot + 1;
                linkRow (row * n::kRowFields, synthyboy::modSlotParams (slot));
            }
        }
        else if ((view == n::DetailDelay || view == n::DetailBeats) && openSlot_ >= 0)
        {
            const auto sp = synthyboy::modSlotParams (openSlot_);
            linkRow (n::kDetail, sp);
            const bool external=inst.param(sp.destination)==0&&inst.externalTargetPresent(openSlot_);
            link (n::kDetail + n::AuxScale, sp.auxOutput, nativeui::kFxDial);
            link (n::kDetail + n::AuxInvert, sp.auxInv, nativeui::kFxToggle);
            link (n::kDetail + n::AuxCurve, sp.auxPower, nativeui::kFxBipolar);
            link (n::kDetail + n::ShapeCurve, sp.power, nativeui::kFxBipolar);
            if(!external)link (n::kDetail + n::Stereo, sp.stereo, nativeui::kFxToggle);
            link (n::kDetail + n::Rise, sp.rise, nativeui::kFxDial);
            link (n::kDetail + n::Fall, sp.fall, nativeui::kFxDial);
            link (n::kDetail + n::Delay, view == n::DetailBeats ? sp.delayBeats : sp.delay, nativeui::kFxDial);
            link (n::kDetail + n::DelaySync, sp.delaySync, nativeui::kFxToggle);
        }
        if (nativeGestureField_ >= 0)
        {
            auto& held = nativeCells_[nativeGestureField_];
            nativeGestureBlocked_ |= nativeGestureTarget_ != held.target;
            if (nativeGestureBlocked_)
                held = {};
        }
        inst.setNativeModMatrix (view, nativeCells_.data(), rows);
        if (! consume || view == n::Hidden)
            return;

        auto apply = [&] (int field)
        {
            const auto cell = nativeCells_[field];
            float value = 0.0f;
            if (cell.target < 0 || ! inst.takeNativeModField (field, cell, value))
                return false;
            uibind::writeNorm (inst, cell.target, value);
            return true;
        };
        const int sync = n::kDetail + n::DelaySync;
        const bool delayChanged = apply (sync);
        for (int field = 0; field < n::kFields; ++field)
            if (field != sync && (field != n::kDetail + n::Delay || ! delayChanged))
                apply (field);
    }

    /** The texts the host skin shows with native Labels (nativeui::nativetext, 71_mod_texts.py): the page title and the slot count of the matrix, the empty-filter lines, the title of the page of one slot. A line that does not apply is empty. */
    void publishNativeText (IInstanceView& inst) const
    {
        namespace t = nativeui::nativetext;
        char buf[t::kLineLen] = {};
        const bool matrixPage = nativeControls_ && pageTop_ == 0;
        inst.setNativeText (t::ModTitle, matrixPage ? "MOD MATRIX" : "");
        if (matrixPage)
            std::snprintf (buf, sizeof buf, "%d / %d SLOTS", matrix_.activeSlots(), synthyboy::kNumModSlots);
        inst.setNativeText (t::ModCount, matrixPage ? buf : "");
        const bool emptyFilter = matrixPage && ! matrix_.boardShown() && matrix_.visibleSlotCount() == 0;
        inst.setNativeText (t::ModEmpty1, emptyFilter ? "NO SLOT FOR THIS FILTER" : "");
        inst.setNativeText (t::ModEmpty2, emptyFilter ? (firstUnusedSlot (inst) >= 0 ? "TAP + ADD TO MAKE ONE" : "MATRIX FULL - CHANGE FILTER") : "");
        buf[0] = '\0';
        if (nativeControls_ && pageTop_ == kPageDetail && openSlot_ >= 0 && openSlot_ < synthyboy::kNumModSlots)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (openSlot_);
            const char* src = sp.source >= 0 ? sourceName (static_cast<int> (std::lround (inst.param (sp.source)))) : "";
            const std::string destText = sp.destination >= 0 ? uibind::slotDestinationLabel (inst,openSlot_,static_cast<int>(std::lround(inst.param(sp.destination)))) : "";
            const char* dst = destText.c_str();
            std::snprintf (buf, sizeof buf, "SLOT %02d   %s  ->  %s", openSlot_ + 1, src[0] != '\0' ? src : "---", dst[0] != '\0' ? dst : "---");
        }
        inst.setNativeText (t::ModDetail, buf);
    }

    void publishNativeBoard (IInstanceView& inst, UiStack& stack, bool consume)
    {
        namespace nb = nativeui::modboard;
        if (nativeControls_ && pageTop_ == kPageList)
        {
            const int count = static_cast<int> (listChoices_.size());
            listRowOpens_.resize (static_cast<size_t> (count));
            int curRow = -1;
            const bool commandList = listKind_ == ListKind::NewTarget || listKind_ == ListKind::BoardSource;   // + ADD and ALL SOURCES: nothing is current, every row stays regular
            const int curChoice = commandList ? -1 : listCurrent (inst);
            for (int i = 0; i < count; ++i)
            {
                const int sel = listChoices_[static_cast<size_t> (i)];
                listRowOpens_[static_cast<size_t> (i)] = externalStage_ ? (externalStage_<4&&sel!=-2?1:0) : (sel < 0 ? 1 : 0);
                if (sel >= 0 && sel == curChoice)
                    curRow = i;
            }
            const char* groupTitle = nullptr;
            if (listGroup_ >= 0)
            {
                if (destList())
                {
                    const auto& groups = uibind::DestIndex::get().groups;
                    if (listGroup_ < static_cast<int> (groups.size()))
                        groupTitle = groups[static_cast<size_t> (listGroup_)].c_str();
                }
                else
                    groupTitle = uibind::sourceGroupName (listGroup_ + 1);
            }
            nativeui::choicelist::ChoiceList::Data data;
            if(externalStage_)groupTitle=externalStage_==1?"EXTERNAL TRACK":externalStage_==2?"TARGET TYPE":externalStage_==3?"DRUM PAD":"EXTERNAL PARAMETER";
            data.header = groupTitle;
            data.fallbackTitle = destList() ? "SELECT TARGET" : "SELECT SOURCE";
            data.items = listNames_.data();
            data.count = count;
            data.current = curRow;
            data.hasCurrent = ! commandList && !externalStage_;
            data.headerBack = listGroup_ >= 0 || externalStage_;
            data.rowOpensLevel = listRowOpens_.data();
            if (! consume)
            {
                listCells_.publish (inst, data, [] (int) {}, [] {}, [] {});
                return;
            }
            listCells_.publish (inst, data,
                [&] (int row) { handle (ui::Change::indexed (kListRow, row, 1.0), stack, inst); },
                [&] { handle (ui::Change::request (kListBackdrop), stack, inst); },
                [&] { handle (ui::Change::request (kListHeader), stack, inst); });
            return;
        }
        listCells_.hide (inst);
        if (! nativeControls_ || pageTop_ != 0 || ! matrix_.boardShown())
        {
            inst.setNativeModBoard (0, nullptr);
            return;
        }

        std::array<nativeui::FxCell, nb::kHandles> fields {};
        fields[nb::Source] = { 0, 0, nativeui::kFxDial };
        fields[nb::Group] = { 0, srcFilter_, nativeui::kFxDial };
        fields[nb::Gate] = { 1, 1, nativeui::kFxToggle };
        inst.setNativeModBoard (1, fields.data());
        if (! consume)
            return;
        float allSources = 0.0f;
        if (inst.takeNativeModBoard (nb::Group, fields[nb::Group], allSources) && allSources >= 0.5f)
        {
            externalStage_=0;externalSourceOnly_=false;externalAllowed_=false;
            listKind_ = ListKind::BoardSource;
            listSlot_ = listParam_ = listGroup_ = -1;
            fillList();
            if (stack.openDetail (kPageList)) pageTop_ = kPageList;
            inst.setNativeModBoard (0, nullptr);
            return;
        }
        float value = 0.0f;
        if (inst.takeNativeModBoard (nb::Source, fields[nb::Source], value))
        {
            const int totalSources = static_cast<int> (synthyboy::modSourceCount());
            int sourceId = static_cast<int> (std::lround (value * static_cast<float> (totalSources)));
            if (sourceId < 1)
                sourceId = static_cast<int> (std::lround (value));
            if (sourceId >= 1 && sourceId <= totalSources)
            {
                beginTargets (inst, stack, sourceId);
                inst.setNativeModBoard (0, nullptr);
            }
        }
    }

    // ---- the quick-add board: every source the engine has, in groups (ui_bind.h sourceGroup), in the order of the engine's table
    /** The text of a chip and the name that picks its colour: the same functions as the board of the page of one control (ui_bind.h). */
    static void boardLabel (int choice, char* out, size_t cap) { uibind::boardLabel (choice, out, cap); }
    static void boardColourName (int choice, char* out, size_t cap) { uibind::boardColourName (choice, out, cap); }

    // ---- the targets page of one source (the board's tap, ADD TARGET): the slots whose source it is
    bool targetsShown() const noexcept { return pageTop_ == kPageTargets || (pageTop_ == kPageList && listKind_ == ListKind::NewTarget); }
    void syncTop (const UiStack& stack) noexcept
    {
        pageTop_ = stack.depth() >= 2 ? stack.id (stack.depth() - 1) : 0;
        if (pageTop_ == kPageTargets && targetsSource_ <= 0)
            targetsSource_ = 1;
    }
    void loadTargets (const IInstanceView& v, bool fresh)
    {
        const uibind::RowsWindow w = uibind::targetsWindow (v, targetsSource_, targetsPageIndex_);
        targetsPageIndex_ = w.page;
        char title[28];
        boardLabel (targetsSource_, title, sizeof title);
        char colour[12];
        boardColourName (targetsSource_, colour, sizeof colour);
        uibind::loadRows (targets_, targetRows_, w, title, ui::theme::sourceColour (colour), fresh);   // only a change of the rows is loaded again (a reload resets the touch of a row that is being dragged)
    }
    /** The targets page of a source (the slots whose source it is). False: no such source, or the page did not open. */
    bool showTargets (IInstanceView& inst, UiStack& stack, int source)
    {
        if (source < 1 || source > static_cast<int> (synthyboy::modSourceCount()) || ! stack.openDetail (kPageTargets))
            return false;
        targetsSource_ = source;
        targetsPageIndex_ = 0;
        openSlot_ = -1;
        pageTop_ = kPageTargets;
        loadTargets (inst, true);
        return true;
    }
    /** The board's tap: the targets page of the source, and over it the list that picks the first target. */
    void beginTargets (IInstanceView& inst, UiStack& stack, int source)
    {
        if (showTargets (inst, stack, source))
            openNewTargetList (inst, stack);
    }
    void openNewTargetList (IInstanceView& inst, UiStack& stack)
    {
        externalStage_=0;externalCommitted_=false;externalAllowed_=externalSourceSupported(targetsSource_);externalSourceOnly_=false;externalSaved_={};
        listKind_ = ListKind::NewTarget;
        listSlot_ = -1;
        listParam_ = -1;
        listGroup_ = -1;
        fillList();
        if (stack.openDetail (kPageList))
            pageTop_ = kPageList;
        (void) inst;
    }
    void addTargetSlot (IInstanceView& inst, int source, int destChoice)
    {
        const int slot = uibind::addTargetSlot (inst, source, destChoice);
        if (slot < 0)
            return;
        constexpr int rows = ModRowsPage::kPerPage;
        const int position = uibind::targetPosition (inst, source, slot);
        targetsPageIndex_ = position / rows;
        loadTargets (inst, true);
        targets_.selectRow (position % rows);
    }
    static void clearSlot (IInstanceView& inst, int slot)
    {
        uibind::resetModSlot (inst, slot);
    }
    /** The choice that is set now in the parameter the open list edits (0 when the list edits none: the target of a new slot). */
    int listCurrent (const IInstanceView& inst) const noexcept { return listParam_ >= 0 ? static_cast<int> (std::lround (inst.param (listParam_))) : 0; }
    bool destList() const noexcept { return listKind_ == ListKind::Dest || listKind_ == ListKind::NewTarget; }

    // ---- the page of one slot
    void pullDetail (IInstanceView& inst)
    {
        const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (openSlot_);
        detail_.setSlot (openSlot_);
        modmodel::Detail::Values& v = detail_.values;
        v.auxOutput = norm (inst, sp.auxOutput);
        v.auxPower = norm (inst, sp.auxPower);
        v.auxInv = inst.param (sp.auxInv) > 0.5f;
        v.power = norm (inst, sp.power);
        v.stereo = inst.param (sp.stereo) > 0.5f;
        v.rise = norm (inst, sp.rise);
        v.fall = norm (inst, sp.fall);
        v.delay = norm (inst, sp.delay);
        v.delayBeats = norm (inst, sp.delayBeats);
        detail_.setDelaySync (inst.param (sp.delaySync) > 0.5f);
    }
    /** The normalised value of parameter p (0 when the engine has none). */
    static double norm (const IInstanceView& v, int p) { return p < 0 ? 0.0 : uibind::normOf (p, v.param (p)); }

    // ---- the grouped lists (the sources, the targets)
    void openList (IInstanceView& inst, UiStack& stack, ListKind kind, int slot)
    {
        externalStage_=0;externalCommitted_=false;
        externalAllowed_=externalSourceSupported(static_cast<int>(inst.param(synthyboy::modSlotParams(slot).source)));
        externalSourceOnly_=(kind==ListKind::Source||kind==ListKind::Aux)
                            && inst.param(synthyboy::modSlotParams(slot).destination)==0 && inst.externalTargetPresent(slot);
        externalSaved_={};if(kind==ListKind::Dest)externalSaved_=inst.externalTarget(slot);
        listKind_ = kind;
        listSlot_ = slot;
        listGroup_ = -1;
        const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slot);
        listParam_ = kind == ListKind::Source ? sp.source : (kind == ListKind::Dest ? sp.destination : sp.auxSource);
        listRowSource_ = kind == ListKind::Source ? static_cast<int> (std::lround (inst.param (sp.source))) : 0;
        fillList();
        stack.openDetail (kPageList);
        pageTop_ = kPageList;
    }
    const BridgeEntry* savedExternalEntry()const
    {
        if(!externalCatalog_||!externalSaved_.valid())return nullptr;
        for(const auto& e:externalCatalog_->entries)
        {
            if(externalSaved_.target=="local")
            {
                const auto key=localTargetIdentity(externalSaved_.trackName);
                if(e.type=="local"&&!key.empty()&&localTargetIdentity(e.name)==key)return &e;
            }
            else if(e.id==externalSaved_.track&&e.name==externalSaved_.trackName)return &e;
        }
        return nullptr;
    }
    void fillExternalList()
    {
        listNames_.clear();listChoices_.clear();externalLabels_.clear();
        auto add=[&](std::string title,int value){externalLabels_.push_back(std::move(title));listChoices_.push_back(value);};
        if(externalStage_==2){if(externalTrack_.type=="plugin"||externalTrack_.type=="local")add("PLUGIN",1);if(externalTrack_.type!="local")add("PROGRAM",2);if(externalTrack_.type=="drum")add("DRUM PAD",3);}
        else if(externalStage_==3){for(int i=0;i<128;++i){char b[8];std::snprintf(b,sizeof b,"%c%02d",'A'+i/16,i%16+1);add(b,i);}}
        else if(externalCatalog_&&externalCatalog_->ready&&externalCatalog_->track==(externalStage_==1?0:externalTrack_.id)&&(externalStage_==1||externalCatalog_->target==externalTarget_))
        {if(externalStage_==1&&savedExternalEntry())add("RE-ARM SAVED TARGET",-2);
         for(size_t i=0;i<externalCatalog_->entries.size();++i){const auto& e=externalCatalog_->entries[i];add(externalStage_==1?(e.type=="local"?e.name.substr(0,e.name.find_last_of(' ')):std::to_string(e.id)+"  "+e.name):e.name,static_cast<int>(i));}if(listChoices_.empty())add("NO TARGETS - REFRESH",-1);}
        else add(externalCatalog_&&!externalCatalog_->status.empty()?externalCatalog_->status+" - REFRESH":"SCANNING - REFRESH",-1);
        for(const auto& label:externalLabels_)listNames_.push_back(label.c_str());
    }
    void selectExternal(IInstanceView& inst,UiStack& stack,int row)
    {
        if(externalCommitted_||inst.stateGeneration()!=stateGeneration_||row<0||row>=static_cast<int>(listChoices_.size()))return;
        const int choice=listChoices_[row];
        if(choice==-2&&externalStage_==1&&externalCatalog_&&externalCatalog_->ready)
        {
            const auto* e=savedExternalEntry();if(!e)return;
            auto saved=externalSaved_;saved.track=e->id;saved.trackName=e->name;
            inst.setExternalTarget(saved,saved.target=="local"?kLocalBridgeProject:externalCatalog_->project);
            externalCommitted_=true;listend::request();return;
        }
        if(choice<0){inst.requestExternalCatalog(externalStage_==1?0:externalTrack_.id,externalStage_==1?"":externalTarget_);externalCatalog_.reset();fillExternalList();return;}
        if(externalStage_==1){if(!externalCatalog_||choice>=static_cast<int>(externalCatalog_->entries.size()))return;externalTrack_=externalCatalog_->entries[choice];externalProject_=externalTrack_.type=="local"?kLocalBridgeProject:externalCatalog_->project;externalStage_=2;}
        else if(externalStage_==2){if(choice==3)externalStage_=3;else{externalTarget_=choice==1?(externalTrack_.type=="local"?"local":"plug"):"prog";externalStage_=4;inst.requestExternalCatalog(externalTrack_.id,externalTarget_);externalCatalog_.reset();}}
        else if(externalStage_==3){char b[8];std::snprintf(b,sizeof b,"%c%02d",'A'+choice/16,choice%16+1);externalTarget_=b;externalStage_=4;inst.requestExternalCatalog(externalTrack_.id,externalTarget_);externalCatalog_.reset();}
        else if(externalStage_==4)
        {
            if(!externalCatalog_||!externalCatalog_->ready||externalCatalog_->project!=externalProject_||externalCatalog_->track!=externalTrack_.id||externalCatalog_->target!=externalTarget_||choice>=static_cast<int>(externalCatalog_->entries.size()))return;
            int slot=listKind_==ListKind::NewTarget?uibind::allocateModSlot(inst):listSlot_;if(slot<0)return;
            auto sp=synthyboy::modSlotParams(slot);const auto& e=externalCatalog_->entries[choice];
            synthyboy::ContentExternalTarget t{slot,externalTrack_.id,e.id,externalTarget_,externalTrack_.name,e.name};if(!t.valid())return;
            if (listKind_ == ListKind::NewTarget) uibind::resetModSlot (inst, slot);
            uibind::writePlain(inst,sp.destination,0);
            if(!externalSourceSupported(static_cast<int>(inst.param(sp.auxSource))))uibind::writePlain(inst,sp.auxSource,0);
            if(listKind_==ListKind::NewTarget){uibind::writePlain(inst,sp.amount,50);uibind::writePlain(inst,sp.bypass,0);uibind::writePlain(inst,sp.source,targetsSource_);}
            inst.setExternalTarget(t,externalProject_);externalCommitted_=true;listend::request();return;
        }
        fillExternalList();listCells_.restart();(void)stack;
    }
    void fillList()
    {
        if(externalStage_){fillExternalList();return;}
        listNames_.clear();
        listChoices_.clear();
        const bool dest = destList();
        if (listGroup_ < 0)
        {
            if (listKind_ == ListKind::Source && listRowSource_ >= 1 && listRowSource_ <= static_cast<int> (synthyboy::modSourceCount()))
            {
                // the way from a used matrix to the targets page of one source: the first row of the source list of its row
                targetsRowName_ = "TARGETS OF ";
                for (const char* p = sourceName (listRowSource_); *p != '\0'; ++p)
                    targetsRowName_ += static_cast<char> (std::toupper (static_cast<unsigned char> (*p)));
                listNames_.push_back (targetsRowName_.c_str());
                listChoices_.push_back (kTargetsOfSource);
            }
            if (listKind_ != ListKind::NewTarget)   // a new slot has to have a target: no NONE in that list
            {
                listNames_.push_back ("NONE");
                listChoices_.push_back (0);
            }
            if (dest)
            {
                const uibind::DestIndex& d = uibind::DestIndex::get();
                for (size_t g = 0; g < d.groups.size(); ++g)
                {
                    listNames_.push_back (d.groups[g].c_str());
                    listChoices_.push_back (-1 - static_cast<int> (g));
                }
                if(externalAllowed_){listNames_.push_back("EXTERNAL MPC");listChoices_.push_back(kExternalGroup);}
            }
            else
                for (int g = 1; g <= uibind::kSourceGroups; ++g)
                {
                    if(externalSourceOnly_)
                    {bool supported=false;for(int c=1;c<=static_cast<int>(synthyboy::modSourceCount());++c)if(uibind::sourceGroup(c)==g&&externalSourceSupported(c)){supported=true;break;}if(!supported)continue;}
                    listNames_.push_back (uibind::sourceGroupName (g));
                    listChoices_.push_back (-g);
                }
        }
        else
        {
            if (dest)
            {
                const uibind::DestIndex& d = uibind::DestIndex::get();
                for (int c : d.choices[static_cast<size_t> (listGroup_)])
                {
                    listNames_.push_back (destName (c));
                    listChoices_.push_back (c);
                }
            }
            else
            {
                for (int c = 1; c <= static_cast<int> (synthyboy::modSourceCount()); ++c)
                    if (uibind::sourceGroup (c) == listGroup_ + 1 && (!externalSourceOnly_ || externalSourceSupported(c)))
                    {
                        listNames_.push_back (uibind::sourceName (c));
                        listChoices_.push_back (c);
                    }
            }
        }
    }
    int firstUnusedSlot (const IInstanceView& inst) const noexcept
    {
        return uibind::freeSlot (inst);
    }

    void handle (ui::Change c, UiStack& stack, IInstanceView& inst)
    {
        if (! c)
            return;
        using K = ui::ChangeKind;

        // the filter tabs and the filter choice
        if (c.id == kFilterAll) { matrix_.setFilterMode (modmodel::Matrix::FilterAll); return; }
        if (c.id == kFilterSource) { matrix_.setFilterMode (modmodel::Matrix::FilterSource); stepSourceFilter(); return; }
        if (c.id == kFilterDest) { matrix_.setFilterMode (modmodel::Matrix::FilterDest); stepDestFilter(); return; }
        if (c.id == kSourceFilterStep && c.kind == K::Index) { srcFilter_ = c.index; stepSourceFilter(); return; }
        if (c.id == kDestFilterStep && c.kind == K::Index) { dstFilter_ = c.index; stepDestFilter(); return; }

        // the board of the sources: a tap opens the targets page of the source and the list of its first target
        if (c.id == kBoard && c.kind == K::Index)
        {
            beginTargets (inst, stack, c.index);
            return;
        }

        // the targets page of a source
        if (c.id == kTargetsBack && c.kind == K::Request) { stack.back(); syncTop (stack); return; }
        if (c.id == kTargetsAdd && c.kind == K::Request) { openNewTargetList (inst, stack); return; }
        if (c.id == kTargetsPage && c.kind == K::Index)
        {
            targetsPageIndex_ = c.index;
            loadTargets (inst, true);
            return;
        }
        if (c.id >= kTargetsRow && c.id < kTargetsRow + 4 * ModRowsPage::kPerPage)
        {
            const int slot = targetRows_[(c.id - kTargetsRow) / 4].slot, what = (c.id - kTargetsRow) % 4;
            if (slot < 0)
                return;
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slot);
            if (what == 0 && c.kind == K::Value)
                uibind::writeNorm (inst, sp.amount, c.value);
            else if (what == 1 && c.kind == K::Index)
                uibind::writePlain (inst, sp.bipolar, c.index != 0 ? 1.0 : 0.0);
            else if (what == 2 && c.kind == K::Index)
                uibind::writePlain (inst, sp.bypass, c.index != 0 ? 0.0 : 1.0);   // the switch says ON (active): bypassed is its opposite
            else if (what == 3 && c.kind == K::Request)
            {
                clearSlot (inst, slot);
                loadTargets (inst, true);
            }
            return;
        }

        // a new slot: the first one that is not used (ENV 1 to the first target of the table, +50 %), its page opens
        if (c.id == kAdd)
        {
            const int s = uibind::allocateModSlot (inst);
            if (s >= 0)
            {
                uibind::resetModSlot (inst, s);
                const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (s);
                uibind::writePlain (inst, sp.destination, 1.0);
                uibind::writeNorm (inst, sp.amount, 0.75);
                if (sp.bypass >= 0) uibind::writePlain (inst, sp.bypass, 0.0);
                uibind::writePlain (inst, sp.source, 1.0);
                matrix_.setFilterMode (modmodel::Matrix::FilterAll);
                openSlotDetail (s, stack);
                pullDetail (inst);
            }
            return;
        }

        // the page of a slot
        if (c.id == kDetailBack) { stack.back(); pageTop_ = stack.depth() >= 2 ? stack.id (stack.depth() - 1) : 0; return; }
        if (c.id == kDetailDelete && openSlot_ >= 0)
        {
            clearSlot (inst, openSlot_);
            stack.back();
            pageTop_ = 0;
            return;
        }

        // the list
        if (c.id == kListBackdrop) { stack.back(); pageTop_ = stack.depth() >= 2 ? stack.id (stack.depth() - 1) : 0; return; }
        if(c.id==kListHeader && c.kind==K::Request && externalStage_)
        {
            if(externalStage_==4)externalStage_=externalTarget_=="plug"||externalTarget_=="prog"||externalTarget_=="local"?2:3;
            else if(externalStage_==3)externalStage_=2;
            else if(externalStage_==2){externalStage_=1;inst.requestExternalCatalog(0,"");externalCatalog_.reset();}
            else {externalStage_=0;listGroup_=-1;}
            fillList();listCells_.restart();return;
        }
        if (c.id == kListHeader && c.kind == K::Request)
        {
            const int leftGroup = listGroup_;
            listGroup_ = -1;
            fillList();
            if (leftGroup >= 0)
            {
                const int target = destList() ? -1 - leftGroup : -(leftGroup + 1);
                for (size_t i = 0; i < listChoices_.size(); ++i)
                    if (listChoices_[i] == target)
                    {
                        listCells_.showRow (static_cast<int> (i));
                        break;
                    }
            }
            return;
        }
        if (c.id == kListRow && c.kind == K::Index)
        {
            const int sel = c.index >= 0 && c.index < static_cast<int> (listChoices_.size()) ? listChoices_[static_cast<size_t> (c.index)] : 0;
            if (externalStage_){selectExternal(inst,stack,c.index);return;}
            if(sel==kExternalGroup){externalStage_=1;externalCommitted_=false;externalCatalog_.reset();inst.requestExternalCatalog(0,"");fillExternalList();listCells_.restart();return;}
            if (sel == kTargetsOfSource)   // the targets page of the row's source replaces the list
            {
                const int source = listRowSource_;
                stack.back();
                syncTop (stack);
                showTargets (inst, stack, source);
                listCells_.restart();
                listend::request();
                return;
            }
            if (sel < 0)   // a group: its entries
            {
                listGroup_ = destList() ? -1 - sel : -sel - 1;
                fillList();
                listCells_.restart();
                return;
            }
            if (listKind_ == ListKind::BoardSource)
            {
                if (sel == 0)   // NONE: no source is chosen, the list closes and the board stays as it was
                {
                    stack.back();
                    syncTop (stack);
                    listCells_.restart();
                    listend::request();
                    return;
                }
                stack.back();
                syncTop (stack);
                beginTargets (inst, stack, sel);
                listCells_.restart();
                listend::request();   // the source is chosen: a final row of the ALL SOURCES list
                return;
            }
            if (listKind_ == ListKind::NewTarget)
            {
                addTargetSlot (inst, targetsSource_, sel);
                loadTargets (inst, true);
                listend::request();
                return;
            }
            if (listParam_ >= 0)
            {
                if (sel == 0 && listSlot_ >= 0 && (listKind_ == ListKind::Source || listKind_ == ListKind::Dest))
                    clearSlot (inst, listSlot_);
                else
                {
                    if (listKind_ == ListKind::Dest && listSlot_ >= 0 && inst.externalTargetPresent (listSlot_))
                    {
                        synthyboy::ContentExternalTarget empty;
                        empty.slot = listSlot_;
                        inst.setExternalTarget (empty, 0);
                    }
                    uibind::writePlain (inst, listParam_, sel);
                }
            }
            listend::request();
            return;
        }

        // the rows of the matrix (id = kRowBase + window row * 10 + offset) and the row of the page of a slot
        int slot = -1, offset = -1;
        if (c.id >= kRowBase && c.id < kRowBase + modmodel::Matrix::kWindowRows * 10)
        {
            slot = matrix_.slotAtWindowIndex ((c.id - kRowBase) / 10);
            offset = (c.id - kRowBase) % 10;
        }
        else if (c.id >= kDetailRowBase && c.id < kDetailRowBase + 10)
        {
            slot = openSlot_;
            offset = c.id - kDetailRowBase;
        }
        if (offset >= 0)
        {
            if (slot < 0 || slot >= synthyboy::kNumModSlots)
                return;
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slot);
            if (offset == kOffsetSource)
                openList (inst, stack, ListKind::Source, slot);
            else if (offset == kOffsetDest)
                openList (inst, stack, ListKind::Dest, slot);
            else if (offset == kOffsetAmount && c.kind == K::Value)
                uibind::writeNorm (inst, sp.amount, c.value);
            else if (offset == kOffsetBi && c.kind == K::Index)
                uibind::writePlain (inst, sp.bipolar, c.index != 0 ? 1.0 : 0.0);
            else if (offset == kOffsetBypass && c.kind == K::Index)
                uibind::writePlain (inst, sp.bypass, c.index != 0 ? 0.0 : 1.0);   // the switch says ON (active): bypassed is its opposite
            else if (offset == kOffsetDetail)
            {
                openSlotDetail (slot, stack);
                pullDetail (inst);
            }
            return;
        }

        // the controls of the page of a slot
        if (openSlot_ >= 0 && openSlot_ < synthyboy::kNumModSlots)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (openSlot_);
            switch (c.id)
            {
                case kDetailAuxSource: openList (inst, stack, ListKind::Aux, openSlot_); return;
                case kDetailAuxOutput: if (c.kind == K::Value) uibind::writeNorm (inst, sp.auxOutput, c.value); return;
                case kDetailAuxInv: if (c.kind == K::Index) uibind::writePlain (inst, sp.auxInv, c.index != 0 ? 1.0 : 0.0); return;
                case kDetailAuxPower: if (c.kind == K::Value) uibind::writeNorm (inst, sp.auxPower, c.value); return;
                case kDetailPower: if (c.kind == K::Value) uibind::writeNorm (inst, sp.power, c.value); return;
                case kDetailStereo: if (c.kind == K::Index && !(inst.param (sp.destination) == 0 && inst.externalTargetPresent (openSlot_))) uibind::writePlain (inst, sp.stereo, c.index != 0 ? 1.0 : 0.0); return;
                case kDetailRise: if (c.kind == K::Value) uibind::writeNorm (inst, sp.rise, c.value); return;
                case kDetailFall: if (c.kind == K::Value) uibind::writeNorm (inst, sp.fall, c.value); return;
                case kDetailDelay: if (c.kind == K::Value) uibind::writeNorm (inst, sp.delay, c.value); return;
                case kDetailDelayBeats: if (c.kind == K::Value) uibind::writeNorm (inst, sp.delayBeats, c.value); return;
                case kDetailDelaySync: if (c.kind == K::Index) uibind::writePlain (inst, sp.delaySync, c.index != 0 ? 1.0 : 0.0); return;
                default: break;
            }
        }
    }

    void stepSourceFilter()
    {
        srcFilter_ = std::clamp (srcFilter_, 0, uibind::kSourceGroups);
        matrix_.setSourceFilterChoice (srcFilter_);
    }
    void stepDestFilter()
    {
        dstFilter_ = std::clamp (dstFilter_, 0, nativeui::mod::kLastDestinationGroup);
        matrix_.setDestModuleFilter (dstFilter_ - 1);
    }

    /** The change of the Q-Link `knobIndex` on the page shown: the matrix steps the row (knob 1) and writes the AMOUNT of the selected row (knob 4), the page of a slot and the targets page write their active block / row. */
    ui::Change turnChange (int knobIndex, double delta)
    {
        if (pageTop_ == kPageDetail)
            return detail_.turnQ (knobIndex, delta, { kDetailAuxOutput, kDetailAuxInv, kDetailAuxPower, kDetailPower, kDetailStereo, kDetailRise, kDetailFall, kDetailDelay, kDetailDelayBeats, kDetailDelaySync });
        if (pageTop_ == kPageTargets)
            return targets_.turnQ (knobIndex, delta);
        if (pageTop_ != 0)
            return {};
        const int w = matrix_.selectedWindowRow();
        if (knobIndex == 0)
        {
            ui::Change c = matrix_.turnRow (delta);
            if (c)
                matrix_.selectRow (c.index);
            return {};
        }
        if (knobIndex == 3 && w >= 0)
        {
            const double cur = matrix_.amountNorm (w), v = std::clamp (cur + delta, 0.0, 1.0);
            return std::fabs (v - cur) < 1.0e-12 ? ui::Change {} : ui::Change::normalised (kRowBase + w * 10 + kOffsetAmount, v);
        }
        return {};
    }

    /** The groups of the page in reading order: a targets list has one group per row, the slot detail its three blocks (AUXILIARY SOURCE, SHAPE, TIME), the matrix the selected slot. The active group is on Q 1 .. 4, the
        next three (wrapping) on 5 .. 16. */
    void publishQGroup (IInstanceView& inst)
    {
        if (pageTop_ == kPageList)
        {
            std::snprintf (qName_, sizeof qName_, "LIST");
            qSlots_.publish (inst, 0, 0, [] (int, int*) {});
        }
        else if (pageTop_ == kPageTargets)
        {
            char title[28];
            boardLabel (targetsSource_, title, sizeof title);
            std::snprintf (qName_, sizeof qName_, "%s TARGETS", title);
            qSlots_.publish (inst, targets_.numRows(), targets_.activeRow(), [this] (int row, int* t) { modRowTargets (row < ModRowsPage::kPerPage ? targetRows_[row].slot : -1, t); });
        }
        else if (pageTop_ == kPageDetail && openSlot_ >= 0 && openSlot_ < synthyboy::kNumModSlots)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (openSlot_);
            std::snprintf (qName_, sizeof qName_, "SLOT %02d %s", openSlot_ + 1, modmodel::Detail::blockName (detail_.activeBlock()));
            const bool external=inst.param(sp.destination)==0&&inst.externalTargetPresent(openSlot_);
            const int active = static_cast<int> (detail_.activeBlock());
            qSlots_.publish (inst, 3, active, [&] (int block, int* t)
            {
                if (block == modmodel::Detail::BlockAux)
                {
                    t[0] = external ? -1 : sp.auxSource; t[1] = sp.auxOutput; t[2] = sp.auxInv; t[3] = sp.auxPower;
                }
                else if (block == modmodel::Detail::BlockShape)
                {
                    t[0] = sp.power; t[1] = external?-1:sp.stereo;
                }
                else
                {
                    t[0] = sp.rise; t[1] = sp.fall; t[2] = detail_.delaySyncOn() ? sp.delayBeats : sp.delay; t[3] = sp.delaySync;
                }
            });
        }
        else
        {
            const int sel = matrix_.selectedSlot();
            if (sel >= 0 && sel < synthyboy::kNumModSlots)
            {
                std::snprintf (qName_, sizeof qName_, "SLOT %02d", sel + 1);
                const int row = matrix_.selectedRow();
                const int s1 = matrix_.slotOfVisibleRow (row + 1), s2 = matrix_.slotOfVisibleRow (row + 2);
                qSlots_.publish (inst, 4, 0, [&] (int g, int* t) { matrixGroupTargets (g, sel, s1, s2, kVirtualRow, t);
                    for(int slot:{sel,s1,s2})if(slot>=0&&inst.externalTargetPresent(slot)){auto sp=synthyboy::modSlotParams(slot);if(inst.param(sp.destination)==0)for(int j=0;j<4;++j)if(t[j]==sp.source||t[j]==sp.destination||t[j]==sp.auxSource)t[j]=-1;} });
            }
            else
            {
                std::snprintf (qName_, sizeof qName_, "MOD MATRIX");
                qSlots_.publish (inst, 0, 0, [] (int, int*) {});
            }
        }
    }

    int w_ = kCanvasW, h_ = kCanvasH;
    int pageTop_ = 0, openSlot_ = -1;
    int srcFilter_ = 0, dstFilter_ = 0;

    modmodel::Matrix matrix_;
    modmodel::Detail detail_;
    ModRowsPage targets_;
    NativeModTargets nativeTargets_;

    // the targets page of a source: which source, the page of its rows, the slot of every row shown
    int targetsSource_ = 0, targetsPageIndex_ = 0;
    uibind::ModRow targetRows_[ModRowsPage::kPerPage];

    ListKind listKind_ = ListKind::Source;
    nativeui::choicelist::ChoiceList listCells_;
    int listSlot_ = -1, listParam_ = -1, listGroup_ = -1;
    static constexpr int kExternalGroup=-10000;
    static constexpr int kTargetsOfSource = -10001;   // the "TARGETS OF <source>" row of the source list of a matrix row
    int listRowSource_ = 0;                           // the source of the row whose source list is open (0: another list)
    std::string targetsRowName_;
    int externalStage_=0;bool externalAllowed_=false,externalSourceOnly_=false,externalCommitted_=false;unsigned externalProject_=0;BridgeEntry externalTrack_;synthyboy::ContentExternalTarget externalSaved_;std::string externalTarget_;
    std::shared_ptr<const BridgeCatalog> externalCatalog_;std::vector<std::string> externalLabels_;
    std::vector<const char*> listNames_;
    std::vector<int> listChoices_;   // per row: the choice value, 0 NONE, a negative number a group
    std::vector<uint8_t> listRowOpens_;

    bool gestureDown_ = false;

    QSlots qSlots_;
    char qName_[40] = "MOD MATRIX";
    bool nativeControls_ = false;
    bool nativeGround_ = false;
    std::array<nativeui::FxCell, nativeui::mod::kFields> nativeCells_ {};
    void suspendNative (IInstanceView& inst) noexcept
    {
        suspended_ = true;
        nativeTargets_.hide (inst, targets_);
        listCells_.hide (inst);
        if (pageTop_ == kPageList)
            inst.setNativeModBoard (0, nullptr);
        inst.setUiFullOpen (false);
    }

    void drainNativePending (IInstanceView& inst) noexcept
    {
        float discarded = 0.0f;
        for (int field = 0; field < nativeui::mod::kFields; ++field)
            inst.takeNativeModField (field, {}, discarded);
        for (int field = 0; field < nativeui::mod::kNavigation; ++field)
            inst.takeNativeModNavigation (field, {}, discarded);
        for (int field = 0; field < nativeui::moddetail::kHandles; ++field)
            inst.takeNativeModDetailNavigation (field, {}, discarded);
        for (int field = 0; field < nativeui::modboard::kHandles; ++field)
            inst.takeNativeModBoard (field, {}, discarded);
    }

    int nativeGestureField_ = -1, nativeGestureTarget_ = -1;
    bool nativeGestureBlocked_ = false;
    bool suspended_ = false;
    uint64_t stateGeneration_ = 0;
};

}} // namespace synthyboy_mpc::overlay

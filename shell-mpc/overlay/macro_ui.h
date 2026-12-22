// SynthyBoy - MPC overlay: the MACROS page as BINDING DATA (the C++ layer has no UI elements). The page of the Macros tab: all sixteen macros as native cards in
// two rows of eight (two Q-Link banks per row) (components/native/macro_card: the dial, the value and the target chips are native cells of the host skin). This page holds the parameter rows macro.1 .. macro.16 (id, key, Q slot), the Q banks as a table, the
// geometry of the native cells (ui/macro_card_contract.h), the targets page of a macro as plain rows over the modulation slots (the native bridge nativeui::targets), the add-target list as plain data, the names of the native cards (a tap opens the rename page). One object per (page view, plugin instance). Pure: no OS headers, no threads of its own.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Q groups: fixed hardware mapping: four consecutive banks of four (XL maps all 16 directly; 4-knob devices switch physically between the four banks). Touching a card or turning
// a hardware bank knob on a 4-knob device moves the visual bank focus without swapping Q-Link slot targets. On the targets page: the depth, polarity and switch of the active row.
//
// The targets page and the ADD TARGET list are the shared components of every source page (Env, LFO, Filter): ModRowsPage + NativeModTargets (the rows, the title, the count and the empty hint as the shared native
// Labels `Native Targets *`) and nativeui::choicelist::ChoiceList (the two-level list of destination groups and parameters in the list panel `nativeListPanel`).
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../list_end.h"
#include "../native_mod_targets.h"
#include "../native_ui_params.h"
#include "../q_router.h"
#include "../ui/binding.h"
#include "../ui/macro_card_contract.h"
#include "../ui/native_apertures.h"
#include "../ui/qgroup.h"
#include "../native_text_entry.h"
#include "../ui/theme.h"
#include "instance_view.h"
#include "../native_choice_list.h"
#include "native_marker_covers.h"
#include "macro_names.h"
#include "mod_rows_loader.h"
#include "mod_rows_page.h"
#include "native_mod_targets_ui.h"
#include "page_view.h"
#include "q_publish.h"
#include "q_publish_mod.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "ui_stack.h"
#include "synthyboy/modulation.h"
#include "synthyboy/params.h"
#include "synthyboy/readout.h"

namespace synthyboy_mpc { namespace overlay {

class MacroUi
{
public:
    static constexpr int kElementPage = 8;           // the page of the Macros tab
    enum Page { kPageTargets = 50, kPageList = 51, kPageKeyboard = 52 };

    using ModRow = uibind::ModRow;

    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kNumMacros = synthyboy::kNumMacros, kBanks = kNumMacros / 4, kPerPage = nativeui::targets::kRows;

    // ---- the parameter rows: the sixteen macro dials (row i = macro i + 1)
#define SB_MACRO_KNOB(N, G, S) binding::Row { 100 + (N) - 1, "macro." #N, binding::Kind::Continuous, 0, 0, 0, 0, binding::Format::Engine, nullptr, 0, G, S, false }
    static constexpr binding::Row kRows[kNumMacros] = {
        SB_MACRO_KNOB (1, 0, 0), SB_MACRO_KNOB (2, 0, 1), SB_MACRO_KNOB (3, 0, 2), SB_MACRO_KNOB (4, 0, 3),
        SB_MACRO_KNOB (5, 1, 0), SB_MACRO_KNOB (6, 1, 1), SB_MACRO_KNOB (7, 1, 2), SB_MACRO_KNOB (8, 1, 3),
        SB_MACRO_KNOB (9, 2, 0), SB_MACRO_KNOB (10, 2, 1), SB_MACRO_KNOB (11, 2, 2), SB_MACRO_KNOB (12, 2, 3),
        SB_MACRO_KNOB (13, 3, 0), SB_MACRO_KNOB (14, 3, 1), SB_MACRO_KNOB (15, 3, 2), SB_MACRO_KNOB (16, 3, 3)
    };
#undef SB_MACRO_KNOB
    /** The Q banks as row indices: four consecutive groups of four macros. */
    static constexpr binding::QTable<kBanks> kQ { { { 0, 1, 2, 3 }, { 4, 5, 6, 7 }, { 8, 9, 10, 11 }, { 12, 13, 14, 15 } } };

    // ---- the geometry of the native cells (ui/macro_card_contract.h, tab coordinates; the page is placed at kTabY) --------------------------------------------------------------------------------------------
    static ui::Rect cardRect (int m) noexcept
    {
        const auto& p = ui::macrocard::kCardPositions[static_cast<size_t> (std::clamp (m, 0, kNumMacros - 1))];
        return { p.x, kTabY + p.y, ui::macrocard::kCardW, ui::macrocard::kCardH };
    }
    static ui::Rect inCard (int m, const ui::Rect& r) noexcept { const ui::Rect c = cardRect (m); return { c.x + r.x, c.y + r.y, r.w, r.h }; }
    static ui::Rect nativeKnobArea (int m) noexcept { return inCard (m, ui::macrocard::kNativeKnobRect); }
    static ui::Rect nativeTargetArea (int m) noexcept { return inCard (m, ui::macrocard::kTargetRect); }
    /** The touch target of the name below the value (56 pixels high, non-overlapping). */
    static ui::Rect nameRect (int m) noexcept { return inCard (m, ui::macrocard::kNameHitRect); }
    static ui::Rect titleRect() noexcept { const auto& r = ui::macrocard::kTitleRect; return { r.x, kTabY + r.y, r.w, r.h }; }
    /** The macro whose native dial lies at (x, y), -1 none. */
    static int nativeDialAt (int x, int y) noexcept
    {
        for (int m = 0; m < kNumMacros; ++m)
            if (nativeKnobArea (m).contains (x, y))
                return m;
        return -1;
    }
    static bool isNativeControl (int x, int y) noexcept
    {
        for (int m = 0; m < kNumMacros; ++m)
            if (nativeTargetArea (m).contains (x, y))
                return true;
        return nativeDialAt (x, y) >= 0;
    }

    // ---- the ids of the targets page and the list (the Changes the shared components hand back)
    enum Id { kTargetsBack = 150, kTargetsPage, kTargetsAdd, kTargetsRow = 160,   // 160 + 4 * row + (0 depth, 1 polarity, 2 bypass, 3 remove)
              kList = 700, kListBackdrop, kListHeader };
    static_assert (ModRowsPage::kPerPage == kPerPage);

    MacroUi()
    {
        setCanvas (kCanvasW, kCanvasH);
        for (int i = 0; i < kNumMacros; ++i)
        {
            macroParams_[i] = uibind::indexOfKey (kRows[i].key);
            macroSource_[i] = uibind::macroSource (i + 1);
        }
        setNativeControls (true);
    }

    void setNativeControls (bool on) { nativeControls_ = on; }
    bool nativeControls() const noexcept { return nativeControls_; }

    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        targets_.place ({ 0, kTabY, w, kTabH });
        targets_.setIds (kTargetsBack, kTargetsAdd, kTargetsPage, kTargetsRow);
    }

    /** Reads the instance: the sixteen macros, what each drives, the pages of the stack, the Q group. */
    void update (IInstanceView& inst, UiStack& stack, double /*nowMs*/, const page::Input&)
    {
        const auto generation = inst.stateGeneration();
        if (presetSeen_ && generation != presetGeneration_)
        {
            if (stack.element() == kElementPage && stack.depth() > 1)
                stack.openFull (kElementPage);
            dropGesture();
            modsDirty_ = true;
            macroInit_ = false;
        }
        presetGeneration_ = generation;
        presetSeen_ = true;
        const bool nativeTargets = nativeControls_ && inst.nativeMacroTargetsSupported();
        const bool nativeRoot = nativeTargets && stack.depth() == 1;
        inst.publishNativeMacroTargets (nativeRoot);
        if (nativeRoot)
        {
            const int macro = inst.takeNativeMacroTarget();
            if (macro >= 0 && macro < kNumMacros)
            {
                setBank (macro / 4);
                openTargets (macro, stack, inst);
                inst.publishNativeMacroTargets (false);
            }
        }
        const int top = stack.depth() >= 2 ? stack.id (stack.depth() - 1) : 0;
        if (top != pageTop_)
        {
            if (gestureDown_)
                dropGesture();
            if (top == kPageTargets && ! (pageTop_ == kPageList && underList_ == kPageTargets))
                targetsPageIndex_ = 0;
            else if (top == kPageList)
                openGroupList();
            else if (top == kPageKeyboard)
                beginKeyboard (inst);
            if (pageTop_ == kPageKeyboard && top != kPageKeyboard)
                closeKeyboard (inst);
            pageTop_ = top;
            qSlots_.forget();
            modsDirty_ = true;
        }
        if (pageTop_ == kPageKeyboard)
            updateKeyboard (inst, stack);
        const bool namesChanged = names_.load (inst.content().get());
        (void) namesChanged;
        const unsigned long qWrites = inst.qWriteCount();
        int hwBankMask = 0;
        for (int m = 0; m < kNumMacros; ++m)
        {
            if (macroParams_[m] < 0)
                continue;
            const float v = inst.param (macroParams_[m]);
            if (macroInit_ && ! ui::QGroup::wideDevice() && qWrites != lastQWriteCount_ && std::fabs (v - prevMacroVal_[m]) > 1.0e-4f)
                hwBankMask |= (1 << (m / 4));
            prevMacroVal_[m] = v;
        }
        if (macroInit_ && ! ui::QGroup::wideDevice() && qWrites != lastQWriteCount_)
        {
            for (int b = 0; b < kBanks; ++b)
                if (hwBankMask == (1 << b))
                    setBank (b);
        }
        lastQWriteCount_ = qWrites;
        macroInit_ = true;
        const uint64_t modsSig = uibind::modsSignature (inst);
        if (modsSig != modsSig_ || modsDirty_)
        {
            publishTargetCounts (inst);
            if (pageTop_ == kPageTargets || (pageTop_ == kPageList && underList_ == kPageTargets))
                loadTargets (inst);
            modsSig_ = modsSig;
            modsDirty_ = false;
        }
        const auto changes = stack.changes();
        syncNativeTargets (inst, stack);
        if (stack.changes() != changes)
        {
            pageTop_ = stack.depth() >= 2 ? stack.top() : 0;
            qSlots_.forget();
            if (pageTop_ == kPageList)
                openGroupList();
        }
        publishNativeText (inst);
        inst.setUiFullOpen (pageTop_ != 0 || ! nativeControls_);
        publishQGroup (inst);
    }

    void setHostBackground (bool on) noexcept { nativeGround_ = on; }
    bool hostBackground() const noexcept { return pageTop_ == 0 && nativeGround_; }
    /** The cover of the host's stale pixels (page_view_base.h drawGround; it is no drawing of the page): until the sentinel of the host's background is read the cards page is covered by the canvas colour around the native cells (the cards and the
        title), and the marker squares and the instance picture of the skin always (they lie under the transparent plane). Everything else of the page, the ground of the targets, list and keyboard pages
        included, is a native element of the skin gated by nativeui::kMacroSubpage. */
    void drawPageGround (gpu::SceneBuilder& sb) const
    {
        if (pageTop_ == 0 && ! hostBackground())
            drawNativeFallback (sb);
        ui::Cell cell (sb, { 0, kTabY, kCanvasW, ui::macrocard::kBarH }, 0);
        drawNativeMarkerCovers (sb, "macros");
    }

    /** Only the targets page needs an overlay picture: its active row Q frame (ModRowsPage::draw). */
    void draw (gpu::SceneBuilder& sb) const
    {
        if (pageTop_ == kPageTargets)
            targets_.draw (sb);
    }

    bool covers (int x, int y) const noexcept
    {
        if (pageTop_ == kPageKeyboard)
            return false;   // the keyboard is the host's (native keys of the skin)
        if (pageTop_ == kPageTargets && targets_.nativeHit (x, y))
            return false;
        if (! ui::Rect { 0, kTabY, w_, kTabH }.contains (x, y))
            return false;
        if (pageTop_ == 0 && nativeControls_ && isNativeControl (x, y))
            return false;
        return true;
    }

    bool touch (const TouchEvent& ev, UiStack& stack, IInstanceView& inst, double)
    {
        const int x = ev.x, y = ev.y;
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
            gestureDown_ = false;
            nameDown_ = -1;
            int macro;
            if (pageTop_ == 0 && nativeControls_ && (macro = nativeDialAt (x, y)) >= 0)
            {
                setBank (macro / 4);
                publishQGroup (inst);
                return false;
            }
            if (! covers (x, y))
                return false;
            gestureDown_ = true;
            if (pageTop_ == kPageList)
                stack.back();   // a host without the native list draws no list: a tap closes the page, as a tap on the backdrop does
            else if (pageTop_ == kPageTargets)
            {
                if (const int row = targets_.rowAt (x, y); row >= 0)
                    targets_.selectRow (row);
            }
            else
            {
                for (int m = 0; m < kNumMacros; ++m)
                    if (nameRect (m).contains (x, y))
                    {
                        nameDown_ = m;
                        setBank (m / 4);
                        break;
                    }
                publishQGroup (inst);
            }
            return true;
        }
        if (! gestureDown_)
            return false;
        if (ev.kind != TouchEvent::Move)
        {
            const int m = nameDown_;
            nameDown_ = -1;
            gestureDown_ = false;
            if (m >= 0 && pageTop_ == 0 && nameRect (m).contains (x, y) && inst.stateGeneration() == presetGeneration_)   // a tap on the name of a card: the keyboard page
            {
                editMacro_ = m;
                stack.openDetail (kPageKeyboard);
            }
        }
        return true;
    }

    void tick (double, UiStack&, IInstanceView&) {}

    bool wheel (int, int, int, UiStack&, IInstanceView&, double) { return false; }

    bool fingerDown() const noexcept { return gestureDown_; }
    void dropGesture() noexcept { gestureDown_ = false; nameDown_ = -1; }
    void leftTab (IInstanceView& inst) noexcept
    {
        closeKeyboard (inst);
        inst.publishNativeMacroTargets (false);
        nativeTargets_.hide (inst, targets_);
        listCells_.hide (inst);
        inst.setNativeMacroSubpage (false);
        inst.setUiFullOpen (false);
    }
    /** The page comes on screen again (another view was shown): it starts on BANK 1 (macros 1 .. 4) every time, so what the page shows and what the knobs write on arrival never depend on a bank left from an earlier visit; the group is published again. */
    void forgetQGroup() noexcept { setBank (0); qSlots_.forget(); }

    /** The hardware knob `knobIndex` (0 .. 3) turned by `delta` (normalised units): on the macros page the macro of that slot in the focused bank; on the targets page the depth, polarity or switch of the active row. */
    void turnQ (int knobIndex, double delta, UiStack&, IInstanceView& v)
    {
        if (v.stateGeneration() != presetGeneration_)
            return;
        if (pageTop_ == kPageTargets)
        {
            if (targets_.activeRow() < 0 || knobIndex < 0 || knobIndex > 2)
                return;
            const int slot = targetRows_[targets_.activeRow()].slot;
            if (slot < 0)
                return;
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slot);
            if (knobIndex == 0)
                uibind::writeNorm (v, sp.amount, binding::turnNorm (uibind::normOf (sp.amount, v.param (sp.amount)), delta));
            else if (knobIndex == 1)
                uibind::writePlain (v, sp.bipolar, delta > 0.0 ? 1.0 : 0.0);
            else
                uibind::writePlain (v, sp.bypass, delta > 0.0 ? 0.0 : 1.0);   // the switch says ON (active): bypassed is its opposite
            modsDirty_ = true;
            return;
        }
        if (pageTop_ != 0)
            return;
        const int r = kQ.row (bank_, knobIndex);
        if (r >= 0 && macroParams_[r] >= 0)
            uibind::writeNorm (v, macroParams_[r], binding::turnNorm (uibind::normOf (macroParams_[r], v.param (macroParams_[r])), delta));
    }

    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }
    int topPage() const noexcept { return pageTop_; }
    /** The macro whose targets page is open (0 .. 15), -1 none. */
    int targetsOf() const noexcept { return pageTop_ == kPageTargets || (pageTop_ == kPageList && underList_ == kPageTargets) ? targetMacro_ : -1; }

    /** The text a card carries as its name: "MACRO n" for the default, else the name in capitals (the style of the labels of the pages). */
    std::string cardName (int m) const
    {
        if (! names_.custom (m))
            return "MACRO " + std::to_string (m + 1);
        std::string s = names_.full (m);
        for (char& c : s)
            c = static_cast<char> (std::toupper (static_cast<unsigned char> (c)));
        return s;
    }
    int bank() const noexcept { return bank_; }
    void setBank (int b) noexcept { bank_ = std::clamp (b, 0, kBanks - 1); }

    /** The list ended (a tap beside the drawer, a leaf row or a tab change): the list page is left. */
    void closeOwnedList (UiStack& stack, IInstanceView& inst)
    {
        listCells_.hide (inst);
        if (pageTop_ == kPageList)
            stack.back();
    }

private:
    // ---- the ADD TARGET list: the groups of the destinations, then the parameters of a group (nativeui::choicelist::ChoiceList in the list panel `nativeListPanel`, as on the Env, LFO and Filter pages)
    void openGroupList()
    {
        listGroup_ = -1;
        fillList();
    }
    void fillList (int focusGroup = -1)
    {
        const uibind::DestIndex& d = uibind::DestIndex::get();
        listNames_.clear();
        listCurrent_ = -1;
        if (listGroup_ < 0)
        {
            for (const std::string& g : d.groups)
                listNames_.push_back (g.c_str());
            listHeader_ = nullptr;
        }
        else
        {
            for (int c : d.choices[static_cast<size_t> (listGroup_)])
                listNames_.push_back (uibind::info (synthyboy::modDestinationParamIndex (static_cast<size_t> (c))).name);
            listHeader_ = d.groups[static_cast<size_t> (listGroup_)].c_str();
        }
        if (listGroup_ < 0 && focusGroup >= 0 && focusGroup < static_cast<int> (listNames_.size()))
            listCells_.showRow (focusGroup);
        else
            listCells_.restart();
    }
    void publishNativeList (IInstanceView& inst, UiStack& stack)
    {
        if (pageTop_ != kPageList || underList_ != kPageTargets || ! nativeControls_)
        {
            listCells_.hide (inst);
            return;
        }
        nativeui::choicelist::ChoiceList::Data data;
        data.header = listHeader_;
        data.fallbackTitle = "SELECT TARGET";
        data.items = listNames_.data();
        data.count = static_cast<int> (listNames_.size());
        data.current = listGroup_ >= 0 ? listCurrent_ : -1;
        data.hasCurrent = false;   // SELECT TARGET: a command list, no row is current
        data.headerBack = listGroup_ >= 0;
        data.allRowsOpenLevel = listGroup_ < 0;
        listCells_.publish (inst, data,
            [&] (int index) { handle (ui::Change::indexed (kList, index, 1.0), stack, inst); },
            [&] { handle (ui::Change::request (kListBackdrop), stack, inst); },
            [&] { handle (ui::Change::request (kListHeader), stack, inst); });
    }

    // ---- the display the overlay draws itself (the title and the names are native cells of the skin)
    void drawNativeFallback (gpu::SceneBuilder& sb) const
    {
        std::array<ui::Rect, kNumMacros + 1> holes;
        for (int i = 0; i < kNumMacros; ++i)
            holes[static_cast<size_t> (i)] = cardRect (i);
        holes[kNumMacros] = titleRect();
        ui::drawNativeCanvas (sb, { 0, kTabY, w_, kTabH }, holes);
    }

    /** The texts and the gate the skin shows with native cells: the names of the cards; the gate hides the cards page while a sub page is open (the targets page writes its own texts through NativeModTargets). */
    void publishNativeText (IInstanceView& inst) const
    {
        namespace t = nativeui::nativetext;
        for (int m = 0; m < kNumMacros; ++m)
            inst.setNativeMacroText (t::MacroName0 + m, cardName (m).c_str());
        inst.setNativeMacroSubpage (pageTop_ != 0);
    }

    /** Use the same assignment predicate as the targets page (including bypassed routes and external targets). */
    void publishTargetCounts (IInstanceView& inst) const
    {
        namespace t = nativeui::nativetext;
        int slots[uibind::kMaxTargetSlots];
        for (int m = 0; m < kNumMacros; ++m)
        {
            const int count = uibind::slotsOfSource (inst, macroSource_[m], slots, uibind::kMaxTargetSlots);
            char label[24];
            if (count == 0)
                std::snprintf (label, sizeof label, "NO TARGET");
            else
                std::snprintf (label, sizeof label, "%d TARGET%s", count, count == 1 ? "" : "S");
            inst.setNativeMacroText (t::MacroTargetText0 + m, label);
        }
    }

    // ---- the targets of one macro (ModRowsPage, the same page as the envelope's, the LFO's and the filter's)
    void openTargets (int macro, UiStack& stack, const IInstanceView& v)
    {
        if (v.stateGeneration() != presetGeneration_)
            return;
        targetMacro_ = macro;
        stack.openDetail (kPageTargets);
    }

    void loadTargets (const IInstanceView& v)
    {
        const int macro = std::clamp (targetMacro_, 0, kNumMacros - 1);
        const int source = macroSource_[macro];
        const uibind::RowsWindow w = uibind::targetsWindow (v, source, targetsPageIndex_);
        targetsPageIndex_ = w.page;
        uibind::loadRows (targets_, targetRows_, w, cardName (macro).c_str(), ui::theme::sourceColour ("MACRO"));
    }

    void addTarget (IInstanceView& v, int destChoice)
    {
        const int source = macroSource_[std::clamp (targetMacro_, 0, kNumMacros - 1)];
        const int slot = uibind::addTargetSlot (v, source, destChoice);
        if (slot < 0)
            return;
        const int position = uibind::targetPosition (v, source, slot);
        targetsPageIndex_ = position / kPerPage;
        loadTargets (v);
        targets_.selectRow (position % kPerPage);
        modsDirty_ = true;
    }

    void removeTarget (int row, IInstanceView& v)
    {
        const int slot = row >= 0 && row < kPerPage ? targetRows_[row].slot : -1;
        if (slot < 0)
            return;
        uibind::resetModSlot (v, slot);
        modsDirty_ = true;
        loadTargets (v);
    }

    /** The shared native bridge of the targets page (NativeModTargets): the cells, the texts and the writes it reports come back as Changes (handle). */
    void syncNativeTargets (IInstanceView& inst, UiStack& stack)
    {
        const int subject = macroSource_[std::clamp (targetMacro_, 0, kNumMacros - 1)];
        nativeTargets_.update (inst, targets_, pageTop_ == kPageTargets && nativeControls_, nativeui::targets::Macros,
                               subject, targetRows_, [&] (ui::Change change) { handle (change, stack, inst); });
        if (pageTop_ != kPageTargets)
            targets_.setNativeControls (false);
        publishNativeList (inst, stack);
    }

    /** What the targets page and the list hand back. */
    void handle (const ui::Change& c, UiStack& stack, IInstanceView& v)
    {
        if (! c || v.stateGeneration() != presetGeneration_)
            return;
        using K = ui::ChangeKind;
        const int id = c.id;
        if (c.kind == K::Request)
        {
            switch (id)
            {
                case kTargetsBack: case kListBackdrop: stack.back(); return;
                case kTargetsAdd: underList_ = kPageTargets; stack.openDetail (kPageList); return;
                case kListHeader: { const int leftGroup = listGroup_; listGroup_ = -1; fillList (leftGroup); return; }
                default: break;
            }
            if (id >= kTargetsRow && id < kTargetsRow + 4 * kPerPage && (id - kTargetsRow) % 4 == 3)
                removeTarget ((id - kTargetsRow) / 4, v);
            return;
        }
        if (id == kList && c.kind == K::Index)
        {
            if (pageTop_ != kPageList)
                return;
            if (listGroup_ < 0)
            {
                listGroup_ = c.index;
                fillList();
                return;
            }
            const std::vector<int>& ch = uibind::DestIndex::get().choices[static_cast<size_t> (listGroup_)];
            if (c.index >= 0 && c.index < static_cast<int> (ch.size()))
            {
                addTarget (v, ch[static_cast<size_t> (c.index)]);   // written at once; the popup stays open with the row marked (AGENTS.md "Lists")
                listCurrent_ = c.index;
                listend::request();
            }
            return;
        }
        if (id == kTargetsPage && c.kind == K::Index)
        {
            targetsPageIndex_ = c.index;
            loadTargets (v);
            return;
        }
        if (id >= kTargetsRow && id < kTargetsRow + 4 * kPerPage)
        {
            const int slot = targetRows_[(id - kTargetsRow) / 4].slot;
            if (slot < 0)
                return;
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slot);
            switch ((id - kTargetsRow) % 4)
            {
                case 0: if (c.kind == K::Value) uibind::writeNorm (v, sp.amount, c.value); break;
                case 1: if (c.kind == K::Index) uibind::writePlain (v, sp.bipolar, c.index != 0 ? 1.0 : 0.0); break;
                case 2: if (c.kind == K::Index) uibind::writePlain (v, sp.bypass, c.index != 0 ? 0.0 : 1.0); break;   // the switch says ON (active): bypassed is its opposite
                default: break;
            }
            modsDirty_ = true;
        }
    }

    // ---- the keyboard page: the native keyboard of the skin (components/native/keyboard); the keys arrive as codes (native_text_entry.h), the text and the OK / CANCEL logic are plain data (kb_)
    /** The keyboard opens with the macro's own name (empty for the default). */
    void beginKeyboard (IInstanceView& inst)
    {
        const auto content = inst.content();
        const std::string current = content != nullptr && editMacro_ >= 0 && editMacro_ < synthyboy::kNumMacros ? content->macroNames[editMacro_] : std::string();
        char title[40];
        std::snprintf (title, sizeof title, "NAME MACRO %d", editMacro_ + 1);
        kb_.begin (title, current.c_str(), synthyboy::kMaxMacroNameChars);
        inst.clearNativeTextKeys();
        publishKeyboard (inst);
    }
    void closeKeyboard (IInstanceView& inst)
    {
        kb_.close();
        inst.clearNativeTextKeys();
        inst.setNativeTextEntry (0, "", "");
    }
    void publishKeyboard (IInstanceView& inst) const
    {
        inst.setNativeTextEntry (textentry::kCtxMacroFirst + editMacro_, kb_.title().c_str(), kb_.display (nativeui::nativetext::kLineLen).c_str());
    }
    /** Applies the keys the host delivered: the text, then OK (the name is the macro's from now on, "" is the default name) or CANCEL (the page closes either way). */
    void updateKeyboard (IInstanceView& inst, UiStack& stack)
    {
        bool edited = false;
        for (int key; (key = inst.takeNativeTextKey()) != 0;)
        {
            const auto outcome = kb_.press (key);
            if (outcome == textentry::Outcome::Edited)
                edited = true;
            else if (outcome == textentry::Outcome::Ok || outcome == textentry::Outcome::Cancel)
            {
                if (outcome == textentry::Outcome::Ok && inst.stateGeneration() == presetGeneration_)
                    inst.setMacroName (editMacro_, synthyboy::sanitizeMacroName (kb_.text(), editMacro_), presetGeneration_);
                closeKeyboard (inst);
                stack.back();
                return;
            }
        }
        if (edited)
            publishKeyboard (inst);
    }

    /** Fixed hardware Q-Link mapping: Q 1..16 = macro.1..16 in four hardware banks; focusing a card never swaps slots. */
    void publishQGroup (IInstanceView& v)
    {
        if (pageTop_ == kPageTargets)
        {
            std::snprintf (qName_, sizeof qName_, "MACRO %d TARGETS", targetMacro_ + 1);
            qSlots_.publish (v, targets_.numRows(), std::max (0, targets_.activeRow()), [this] (int row, int* t) { modRowTargets (row < kPerPage ? targetRows_[row].slot : -1, t); });
        }
        else if (pageTop_ == kPageList || pageTop_ == kPageKeyboard)   // no group: the knobs do nothing on these pages
        {
            std::snprintf (qName_, sizeof qName_, pageTop_ == kPageList ? "LIST" : "KEYBOARD");
            qSlots_.publish (v, 0, 0, [] (int, int*) {});
        }
        else
        {
            std::snprintf (qName_, sizeof qName_, "MACROS %d-%d", bank_ * 4 + 1, bank_ * 4 + 4);
            qSlots_.publish (v, kBanks, 0, [this] (int bank, int* t)
            {
                for (int k = 0; k < binding::QTable<kBanks>::kSlots; ++k)
                {
                    const int r = kQ.row (bank, k);
                    t[k] = r >= 0 ? macroParams_[r] : -1;
                }
            });
        }
    }

    int w_ = kCanvasW, h_ = kCanvasH;
    int pageTop_ = 0, underList_ = 0, listGroup_ = -1, targetMacro_ = 0, targetsPageIndex_ = 0, bank_ = 0;
    int macroParams_[kNumMacros] = {};
    int macroSource_[kNumMacros] = {};
    ModRowsPage targets_ { ModRowsPage::Kind::Targets };
    NativeModTargets nativeTargets_;
    ModRow targetRows_[kPerPage];

    MacroNames names_;
    int editMacro_ = 0, nameDown_ = -1;
    textentry::Model kb_;
    uint64_t modsSig_ = 0;   // the matrix signature the readout was built from (uibind::modsSignature)
    bool modsDirty_ = true;
    bool gestureDown_ = false;
    nativeui::choicelist::ChoiceList listCells_;
    std::vector<const char*> listNames_;
    int listCurrent_ = -1;   // the row just added in the open group (marked current while the popup stays open)
    const char* listHeader_ = nullptr;

    QSlots qSlots_;
    char qName_[32] = "MACROS 1-4";
    bool nativeGround_ = false;
    bool nativeControls_ = true;
    bool presetSeen_ = false;
    uint64_t presetGeneration_ = 0;
    bool macroInit_ = false;
    unsigned long lastQWriteCount_ = 0;
    float prevMacroVal_[kNumMacros] = {};
};

}} // namespace synthyboy_mpc::overlay

// SynthyBoy - MPC overlay: the envelope UI of the Env tab and of the compact view of the Play page: the parameter binding rows of the six envelopes (binding::Row, one table per envelope), the Q-Link banks (binding::QTable), the geometry of
// the native cells of the host skin, the native bridge, the envelope graph (a display with its handles) and the detail pages (the targets of the envelope, the modulations of one control: ModRowsPage data). The page holds no
// control (the C++ layer has no UI elements); one object per (page view, plugin instance). Pure: no OS headers, no threads of its own; the overlay thread calls update () / touch () / tick () / draw*,
// with the instance as IInstanceView.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it shows (UiStack, ui_stack.h; the element id of this UI is kElementEnv, the pages above it are ours): main = the compact view in the middle third of the Play page (the graph; the four ADSR dials and the selector
// are native cells of the Play skin); full = the page of an Env tab (the graph; every control is a native cell); detail pages above it: the targets of the envelope (the modulation matrix seen from the source), the list that
// picks a new target (groups, then the parameters of a group; the native picker cells: native_choice_list.h), the modulations of one control (a long press on a dial).
// What it does with a touch: the graph gives a Change { id, kind, value } (a handle moved); a native cell of the skin writes its value through the native bridge (consumeNativeEditor) into the row it stands for (row.key, the
// engine table); the write goes through IInstanceView::writeParam (normalised; the plugin tells the host). Every update () reads every parameter back, so host automation, presets and the host's own widgets show on the next frame.
// Units: the time dials and the graph follow `envN.units`: milliseconds (envN.attack ..) or beats (envN.attack_beats ..); the sustain and the three curves have one parameter each.
// Live: the running dots come from LiveValues::envVoiceStage / envVoiceFraction (one per sounding voice, the newest first); an engine that fills only envFineStage / envFineFraction gives the one dot.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../list_end.h"
#include "../native_ui_params.h"
#include "../q_router.h"
#include "../ui/binding.h"
#include "../ui/env_graph.h"
#include "../ui/native_apertures.h"
#include "../ui/play_rows.h"
#include "instance_view.h"
#include "mod_rows_controller.h"
#include "mod_rows_loader.h"
#include "mod_rows_page.h"
#include "modulation_window.h"
#include "../native_choice_list.h"
#include "native_marker_covers.h"
#include "native_mod_targets_ui.h"
#include "page_layout.h"
#include "page_view.h"
#include "q_publish.h"
#include "q_publish_mod.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "ui_stack.h"
#include "synthyboy/readout.h"

namespace synthyboy_mpc { namespace overlay {

class EnvUi
{
public:
    // ---- the element and its pages (UiStack ids)
    static constexpr int kElementEnv = 2;
    static constexpr int kElementPage = kElementEnv;   // the page of an Env tab is the full screen of the element (page_view.h)
    enum Page { kPageTargets = 30, kPageList = 31, kPageMods = 32 };

    // ---- the id spaces (a Change comes out with the id the owner gave)
    enum Id : int
    {
        kGraph = 3, kTargets = 4,
        kDial = 100,                        // 100 + dial index: the dials (the compact view and the full screen share the ids)
        kBeats = 130, kLegato,
        kTargetsBack = 150, kTargetsPage, kTargetsAdd, kTargetsRow = 160,    // 160 + 4 * row + (0 depth, 1 polarity, 2 bypass, 3 remove)
        kModsBack = 600, kModsRow = 610, kModsAddStep = 660, kModsAdd, kModsPage,
        kList = 700, kListBackdrop, kListHeader
    };
    enum DialId : int { kAttack = 0, kDecay, kSustain, kRelease, kACurve, kDCurve, kRCurve, kDelay, kHold, kNumDials };

    // ---- the parameter rows: sixteen per envelope (row index = kRowsPerEnv * (envelope - 1) + slot)
    /** The slots of an envelope's rows: the nine dials (DialId), the units switch (BEATS), the retrigger switch (the engine's `legato_inverted`), then the beats versions of the five time dials. */
    enum Slot : int { kSlotUnits = kNumDials, kSlotLegato, kSlotAttackBeats, kSlotDecayBeats, kSlotReleaseBeats, kSlotDelayBeats, kSlotHoldBeats, kRowsPerEnv };
    static constexpr int kEnvs = 6;
    /** Q-Link: three groups, ADSR [attack, decay, sustain, release], SHAPE [A curve, D curve, R curve], TIME [delay, hold, BEATS, RETRIG]; the beats rows share the slot of their dial (the engine parameter in force is chosen by the units). */
#define SB_ENV_C(ID, N, KEY, QG, QS) binding::Row { ID, "env" #N "." KEY, binding::Kind::Continuous, 0, 0, 0, 0, binding::Format::Engine, nullptr, 0, QG, QS, false }
#define SB_ENV_T(ID, N, KEY, QG, QS) binding::Row { ID, "env" #N "." KEY, binding::Kind::Toggle, 0, 0, 0, 0, binding::Format::Engine, nullptr, 0, QG, QS, false }
#define SB_ENV(N) \
    SB_ENV_C (100, N, "attack", 0, 0), SB_ENV_C (101, N, "decay", 0, 1), SB_ENV_C (102, N, "sustain", 0, 2), SB_ENV_C (103, N, "release", 0, 3), \
    SB_ENV_C (104, N, "attack_curve", 1, 0), SB_ENV_C (105, N, "decay_curve", 1, 1), SB_ENV_C (106, N, "release_curve", 1, 2), \
    SB_ENV_C (107, N, "delay", 2, 0), SB_ENV_C (108, N, "hold", 2, 1), SB_ENV_T (130, N, "units", 2, 2), SB_ENV_T (131, N, "legato_inverted", 2, 3), \
    SB_ENV_C (140, N, "attack_beats", 0, 0), SB_ENV_C (141, N, "decay_beats", 0, 1), SB_ENV_C (143, N, "release_beats", 0, 3), \
    SB_ENV_C (147, N, "delay_beats", 2, 0), SB_ENV_C (148, N, "hold_beats", 2, 1)
    static constexpr binding::Row kRows[kEnvs * kRowsPerEnv] = { SB_ENV (1), SB_ENV (2), SB_ENV (3), SB_ENV (4), SB_ENV (5), SB_ENV (6) };
#undef SB_ENV
#undef SB_ENV_T
#undef SB_ENV_C
    static constexpr int kGroups = 3;
    /** The Q banks as slot numbers of one envelope (add kRowsPerEnv * (envelope - 1) for the row index). */
    static constexpr binding::QTable<kGroups> kQ { { { kAttack, kDecay, kSustain, kRelease }, { kACurve, kDCurve, kRCurve, -1 }, { kDelay, kHold, kSlotUnits, kSlotLegato } } };
    static const char* groupName (int g) noexcept { static const char* const n[kGroups] = { "ADSR", "SHAPE", "TIME" }; return g >= 0 && g < kGroups ? n[g] : ""; }
    /** The row slot of the beats version of a time dial (-1: the dial has none). */
    static constexpr int beatsSlotOf (int slot) noexcept
    {
        return slot == kAttack ? kSlotAttackBeats : slot == kDecay ? kSlotDecayBeats : slot == kRelease ? kSlotReleaseBeats : slot == kDelay ? kSlotDelayBeats : slot == kHold ? kSlotHoldBeats : -1;
    }
    static constexpr const binding::Row& rowOf (int env, int slot) noexcept { return kRows[(env - 1) * kRowsPerEnv + slot]; }

    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kCompactX = 440, kCompactW = 400;       // the middle third of the Play page

    // ---- the geometry of the native cells
    static constexpr int kTopH = 64, kBottomH = 212, kBlockGap = 32, kBlockTitleH = 38, kBlockPad = 6, kKnobH = 84;
    /** The cells of the page of an Env tab: the nine dials, BEATS, RETRIG, the graph, the blocks. */
    struct FullGeometry
    {
        ui::Rect knob[kNumDials], beats, legato, graph, block[kGroups];
    };
    /** The compact view of the Play page: the graph and the four ADSR dial cells. */
    struct CompactView
    {
        ui::Rect graph, plot, knob[4];
    };

    EnvUi() { setCanvas (kCanvasW, kCanvasH); configure (1); }
    ui::Rect previewFullGraphRect() { layoutFull(); return geo_.graph; }

    void setHostBackground (bool on) noexcept { nativeGround_ = on; }
    bool hostBackground() const noexcept
    {
        return nativeGround_ && page_ && stackDepth_ == 1 && pageTop_ == 0
            && w_ == page::kW && h_ == page::kH && &ui::theme::L() == &ui::theme::kLook1;
    }

    bool isNativeControl (int x, int y) const noexcept { return listShown() || nativeCellAt (x, y); }

    /** The envelope this UI shows: on the page of a tab (page_view.h) the one the hardware sub-tab names (Env 1 .. Env 6: the view's own instance number, no selector on the screen, nothing shared with the Play page); on the compact
        view of the Play page the shared Play selection (Play Env, chunk saved). */
    int shownEnv (const IInstanceView& inst) const noexcept { return pageEnv_ > 0 ? pageEnv_ : uibind::selectedEnv (inst); }

    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        const ui::Rect tab { 0, kTabY, w, kTabH };
        layoutCompact();
        if (page_)
            layoutFull();
        targets_.place (tab);
        mods_.place (tab);
        targets_.back.setId (kTargetsBack);
        targets_.page.setId (kTargetsPage);
        targets_.add.setId (kTargetsAdd);
        mods_.page.setId (kModsPage);
        mods_.back.setId (kModsBack);
        mods_.add.setId (kModsAdd);
        for (int r = 0; r < ModRowsPage::kPerPage; ++r)
        {
            targets_.setRowIds (r, kTargetsRow + 4 * r, kTargetsRow + 4 * r + 1, kTargetsRow + 4 * r + 2, kTargetsRow + 4 * r + 3);
            mods_.setRowIds (r, kModsRow + 4 * r, kModsRow + 4 * r + 1, kModsRow + 4 * r + 2, kModsRow + 4 * r + 3);
        }
    }

    /** Reads the instance: the selected envelope, every value of the visible controls, the modulations of the dials, the pages of the stack, the dots of the voices, the Q group. */
    void update (IInstanceView& inst, int highlight, const UiStack& stack, double /*nowMs*/, const synthyboy::LiveValues* live)
    {
        highlight_ = highlight;
        const uint64_t generation = inst.stateGeneration();
        if (selectorInstance_ != &inst || selectorGeneration_ != generation)
        {
            compactGraph_.cancelGesture();
            fullGraph_.cancelGesture();
            gesture_ = nullptr;
            gestureDown_ = false;
            selectorInstance_ = &inst;
            selectorGeneration_ = generation;
            modsDirty_ = true;
        }
        const int sel = shownEnv (inst);   // the page of a tab: its sub-tab's envelope; the compact view of the Play page: the Play selection (Play Env, chunk saved)
        if (sel != sel_ || ! configured_)
            configure (sel);
        selectedSource_ = uibind::envSource (sel_);
        const int unitsIdx = param_[kSlotUnits];
        const bool nextBeats = unitsIdx >= 0 && inst.param (unitsIdx) >= 0.5f;
        if (nextBeats != beats_)
        {
            // The zoom window is expressed in the old axis unit; preserve its duration and retire an in-flight graph edit.
            const double scale = ui::envgraph::axisTimeScale (beats_, nextBeats, inst.bpm());
            for (auto& view : graphView_)
                view.zoom *= scale;
            compactGraph_.cancelGesture();
            fullGraph_.cancelGesture();
            if (gesture_ == &compactGraph_ || gesture_ == &fullGraph_)
            {
                gesture_ = nullptr;
                gestureDown_ = false;
            }
        }
        beats_ = nextBeats;
        const bool open = stack.depth() > 0 && stack.element() == kElementEnv;
        if (open && stack.top() == kPageMods)
        {
            const int parameter = paramOfId (modsTarget_);
            const uint64_t preset = inst.stateGeneration();
            if (modsCtx_.generation != preset || modsCtx_.param != parameter)
            {
                dropGesture();
                modsCtx_.generation = preset;
                modsDirty_ = true;
                addList_.close();
            }
        }
        if (open && stackDepth_ == 0)
            activeGroup_ = 0;
        stackDepth_ = open ? stack.depth() : 0;
        otherOpen_ = stack.depth() > 0 && ! open;
        syncPages (open ? stack : idle_, inst);
        const uint64_t modsSig = uibind::modsSignature (inst);
        if (modsSig != modsSig_ || modsDirty_)
        {
            refreshMods (inst);
            modsSig_ = modsSig;
            modsDirty_ = false;
        }
        pullGraph (inst, live);
        if (open)
            inst.setUiFullOpen (stack.depth() > 1);
        else if (stack.isMain())
            inst.setUiFullOpen (false);
        publishQGroup (inst);
    }

    /** The page of the Env tab (page_view.h): the full screen of the envelope the hardware sub-tab names, nothing to close. */
    void update (IInstanceView& inst, UiStack& stack, double nowMs, const page::Input& in)
    {
        if (! page_)
        {
            page_ = true;
            layoutFull();
        }
        pageEnv_ = std::clamp (in.instance, 1, kEnvs);
        if (selectorInstance_ != &inst || selectorGeneration_ != inst.stateGeneration())
        {
            inst.suspendNativeEnvEditor();
            nativeGestureBlocked_ = nativeGestureField_ >= 0;
            gesture_ = nullptr;
            gestureDown_ = false;
        }
        else if (stack.depth() == 1 && stack.element() == kElementEnv && shownEnv (inst) == sel_)
        {
            const auto& targets = nativeCells_[nativeui::env::Targets];
            float action = 0.0f;
            if (targets.target >= 0 && inst.takeNativeEnvField (nativeui::env::Targets, targets, action) && action >= 0.5f)
                stack.openDetail (kPageTargets);   // an opening detail owns the frame before the virtual selector is read
        }
        update (inst, 2, stack, nowMs, in.live);
        syncNativeTargets (inst, stack);
        publishNativeEditor (inst);
        if (consumeNativeEditor (inst, stack))
        {
            update (inst, 2, stack, nowMs, in.live);
            syncNativeTargets (inst, stack);
            publishNativeEditor (inst);
        }
    }
    /** The whole picture of the page: its ground, the full screen or the page above it, the running dots, the popup. */
    void draw (gpu::SceneBuilder& sb) const
    {
        drawPage (sb);
        drawLive (sb);
    }

    bool isMain() const noexcept { return stackDepth_ == 0; }
    int selection() const noexcept { return sel_; }
    bool beats() const noexcept { return beats_; }
    int topPage() const noexcept { return pageTop_; }
    int activeQ() const noexcept { return activeGroup_; }
    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }

    // ---- the drawing (a picture is one scene of cached cells, then the live parts, then the popups)
    /** The compact view (main state): the graph and the Q focus of the bank (the host draws everything else of the Play page). */
    void drawCompact (gpu::SceneBuilder& sb) const
    {
        const ui::Rect atk = compactView_.knob[0];
        const ui::Rect dec = compactView_.knob[1];
        const ui::Rect sus = compactView_.knob[2];
        const ui::Rect rel = compactView_.knob[3];
        compactGraph_.draw (sb);
        if (highlight_ == 2 && ! ui::QGroup::wideDevice())
            drawBank (sb, ui::Rect::unite (ui::Rect::unite (atk, dec), ui::Rect::unite (sus, rel)));
    }
    /** The graph of the full screen, and the page of the stack above it (the targets, the modulations of a control; the cells of both and the lists are native). */
    void drawPage (gpu::SceneBuilder& sb) const
    {
        if (hostBackground())
        {
            char name[8];
            std::snprintf (name, sizeof name, "env%d", std::clamp (pageEnv_, 1, kEnvs));
            drawNativeMarkerCovers (sb, name);   // the shown tab's own covers
            fullGraph_.draw (sb);
            return;
        }
        if (pageTop_ == 0)
        {
            ui::drawNativeCanvas (sb, ui::Rect { 0, kTabY, w_, kTabH }, nativeApertures());
            fullGraph_.draw (sb);
            return;
        }
        if (pageTop_ == kPageTargets)
            targets_.draw (sb);
        else if (pageTop_ == kPageMods)
            mods_.draw (sb);
    }
    /** The running dots (the graph that is on screen). */
    void drawLive (gpu::SceneBuilder& sb) const
    {
        if (stackDepth_ == 0)
            compactGraph_.drawLive (sb);
        else if (pageTop_ == 0)
            fullGraph_.drawLive (sb);
    }
    /** What the current state draws, as one number (the picture changes when it does): a scene of everything, the live dots included. */
    uint32_t drawHash (gpu::SceneData& scratch) const
    {
        gpu::SceneBuilder sb (scratch);
        sb.begin (gpu::kKindPlay, 0, w_, h_);
        if (stackDepth_ == 0)
            drawCompact (sb);
        else
            drawPage (sb);
        drawLive (sb);
        return page::sceneHash (scratch) ^ static_cast<uint32_t> (stackDepth_ * 7 + pageTop_);
    }
    /** The touch hit this UI's drawing (the main state: the middle third; any other state: the whole tab). */
    bool covers (int x, int y) const noexcept
    {
        if (listShown())
            return false;   // the native list cells fill the tab
        if ((pageTop_ == kPageTargets && targets_.nativeHit (x, y))
            || (pageTop_ == kPageMods && mods_.nativeHit (x, y)))
            return false;
        if (stackDepth_ > 0)
        {
            if (pageTop_ == 0 && nativeCellAt (x, y))
                return false;
            return ui::Rect { 0, kTabY, w_, kTabH }.contains (x, y);
        }
        if (! ui::Rect { kCompactX, kTabY + 4, kCompactW, kTabH - 8 }.contains (x, y))
            return false;
        for (const ui::Rect& k : compactView_.knob)
            if (k.contains (x, y))
                return false;
        return true;
    }

    // ----------------------------------------------------------------------------------------------------------------------------------------------------------------------
    /** One touch event in UI pixels (the whole screen), `stack` is the instance's stack (the caller holds its lock). true: the touch belongs to the overlay pages. */
    bool touch (const TouchEvent& ev, UiStack& stack, IInstanceView& inst, double nowMs)
    {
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
            gesture_ = nullptr;
            gestureDown_ = false;
            if (page_ && stackDepth_ == 1 && pageTop_ == 0)
            {
                nativeGestureField_ = nativeFieldAt (x, y);
                nativeGestureTarget_ = nativeGestureField_ >= 0 ? nativeCells_[nativeGestureField_].target : -1;
                nativeGestureBlocked_ = false;
                nativeHold_ = nativeGestureField_ >= 0 && nativeGestureField_ < kNumDials;
                nativeDownX_ = x;
                nativeDownY_ = y;
                nativeDownMs_ = nowMs;
            }
            if (! covers (x, y))
            {
                if (pageTop_ == 0 && stackDepth_ > 0 && ! ui::QGroup::wideDevice())
                {
                    const int group = groupAt (x, y);
                    if (group >= 0)
                    {
                        activeGroup_ = group;
                        publishQGroup (inst);
                    }
                }
                return false;
            }
            if (pageTop_ == kPageTargets || pageTop_ == kPageMods)
            {
                // a touch on a row of the page makes it the active row (the Q group of the page); the cells themselves are the skin's
                uibind::selectRowAt (pageTop_ == kPageMods ? mods_ : targets_, x, y);
                publishQGroup (inst);
                return true;
            }
            ui::Component* top = topComponent();
            if (! top)
                return false;
            gesture_ = top;
            gestureDown_ = true;
            handle (top->touchDown (x, y, nowMs), stack, inst);
            publishQGroup (inst);
            return true;
        }
        if (ev.kind == TouchEvent::Move && nativeHold_ &&
            (std::abs (x - nativeDownX_) > ui::TapGesture::kSlop || std::abs (y - nativeDownY_) > ui::TapGesture::kSlop))
            nativeHold_ = false;
        if (ev.kind == TouchEvent::Up && nativeGestureField_ >= 0)
        {
            nativeHold_ = false;
            nativeGestureField_ = -1;
            nativeGestureBlocked_ = false;
            publishNativeEditor (inst);
        }
        if (! gesture_ || ! gestureDown_)
            return false;
        if (ev.kind == TouchEvent::Move)
            handle (gesture_->touchMove (x, y), stack, inst);
        else
        {
            handle (gesture_->touchUp (x, y), stack, inst);
            gestureDown_ = false;
            gesture_ = nullptr;
        }
        return true;
    }
    void tick (double nowMs, UiStack& stack, IInstanceView& inst)
    {
        if (nativeHold_ && ! nativeGestureBlocked_ && nowMs - nativeDownMs_ >= ui::kLongPressMs)
        {
            const int field = nativeGestureField_;
            nativeHold_ = false;
            handle (ui::Change::modsRequest (kNativeScalarIds[field]), stack, inst);
            syncPages (stack, inst);
            publishNativeEditor (inst);
        }
        if (gesture_ && gestureDown_)
            handle (gesture_->tick (nowMs), stack, inst);
    }
    /** The mouse wheel at (x, y) (UI pixels, `notches` positive away from the user): the graph or the list under the pointer takes it as steps of its own. false: nothing of
        this page lies there, or a finger is down on it. */
    bool wheel (int x, int y, int notches, UiStack& stack, IInstanceView& inst, double nowMs)
    {
        ui::Component* top = topComponent();
        if (gestureDown_)
            return false;
        if (! top || ! covers (x, y))
            return false;
        ui::Change ch;
        if (! top->wheelOver (x, y, notches, ch))
            return false;
        handle (ch, stack, inst);
        (void) nowMs;
        return true;
    }

    bool fingerDown() const noexcept { return gestureDown_ || (nativeHold_ && ! nativeGestureBlocked_); }
    /** Another element's full screen opened or closed: the Q group is published again at the next update (the router keeps what the last page set). */
    void forgetQGroup() noexcept { qSlots_.forget(); }
    void dropGesture() noexcept
    {
        compactGraph_.cancelGesture();
        fullGraph_.cancelGesture();
        gesture_ = nullptr;
        gestureDown_ = false;
        nativeGestureField_ = -1;
        nativeGestureBlocked_ = false;
        nativeHold_ = false;
    }

    // ---- access
    CompactView& compact() noexcept { return compactView_; }
    const CompactView& compact() const noexcept { return compactView_; }
    ui::EnvGraph& graph() noexcept { return stackDepth_ == 0 ? compactGraph_ : fullGraph_; }
    void syncNativeTargets (IInstanceView& inst, UiStack& stack)
    {
        using namespace nativeui::targets;
        const auto before = stack.changes();
        nativeTargets_.update (inst, targets_, pageTop_ == kPageTargets, Env,
                               selectedSource_, targetRows_, [&] (ui::Change change) { handle (change, stack, inst); });
        const auto destination = synthyboy::modDestinationChoiceOf (static_cast<size_t> (modsCtx_.param));
        nativeModulations_.update (inst, mods_, ! addList_.picking && modsContextValid (inst),
            Env, static_cast<int> (destination), modRows_,
            [&] (ui::Change change) { handle (change, stack, inst); }, Modulations);
        publishNativeList (inst, stack);
        if (stack.changes() != before)
        {
            stackDepth_ = stack.depth();
            syncPages (stack, inst);
        }
        if (pageTop_ == kPageTargets || pageTop_ == kPageMods || stack.changes() != before)
            publishQGroup (inst);
    }
    void hideNativeTargets (IInstanceView& inst, bool clearTags = true)
    {
        nativeTargets_.hide (inst, targets_);
        nativeModulations_.hide (inst, mods_);
        listCells_.hide (inst);
        if (clearTags)
            publishNativeTags (inst, false);
        targets_.setNativeControls (false);
        mods_.setNativeControls (false);
    }
    ModRowsPage& targetsPage() noexcept { return targets_; }
    ModRowsPage& modsPage() noexcept { return mods_; }
    /** The engine parameter behind a slot of the shown envelope (the milliseconds / beats version chosen by the units; -1: none). */
    int paramOfSlot (int slot) const noexcept
    {
        if (slot < 0 || slot >= kSlotUnits + 2)
            return -1;
        const int b = beatsSlotOf (slot);
        return beats_ && b >= 0 && param_[b] >= 0 ? param_[b] : param_[slot];
    }
    int timeParam (int stage, bool beats) const noexcept
    {
        static const int kStage[5] = { kDelay, kAttack, kHold, kDecay, kRelease };
        if (stage < 0 || stage >= 5)
            return -1;
        const int s = kStage[stage], b = beatsSlotOf (s);
        return beats && b >= 0 && param_[b] >= 0 ? param_[b] : param_[s];
    }
    /** The number of the targets of the shown envelope. */
    int numTargets() const noexcept { return numTargets_; }
    /** The Env tab was left (page_view_base.h): a selected envelope that is neither used nor edited (a `+` pick the user did not touch) falls back to the last used one (uibind::fallbackSelection). */
    void leftTab (IInstanceView& v)
    {
        dropGesture();
        hideNativeTargets (v, ! page_);   // the page keeps the tag texts readable while away
        selectorInstance_ = nullptr;
        if (page_)
            v.suspendNativeEnvEditor();   // the sub-tab's envelope is its own: no shared selection to fall back (no leaveSelector)
        else
            uibind::leaveSelector (uibind::SelKind::Env, v);
        v.setUiFullOpen (false);
    }
    /** The four targets of the ADSR group of the compact view (the Play view maps the groups of the three thirds together). */
    void compactTargets (int* t) const noexcept { for (int i = 0; i < 4; ++i) t[i] = paramOfSlot (i); }
    void closeOwnedList (UiStack& stack, IInstanceView& inst)
    {
        listCells_.hide (inst);
        if (addList_.picking)
            addList_.close();
        else if (pageTop_ == kPageList)
            stack.back();
    }

private:
    using ModRow = uibind::ModRow;

    static constexpr int kNativeScalarIds[] {
        kDial + kAttack, kDial + kDecay, kDial + kSustain, kDial + kRelease,
        kDial + kACurve, kDial + kDCurve, kDial + kRCurve, kDial + kDelay, kDial + kHold, kBeats, kLegato,
    };
    static_assert (std::size (kNativeScalarIds) == nativeui::env::TagCount);

    bool native() const noexcept { return page_; }
    /** The slot of a control id (-1: none): the dials 100 .. 108, BEATS 130, RETRIG 131. */
    static constexpr int slotOfId (int id) noexcept
    {
        return id >= kDial && id < kDial + kNumDials ? id - kDial : id == kBeats ? kSlotUnits : id == kLegato ? kSlotLegato : -1;
    }
    int paramOfId (int id) const noexcept { return paramOfSlot (slotOfId (id)); }
    static const char* labelOfSlot (int slot) noexcept
    {
        static const char* const n[kNumDials] = { "ATTACK", "DECAY", "SUSTAIN", "RELEASE", "A CURVE", "D CURVE", "R CURVE", "DELAY", "HOLD" };
        return slot >= 0 && slot < kNumDials ? n[slot] : "MODULATIONS";
    }
    /** The colour of envelope n (0 .. 5): the orange to red of the look, a step further along it for every envelope. */
    static uint32_t envColour (int n) noexcept
    {
        const ui::theme::Look& T = ui::theme::L();
        return ui::theme::mix (T.env[0], T.env[1], static_cast<float> (((n % kEnvs) + kEnvs) % kEnvs) / 5.0f);
    }

    // ---- the geometry
    void layoutCompact()
    {
        const ui::Rect third { kCompactX, kTabY + 4, kCompactW, kTabH - 8 };
        const int m = 6, W = third.w - 2 * m;
        const ui::Rect gr = ui::playrows::displayRect (third);
        compactGraph_.place (gr);
        compactGraph_.plotArea = ui::playrows::compactPlotRect (gr);   // Play phase 2: the display has no band; the header cells stand in the header band of the third
        compactGraph_.setId (kGraph);
        compactView_.graph = gr;
        compactView_.plot = compactGraph_.plotArea;
        const int gap = ui::playrows::kControlGap;
        const int by = ui::playrows::controlsLine (third), kh = std::max (kKnobH, (third.bottom() - m - by - gap) / 2);
        const int cw = (W - gap) / 2;
        compactView_.knob[0] = { third.x + m, by, cw, kh };
        compactView_.knob[1] = { third.x + m + cw + gap, by, W - cw - gap, kh };
        compactView_.knob[2] = { third.x + m, by + kh + gap, cw, kh };
        compactView_.knob[3] = { third.x + m + cw + gap, by + kh + gap, W - cw - gap, kh };
    }
    void layoutFull()
    {
        const ui::Rect tab { 0, kTabY, w_, kTabH };
        const int m = 8, W = tab.w - 2 * m;
        FullGeometry g;
        // ---- the top bar (the TARGETS button is in the skin's Env header): only the upper bound of the graph
        const ui::Rect top { tab.x + m, tab.y + m, W, kTopH - m };
        // ---- the bottom band: three blocks (a Q group each), in proportion to their cells, with a wide gap between the groups
        const int bandY = tab.bottom() - m - kBottomH;
        const int unit = (W - 2 * kBlockGap) / 10;   // ADSR four cells, SHAPE three, TIME three (BEATS over RETRIG in its last cell)
        const int bw[3] = { 4 * unit, 3 * unit, W - 2 * kBlockGap - 7 * unit };
        int bx = tab.x + m;
        for (int i = 0; i < 3; ++i)
        {
            g.block[i] = { bx, bandY, bw[i], kBottomH };
            bx += bw[i] + kBlockGap;
        }
        ui::Rect c[4];
        pagegeo::blockCells (g.block[0], kBlockTitleH, kBlockPad, 4, pagegeo::kGap, c);
        for (int i = 0; i < 4; ++i)
            g.knob[kAttack + i] = c[i];
        pagegeo::blockCells (g.block[1], kBlockTitleH, kBlockPad, 3, pagegeo::kGap, c);
        for (int i = 0; i < 3; ++i)
            g.knob[kACurve + i] = c[i];
        pagegeo::blockCells (g.block[2], kBlockTitleH, kBlockPad, 3, pagegeo::kGap, c);
        g.knob[kDelay] = c[0];
        g.knob[kHold] = c[1];
        const int half = (c[2].h - pagegeo::kGap) / 2;
        g.beats = { c[2].x, c[2].y, c[2].w, half };
        g.legato = { c[2].x, c[2].bottom() - half, c[2].w, half };
        // ---- the middle: the graph (the whole width)
        const int midY = top.bottom() + 4, midH = bandY - m - midY;
        g.graph = { tab.x + m, midY, W, std::max (0, midH) };
        geo_ = g;
        fullGraph_.place (g.graph);
        fullGraph_.setId (kGraph);
    }
    /** The rectangle of native field `field` (nativeui::env::Field): a dial, BEATS, RETRIG (TARGETS is the header button, no cell here). */
    ui::Rect cellOf (int field) const noexcept
    {
        namespace n = nativeui::env;
        if (field >= 0 && field < kNumDials)
            return geo_.knob[field];
        switch (field)
        {
            case n::Beats: return geo_.beats;
            case n::Retrig: return geo_.legato;
            default: return {};
        }
    }
    bool nativeCellAt (int x, int y) const noexcept
    {
        if (! native())
            return false;
        for (int f = 0; f < nativeui::env::kFields; ++f)
            if (cellOf (f).contains (x, y))
                return true;
        return false;
    }
    /** The group whose native cells hold (x, y): ADSR 0, SHAPE 1, TIME 2 (-1: none). */
    int groupAt (int x, int y) const noexcept
    {
        for (int g = 0; g < kGroups; ++g)
            for (int k = 0; k < 4; ++k)
            {
                const int s = kQ.row (g, k);
                if (s >= 0 && slotCell (s).contains (x, y))
                    return g;
            }
        return -1;
    }
    ui::Rect slotCell (int slot) const noexcept { return slot == kSlotUnits ? geo_.beats : slot == kSlotLegato ? geo_.legato : slot >= 0 && slot < kNumDials ? geo_.knob[slot] : ui::Rect {}; }
    std::array<ui::Rect, nativeui::env::kFields + 1> nativeApertures() const noexcept
    {
        std::array<ui::Rect, nativeui::env::kFields + 1> areas {};
        if (! native())
            return areas;
        for (int f = 0; f < nativeui::env::kFields; ++f)
            areas[f] = cellOf (f);
        return areas;
    }
    static void drawBank (gpu::SceneBuilder& sb, const ui::Rect& frame)
    {
        if (frame.empty())
            return;
        ui::Pen pen (sb, true, false);
        ui::Cell cell (sb, ui::Rect::unite (frame, ui::Pen::qMarkerRect (frame)));
        pen.qFocus (frame);
    }

    // ---- the native bridge
    int nativeFieldAt (int x, int y) const noexcept
    {
        for (int field = 0; field < nativeui::env::TagCount; ++field)
            if (cellOf (field).contains (x, y))
                return field;
        return -1;
    }

    void publishNativeEditor (IInstanceView& inst) noexcept
    {
        namespace n = nativeui::env;
        if (! page_)
            return;
        const bool visible = stackDepth_ == 1 && pageTop_ == 0;
        nativeCells_.fill ({});
        if (visible)
        {
            for (int field = 0; field < n::TagCount; ++field)
            {
                const int slot = slotOfId (kNativeScalarIds[field]);
                const int target = paramOfSlot (slot);
                const int kind = rowOf (sel_, slot).kind == binding::Kind::Toggle ? nativeui::kFxToggle : nativeui::kFxDial;
                nativeCells_[field] = { target, target, kind };
            }
            // The TARGETS press (skin envHeader: HdrTargets, an env::Navigation handle) is an action, never a write of an engine parameter. Its cell
            // targets the sustain parameter only to identify the envelope: a stale press from another envelope is rejected by the bank.
            nativeCells_[n::Targets] = { param_[kSustain], param_[kSustain], nativeui::kFxToggle };
            nativeCells_[n::Fit] = nativeCells_[n::Targets];   // the fit button of the header (skin envHeader: HdrFit): an action of the same kind
        }
        if (nativeGestureField_ >= 0)
        {
            auto& held = nativeCells_[nativeGestureField_];
            nativeGestureBlocked_ |= held.target != nativeGestureTarget_;
            if (nativeGestureBlocked_)
                held = {};
        }
        inst.setNativeEnvTargetCount (numTargets_);
        inst.setNativeEnvEditor (visible, nativeCells_.data());
        publishNativeTags (inst, visible);
    }
    /** What the envelope modulates, as the text lines of the tags in the top bar (nativeui::nativetext::EnvTag0 .., native Labels of the Env tabs): the first targets that fit (three) and "+n" for the rest. */
    void publishNativeTags (IInstanceView& inst, bool visible) const noexcept
    {
        namespace t = nativeui::nativetext;
        const int slots = 3;
        const int shown = visible ? std::min ({ numTargetLines_, numTargets_, slots }) : 0;
        inst.setNativeEnvTagCount (shown);
        for (int i = 0; i < 3; ++i)
            inst.setNativeText (t::EnvTag0 + i, i < shown ? targetLines_[i] : "");
        char rest[12] = {};
        if (visible && numTargets_ > shown)
            std::snprintf (rest, sizeof rest, "+%d", numTargets_ - shown);
        inst.setNativeText (t::EnvTagMore, rest);
    }

    bool consumeNativeEditor (IInstanceView& inst, UiStack& stack)
    {
        if (stackDepth_ != 1 || pageTop_ != 0)
            return false;
        namespace n = nativeui::env;
        auto take = [&] (int field, float& value)
        {
            const auto& cell = nativeCells_[field];
            return cell.target >= 0 && inst.takeNativeEnvField (field, cell, value);
        };
        float value = 0.0f;
        if (take (n::Targets, value) && value >= 0.5f)
        {
            stack.openDetail (kPageTargets);
            return true;
        }
        if (take (n::Fit, value) && value >= 0.5f)
        {
            graphView_[1].fill = true;   // the fit button of the header: the envelope fills the graph again
            return true;
        }
        // The units switch takes precedence over queued edits in the old domain.
        if (take (n::Beats, value))
        {
            uibind::writeNorm (inst, nativeCells_[n::Beats].target, value);
            return true;
        }
        for (int field = 0; field < n::TagCount; ++field)
            if (field != n::Beats && take (field, value))
                uibind::writeNorm (inst, nativeCells_[field].target, value);
        return false;
    }

    // ======================================================================================================================================================================
    // building: the selected envelope decides the parameters behind the rows
    void configure (int sel)
    {
        sel_ = sel;
        configured_ = true;
        for (int s = 0; s < kRowsPerEnv; ++s)
            param_[s] = rowOf (sel, s).hasParam() ? uibind::indexOfKey (rowOf (sel, s).key) : -1;
        pageTop_ = 0;
        underList_ = 0;
        modsDirty_ = true;
        qSlots_.clear();
        qSlots_.forget();
        compactGraph_.cancelGesture();
        fullGraph_.cancelGesture();
        gesture_ = nullptr; gestureDown_ = false;
        activeGroup_ = 0;
    }

    // ======================================================================================================================================================================
    // reading
    /** The shape of envelope `n` (1 .. 6) from the parameters: normalised times, the sustain level, the curves; false when the table has none of it. */
    bool shapeOf (const IInstanceView& v, int n, bool beats, ui::envgraph::Shape& s, ui::envgraph::Shape* def) const
    {
        const std::string pre = "env" + std::to_string (n) + ".";
        static const char* const kTime[5] = { "delay", "attack", "hold", "decay", "release" };
        const int units = uibind::indexOfKey (pre + "units");
        const bool b = units >= 0 ? v.param (units) >= 0.5f : beats;
        for (int i = 0; i < 5; ++i)
        {
            const int p = uibind::indexOfKey (pre + kTime[i] + (b ? "_beats" : ""));
            if (p < 0)
                return false;
            s.t[i] = uibind::normOf (p, v.param (p));
            s.timeMs[i] = static_cast<double> (v.param (p));
            if (def != nullptr)
            {
                def->t[i] = uibind::normOf (p, uibind::info (p).def);
                def->timeMs[i] = static_cast<double> (uibind::info (p).def);
            }
        }
        const int sp = uibind::indexOfKey (pre + "sustain");
        if (sp < 0)
            return false;
        s.sustain = std::clamp (static_cast<double> (v.param (sp)) / 100.0, 0.0, 1.0);
        if (def != nullptr)
            def->sustain = static_cast<double> (uibind::info (sp).def) / 100.0;
        static const char* const kCurve[3] = { "attack_curve", "decay_curve", "release_curve" };
        for (int i = 0; i < 3; ++i)
        {
            const int p = uibind::indexOfKey (pre + kCurve[i]);
            if (p < 0)
                return false;
            s.curve[i] = static_cast<double> (v.param (p));
            if (def != nullptr)
                def->curve[i] = static_cast<double> (uibind::info (p).def);
        }
        return true;
    }
    void pullGraph (IInstanceView& v, const synthyboy::LiveValues* live)
    {
        for (int gi = 0; gi < 2; ++gi)
        {
            ui::EnvGraph::State& st = (gi == 0 ? compactGraph_ : fullGraph_).state;
            st.selected = graphView_[gi].selected;   // the view state of the graph is the page's: the graph stores none of it
            st.fill = graphView_[gi].fill;
            st.zoom = graphView_[gi].zoom;
            ui::envgraph::Shape s, d;
            if (! shapeOf (v, sel_, beats_, s, &d))
                continue;
            st.shape = s;
            st.defaults = d;
            st.colour = envColour (sel_ - 1);
            st.beats = beats_;
            st.ghost = false;
            if (sel_ != 1)
            {
                ui::envgraph::Shape gs;
                const int unitsIdx = uibind::indexOfKey ("env1.units");
                const bool gb = unitsIdx >= 0 && v.param (unitsIdx) >= 0.5f;   // ENV 1 in beats or in ms: its own switch
                if (shapeOf (v, 1, gb, gs, nullptr))
                {
                    // Convert geometry rather than normalised parameters: converted durations may legally exceed the destination parameter's range.
                    st.ghost = true;
                    st.ghostShape = gs;
                    st.ghostBeats = gb;
                    st.ghostTimeScale = ui::envgraph::axisTimeScale (gb, beats_, v.bpm());
                }
            }
            if (param_[kSustain] >= 0 && timeParam (3, beats_) >= 0)
            {
                char t[16];
                uibind::formatValue (uibind::info (timeParam (3, beats_)), v.param (timeParam (3, beats_)), t, sizeof t);
                std::snprintf (st.decayTime, sizeof st.decayTime, "%.15s", t);   // under the axis: the time under DECAY, the level under SUSTAIN
                std::snprintf (st.sustainText, sizeof st.sustainText, "%.0f%%", static_cast<double> (v.param (param_[kSustain])));
            }
            // the dots: one per sounding voice (newest first); an engine without them gives the one the fine read-out has
            st.numDots = 0;
            if (live != nullptr)
            {
                const int e = sel_ - 1;
                const int maxDots = gi == 0 ? 1 : ui::EnvGraph::kMaxDots;   // Play (compact): one key press, one dot (the newest note); the full page shows every voice
                for (int i = 0; i < synthyboy::LiveValues::kReadVoices && st.numDots < maxDots; ++i)
                {
                    const int stage = static_cast<int> (live->envVoiceStage[e][i] + 0.5f);
                    if (stage >= 1 && stage <= 6)
                        st.dots[st.numDots++] = { stage, quantise (live->envVoiceFraction[e][i]) };
                }
                if (st.numDots == 0)
                {
                    const int stage = static_cast<int> (live->envFineStage[e] + 0.5f);
                    if (stage >= 1 && stage <= 6)
                        st.dots[st.numDots++] = { stage, quantise (live->envFineFraction[e]) };
                }
            }
        }
    }
    static float quantise (float f) noexcept { return std::round (std::clamp (f, 0.0f, 1.0f) * 256.0f) / 256.0f; }

    // ---- what the envelope drives and which envelopes have targets
    void refreshMods (IInstanceView& v)
    {
        // what the envelope drives: the slots of the matrix with this source
        int slots[uibind::kMaxTargetSlots];
        numTargets_ = uibind::slotsOfSource (v, selectedSource_, slots, uibind::kMaxTargetSlots);
        for (int i = 0; i < 3; ++i)
            targetLines_[i][0] = '\0';
        numTargetLines_ = std::min (3, numTargets_);
        for (int i = 0; i < numTargetLines_; ++i)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slots[i]);
            char name[40];
            ui::setText (name, sizeof name, uibind::slotDestinationLabel (v, slots[i], static_cast<int> (std::lround (v.param (sp.destination)))).c_str());
            std::snprintf (targetLines_[i], sizeof targetLines_[i], "%.28s  %+.0f%%", name, static_cast<double> (v.param (sp.amount)));
        }
        uint8_t mask = 0;
        for (int s = 0; s < synthyboy::kNumModSlots; ++s)
        {
            const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (s);
            if (sp.source < 0 || sp.destination < 0)
                continue;
            if (std::lround (v.param (sp.destination)) > 0 || v.externalTargetPresent (s))
            {
                const int src = static_cast<int> (std::lround (v.param (sp.source)));
                if (src >= 1 && src <= kEnvs)
                    mask |= static_cast<uint8_t> (1u << (src - 1));
            }
        }
        targetMask_ = mask;
        if (pageTop_ == kPageTargets || (pageTop_ == kPageList && underList_ == kPageTargets))
            loadTargets (v, false);
        else if (pageTop_ == kPageMods && modsCtx_.param >= 0)
            loadMods (v);
    }

    // ======================================================================================================================================================================
    // the pages above the full screen
    void syncPages (const UiStack& stack, IInstanceView& inst)
    {
        const int top = stack.depth() >= 2 ? stack.top() : 0;
        const int sig = top * 16 + (top == kPageMods ? modsTarget_ & 0xff : 0);
        if (top == pageTop_ && sig == pageSig_)
            return;
        if (gesture_ != nullptr && pageTop_ != top)
            dropGesture();
        if (top == kPageList && pageTop_ != kPageList)
            underList_ = pageTop_;
        const bool fromTargetsList = pageTop_ == kPageList && underList_ == kPageTargets;
        pageTop_ = top;
        pageSig_ = sig;
        modsDirty_ = true;
        qSlots_.forget();
        switch (top)
        {
            case kPageTargets: if (! fromTargetsList) targetsPageIndex_ = 0; loadTargets (inst, true); break;
            case kPageMods: loadMods (inst); break;
            case kPageList: addList_.openGroups (listCells_); break;
            default: activeGroup_ = 0; break;
        }
    }

    // ---- the targets page: the rows of the matrix whose source is this envelope
    ModRow targetRows_[ModRowsPage::kPerPage];
    void loadTargets (const IInstanceView& v, bool fresh)
    {
        char title[16];
        std::snprintf (title, sizeof title, "ENV %d", sel_);
        uibind::loadTargets (targets_, targetRows_, targetsPageIndex_, v, selectedSource_, title, ui::theme::sourceColour ("ENV"), fresh);   // the colour of the source on the depth arcs of the dials
    }

    // ---- the list that picks a new target (the groups of the destinations, then the parameters of a group) or a source (the host list, as it is)
    uibind::AddList addList_;
    /** The add-target / add-source list is on the screen as the native picker cells (nativeui::modboard; the list panel). */
    bool listShown() const noexcept { return pageTop_ == kPageList || (pageTop_ == kPageMods && addList_.picking); }
    void publishNativeList (IInstanceView& inst, UiStack& stack)
    {
        if (! native() || ! listShown())
        {
            listCells_.hide (inst);
            return;
        }
        nativeui::choicelist::ChoiceList::Data data;
        addList_.fill (data);
        listCells_.publish (inst, data,
            [&] (int index) { handle (ui::Change::indexed (kList, index, 1.0), stack, inst); },
            [&] { if (addList_.picking) addList_.close(); else handle (ui::Change::request (kListBackdrop), stack, inst); },
            [&] { if (! addList_.picking) handle (ui::Change::request (kListHeader), stack, inst); });
    }

    // ---- the modulations page of one control (a long press on a dial or a switch)
    ModRow modRows_[ModRowsPage::kPerPage];
    NativeModTargets nativeModulations_;
    uibind::ModsContext modsCtx_;
    int modsTarget_ = 0;
    bool modsContextValid (const IInstanceView& inst) const noexcept
    {
        if (! modsCtx_.valid (inst, pageTop_ == kPageMods) || shownEnv (inst) != sel_)
            return false;
        const int units = param_[kSlotUnits];
        const bool beats = units >= 0 && inst.param (units) >= 0.5f;
        const int slot = slotOfId (modsTarget_);
        const int b = beatsSlotOf (slot);
        const int p = slot < 0 ? -1 : (beats && b >= 0 && param_[b] >= 0 ? param_[b] : param_[slot]);
        return p == modsCtx_.param;
    }

    void loadMods (const IInstanceView& v, int focusSlot = -1)
    {
        const int target = paramOfId (modsTarget_);
        char title[13] = "MODULATIONS";
        modsCtx_.retarget (target);
        const int slotId = slotOfId (modsTarget_);
        if (modsCtx_.param >= 0 && slotId >= 0 && slotId < kNumDials)
            std::snprintf (title, sizeof title, "%.12s", labelOfSlot (slotId));
        uibind::loadModulations (mods_, modRows_, modsCtx_, v, selectedSource_, title, focusSlot);
        uibind::showTargetValue (mods_, v, modsCtx_.param);
    }
    // ======================================================================================================================================================================
    // the touch: the graph, the list; the cells of the skin are the host's
    ui::Component* topComponent() noexcept
    {
        if (stackDepth_ == 0)
            return &compactGraph_;
        if (listShown())
            return nullptr;
        if (pageTop_ == 0)
            return &fullGraph_;
        return nullptr;
    }

    void handle (const ui::Change& c, UiStack& stack, IInstanceView& v)
    {
        if (! c)
            return;
        using K = ui::ChangeKind;
        const int id = c.id;
        if (targetsRowCommand (c, v) || modsRowCommand (c, v))
            return;
        if (c.kind == K::Request)
        {
            switch (id)
            {
                case kModsBack:
                    if (addList_.picking)
                        addList_.close();
                    else
                        stack.back();
                    return;
                case kModsAdd:
                    if (modsContextValid (v))
                        addList_.openSources (listCells_, selectedSource_);
                    return;
                case kTargetsBack: case kListBackdrop: addList_.close(); stack.back(); return;
                case kTargets: stack.openDetail (kPageTargets); return;
                case kTargetsAdd: stack.openDetail (kPageList); return;
                case kListHeader: { addList_.leaveGroup (listCells_); return; }
                case kGraph: applyViewEdit ((stackDepth_ == 0 ? compactGraph_ : fullGraph_).edit()); return;   // the graph asks: a handle was touched, the ruler was dragged
                default: break;
            }
            return;
        }
        if (c.kind == K::ModsRequest)
        {
            modsCtx_.begin (v.stateGeneration());
            addList_.close();
            modsTarget_ = id;
            stack.openDetail (kPageMods);
            return;
        }
        if (id == kList && c.kind == K::Index)
        {
            addList_.choose (listCells_, c.index, [&] (int source) { addModulation (v, source); }, [&] (int destChoice) { addTarget (v, destChoice); });
            return;
        }
        if (id == kTargetsPage && c.kind == K::Index)
        {
            targetsPageIndex_ = c.index;
            loadTargets (v, true);
            return;
        }
        if (id == kModsPage && c.kind == K::Index && modsContextValid (v))
        {
            modsCtx_.pageIndex = c.index;
            loadMods (v);
            return;
        }
        // ---- the graph: the handle that was moved
        if (id == kGraph)
            applyEdit ((stackDepth_ == 0 ? compactGraph_ : fullGraph_).edit(), v);
    }

    /** The graph asked for a change of its view state (a Request of its id): the page keeps it and gives it back with the next update (pullGraph). */
    void applyViewEdit (const ui::EnvGraph::Edit& e) noexcept
    {
        GraphView& gv = graphView_[stackDepth_ == 0 ? 0 : 1];
        switch (e.handle)
        {
            case ui::EnvGraph::kSelect: gv.selected = e.touched; break;
            case ui::EnvGraph::kZoom: gv.fill = false; gv.zoom = e.level; break;   // a drag along the ruler leaves the filled picture
            default: break;
        }
    }
    /** A handle of the graph was moved: the parameters it stands for. */
    void applyEdit (const ui::EnvGraph::Edit& e, IInstanceView& v)
    {
        const int units = param_[kSlotUnits];
        if (selectorInstance_ != &v || selectorGeneration_ != v.stateGeneration() || shownEnv (v) != sel_
            || (units >= 0 && (v.param (units) >= 0.5f) != beats_))
            return;   // reject an edit computed for a previous preset, instance or time unit
        using namespace ui::envgraph;
        if (e.handle >= Delay && e.handle < kNumHandles)
            graphView_[stackDepth_ == 0 ? 0 : 1].selected = e.handle;   // a handle that is dragged (or reset) is the selected one
        if (e.handle >= Delay && e.handle <= Release)
        {
            const int p = timeParam (e.handle == Release ? 4 : e.handle, beats_);
            if (p >= 0)
                uibind::writeNorm (v, p, e.t);
            if (e.handle == Decay && param_[kSustain] >= 0)
                uibind::writeNorm (v, param_[kSustain], e.level);
        }
        else if (e.handle >= CurveA && e.handle <= CurveR)
        {
            const int p = param_[kACurve + (e.handle - CurveA)];
            if (p >= 0)
                uibind::writePlain (v, p, e.curve);
        }
    }
    void addTarget (IInstanceView& v, int destChoice)
    {
        if (uibind::addTarget (v, selectedSource_, destChoice, targetsPageIndex_, targets_, [&] { loadTargets (v, true); }))
            modsDirty_ = true;
    }
    /** A change of a cell of a row of the targets page (the native cells of the skin). */
    bool targetsRowCommand (const ui::Change& c, IInstanceView& v)
    {
        const uibind::RowCell rc = uibind::rowCellOf (c.id, kTargetsRow);
        if (rc.row < 0)
            return false;
        const uibind::RowEdit edit = uibind::editRow (v, targetRows_[rc.row].slot, rc.cell, c);
        if (edit != uibind::RowEdit::None)
            modsDirty_ = true;
        if (edit == uibind::RowEdit::Removed)
            loadTargets (v, true);
        return true;
    }
    /** A change of a cell of a row of the modulations page of a control. */
    bool modsRowCommand (const ui::Change& c, IInstanceView& v)
    {
        const uibind::RowCell rc = uibind::rowCellOf (c.id, kModsRow);
        if (rc.row < 0)
            return false;
        const ModRow row = modRows_[rc.row];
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
    void addModulation (IInstanceView& v, int source)
    {
        if (! modsContextValid (v))
            return;
        if (const int slot = uibind::ensureModulationSource (v, modsCtx_.param, source); slot >= 0)
            loadMods (v, slot);
    }

    // ======================================================================================================================================================================
    // the Q group: the four targets the hardware knobs are mapped to
    /** The groups of the page in reading order, published to the sixteen Q slots (q_publish.h): the compact view has ADSR; the full screen ADSR, SHAPE, TIME (the active one on Q 1 .. 4, the next on 5 .. 16); the
        targets and modulation pages one group per row. */
    void publishQGroup (IInstanceView& v)
    {
        if (otherOpen_)
            return;   // the Q group belongs to the page of another element
        const char* name = "";
        if (stackDepth_ == 0)
        {
            name = groupName (0);
            return;   // the main state: the Play view publishes the three groups of the page together (PlayView::publishQ)
        }
        else if (pageTop_ == kPageTargets || pageTop_ == kPageMods)
        {
            const bool tg = pageTop_ == kPageTargets;
            name = tg ? "Targets" : "Mods";
            const ModRow* rows = tg ? targetRows_ : modRows_;
            ModRowsPage& page = tg ? targets_ : mods_;
            const int n = page.numRows(), act = page.activeRow();
            qSlots_.publish (v, n, act, [&] (int row, int* t) { modRowTargets (row >= 0 && row < ModRowsPage::kPerPage ? rows[row].slot : -1, t); });
        }
        else if (pageTop_ == kPageList)
        {
            name = "List";
            qSlots_.publish (v, 0, 0, [] (int, int*) {});
        }
        else
        {
            name = groupName (activeGroup_);
            qSlots_.publish (v, kGroups, activeGroup_, [&] (int g, int* t)
            {
                for (int k = 0; k < 4; ++k)
                    t[k] = kQ.row (g, k) >= 0 ? paramOfSlot (kQ.row (g, k)) : -1;
            });
        }
        ui::setText (qName_, sizeof qName_, name);
    }

    // ======================================================================================================================================================================
    ui::EnvGraph compactGraph_, fullGraph_;
    CompactView compactView_;
    FullGeometry geo_;
    ModRowsPage targets_ { ModRowsPage::Kind::Targets };
    NativeModTargets nativeTargets_;
    ModRowsPage mods_ { ModRowsPage::Kind::Modulations };
    nativeui::choicelist::ChoiceList listCells_;
    UiStack idle_;                       // an empty stack: the pages are read from it while another element's page is open
    ui::Component* gesture_ = nullptr;
    std::array<nativeui::FxCell, nativeui::env::kFields> nativeCells_ {};
    int nativeGestureField_ = -1, nativeGestureTarget_ = -1;
    bool nativeGestureBlocked_ = false;
    bool nativeHold_ = false;
    int nativeDownX_ = 0, nativeDownY_ = 0;
    double nativeDownMs_ = 0.0;
    bool page_ = false;                  // the page of the Env tab
    const IInstanceView* selectorInstance_ = nullptr;
    uint64_t selectorGeneration_ = 0;
    int pageEnv_ = 0;                    // the page of a tab: the envelope of the sub-tab (1 .. 6); 0 in the compact view of the Play page
    bool gestureDown_ = false, otherOpen_ = false, configured_ = false, modsDirty_ = true, beats_ = false, nativeGround_ = false;
    int w_ = 1280, h_ = 800, sel_ = 1, highlight_ = 1, stackDepth_ = 0, pageTop_ = 0, pageSig_ = 0, underList_ = 0, selectedSource_ = ui::kNoSource, numTargets_ = 0, targetsPageIndex_ = 0, activeGroup_ = 0;
    int param_[kRowsPerEnv] = {};        // the engine parameter index of every row of the selected envelope (-1: none)
    uint8_t targetMask_ = 0;
    char targetLines_[3][40] = {};
    int numTargetLines_ = 0;
    struct GraphView { int selected = ui::envgraph::None; bool fill = true; double zoom = 0.0; };   // what the graph shows besides the envelope: the handle whose value is written, LOCKED, the zoom of the unlocked ruler
    GraphView graphView_[2];             // the compact graph, the full screen graph
    uint64_t modsSig_ = 0;   // the matrix signature the readout was built from (uibind::modsSignature)
    char qName_[16] = {};
    QSlots qSlots_;
};

}} // namespace synthyboy_mpc::overlay

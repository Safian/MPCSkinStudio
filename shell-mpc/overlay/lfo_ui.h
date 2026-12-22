// SynthyBoy - MPC overlay: the LFO UI of the Play page and of the LFO tab (the C++ layer has no UI elements). Every control of the element is a native component of the host skin: the shape / style
// choice, the rate, the division, the sync, the rise, the smoothing, the trigger, the phase, the delay, the direction, the swing, the stereo, the mono and host switches, the key numbers, the targets button, the instance choice
// of the compact view and, in the shape editor, the tools, the buttons, the numbers and the choices around the canvas. This page holds what is left: the parameter ROWS (the parameter behind every control: `rows`), the Q-Link
// groups (published to the router), the native bridge (nativeui::lfo, lfoeditor, lfodetail, playenvlfo, targets: publishes the values, takes the edits and writes them), the GEOMETRY the skin lays the cells out in
// (lfo_layout.h: so the overlay leaves them open and selects the Q group of a touched one), the displays (the shape of one cycle, the trace of a random LFO: ui::lfodisplay) and the EDITORS (the drawn shape on its canvas,
// the shape model, the undo stack, the content state, the saved shapes). One object per (Play view, plugin instance). Pure: no OS headers, no threads of its own; the overlay thread calls update () / touch () / tick (),
// with the instance as IInstanceView. The element has two types: an LFO (LFO 1 .. 10: a shape of one cycle, the drawn shape in the content state) and a RANDOM LFO (RND 1 .. 4: a style; the display is the trace of its output).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// What it shows (UiStack, ui_stack.h; the element id of this UI is kElementLfo, the pages above it are ours): main = the compact view in the right third of the Play page; full = the page of an LFO tab; detail pages above it: the shape editor, the modulation of the selected points (PointModModel) and the name keyboard of a saved shape (the native keyboard of the skin, components/native/keyboard; the page only holds
// the text model) above that, the targets of the LFO (the modulation matrix seen from the source), the list menu (the destination to add, the source to add, the SHAPES and MORE lists of the editor) and the modulations of a
// control. The editor's file work (the saved shapes in SynthyBoy/LFO Shapes/ on the card, lfo_shape_files.h) happens in the touch handler on the overlay thread, never in draw.
// What it does with an edit of the host: the native cell reports { field, value }; the row of the field says which parameter and how the value converts; the write goes through IInstanceView::writeParam (normalised; the
// plugin tells the host). The drawn shape is not a parameter: the editor changes a shape model, which goes to the content state through IInstanceView::setLfoShape (at most every kShapeSendMs while a finger is down, and
// at the end of the gesture). Every update () reads every parameter back, so host automation, presets and the host's own widgets show on the next frame.
// Q-Link: the compact view and the full screen have Q groups of table parameters (q_router.h); the shape editor's group EDIT (X, Y, CURVE, GRID of the selected point) is VIRTUAL: the router keeps the values and hands
// the host's writes back through takeQVirtual.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ostream>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include <sys/stat.h>

#include "../list_end.h"
#include "../native_lfo_detail.h"
#include "../native_lfo_editor.h"
#include "../native_lfo_pick.h"
#include "../native_play_env_lfo.h"
#include "../ui/binding.h"
#include "../ui/lfo_names.h"
#include "../ui/native_apertures.h"
#include "../ui/play_rows.h"
#include "../ui/shape_editor.h"
#include "../native_text_entry.h"
#include "../safe_file.h"
#include "../q_router.h"
#include "backgrounds_manifest.h"
#include "q_publish.h"
#include "q_publish_mod.h"
#include "instance_view.h"
#include "lfo_layout.h"
#include "modulation_window.h"
#include "mod_rows_controller.h"
#include "mod_rows_loader.h"
#include "mod_rows_page.h"
#include "native_mod_targets_ui.h"
#include "lfo_shape_files.h"
#include "overlay_layout.h"
#include "page_view.h"
#include "touch_decoder.h"
#include "ui_bind.h"
#include "native_marker_covers.h"
#include "ui_stack.h"
#include "synthyboy/lfo_display.h"
#include "synthyboy/osc_cycle.h"
#include "synthyboy/params.h"
#include "synthyboy/user_content.h"
#include "synthyboy/wave_convert.h"
#include "synthyboy/wavetable_catalogue.h"
#include "synthyboy/wavetable_edit.h"

namespace synthyboy_mpc { namespace overlay {

class LfoUi
{
public:
    // ---- the pages (UiStack ids)
    static constexpr int kElementPage = 3;                                    // the page of an LFO tab is the full screen of the element (page_view.h)
    static constexpr int kElementLfo = 3;                                     // the full screen of the LFO (the oscillator is 1, the envelope 2)
    enum Page { kPageTargets = 41, kPageList = 42, kPageMods = 43, kPageKeyboard = 45 };
    /** The virtual Q targets of the router (QRouter::kNumVirtual = 10) this page uses: 0 .. 7 are the editor's (POINT, X, Y, CURVE, GRID X, GRID Y, SNAP, BEND ALL), 8 and 9 belong to the page of the point modulation (MODULATE, AMOUNT). */
    static constexpr int kVirtEditorCount = 8, kVirtPmTarget = 8, kVirtPmAmount = 9;
    static_assert (kVirtPmAmount < QRouter::kNumVirtual, "the router must have a virtual target for every Q knob of the page");

    // ---- the ids of the controls (the page-local id of a row of the native bridge)
    enum Id : int
    {
        kInstance = 2, kSyncMode = 4, kTargets = 7, kPicker, kPagePicker, kSmoothPick, kEdit = 12,   // kInstance: compact choice
        kShape = 100, kStyle, kRate, kDivision, kRise, kSmoothTime, kSync, kMode, kPhase, kDelay, kDirection, kSwing, kStereo, kMono, kStereoToggle, kKeyTranspose, kKeyTune, kModeList,
        kEdBack = 200, kEdTools, kEdUndo, kEdRedo, kEdDelete, kEdSnap, kEdLoop, kEdSmooth, kEdCycleLink, kEdLoopLink, kEdCanvas, kEdX, kEdY, kEdCurve, kEdGridX, kEdGridY, kEdPoint, kEdShapes, kEdMore, kEdMode, kEdPhase, kEdBend,
        kTgBack = 300, kTgAdd, kTgPage, kTgRow = 310,    // the cells of the targets page (310 + 4 * row + 0 depth, 1 polarity, 2 on / off, 3 remove)
        kMdBack = 340, kMdAdd, kMdPage, kMdRow = 350,    // the cells of the modulations page (same numbering)
        kMpTarget = 230, kMpAmount, kMpRemove,
        kMemberRate = 900, kMemberSync   // the members of a Q group that are no row: the rate (the rate, or the division in the BPM sync) and the sync mode list
    };

    /** What a value is and how it converts to the engine's plain value. */
    enum class T : uint8_t
    {
        Dial,      // normalised 0 .. 1 of the parameter
        Number,    // a number in the units of the parameter
        Choice,   // a choice parameter
        Toggle,
        List,      // a choice parameter as a list (every option visible)
        Picker,    // the shape / style picker: the index is the value of the parameter
        Inert
    };
    /** One binding row of the page: the id of the control, the suffix of its engine key ("rate" -> "lfo3.rate": the prefix is the LFO shown) for a standard LFO and for a random LFO ("" = the control is not there), the type. */
    struct RowSpec { int id; const char* standard; const char* random; T type; };
    static constexpr RowSpec kRows[] = {
        { kShape, "shape", "", T::Choice },           { kStyle, "", "style", T::Choice },             { kRate, "rate", "rate", T::Dial },
        { kDivision, "division", "division", T::Choice }, { kRise, "fade_in", "", T::Dial },             { kSmoothTime, "smooth_time", "", T::Dial },
        { kSync, "sync", "sync", T::Choice },         { kStereoToggle, "", "stereo", T::Toggle },      { kPicker, "shape", "style", T::Picker },
        { kPagePicker, "shape", "style", T::Choice }, { kSmoothPick, "smooth", "", T::Toggle },
        { kMode, "sync_type", "", T::Choice },        { kModeList, "", "sync_type", T::List },         { kPhase, "phase", "", T::Dial },
        { kDelay, "delay", "", T::Dial },              { kDirection, "direction", "", T::List },        { kSwing, "swing", "", T::Dial },
        { kStereo, "stereo", "", T::Dial },            { kMono, "mono", "", T::Toggle },                { kKeyTranspose, "keytrack_transpose", "keytrack_transpose", T::Number },
        { kKeyTune, "keytrack_tune", "keytrack_tune", T::Number },
        { kInstance, "", "", T::Inert },               { kSyncMode, "", "", T::Inert },
        { kTargets, "", "", T::Inert },                { kEdit, "", "", T::Inert }
    };
    /** The binding of a row to the engine parameter of the LFO shown. */
    struct Item
    {
        int id = 0;
        T type = T::Inert;
        int param = -1;
    };

    static constexpr int kCanvasW = 1280, kCanvasH = 800, kTabY = 110, kTabH = 628;
    static constexpr int kCompactX = 858, kCompactW = 408;                    // the right third of the Play page
    static constexpr int kInstances = 14;                                      // LFO 1 .. 10, RND 1 .. 4
    static constexpr int kCurvePoints = 256, kTracePoints = 192;
    static constexpr double kShapeSendMs = 90.0, kTraceMs = 33.0;
    static constexpr int kLfos = 10;

    LfoUi() { setCanvas (kCanvasW, kCanvasH); }

    void setCanvas (int w, int h)
    {
        w_ = w; h_ = h;
        geomKey_ = ~0u;
        relayout();
    }

    /** Selects LFO 1 .. 10 or RND 1 .. 4 (0 .. 13) without a touch: the gallery and the tests. */
    void select (int s, IInstanceView& v)
    {
        s = std::clamp (s, 0, kInstances - 1);
        uibind::chooseLfo (v, s < kLfos ? s + 1 : uibind::kRndBase + (s - kLfos + 1));
        adoptSelection (v);
    }


    /** Reads the instance: the selected LFO (the type and the number), every value of the visible controls, the modulations of the knobs, the pages of the stack, the shape, the cursors of the voices, the Q group. */
    void update (IInstanceView& inst, const UiStack& stack, double nowMs, const synthyboy::LiveValues* live)
    {
        adoptSelection (inst);   // the page of a tab: the LFO of its hardware sub-tab; the compact view of the Play page: the Play selection (Play LFO + mpcTabView.rnd, chunk saved)
        const bool open = stack.depth() > 0 && stack.element() == kElementLfo;
        if (open && stack.top() == kPageMods)
        {
            const Item* control = item (modsTarget_);
            const int parameter = control != nullptr ? control->param : -1;
            const uint64_t preset = inst.stateGeneration();
            if (modsCtx_.generation != preset || modsCtx_.param != parameter)
            {
                dropGesture();
                modsCtx_.generation = preset;
                modsDirty_ = true;
            }
        }
        if (open && stackDepth_ == 0)
            setActiveGroup (0);
        stackDepth_ = open ? stack.depth() : 0;
        syncPages (open ? stack : idle_, inst);
        if(!open||!(canvasLive()&&editMode_))clipImportTicket_=0;
        content_ = inst.content();
        bpm_ = inst.bpm();
        if (canvasLive() && ! editorReady_)
            loadEditorModel (inst);
        const uint64_t modsSig = uibind::modsSignature (inst);
        if (modsSig != modsSig_ || modsDirty_)
        {
            refreshMods (inst);
            modsSig_ = modsSig;
            modsDirty_ = false;
        }
        pull (inst);
        updateDisplay (inst, live, nowMs);
        if (canvasLive())
            updateEditor (inst, nowMs);
        else
        {
            if (nativeDetailView_ != nativeui::lfodetail::Hidden && pageTop_ == kPageList && listKind_ == ListKind::Editor)
                syncEditorContent();
            if ((shapeDirty_ || shapeCommitPending_) && ! editorContentExternal_)
                flushShape (inst, nowMs);
        }
        if (open)
            inst.setUiFullOpen (stack.depth() > 1);
        else if (stack.isMain())
            inst.setUiFullOpen (false);
        publishQGroup (inst);
    }

    /** The page of an LFO tab (page_view.h): the full screen of the LFO or random LFO the hardware sub-tab names (LFO 1 .. LFO 10, RND 1 .. RND 4: the view's own instance number 1 .. 14, no selector on the screen,
        nothing shared with the Play page), nothing to close. */
    void update (IInstanceView& inst, UiStack& stack, double nowMs, const page::Input& in)
    {
        if (! page_)
        {
            page_ = true;
            configured_ = false;
            geomKey_ = ~0u;
        }
        pageSlot_ = std::clamp (in.instance, 1, kInstances) - 1;
        updateHostedEditor (inst, stack, 3, nowMs, in.live, true);
    }

    /** The whole picture of the page: its ground, the full screen or the page above it, the cursors, the popup. */
    void draw (gpu::SceneBuilder& sb) const
    {
        drawPage (sb);
        drawLive (sb);
        drawPopup (sb);
    }

    bool isMain() const noexcept { return stackDepth_ == 0; }
    void setHostBackground (bool confirmed) noexcept { nativeGround_ = confirmed; }
    bool hostBackground() const noexcept { return nativeGround_ && nativePage_ && pageTop_ == 0; }

    ui::Rect nativeRect (int field) const noexcept
    {
        namespace n = nativeui::lfo;
        const lfolayout::Full& f = fullG_;
        switch (field)
        {
            case n::kShape: case n::kStyle: return f.namedPicker;
            case n::kAction: return f.targets;
            case n::kView: return f.view;
            case n::kSmooth: case n::kSmoothTime:
            {
                if (random() || f.smoothArea.empty())
                    return {};
                const ui::Rect r = f.smoothArea;
                constexpr int dialW = 96, switchX = 96, switchY = 12, switchW = 100, switchH = 40;   // the dial, then the SMOOTH switch at the caption place of the other dials (lfolayout::full)
                return field == n::kSmooth ? ui::Rect { r.x + switchX, r.y + switchY, switchW, switchH } : ui::Rect { r.x, r.y, dialW, r.h };
            }
            case n::kRate: case n::kDivision: return f.rate;
            case n::kRise: return f.rise;
            case n::kSync: case n::kTiming: return f.syncMode;
            case n::kMode: return f.mode;
            case n::kRandomMode: return f.modeList;
            case n::kPhase: return f.phase;
            case n::kDelay: return f.delay;
            case n::kHost: return f.host;
            case n::kDirection: return f.direction;
            case n::kSwing: return f.swing;
            case n::kStereo: return f.stereo;
            case n::kMono: return f.mono;
            case n::kRandomStereo: return f.stereoToggle;
            case n::kTranspose: return f.keyTranspose;
            case n::kTune: return f.keyTune;
            default: return {};
        }
    }
    ui::Rect nativeEditorRect (int field) const noexcept { return editor_.rect (field); }
    ui::Rect nativeDetailRect (int field) const noexcept
    {
        namespace n = nativeui::lfodetail;
        if (field < n::Header)
            return pointMod_.rect (field);
        if (field == n::Header)
            return menu_.headerRect();
        const int row = field - n::FirstRow;
        return row < listNativeRows() ? menu_.rowRect (menu_.firstRow() + row) : ui::Rect {};
    }

    /** The LFO shown: 1 .. 10 (LFO) or 1 .. 4 (RND, `random ()`). */
    bool random() const noexcept { return rnd_ != 0; }
    int selection() const noexcept { return rnd_ != 0 ? rnd_ : lfoNum_; }
    int topPage() const noexcept { return pageTop_; }
    /** Extra status lines of the page (the status file): whether the curve editor controls are shown (EDIT) or the PLAY controls. */
    void writeStatus (std::ostream& o) const { o << "lfo_edit: " << (canvasLive() && editMode_ ? "yes" : "no") << "\n" << "lfo_mod: " << (inlineMod() ? "yes" : "no") << "\n"; }
    int activeQ() const noexcept { return activeGroup(); }
    const int* qTargets() const noexcept { return qSlots_.data(); }
    int qSlotCount() const noexcept { return QRouter::kCount; }
    const char* qGroupName() const noexcept { return qName_; }
    /** The modulation source id (choice of modNN.source) of the LFO shown. */
    int source() const noexcept { return rnd_ != 0 ? 14 + rnd_ : uibind::lfoSource (lfoNum_); }
    /** The rectangle the picture of the LFO goes into now (empty when the current page shows none). */
    ui::Rect displayRect() const noexcept
    {
        if (stackDepth_ == 0)
            return compG_.display;
        if (pageTop_ == 0 || pageTop_ == kPageList)
            return fullG_.display;
        return {};
    }

    // ---- the drawing: only the live display (the shape of one cycle / the trace) and the editor canvas; the ground, the frames and every text are native cells of the host skin
    void drawCompact (gpu::SceneBuilder& sb) const
    {
        ui::lfodisplay::draw (sb, compG_.display, compactData(), ! displayHot_, displayHot_ ? ui::lfodisplay::Part::Ground : ui::lfodisplay::Part::All);   // hot: the data follows with the live parts (drawLive), the cells keep their groups
    }
    /** The page of the stack: the marker covers, the editor canvas, the name keyboard (kept until the native keyboard), the Q frames of the targets pages and the display. */
    void drawPage (gpu::SceneBuilder& sb) const
    {
        if (page_ && pageTop_ == 0)
            drawNativeMarkerCovers (sb, "lfo1");
        if (pageTop_ == kPageList)
            return;   // the native host list (SHAPES / menu) sits on the host plane beneath the overlay
        if (canvasLive())
        {
            editor_.canvas.draw (sb);   // the curve of the page is the editable canvas
            return;
        }
        if (pageTop_ == kPageKeyboard)
            return;   // the native keyboard of the skin
        if (pageTop_ == kPageTargets)
            targetsView_.draw (sb);
        else if (pageTop_ == kPageMods)
            modsView_.draw (sb);
        else
            ui::lfodisplay::draw (sb, fullG_.display, fullDisplayData(), ! displayHot_, displayHot_ ? ui::lfodisplay::Part::Ground : ui::lfodisplay::Part::All);
    }
    /** The scroll thumb of a long list (a live indicator: its place follows the scrolling); the rows, the header, the backdrop and the box are native cells. */
    void drawPopup (gpu::SceneBuilder& sb) const
    {
        if (stackDepth_ > 0 && pageTop_ == kPageList && menu_.scrolls())
            drawMenuThumb (sb);
    }
    /** The cursors of the voices / the newest value of the trace (the display that is on screen). */
    void drawLive (gpu::SceneBuilder& sb) const
    {
        if (stackDepth_ == 0)
        {
            if (displayHot_)
                ui::lfodisplay::draw (sb, compG_.display, compactData(), false, ui::lfodisplay::Part::Data);   // the data of a hot display (drawCompact left it out): live, after every cell
            ui::lfodisplay::drawLive (sb, compG_.display, compactData());
        }
        else if (canvasLive())
        {
            auto data = data_;   // the cursors of the voices over the canvas: the plot of the canvas is the one of an editing display
            data.editing = true;
            ui::lfodisplay::drawLive (sb, editor_.canvas.rect(), data);
        }
        else if (pageTop_ == 0)
        {
            const auto data = fullDisplayData();
            if (displayHot_)
                ui::lfodisplay::draw (sb, fullG_.display, data, false, ui::lfodisplay::Part::Data);
            ui::lfodisplay::drawLive (sb, fullG_.display, data);
        }
    }
    /** What the current state draws, as one number (the picture changes when it does): a scene of everything, the live parts included. */
    uint32_t drawHash (gpu::SceneData& scratch) const
    {
        gpu::SceneBuilder sb (scratch);
        sb.begin (gpu::kKindPlay, 0, w_, h_);
        if (stackDepth_ == 0)
            drawCompact (sb);
        else
            drawPage (sb);
        drawLive (sb);
        drawPopup (sb);
        return page::sceneHash (scratch) ^ static_cast<uint32_t> (stackDepth_ * 7 + pageTop_);
    }
    /** The touch hit this UI's drawing (the main state: the right third; any other state: the whole tab). */
    bool covers (int x, int y) const noexcept
    {
        if (pageTop_ == kPageKeyboard || pageTop_ == kPageList)
            return false;   // the keyboard and in-page list are the host's (native controls of the skin)
        if ((pageTop_ == kPageTargets && targetsView_.nativeHit (x, y))
            || (pageTop_ == kPageMods && modsView_.nativeHit (x, y)))
            return false;
        if (stackDepth_ > 0)
        {
            if (nativeFieldAt (x, y) >= 0 || nativeEditorHit (x, y) || nativeDetailHit (x, y))
                return false;
            if (canvasLive())
                return editor_.canvas.rect().contains (x, y);
            return ui::Rect { 0, kTabY, w_, kTabH }.contains (x, y);
        }
        if (rnd_ == 0 && (compG_.rise.contains (x, y) || compG_.smoothTime.contains (x, y)))
            return false;
        return ui::Rect { kCompactX, kTabY + 4, kCompactW, kTabH - 8 }.contains (x, y);
    }

    // ----------------------------------------------------------------------------------------------------------------------------------------------------------------------
    /** One touch event in UI pixels (the whole screen), `stack` is the instance's stack (the caller holds its lock). true: the touch belongs to the overlay pages. */
    bool touch (const TouchEvent& ev, UiStack& stack, IInstanceView& inst, double nowMs)
    {
        const int x = ev.x, y = ev.y;
        if (ev.kind == TouchEvent::Down)
        {
            bool rowSelected = false;
            if (pageTop_ == kPageMods ? uibind::nativeRowTouch (modsView_, x, y, rowSelected)
                                      : pageTop_ == kPageTargets && uibind::nativeRowTouch (targetsView_, x, y, rowSelected))
            {
                dropGesture();
                if (rowSelected)
                    publishQGroup (inst);
                return false;
            }
            gesture_ = Gesture::None;
            gestureDown_ = false;
            if (nativeEditorHit (x, y))
            {
                editor_.selectGroupAt (x, y);
                publishQGroup (inst);
                return false;
            }
            if (nativeDetailHit (x, y))
                return false;
            const int native = nativeFieldAt (x, y);
            if (native >= 0)
            {
                selectNativeQGroup (native);
                publishQGroup (inst);
                return false;
            }
            if (! covers (x, y))
                return false;
            gesture_ = gestureOfPage();
            gestureDown_ = true;
            virtualUndoActive_ = false;
            touchDown (x, y, stack, inst, nowMs);
            publishQGroup (inst);
            return true;
        }
        if (gesture_ == Gesture::None || ! gestureDown_)
            return false;
        if (ev.kind == TouchEvent::Move)
            touchMove (x, y, stack, inst, nowMs);
        else
        {
            touchUp (x, y, stack, inst, nowMs);
            gestureDown_ = false;
            gesture_ = Gesture::None;
            virtualUndoActive_ = false;
            if ((shapeDirty_ || shapeCommitPending_) && ! editorContentExternal_)
                flushShape (inst, nowMs);   // the end of a gesture: the shape goes to the content at once
        }
        return true;
    }
    /** The clock while a finger is down (the long press of a point of the shape). */
    void tick (double nowMs, UiStack& stack, IInstanceView& inst)
    {
        if (gesture_ == Gesture::Canvas && gestureDown_)
            handle (editor_.canvas.tick (nowMs), stack, inst, nowMs);
    }
    /** The mouse wheel at (x, y) (UI pixels, `notches` positive away from the user): the list menu scrolls; every other control is a native cell that takes its own wheel. */
    bool wheel (int x, int y, int notches, UiStack&, IInstanceView&, double)
    {
        if (gestureDown_ || pageTop_ != kPageList || ! covers (x, y) || ! menu_.box().contains (x, y))
            return false;
        menu_.scroll (-notches);
        return true;
    }

    bool fingerDown() const noexcept { return gestureDown_; }
    void dropGesture() noexcept { gesture_ = Gesture::None; gestureDown_ = false; }
    /** The page went off the screen: nothing of the compact view stays open. */
    void closePopups() {}
    /** A full screen opened or closed somewhere: the router keeps what the last page set, so this UI publishes its Q group again at the next update (). */
    void forgetQGroup() noexcept { qSlots_.forget(); }

    // ---- access for the tests and the other pages
    ui::Rect compactNativeRect (int field) const noexcept
    {
        namespace n = nativeui::playenvlfo;
        switch (field)
        {
            case n::Shape: return compG_.shape;
            case n::Rate: return compG_.rateKnob;
            case n::Style: return compG_.style;
            case n::Sync: return compG_.sync;
            case n::StandardSync: return { 1067, kTabY + 514, 96, 84 };   // the Play HZ/BPM/KEY stack in TUI.json
            case n::Stereo: return compG_.stereo;
            case n::Retrig: return compG_.retrig;
            case n::Choose: return compG_.instance;
            default: return {};
        }
    }
    void setCompactNativeParts (const nativeui::playenvlfo::State& view)
    {
        namespace n = nativeui::playenvlfo;
        compactNativeKey_ = view.context.view == n::LfoKey || view.context.view == n::RndKey;
    }
    void prepareCompactPresentation (IInstanceView& inst)
    {
        adoptSelection (inst);
        const int sync = paramOf ("sync");
        syncMode_ = ui::lfo::syncModeOf (static_cast<int> (std::lround (inst.param (sync))));
        const int modeP = paramOf ("sync_type");
        syncType_ = modeP >= 0 ? static_cast<int> (std::lround (inst.param (modeP))) : 0;
    }
    bool freeRun() const noexcept { return ! random() && syncType_ == 1; }

    int compactNativeTarget (int field) const noexcept
    {
        namespace n = nativeui::playenvlfo;
        if (field == n::StandardSync && ! random())
            return paramOf ("sync");
        if (field == n::Retrig)
            return paramOf ("sync_type");
        if (field == n::Rate)
        {
            if (syncMode_ == ui::lfo::SyncMode::Key)
                return -1;
            return syncMode_ == ui::lfo::SyncMode::Bpm ? paramOf ("division") : paramOf ("rate");
        }
        const Item* it = item (compactItemOf (field));
        return it != nullptr && it->type != T::Inert ? it->param : -1;
    }
    bool applyCompactNative (IInstanceView& v, int field, float value)
    {
        namespace n = nativeui::playenvlfo;
        if (field == n::StandardSync && ! random())
        {
            const int target = paramOf ("sync");
            const int mode = static_cast<int> (std::lround (value * 2.0f));
            const int next = nextSync (SyncPart::Mode, mode);
            if (target < 0 || static_cast<float> (next) == v.param (target))
                return false;
            uibind::writePlain (v, target, next);
            return true;
        }
        if (field == n::Rate)
        {
            if (syncMode_ == ui::lfo::SyncMode::Key)
                return false;
            const Item* it = item (syncMode_ == ui::lfo::SyncMode::Bpm ? kDivision : kRate);
            if (it == nullptr || it->type == T::Inert || it->param < 0)
                return false;
            if (syncMode_ == ui::lfo::SyncMode::Bpm)
            {
                const auto& info = uibind::info (it->param);
                const auto wanted = synthyboy::constrainValue (info, synthyboy::fromNormalised (info, value));
                if (wanted == v.param (it->param))
                    return false;
                write (*it, ui::Change::indexed (it->id, static_cast<int> (std::lround (wanted - info.min)), wanted), v);
                return true;
            }
            if (std::fabs (uibind::normOf (it->param, v.param (it->param)) - value) <= 1.0e-6)
                return false;
            write (*it, ui::Change::normalised (it->id, value), v);
            return true;
        }
        const Item* it = item (compactItemOf (field));
        if (it == nullptr || it->type == T::Inert || it->param < 0)
            return false;
        const auto& info = uibind::info (it->param);
        const auto wanted = synthyboy::constrainValue (info, synthyboy::fromNormalised (info, value));
        if (wanted == v.param (it->param))
            return false;
        write (*it, ui::Change::indexed (it->id, static_cast<int> (std::lround (wanted - info.min)), wanted), v);
        return true;
    }
    /** What the Play view's native bridge asks of the compact view: the sync mode of its rate (`compact ().rate.mode ()`). */
    struct CompactView
    {
        struct Rate
        {
            ui::lfo::SyncMode m;
            ui::lfo::SyncMode mode() const noexcept { return m; }
        } rate;
    };
    CompactView compact() const noexcept { return { { syncMode_ } }; }
    ui::ShapeEditorModel& editor() noexcept { return editor_; }
    void syncNativeTargets (IInstanceView& inst, UiStack& stack)
    {
        using namespace nativeui::targets;
        const auto before = stack.changes();
        targetsNative_.update (inst, targetsView_, pageTop_ == kPageTargets, Lfo, source(), targetRows_,
                               [&] (ui::Change c) { rowsCommand (false, c, stack, inst); });
        const auto destination = synthyboy::modDestinationChoiceOf (static_cast<size_t> (modsCtx_.param));
        modsNative_.update (inst, modsView_, modsContextValid (inst), Lfo, static_cast<int> (destination), modRows_,
                            [&] (ui::Change c) { rowsCommand (true, c, stack, inst); }, Modulations);
        if (stack.changes() != before)
        {
            stackDepth_ = stack.depth();
            syncPages (stack, inst);
        }
        updateNativePick (inst, stack);
        if (pageTop_ == kPageTargets || pageTop_ == kPageMods || stack.changes() != before)
            publishQGroup (inst);
    }
    void hideNativeTargets (IInstanceView& inst)
    {
        targetsNative_.hide (inst, targetsView_);
        modsNative_.hide (inst, modsView_);
        hideNativePick (inst);
    }
    LfoShapeLibrary& library() noexcept { return lib_; }
    const std::vector<Item>& items() const noexcept { return items_; }
    const Item* item (int id) const noexcept { for (const Item& it : items_) if (it.id == id) return &it; return nullptr; }
    const ui::lfodisplay::Data& displayData() const noexcept { return data_; }
    /** The data of the full page of an RND tab: the picture of the trace. */
    ui::lfodisplay::Data fullDisplayData() const noexcept { return data_; }

    /** The data of the compact view (the Play third): the same picture with the plot area of the display (the buttons stand in the header band above it). The full page and the shape editor draw data_ as it is (no area). */
    ui::lfodisplay::Data compactData() const noexcept
    {
        ui::lfodisplay::Data d = data_;
        d.area = ui::playrows::compactPlotRect (compG_.display);
        return d;
    }
    int gridXOf (int lfo) const noexcept { return lfo >= 1 && lfo <= kLfos ? gridX_[lfo - 1] : 8; }
    int gridYOf (int lfo) const noexcept { return lfo >= 1 && lfo <= kLfos ? gridY_[lfo - 1] : 8; }

    // ---- the drawn shape and the content state (public for the tests)

    static ui::lfo::ShapeModel modelOf (const synthyboy::ContentLfoShape& s)
    {
        ui::lfo::ShapeModel m;
        m.n = static_cast<int> (std::min<size_t> (s.points.size(), ui::lfo::kMaxPoints));
        for (int i = 0; i < m.n; ++i)
        {
            const synthyboy::ContentPoint& cp = s.points[static_cast<size_t> (i)];
            m.p[i] = ui::lfo::Point (cp.x, cp.y, cp.power);
            m.p[i].mx = modOf (cp.modX);
            m.p[i].my = modOf (cp.modY);
            m.p[i].mc = modOf (cp.modCurve);
        }
        m.smooth = s.smooth;
        m.loop = s.loopPoint;
        m.linkCycleEnds = s.linkCycleEnds;
        m.linkLoopEnds = s.linkLoopEnds;
        m.envelopeEndPhase = s.envelopeEndPhase;
        m.clean();
        return m;
    }
    /** The content entry of a shape and, stored with it (state version 5, "grid_x" / "grid_y"), the grid of the editor (0 = not stored). */
    static synthyboy::ContentLfoShape contentOf (int lfo, const ui::lfo::ShapeModel& m, int gridX = 0, int gridY = 0)
    {
        synthyboy::ContentLfoShape s;
        s.lfo = lfo;
        s.gridX = gridX >= ui::lfo::kMinGrid && gridX <= ui::lfo::kMaxGrid ? gridX : 0;
        s.gridY = gridY >= ui::lfo::kMinGrid && gridY <= ui::lfo::kMaxGrid ? gridY : 0;
        s.name = "Drawn";
        s.smooth = m.smooth;
        s.loopPoint = m.loop >= 0 && m.loop < m.n ? m.loop : -1;
        s.linkCycleEnds = m.linkCycleEnds;
        s.linkLoopEnds = m.linkLoopEnds;
        s.envelopeEndPhase = m.envelopeEndPhase;
        for (int i = 0; i < m.n; ++i)
        {
            synthyboy::ContentPoint cp (m.p[i].x, m.p[i].y, m.p[i].power);
            cp.modX = refOf (m.p[i].mx);
            cp.modY = refOf (m.p[i].my);
            cp.modCurve = refOf (m.p[i].mc);
            s.points.push_back (cp);
        }
        return s;
    }
    /** The modulation of a point as the model holds it (the choice id of the source) from the content state (the key of the source) and back; a source the table does not know is none. */
    static ui::lfo::PointMod modOf (const synthyboy::ContentModRef& r)
    {
        ui::lfo::PointMod m;
        if (! r.present)
            return m;
        for (size_t i = 0; i < synthyboy::modSourceCount(); ++i)
            if (r.source == synthyboy::modSourceTable()[i].key)
            {
                m.source = static_cast<int> (i) + 1;
                m.amount = std::clamp (r.amount, -1.0f, 1.0f);
                break;
            }
        return m;
    }
    static synthyboy::ContentModRef refOf (const ui::lfo::PointMod& m)
    {
        synthyboy::ContentModRef r;
        if (m.on() && m.source <= static_cast<int> (synthyboy::modSourceCount()))
        {
            r.present = true;
            r.source = synthyboy::modSourceTable()[m.source - 1].key;
            r.amount = m.amount;
        }
        return r;
    }

private:
    static constexpr int kGroundX1 = 1280;
    using ModRow = uibind::ModRow;
    enum class Gesture : uint8_t { None, Canvas, Menu, Ground };
    enum class SyncPart : uint8_t { Mode, Trip, Dot };

    // ======================================================================================================================================================================
    // building: the selected LFO (the type and the number) decides the parameters behind the ids
    void buildItems()
    {
        items_.clear();
        for (const RowSpec& row : kRows)
        {
            Item it;
            it.id = row.id;
            it.type = row.type;
            const char* suffix = rnd_ != 0 ? row.random : row.standard;
            it.param = suffix != nullptr && suffix[0] != '\0' ? uibind::indexOfKey (prefix_ + suffix) : -1;
            items_.push_back (it);
        }
    }
    /** The row id of the control the native Play view calls `field`. */
    int compactItemOf (int field) const noexcept
    {
        namespace n = nativeui::playenvlfo;
        switch (field)
        {
            case n::Shape: return kShape;
            case n::Rate: return kRate;
            case n::Style: return kStyle;
            case n::Sync: return kSync;
            case n::Stereo: return kStereoToggle;
            case n::Retrig: return random() ? kModeList : kMode;
            default: return 0;
        }
    }
    /** The sync value after a change of the mode (HZ / BPM / KEY: `index`) or of TRIP / DOT: the mode keeps the switches, a switch excludes the other. */
    int nextSync (SyncPart part, int index) const noexcept
    {
        using M = ui::lfo::SyncMode;
        M m = ui::lfo::syncModeOf (sync_);
        bool tr = ui::lfo::syncTrip (sync_), dt = ui::lfo::syncDot (sync_);
        if (part == SyncPart::Mode)
            m = static_cast<M> (std::clamp (index, 0, 2));
        else if (part == SyncPart::Trip) { tr = index != 0; if (tr) dt = false; }
        else { dt = index != 0; if (dt) tr = false; }
        return ui::lfo::syncOf (m, tr, dt);
    }

    /** Recomputes the rectangles of the pages when something that decides them changed (the type, the sync, the page mode, the editor button). */
    void relayout()
    {
        const uint32_t key = static_cast<uint32_t> ((random() ? 1 : 0) | (page_ ? 2 : 0) | (keyActive_ ? 4 : 0) | (w_ << 8));
        if (key == geomKey_)
            return;
        geomKey_ = key;
        const ui::Rect tab { 0, kTabY, w_, kTabH };
        fullG_ = lfolayout::full (tab, random(), keyActive_);
        compG_ = lfolayout::compact ({ kCompactX, kTabY + 4, kCompactW, kTabH - 8 }, random());
        editor_.place (tab);
        pointMod_.place (editor_.rect (ui::ShapeEditorModel::kMode));
        menu_.parent = tab;
    }
    /** The curve of the LFO page (an LFO tab, not an RND) is the editable canvas, whichever control set is shown. */
    bool canvasLive() const noexcept { return page_ && stackDepth_ > 0 && ! random() && pageTop_ == 0; }


    void updateHostedEditor (IInstanceView& inst, UiStack& stack, int /*highlight*/, double nowMs,
                             const synthyboy::LiveValues* live, bool refresh)
    {
        const auto useNative = [&]
        {
            return stack.depth() == 1 && stack.element() == kElementLfo;
        };
        const auto pull = [&]
        {
            nativePage_ = useNative();
            update (inst, stack, nowMs, live);
        };
        if (refresh || nativePage_ != useNative())
            pull();
        if (page_)
            syncNativeTargets (inst, stack);
        nativePage_ = useNative();
        const auto changes = stack.changes();
        pollClipExport(inst,stack);
        updateNativeEditor (inst, stack, nowMs);
        updateNativeDetail (inst, stack, nowMs);
        updateNativePick (inst, stack);
        updateKeyboard (inst, stack);
        if (stack.changes() != changes)
        {
            pull();
            publishNativeEditor (inst, nativeEditorView (inst, stack));
            publishNativeDetail (inst, nativeDetailView (inst, stack));
            updateNativePick (inst, stack);
        }
        publishTexts (inst);
        if (! nativePage_)
        {
            if (nativePublished_)
                inst.setNativeLfoState ({});
            nativePublished_ = false;
            return;
        }
        auto state = nativeView (inst);
        for (int field = 0; field < nativeui::lfo::kCount; ++field)
        {
            float value;
            if (inst.takeNativeLfo (state, field, value) && applyNative (inst, stack, field, value))
            {
                pull();
                state = nativeView (inst);
            }
        }
        updateNativeEditor (inst, stack, nowMs);
        inst.setNativeLfoState (state);
        nativePublished_ = state.layout != 0;
    }

    int nativeFieldAt (int x, int y) const noexcept
    {
        namespace n = nativeui::lfo;
        if (! nativePage_)
            return -1;
        for (int field = 0; field < n::kCount; ++field)
            if ((nativeFields_ & n::bit (field)) != 0 && nativeRect (field).contains (x, y))
                return field;
        return -1;
    }

    /** A touch on (or an edit of) the native control of `field` makes the Q group it is a member of the active one. */
    void selectNativeQGroup (int field)
    {
        const int target = nativeTargets_[field];
        if (target < 0)
            return;
        buildGroups();
        for (int group = 0; group < nGroups_; ++group)
            for (int slot = 0; slot < 4; ++slot)
                if (paramOfMember (groups_[group].member[slot]) == target)
                {
                    setActiveGroup (group);
                    return;
                }
    }


    nativeui::lfo::ViewState nativeView (const IInstanceView& inst) noexcept
    {
        namespace n = nativeui::lfo;
        nativeFields_ = 0;
        if (! nativePage_)
            return {};
        if (editMode_ && canvasLive())
            return {};   // the EDIT control set: the page's own cells (and the header) are withdrawn, the editor's are published
        n::ViewState state;
        state.selection = slot() + 1;
        state.preset = inst.stateGeneration();
        const int syncTarget = nativeTargets_[n::kSync];
        const auto sync = ui::lfo::syncModeOf (syncTarget >= 0 ? static_cast<int> (std::lround (inst.param (syncTarget))) : 0);
        const bool key = sync == ui::lfo::SyncMode::Key, beats = sync == ui::lfo::SyncMode::Bpm;
        state.layout = (random() ? 3 : 0) + (key ? 3 : beats ? 2 : 1);
        state.values[n::kLayout] = static_cast<float> (state.layout) / n::kLayoutLast;
        state.fields = n::bit (n::kAction) | n::bit (n::kView);
        for (int field = 0; field < n::kCount; ++field)
        {
            const int target = nativeTargets_[field];
            if (target < 0 || ! nativeFieldVisible (field, key, beats))
                continue;
            state.values[field] = field == n::kTiming ? std::clamp (inst.param (target), 0.0f, 4.0f) / 4.0f : uibind::normOf (target, inst.param (target));
            if (nativeFieldEnabled (field, key))
                state.fields |= n::bit (field);
        }
        nativeFields_ = state.fields;
        return state;
    }

    bool nativeFieldVisible (int field, bool key, bool beats) const noexcept
    {
        namespace n = nativeui::lfo;
        switch (field)
        {
            case n::kRate: return ! key && ! beats;
            case n::kDivision: return beats;
            case n::kTranspose: case n::kTune: return key;
            case n::kShape: case n::kSmooth: case n::kSmoothTime: case n::kMode:
            case n::kPhase: case n::kDelay: case n::kDirection: case n::kSwing:
            case n::kStereo: return ! random();
            case n::kHost: return ! random() && freeRun() && ! key;   // the engine reads HOST in Free-run outside KEY sync only
            case n::kMono: return ! random() && syncType_ >= 2;       // and MONO in the envelope and loop modes only
            case n::kRise: case n::kTiming: case n::kView: return ! random();
            case n::kStyle: case n::kRandomMode: case n::kRandomStereo: return random();
            default: return true;
        }
    }

    /** A mode-inapplicable control retains its value without arming native writes. */
    bool nativeFieldEnabled (int field, bool key) const noexcept
    {
        namespace n = nativeui::lfo;
        if (field == n::kHost)
            return freeRun() && ! key;
        if (field == n::kMono)
            return syncType_ >= 2;
        return true;
    }

    bool applyNative (IInstanceView& inst, UiStack& stack, int field, float value)
    {
        namespace n = nativeui::lfo;
        if (field == n::kAction)
        {
            const int action = static_cast<int> (std::lround (value * n::kActionLast));
            if (action == n::kTargets)
                return stack.openDetail (kPageTargets);
            return false;
        }
        if (field == n::kView)
        {
            if (value < 0.5f || random())
                return false;
            if (! editorReady_)
                loadEditorModel (inst);
            editMode_ = true;
            editor_.setActiveGroup (0);
            qSlots_.forget();
            return true;
        }
        if (field == n::kTiming)
        {
            const int syncTarget = nativeTargets_[n::kSync];
            const int next = std::clamp (static_cast<int> (std::lround (value * 4.0f)), 0, 4);   // the five rows are the sync values: Hz, tempo, dotted, triplet, key
            if (syncTarget < 0 || static_cast<float> (next) == inst.param (syncTarget))
                return false;
            selectNativeQGroup (field);
            uibind::writePlain (inst, syncTarget, next);
            return true;
        }
        const int target = nativeTargets_[field];
        if (target < 0 || ! nativeFieldEnabled (field, keyActive_)
            || (field == n::kSmoothTime && inst.param (nativeTargets_[n::kSmooth]) < 0.5f))
            return false;
        const auto& info = uibind::info (target);
        const float plain = synthyboy::constrainValue (info, synthyboy::fromNormalised (info, value));
        if (plain == inst.param (target))
            return false;
        selectNativeQGroup (field);
        if (field == n::kShape)
        {
            auto* shape = find (kPagePicker);
            if (shape == nullptr)
                return false;
            const int next = static_cast<int> (std::lround (value * n::kShapeLast));
            write (*shape, ui::Change::indexed (kPagePicker, next, next), inst);
        }
        else
            uibind::writeNorm (inst, target, value);
        return true;
    }

    void configure (IInstanceView& inst)
    {
        (void) inst;
        configured_ = true;
        const bool rnd = rnd_ != 0;
        prefix_ = rnd ? "rlfo" + std::to_string (rnd_) + "." : "lfo" + std::to_string (lfoNum_) + ".";
        for (int field = 0; field < nativeui::lfo::kCount; ++field)
        {
            const char* suffix = nativeui::lfo::kSuffixes[field];
            nativeTargets_[field] = suffix != nullptr ? uibind::indexOfKey (prefix_ + suffix) : -1;
        }
        nativeTargets_[nativeui::lfo::kTiming] = nativeTargets_[nativeui::lfo::kSync];   // the HZ / BPM / KEY radio writes the sync parameter
        buildItems();
        // the parameters of the display
        values_ = synthyboy::ParamValues::defaults();
        dispIdx_.clear();
        const std::string lp = "lfo" + std::to_string (lfoNum_) + ".";
        for (size_t i = 0; i < synthyboy::paramCount(); ++i)
            if (std::strncmp (synthyboy::paramTable()[i].key, lp.c_str(), lp.size()) == 0)
                dispIdx_.push_back (static_cast<int> (i));
        seen_.assign (dispIdx_.size(), 0.0f);
        haveCurve_ = false;
        std::fill (std::begin (trace_), std::end (trace_), 0.0f);
        qSlots_.forget();
        modsDirty_ = true;
        gesture_ = Gesture::None; gestureDown_ = false;
        editorContent_.reset();
        editorContentExternal_ = false;
        editorShapeIdx_ = -1;
        editorReady_ = false;
        editMode_ = false;
        pageSig_ = -1;
        nCache_ = 0;
        geomKey_ = ~0u;
        relayout();
    }

    // ======================================================================================================================================================================
    // the pages above the full screen
    void syncPages (const UiStack& stack, IInstanceView& inst)
    {
        const int top = stack.depth() >= 2 ? stack.top() : 0;
        const int sig = top * 16 + (top == kPageMods ? modsTarget_ & 0xff : 0);
        if (top == pageTop_ && sig == pageSig_)
            return;
        if (pageTop_ == kPageList && top != kPageList)
        {
            menu_.items.clear();
            menu_.header = nullptr;
            listKind_ = ListKind::None;
        }
        if (gesture_ != Gesture::None && pageTop_ != top)
            dropGesture();
        if (pageTop_ == 0 && top != 0 && top != kPageList && page_ && rnd_ == 0 && ! editorContentExternal_)
            flushShape (inst, lastNowMs_);
        if (top == kPageList && pageTop_ != kPageList)
            underList_ = stack.depth() >= 3 ? stack.id (stack.depth() - 2) : 0;   // the page the list lies over (the stack knows it: a page may have been closed and the list opened in one step)
        const bool fromTargetsList = pageTop_ == kPageList && underList_ == kPageTargets;
        if (pageTop_ == kPageKeyboard && top != kPageKeyboard)
            closeKeyboard (inst);
        pageTop_ = top;
        pageSig_ = sig;
        switch (top)
        {
            case kPageTargets: if (! fromTargetsList) targetsPageIndex_ = 0; loadTargets (inst, true); break;
            case kPageMods: loadMods (inst); break;
            case 0: if (page_ && rnd_ == 0) syncEditor (inst); break;
            case kPageKeyboard: beginKeyboard (inst); break;
            default: break;
        }
        modsDirty_ = true;
        qSlots_.forget();
    }

    // ---- the targets page: the rows of the matrix whose source is this LFO
    ModRow targetRows_[ModRowsPage::kPerPage];
    void loadTargets (const IInstanceView& v, bool fresh)
    {
        char title[16];
        std::snprintf (title, sizeof title, rnd_ != 0 ? "RND %d" : "LFO %d", selection());
        targetsView_.place ({ 0, kTabY, w_, kTabH });
        targetsView_.setIds (kTgBack, kTgAdd, kTgPage, kTgRow);
        uibind::loadTargets (targetsView_, targetRows_, targetsPageIndex_, v, source(), title, ui::theme::sourceColour (rnd_ != 0 ? "RND" : "LFO"), fresh);   // only a change of the rows is loaded again
    }
    void addTarget (IInstanceView& v, int destChoice)
    {
        if (uibind::addTarget (v, source(), destChoice, targetsPageIndex_, targetsView_, [&] { loadTargets (v, true); }))
            modsDirty_ = true;
    }

    // ---- the list menu of the shape editor (SHAPES, MORE): the rows are native cells of the host (nativeui::lfodetail menu); the plugin holds the names and the window. The sources and the targets that are added
    // here are NOT in it: ADD SOURCE, ADD TARGET and the SOURCE of a point modulation are list choices (nativeui::lfopick) that open the list panel.
    enum class ListKind : uint8_t { None, Editor };
    ListKind listKind_ = ListKind::None;
    int underList_ = 0;
    std::vector<std::string> listText_;
    void placePageList() { menu_.parent = { 0, kTabY, w_, kTabH }; menu_.first = 0; }
    /** The names of the editor list that is open. */
    void fillList (const IInstanceView* v)
    {
        (void) v;
        if (listKind_ == ListKind::Editor)
            fillEditorList();
    }
    int listNativeRows() const noexcept { return menu_.nativeRows (nativeui::lfodetail::kRows); }
    /** The header of the list was tapped: one level up (the editor lists), or the list closes. */
    void listUp (UiStack& stack, IInstanceView& v)
    {
        (void) v;
        if (listKind_ == ListKind::Editor)
            editorListUp();
        else
            stack.back();
    }
    /** A row of the list was chosen. */
    void listChosen (int index, UiStack& stack, IInstanceView& v)
    {
        if (listKind_ == ListKind::Editor)
            editorListChosen (index, stack, v);
    }

    /** The instance as one number 0 .. 13: LFO 1 .. 10, then RND 1 .. 4. */
    int slot() const noexcept { return rnd_ != 0 ? kLfos + rnd_ - 1 : lfoNum_ - 1; }
    /** The shown LFO: on the page of a tab the one of its sub-tab; on the compact view of the Play page the shared view state (Play LFO and mpcTabView.rnd): a change reconfigures the page. */
    void adoptSelection (IInstanceView& v)
    {
        int num, r;
        if (page_ && pageSlot_ >= 0)   // the hardware sub-tab names the LFO: nothing is read from the Play selection or the chunk view state
        {
            num = pageSlot_ < kLfos ? pageSlot_ + 1 : 1;
            r = pageSlot_ < kLfos ? 0 : pageSlot_ - kLfos + 1;
        }
        else
        {
            const int id = uibind::selectedLfo (v);   // 1 .. 10, or kRndBase + m
            num = std::clamp (v.playSelection (2), 1, kLfos);
            r = id > uibind::kRndBase ? id - uibind::kRndBase : 0;
        }
        if (! configured_ || num != lfoNum_ || r != rnd_)
        {
            lfoNum_ = num;
            rnd_ = r;
            configure (v);
        }
    }
    int pageSlot_ = -1;   // the page of a tab: the LFO of its sub-tab (0 .. 13: LFO 1 .. 10, RND 1 .. 4); -1 in the compact view of the Play page
public:
    /** The LFO tab was left (page_view_base.h): a selected LFO or random LFO that is neither used nor edited (a `+` pick the user did not touch) falls back to the last used one (uibind::fallbackSelection). */
    void leftTab (IInstanceView& v)
    {
        if(clipPreviewTicket_||(clipExportTicket_&&!clipExportWriting_))v.cancelClipPreview();
        clipImportTicket_=0;clipExportTicket_=0;clipPreviewTicket_=0;
        if ((shapeDirty_ || shapeCommitPending_) && ! editorContentExternal_)
            flushShape (v, lastNowMs_);
        closeKeyboard (v);
        editMode_ = false;   // the toggle is PLAY again on the next visit
        hideNativeTargets (v);
        publishNativeEditor (v, {});
        publishNativeDetail (v, {});
        if (nativePublished_)
        {
            v.setNativeLfoState ({});
            nativePublished_ = false;
        }
        v.setUiFullOpen (false);
        if (! page_)   // the sub-tab's LFO is its own: no shared selection to fall back
            uibind::leaveSelector (uibind::SelKind::Lfo, v);
    }
private:

    // ---- the modulations page of one control
    ModRow modRows_[ModRowsPage::kPerPage];
    NativeModTargets targetsNative_, modsNative_;
    uibind::ModsContext modsCtx_;
    int modsTarget_ = 0;
    bool modsContextValid (const IInstanceView& inst) const noexcept
    {
        const Item* control = item (modsTarget_);
        const int activeLfo = (page_ && pageSlot_ >= 0)
            ? (pageSlot_ < kLfos ? pageSlot_ + 1 : uibind::kRndBase + (pageSlot_ - kLfos + 1))
            : uibind::selectedLfo (inst);
        return modsCtx_.valid (inst, pageTop_ == kPageMods)
            && activeLfo == (rnd_ > 0 ? uibind::kRndBase + rnd_ : lfoNum_)
            && control != nullptr && control->param == modsCtx_.param;
    }

    void loadMods (const IInstanceView& v, int focusSlot = -1)
    {
        const Item* t = item (modsTarget_);
        char title[13] = "MODULATIONS";
        const int target = t != nullptr ? t->param : -1;
        modsCtx_.retarget (target);
        if (t != nullptr && modsCtx_.param >= 0)
            std::snprintf (title, sizeof title, "%.12s", controlLabel (t->id));
        modsView_.place ({ 0, kTabY, w_, kTabH });
        modsView_.setIds (kMdBack, kMdAdd, kMdPage, kMdRow);
        uibind::loadModulations (modsView_, modRows_, modsCtx_, v, source(), title, focusSlot);
        uibind::showTargetValue (modsView_, v, modsCtx_.param);
    }
    /** The label of the control a modulations page is about (the title of the page). */
    const char* controlLabel (int id) const noexcept
    {
        switch (id)
        {
            case kRate: return "RATE"; case kRise: return "FADE IN"; case kSmoothTime: return "SMOOTH"; case kPhase: return "PHASE"; case kDelay: return "DELAY";
            case kSwing: return "SWING"; case kStereo: return "STEREO"; case kKeyTranspose: return "TRANSPOSE"; case kKeyTune: return "TUNE";
            default: return "MODULATIONS";
        }
    }
    void addModulation (IInstanceView& v, int src)
    {
        if (! modsContextValid (v))
            return;
        if (const int slot = uibind::ensureModulationSource (v, modsCtx_.param, src); slot >= 0)
            loadMods (v, slot);
    }
    void refreshMods (const IInstanceView& v)
    {
        if (pageTop_ == kPageTargets)
            loadTargets (v, false);
        else if (pageTop_ == kPageMods && modsCtx_.param >= 0)
            loadMods (v);
    }
    /** The commands of the native cells of a row page (targets, modulations of a control). */
    void rowsCommand (bool modulations, const ui::Change& c, UiStack& stack, IInstanceView& v)
    {
        using K = ui::ChangeKind;
        const int idBack = modulations ? kMdBack : kTgBack, idAdd = modulations ? kMdAdd : kTgAdd, idPage = modulations ? kMdPage : kTgPage, idRow = modulations ? kMdRow : kTgRow;
        if (c.id == idBack && c.kind == K::Request)
        {
            stack.back();
            return;
        }
        if (c.id == idAdd && c.kind == K::Request)
            return;   // ADD SOURCE and ADD TARGET are host choices (nativeui::lfopick): the cell of the shared page is covered by them and adds nothing itself
        if (c.id == idPage && c.kind == K::Index)
        {
            if (modulations && modsContextValid (v))
            {
                modsCtx_.pageIndex = c.index;
                loadMods (v);
            }
            else if (! modulations)
            {
                targetsPageIndex_ = c.index;
                loadTargets (v, true);
            }
            return;
        }
        const uibind::RowCell rc = uibind::rowCellOf (c.id, idRow);
        if (rc.row < 0)
            return;
        const ModRow r = modulations ? modRows_[rc.row] : targetRows_[rc.row];
        if (modulations && ! (modsContextValid (v) && uibind::modulationMatches (v, modsCtx_.param, r)))
            return;
        if (r.slot < 0)
            return;
        (modulations ? modsView_ : targetsView_).selectRow (rc.row);
        if (uibind::editRow (v, r.slot, rc.cell, c) == uibind::RowEdit::Removed)
            modulations ? loadMods (v) : loadTargets (v, true);
        modsDirty_ = true;
    }

    // ======================================================================================================================================================================
    // reading: the state of the page from the parameters
    /** The table index of a key of the LFO shown ("sync" -> lfo3.sync): looked up once per string literal and configuration (the update asks for a dozen of them every picture). */
    int paramOf (const char* suffix) const
    {
        for (int i = 0; i < nCache_; ++i)
            if (cacheKey_[i] == suffix)
                return cacheIdx_[i];
        const int idx = uibind::indexOfKey (prefix_ + suffix);
        if (nCache_ < kCache)
        {
            cacheKey_[nCache_] = suffix;
            cacheIdx_[nCache_] = idx;
            ++nCache_;
        }
        return idx;
    }
    void pull (IInstanceView& v)
    {
        // ---- what depends on the sync, the mode and the smoothing
        const int syncP = paramOf ("sync");
        sync_ = syncP >= 0 ? static_cast<int> (std::lround (v.param (syncP))) : 0;
        syncMode_ = ui::lfo::syncModeOf (sync_);
        const bool key = syncMode_ == ui::lfo::SyncMode::Key;
        if (key != keyActive_)
        {
            keyActive_ = key;
            qSlots_.forget();
        }
        const int smoothP = paramOf ("smooth");
        smoothOn_ = smoothP < 0 || v.param (smoothP) >= 0.5f;
        const int modeP = paramOf ("sync_type");
        syncType_ = modeP >= 0 ? static_cast<int> (std::lround (v.param (modeP))) : 0;
        const int directionP = paramOf ("direction");
        const int swingP = paramOf ("swing");
        direction_ = directionP >= 0 ? static_cast<int> (std::lround (v.param (directionP))) : 0;
        swing_ = swingP >= 0 ? static_cast<float> (v.param (swingP) * 0.01) : 0.0f;
        const int shapeP = paramOf (rnd_ != 0 ? "style" : "shape");
        shapeIdx_ = shapeP >= 0 ? static_cast<int> (std::lround (v.param (shapeP))) : 0;
        relayout();
        if (canvasLive())
            syncEditor (v);
    }


    // ======================================================================================================================================================================
    // the display: the shape of one cycle (the engine's own picture), the lead-in, the loop point, the cursors of the voices; the trace of a random LFO
    static float beatsOf (int division) noexcept
    {
        static const float kBeats[13] = { 0.0f, 128.0f, 64.0f, 32.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f, 0.0625f };
        return kBeats[std::clamp (division, 0, 12)];
    }
    /** The rate of the LFO in Hz as the engine reads it (0: frozen or not known: the key follow). */
    double rateHz (const IInstanceView& v) const noexcept
    {
        const int sync = static_cast<int> (std::lround (v.param (paramOf ("sync"))));
        if (sync == 0)
            return v.param (paramOf ("rate"));
        if (sync == 4)
            return 0.0;
        const float b = beatsOf (static_cast<int> (std::lround (v.param (paramOf ("division")))));
        if (! (b > 0.0f))
            return 0.0;
        return std::max (0.0, bpm_) / 60.0 / static_cast<double> (b) * (sync == 2 ? 1.0 / 1.5 : (sync == 3 ? 1.5 : 1.0));
    }
    void updateDisplay (IInstanceView& v, const synthyboy::LiveValues* live, double nowMs)
    {
        lastNowMs_ = nowMs;
        ui::lfodisplay::Data d;
        d.dim = false;
        bool changed = false;
        const uint64_t generation = v.stateGeneration();
        const bool presetChanged = generation != traceGeneration_;
        if (rnd_ != traceSource_ || presetChanged)
        {
            std::fill (std::begin (trace_), std::end (trace_), 0.0f);
            traceRepeats_ = kTracePoints;
            traceHasSignal_ = false;
            traceSource_ = rnd_;
            traceGeneration_ = generation;
            changed = rnd_ != 0;
        }
        if (rnd_ == 0)
        {
            // ---- the shape: the picture the engine's own code gives (shape, swing, direction, phase, sync type, smoothing), again when a parameter of the LFO, the content or the tempo moved
            bool dirty = ! haveCurve_ || content_ != contentSeen_ || bpm_ != bpmSeen_;
            for (size_t k = 0; k < dispIdx_.size(); ++k)
            {
                const float x = v.param (dispIdx_[k]);
                values_.plain[dispIdx_[k]] = x;
                dirty = dirty || x != seen_[k];
            }
            using LfoDisplay = synthyboy::LfoDisplay;
            const bool livePreview = pageSlot_ < 0 && std::lround (values_.plain[paramOf ("shape")]) == LfoDisplay::kCustomShape;
            const auto curveSources = LfoDisplay::pointSources (livePreview ? live : nullptr, content_.get(), lfoNum_);
            dirty |= curveSources != curveSources_;
            if (dirty && (nowMs - curveAtMs_ >= 30.0 || ! haveCurve_))
            {
                synthyboy::LfoDisplay::Request req;
                req.lfo = lfoNum_;
                req.bpm = bpm_;
                req.sources = curveSources ? curveSources->data() : nullptr;
                synthyboy::LfoDisplay::compute (values_, content_.get(), req, curve_, kCurvePoints);
                curveSources_ = curveSources;
                for (size_t k = 0; k < dispIdx_.size(); ++k)
                    seen_[k] = values_.plain[dispIdx_[k]];
                contentSeen_ = content_;
                bpmSeen_ = bpm_;
                haveCurve_ = true;
                curveAtMs_ = nowMs;
                changed = true;
            }
            d.kind = ui::lfodisplay::Data::Kind::Shape;
            d.y = curve_;
            d.n = kCurvePoints;
            const bool envType = syncType_ >= 2 && syncType_ <= 5;
            d.envelope = envType;
            const float phase = std::clamp (v.param (paramOf ("phase")) / 360.0f, 0.0f, 1.0f);
            d.phase = phase;
            d.loopX = syncType_ >= 3 ? phase : -1.0f;
            const double hz = rateHz (v);
            if (hz > 0.0)
            {
                const double period = 1.0 / hz;
                d.delayShare = static_cast<float> (std::min (4.0, static_cast<double> (v.param (paramOf ("delay"))) * 0.001 / period));
                d.riseShare = static_cast<float> (std::min (4.0, static_cast<double> (v.param (paramOf ("fade_in"))) * 0.001 / period));
            }
            else
            {
                d.delayShare = 0.0f;
                d.riseShare = 0.0f;
            }
            d.gridX = d.gridY = 0;
            // the cursors: one per sounding voice (the mono LFO has one), the first at the value the LFO really gives now
            d.numCursors = 0;
            if (live != nullptr)
            {
                const bool mono = syncType_ >= 2 && v.param (paramOf ("mono")) >= 0.5f;
                const int n = mono ? std::min (1, live->numLfoVoices) : std::min (live->numLfoVoices, ui::lfodisplay::kMaxCursors);
                for (int i = 0; i < n; ++i)
                {
                    const float x = synthyboy::LfoDisplay::cursorX (live->lfoVoicePhase[lfoNum_ - 1][i]);
                    if (x < 0.0f)
                        continue;
                    const float f = x * static_cast<float> (kCurvePoints - 1);
                    const int k = std::min (static_cast<int> (f), kCurvePoints - 2);
                    d.cx[d.numCursors] = x;
                    d.cy[d.numCursors] = curve_[k] + (curve_[k + 1] - curve_[k]) * (f - static_cast<float> (k));
                    ++d.numCursors;
                }
                const int src = uibind::lfoSource (lfoNum_);
                if (d.numCursors > 0 && src > 0 && src <= synthyboy::LiveValues::kMaxSources)
                    d.cy[0] = std::clamp (live->source[src - 1], -1.0f, 1.0f);
            }
        }
        else
        {
            // ---- a random LFO: the trace of its output over the last moments
            d.kind = ui::lfodisplay::Data::Kind::Random;
            // Silence freezes the last trace. An active midpoint is a real zero sample.
            // A preset change may still have the preceding audio block's live readout.
            if (! presetChanged && live != nullptr && live->numLfoVoices > 0 && nowMs - traceAtMs_ >= kTraceMs)
            {
                traceAtMs_ = nowMs;
                changed = changed || ! traceHasSignal_;
                traceHasSignal_ = true;
                const int src = 14 + rnd_;
                const float y = std::clamp (2.0f * live->source[src - 1] - 1.0f, -1.0f, 1.0f);   // the engine's scale is 0 .. 1 (0.5 + 0.5 value)
                if (y != trace_[kTracePoints - 1])
                    traceRepeats_ = 0;
                if (traceRepeats_ < kTracePoints)
                {
                    std::memmove (trace_, trace_ + 1, sizeof (float) * (kTracePoints - 1));
                    trace_[kTracePoints - 1] = y;
                    ++traceRepeats_;
                    changed = true;
                }
            }
            d.trace = trace_;
            d.traceN = kTracePoints;
            d.traceHasSignal = traceHasSignal_;
            d.style = static_cast<int> (std::lround (v.param (paramOf ("style"))));
            if (d.style != styleSeen_)   // the picture of a style at rest changes with the style
            {
                styleSeen_ = d.style;
                changed = true;
            }
        }
        if (changed)
            displayChangedMs_ = nowMs;
        displayHot_ = nowMs - displayChangedMs_ < 350.0;
        d.traceMarkerCached = ! displayHot_;
        data_ = d;
    }
    // ======================================================================================================================================================================
    // the shape editor
    /** Loads the local editable model of the LFO shown into the canvas of the page. The first edit commits its points to the instrument. */
    void loadEditorModel (IInstanceView& v)
    {
        if (rnd_ != 0)
            return;
        editorReady_ = true;
        const int shapeP = paramOf ("shape");
        if (shapeP < 0)
            return;
        ui::lfo::ShapeModel m;
        const int shape = static_cast<int> (std::lround (v.param (shapeP)));
        const synthyboy::ContentLfoShape* have = contentShape (lfoNum_);
        if (shape == ui::lfo::kShapeCustom && have != nullptr)
            m = modelOf (*have);
        else if (shape == ui::lfo::kShapeCustom)
            m = ui::lfo::ShapeModel::fromBuiltin (1);   // a drawn shape that has no points yet starts as a triangle
        else
            m = ui::lfo::ShapeModel::fromBuiltin (shape);
        editor_.model = m;
        ++nativeEditorShape_;
        linkedSnapshot_ = m; linkedSnapshotValid_ = true;
        editor_.undo.clear();
        editor_.canvas.selectOnly (-1);
        editorContent_ = content_;
        editorContentExternal_ = false;
        editorSentValid_ = false;
        editorShapeIdx_ = shape;
        phaseBound_ = false;
        // the grid: the one stored with the shape (the preset / the project), else the default (the grid the points lie on)
        int& gx = gridX_[lfoNum_ - 1];
        int& gy = gridY_[lfoNum_ - 1];
        if (have != nullptr && shape == ui::lfo::kShapeCustom && have->gridX > 0 && have->gridY > 0)
        {
            gx = have->gridX;
            gy = have->gridY;
        }
        else
            gx = gy = ui::lfo::inferGrid (m);
        editor_.canvas.state.gridX = gx;
        editor_.canvas.state.gridY = gy;
        editor_.setActiveGroup (0);
        editor_.setStatus ("");
        shapeDirty_ = false;
        shapeCommitPending_ = false;
        syncEditor (v);
    }
    const synthyboy::ContentLfoShape* contentShape (int lfo) const noexcept
    {
        if (content_ == nullptr)
            return nullptr;
        for (const synthyboy::ContentLfoShape& s : content_->lfoShapes)
            if (s.lfo == lfo && s.points.size() >= 2)
                return &s;
        return nullptr;
    }
    void reloadEditorContent()
    {
        ++nativeEditorShape_;
        const synthyboy::ContentLfoShape* shape = shapeIdx_ == ui::lfo::kShapeCustom ? contentShape (lfoNum_) : nullptr;
        const ui::lfo::ShapeModel m = shape != nullptr ? modelOf (*shape) : ui::lfo::ShapeModel::fromBuiltin (shapeIdx_ == ui::lfo::kShapeCustom ? 1 : shapeIdx_);
        editor_.model = m;
        linkedSnapshot_ = m; linkedSnapshotValid_ = true;
        editor_.undo.clear();
        editor_.canvas.selectOnly (-1);
        int& gx = gridX_[lfoNum_ - 1];
        int& gy = gridY_[lfoNum_ - 1];
        if (shape != nullptr && shape->gridX >= ui::lfo::kMinGrid && shape->gridY >= ui::lfo::kMinGrid)
        {
            gx = shape->gridX;
            gy = shape->gridY;
        }
        else
            gx = gy = ui::lfo::inferGrid (m);
        editor_.canvas.state.gridX = gx;
        editor_.canvas.state.gridY = gy;
        phaseBound_ = false;
        shapeDirty_ = false;
        shapeCommitPending_ = false;
        editorContent_ = content_;
        editorContentExternal_ = false;
        editorSentValid_ = false;
        editorShapeIdx_ = shapeIdx_;
    }
    void syncEditorContent()
    {
        if (content_ == editorContent_ && editorShapeIdx_ == shapeIdx_ && ! editorContentExternal_)
            return;
        const synthyboy::ContentLfoShape* shape = shapeIdx_ == ui::lfo::kShapeCustom ? contentShape (lfoNum_) : nullptr;
        const ui::lfo::ShapeModel incoming = shape != nullptr ? modelOf (*shape) : ui::lfo::ShapeModel::fromBuiltin (shapeIdx_ == ui::lfo::kShapeCustom ? 1 : shapeIdx_);
        if (editorSentValid_ && incoming == editorSentModel_)
        {
            // A display/content acknowledgement of our own earlier gesture may arrive after
            // the model has moved again; it is not a preset change and must not cancel capture.
            editorContent_ = content_;
            editorContentExternal_ = false;
            editorSentValid_ = false;
            editorShapeIdx_ = shapeIdx_;
            linkedSnapshot_ = incoming; linkedSnapshotValid_ = true;
            return;
        }
        const bool sameModel = incoming == editor_.model;
        const bool sameGrid = shape == nullptr || (shape->gridX == editor_.canvas.state.gridX && shape->gridY == editor_.canvas.state.gridY);
        if (sameModel && sameGrid)
        {
            editorContent_ = content_;
            editorContentExternal_ = false;
            editorShapeIdx_ = shapeIdx_;
            linkedSnapshot_ = incoming; linkedSnapshotValid_ = true;
            return;
        }
        if (gestureDown_)
        {
            // Keep the in-progress picture, but never flush it into the newly arrived preset.
            shapeDirty_ = false;
            shapeCommitPending_ = false;
            editorContent_ = content_;
            editorContentExternal_ = true;
            return;
        }
        reloadEditorContent();
    }
    /** The shape is the drawn one: it must have points (the engine reads a drawn shape without points as a flat line). `from` = the built-in shape the points start as (the shape that was shown when DRAWN was chosen: EDIT is
        hidden for the built-in shapes, so the DRAWN cell is the way to start from one; a triangle when none). */
    void ensureCustom (IInstanceView& v, int from = 1)
    {
        if (rnd_ != 0 || contentShape (lfoNum_) != nullptr)
            return;
        v.setLfoShape (lfoNum_, contentOf (lfoNum_, ui::lfo::ShapeModel::fromBuiltin (from >= 0 && from < ui::lfo::kShapeCustom ? from : 1), gridXOf (lfoNum_), gridYOf (lfoNum_)));
    }
    void applyEditorLinks() noexcept
    {
        auto& m = editor_.model;
        if (m.n < 2)
            return;
        int a = -1, b = -1;
        if (m.linkLoopEnds)
        {
            // Loop modes use the transport PHASE, not the optional authored loop index.
            // The engine first applies swing and direction, so use the same authored abscissa
            // here.  If PHASE falls inside a segment, materialise the seam as a point so either
            // endpoint remains editable and the link never silently chooses a neighbour.
            float phase = std::clamp (editor_.canvas.state.markerX, 0.0f, 1.0f);
            auto shapePhase = [this] (float u) noexcept {
                const float b = 0.5f + 0.25f * std::min (std::max (swing_, 0.0f), 1.0f);
                const float x = u * 4.0f;
                const float k = std::floor (x);
                const float w = x - k;
                const float w2 = w < b ? 0.5f * w / b : 0.5f + 0.5f * (w - b) / (1.0f - b);
                const float swung = (k + w2) * 0.25f;
                if (direction_ == 1) return 1.0f - swung;
                if (direction_ == 2) return 1.0f - std::fabs (2.0f * swung - 1.0f);
                return swung;
            };
            const float seam = shapePhase (phase);
            const float other = shapePhase (syncType_ == 5 ? 0.0f : 1.0f);
            auto pointAt = [&m] (float x) noexcept {
                for (int i = 0; i < m.n; ++i)
                    if (std::fabs (m.p[i].x - x) <= 1.0e-5f)
                        return i;
                return -1;
            };
            int seamPoint = pointAt (seam);
            if (seamPoint < 0 && m.n < ui::lfo::kMaxPoints)
                seamPoint = m.insert (seam, m.eval (seam));
            int otherPoint = pointAt (other);
            if (seamPoint >= 0 && otherPoint >= 0 && seamPoint != otherPoint)
            {
                if (syncType_ == 5) { a = otherPoint; b = seamPoint; }
                else { a = seamPoint; b = otherPoint; }
            }
        }
        // In both loop modes one end of the phase seam is a cycle endpoint. With
        // both links enabled, an edit at any of the three points moves all three.
        if (a < 0 && m.linkCycleEnds) { a = 0; b = m.n - 1; }
        if (a < 0 || b < 0 || a == b)
            return;
        const auto changed = [&] (int i) {
            if (! linkedSnapshotValid_) return false;
            if (m.n == linkedSnapshot_.n) return m.p[i].y != linkedSnapshot_.p[i].y;
            // Materialising a phase point may have moved all later indices.
            for (int j = 0; j < linkedSnapshot_.n; ++j)
                if (m.p[i].x == linkedSnapshot_.p[j].x)
                    return m.p[i].y != linkedSnapshot_.p[j].y;
            return false;
        };
        int source = a;
        if (! changed (a))
        {
            if (changed (b)) source = b;
            else if (m.linkCycleEnds && changed (0)) source = 0;
            else if (m.linkCycleEnds && changed (m.n - 1)) source = m.n - 1;
        }
        const float y = m.p[source].y;
        m.p[a].y = m.p[b].y = y;
        if (m.linkCycleEnds) m.p[0].y = m.p[m.n - 1].y = y;
    }
    void markDirty() noexcept { applyEditorLinks(); linkedSnapshot_ = editor_.model; linkedSnapshotValid_ = true; shapeDirty_ = true; }
    void markGridDirty() noexcept
    {
        // Built-ins have no stored grid. The first shape edit saves the current grid with its points.
        if (editorShapeIdx_ == ui::lfo::kShapeCustom)
            shapeDirty_ = true;
    }
    /** Sends the model to the content state (the plugin applies it on its display thread). */
    void flushShape (IInstanceView& v, double nowMs)
    {
        const bool final = ! editor_.canvas.capturing() && ! gestureDown_;
        if (! shapeDirty_ && ! (final && shapeCommitPending_))
            return;
        shapeDirty_ = false;
        shapeCommitPending_ = ! final;
        shapeSentMs_ = nowMs;
        editorSentModel_ = editor_.model;
        editorSentValid_ = true;
        v.setLfoShape (lfoNum_, contentOf (lfoNum_, editor_.model, editor_.canvas.state.gridX, editor_.canvas.state.gridY), final);
        if (editorShapeIdx_ != ui::lfo::kShapeCustom)
        {
            editorShapeIdx_ = ui::lfo::kShapeCustom;
            uibind::writePlain (v, paramOf ("shape"), editorShapeIdx_);
        }
    }
    /** The editor page from the model, the canvas state and the trigger of the LFO (the mode and the phase: the marker). */
    void syncEditor (IInstanceView& v)
    {
        const int modeP = paramOf ("sync_type"), phaseP = paramOf ("phase");
        if (modeP >= 0 && phaseP >= 0)
        {
            const synthyboy::ParamInfo& pi = uibind::info (modeP);
            const int st = std::clamp (static_cast<int> (std::lround (v.param (modeP) - pi.min)), 0, std::max (0, pi.numChoices - 1));
            const float keep = editor_.canvas.state.markerX;
            editor_.setTrigger (st, pi.choices != nullptr && st < pi.numChoices ? pi.choices[st] : "", pi.numChoices, static_cast<double> (v.param (phaseP)));
            if (gestureDown_ && gesture_ == Gesture::Canvas)
                editor_.canvas.state.markerX = keep;   // a finger on the page: the marker is where the finger put it until the parameter says the same
            const ui::lfo::ShapeModel& m = editor_.model;
            if (! gestureDown_)   // the loop point and the PHASE belong together while they say the same (a change of the shape then moves the PHASE)
                phaseBound_ = st >= 3 && m.loop >= 0 && m.loop < m.n && std::fabs (m.p[m.loop].x * 360.0f - v.param (phaseP)) < 0.51f;
        }
        editor_.sync();
    }
    /** The loop modes (3, 4, 5) read the PHASE as the loop position: after a change that moved the loop point the PHASE follows it when it was bound to it; `force`: it takes the loop point of the model. */
    void alignPhase (IInstanceView& v, bool force)
    {
        const ui::lfo::ShapeModel& m = editor_.model;
        const int phaseP = paramOf ("phase");
        if (phaseP < 0 || syncType_ < 3 || m.loop < 0 || m.loop >= m.n || ! (force || phaseBound_))
            return;
        uibind::writePlain (v, phaseP, std::clamp (static_cast<double> (m.p[m.loop].x) * 360.0, 0.0, 360.0));
    }
    void setStatusText (const std::string& s)
    {
        editor_.setStatus (s.c_str());
        statusUntilMs_ = lastNowMs_ + kStatusMs;
    }
    // the virtual targets of the Q groups of the editor, each as 0 .. 1: EDIT 0 POINT (the selected point of n), 1 X, 2 Y, 3 CURVE (with several points selected: the centre in time, the centre in level, the height); GRID 4 GRID X,
    // 5 GRID Y, 6 SNAP; TRIGGER 7 BEND ALL (MODE and PHASE are parameters of the table)
    static float gridNorm (int g) noexcept { return static_cast<float> (g - ui::lfo::kMinGrid) / static_cast<float> (ui::lfo::kMaxGrid - ui::lfo::kMinGrid); }
    static int gridOfNorm (float x) noexcept { return std::clamp (ui::lfo::kMinGrid + static_cast<int> (std::lround (x * static_cast<float> (ui::lfo::kMaxGrid - ui::lfo::kMinGrid))), ui::lfo::kMinGrid, ui::lfo::kMaxGrid); }
    float virtualValue (int id) const noexcept
    {
        const ui::lfo::ShapeModel& m = editor_.model;
        const int sel = editor_.canvas.state.selected;
        const bool ok = sel >= 0 && sel < m.n;
        const ui::lfo::PointSet set = editor_.canvas.selection();
        const bool multi = set.count() >= 2;
        float x0 = 0.0f, x1 = 0.0f, y0 = 0.0f, y1 = 0.0f;
        if (multi)
            m.spanOf (set, x0, x1, y0, y1);
        switch (id)
        {
            case 0: return ok && m.n > 1 ? static_cast<float> (sel) / static_cast<float> (m.n - 1) : 0.0f;
            case 1: return multi ? 0.5f * (x0 + x1) : (ok ? m.p[sel].x : 0.0f);
            case 2: return multi ? 0.5f * (y0 + y1) : (ok ? m.p[sel].y : 0.0f);
            case 3: return multi ? y1 - y0 : (ok && sel + 1 < m.n ? (m.p[sel].power + ui::lfo::kMaxPower) / (2.0f * ui::lfo::kMaxPower) : 0.5f);
            case 4: return gridNorm (editor_.canvas.state.gridX);
            case 5: return gridNorm (editor_.canvas.state.gridY);
            case 6: return editor_.canvas.state.snap ? 1.0f : 0.0f;
            default: return std::clamp ((m.meanCurve() + ui::lfo::kMaxPower) / (2.0f * ui::lfo::kMaxPower), 0.0f, 1.0f);
        }
    }
    void applyVirtual (int id, float x, IInstanceView& v)
    {
        ui::lfo::ShapeModel& m = editor_.model;
        ui::ShapeCanvas::State& cs = editor_.canvas.state;
        if (id == 4 || id == 5)
        {
            const int g = gridOfNorm (x);
            (id == 4 ? cs.gridX : cs.gridY) = g;
            (id == 4 ? gridX_ : gridY_)[lfoNum_ - 1] = g;
            markGridDirty();
            return;
        }
        if (id == 6)
        {
            cs.snap = x >= 0.5f;
            return;
        }
        if (id == 0)
        {
            editor_.canvas.selectOnly (m.n > 0 ? std::clamp (static_cast<int> (std::lround (x * static_cast<float> (std::max (1, m.n - 1)))), 0, m.n - 1) : -1);
            return;
        }
        const ui::lfo::ShapeModel before = m;
        if (id == 7)
        {
            if (m.bendAll (x * 2.0f * ui::lfo::kMaxPower - ui::lfo::kMaxPower - m.meanCurve()))
            {
                pushVirtualUndo (before);
                markDirty();
            }
            return;
        }
        const ui::lfo::PointSet set = editor_.canvas.selection();
        if (set.count() >= 2)   // several points: the fields move and scale the selection
        {
            float x0, x1, y0, y1;
            m.spanOf (set, x0, x1, y0, y1);
            float dx = id == 1 ? x - 0.5f * (x0 + x1) : 0.0f, dy = id == 2 ? x - 0.5f * (y0 + y1) : 0.0f;
            const bool changed = id == 3 ? m.scaleSetY (set, x) : m.moveSet (set, dx, dy);
            if (changed)
            {
                pushVirtualUndo (before);
                markDirty();
                alignPhase (v, false);
            }
            return;
        }
        const int sel = cs.selected;
        if (! (sel >= 0 && sel < m.n))
            return;
        if (id == 1) m.move (sel, x, m.p[sel].y);
        else if (id == 2) m.move (sel, m.p[sel].x, x);
        else if (sel + 1 < m.n) m.setPower (sel, std::round (x * 2.0f * ui::lfo::kMaxPower - ui::lfo::kMaxPower));
        if (! (m == before))   // a turn that changes nothing (CURVE on the last point, a value already there) leaves no undo state and writes nothing
        {
            pushVirtualUndo (before);
            markDirty();
            alignPhase (v, false);
        }
    }
    void pushVirtualUndo (const ui::lfo::ShapeModel& before) noexcept
    {
        if (gestureDown_)
        {
            if (! virtualUndoActive_)
            {
                editor_.undo.push (before);
                virtualUndoActive_ = true;
            }
        }
        else
            editor_.undo.push (before);
    }

    // ---- the native controls around the canvas: the id of a field (the Change of the editor handlers) and what the page knows of it
    static int editorIdOf (int field) noexcept
    {
        static const int ids[nativeui::lfoeditor::kCount] = { kEdBack, kEdTools, kEdShapes, kEdMore, kEdUndo, kEdRedo, kEdDelete, kEdSnap, kEdLoop, kEdSmooth, kEdCycleLink, kEdLoopLink,
                                                              kEdPoint, kEdX, kEdY, kEdCurve, kEdGridX, kEdGridY, kEdPhase, kEdBend, kEdMode };
        return ids[std::clamp (field, 0, nativeui::lfoeditor::kCount - 1)];
    }
    bool nativeEditorHit (int x, int y) const noexcept
    {
        if (! (canvasLive() && editMode_)) return false;
        for (int field = 0; field < nativeui::lfoeditor::kCount; ++field)
            if (editor_.fields[field].enabled && nativeEditorRect (field).contains (x, y))
                return true;
        return false;
    }

    nativeui::lfoeditor::Context nativeEditorContext (const IInstanceView& v) const
    {
        return { lfoNum_, v.stateGeneration(), nativeEditorShape_, editor_.canvas.selection(),
                 editor_.canvas.state.selected, editor_.model.n };
    }

    nativeui::lfoeditor::State nativeEditorView (IInstanceView& v, const UiStack& stack) const
    {
        namespace n = nativeui::lfoeditor;
        if ((! page_) || ! v.nativeLfoShapeEditor() || rnd_ != 0 || editorContentExternal_
            || stack.depth() != 1 || stack.element() != kElementLfo || ! editMode_ || ! canvasLive()
            || &ui::theme::L() != &ui::theme::kLook1)
            return {};
        n::State state;
        state.context = nativeEditorContext (v);
        const int selected = state.context.selection.count();
        for (int field = 0; field < n::kCount; ++field)
        {
            const ui::EditorField& control = editor_.fields[field];
            if (control.enabled)
                state.enabled |= 1u << field;
            const auto range = n::rangeOf (field, state.context.points, selected > 1);
            switch (n::kFields[field].type)
            {
                case n::kAction: break;
                case n::kToolChoice: state.values[field] = range.encode (editor_.canvas.state.tool); break;
                case n::kToggle: state.values[field] = control.on ? 1.0f : 0.0f; break;
                case n::kNumber:
                    if (field != n::kPoint || selected == 1)
                        state.values[field] = range.encode (control.value);
                    break;
                case n::kChoice: state.values[field] = range.encode (control.index); break;
            }
        }
        return state;
    }

    void publishNativeEditor (IInstanceView& v, const nativeui::lfoeditor::State& state)
    {
        if (state.context.owner == 0 && nativeEditorState_.context.owner == 0)
            return;
        nativeEditorState_ = state;
        v.setNativeLfoEditor (state);
    }

    void updateNativeEditor (IInstanceView& v, UiStack& stack, double nowMs)
    {
        namespace n = nativeui::lfoeditor;
        auto state = nativeEditorView (v, stack);
        if (state.context.owner != 0)
        {
            for (int field = 0; field < n::kCount && state.context.owner != 0; ++field)
            {
                float value;
                if (! v.takeNativeLfoEditor (state, field, value))
                    continue;
                const auto type = n::kFields[field].type;
                const auto range = n::rangeOf (field, state.context.points, state.scale());
                const double next = range.decode (value);
                const double current = range.decode (state.values[field]);
                const int id = editorIdOf (field);
                ui::Change change;
                if (type == n::kAction && value >= 0.5f)
                    change = ui::Change::request (id);
                else if (type != n::kAction && next != current && (field != n::kPoint || next > 0.0))
                    change = type == n::kNumber ? ui::Change::normalised (id, next)
                                                : ui::Change::indexed (id, static_cast<int> (next), next);
                if (change.kind != ui::ChangeKind::None)
                {
                    editorChange (change, stack, v, nowMs);
                    state = nativeEditorView (v, stack);
                }
            }
            if ((shapeDirty_ || shapeCommitPending_) && ! editorContentExternal_ && ! gestureDown_)
                flushShape (v, nowMs);
        }
        publishNativeEditor (v, state);
    }

    void updateEditor (IInstanceView& v, double nowMs)
    {
        syncEditorContent();
        if(clipImportTicket_)
        {
            if(gestureDown_||clipImportGeneration_!=v.stateGeneration()||clipImportLfo_!=lfoNum_||editor_.model!=clipImportBefore_)clipImportTicket_=0;
            else if(auto r=v.clipShapeResult();r&&r->ticket==clipImportTicket_)
            {
                clipImportTicket_=0;
                if(r->ok){char label[48];std::snprintf(label,sizeof label,"MPC CLIP %.3g BEATS",r->beats);adoptShape(modelOf(r->shape),label,v);}
                else setStatusText(r->status);
            }
        }
        for (int id = 0; id < kVirtEditorCount; ++id)
        {
            float x;
            if (v.takeQVirtual (id, x))
                applyVirtual (id, x, v);
        }
        if (statusUntilMs_ > 0.0 && nowMs >= statusUntilMs_)
        {
            editor_.setStatus ("");
            statusUntilMs_ = 0.0;
        }
        syncEditor (v);
        updateInlineMod (v, nowMs);
        for (int id = 0; id < kVirtEditorCount; ++id)
            v.setQVirtual (id, virtualValue (id));
        if ((shapeDirty_ && nowMs - shapeSentMs_ >= kShapeSendMs) || ((shapeDirty_ || shapeCommitPending_) && ! gestureDown_))
            flushShape (v, nowMs);
    }

    void editorChange (const ui::Change& c, UiStack& stack, IInstanceView& v, double nowMs)
    {
        using K = ui::ChangeKind;
        ui::lfo::ShapeModel& m = editor_.model;
        ui::ShapeCanvas& cv = editor_.canvas;
        ui::ShapeCanvas::State& cs = cv.state;
        const ui::lfo::PointSet set = cv.selection();
        const int cnt = set.count();
        const bool multi = cnt >= 2;
        const int sel = cs.selected >= 0 && cs.selected < m.n ? cs.selected : (cnt == 1 ? set.first() : -1);   // the point the fields show
        bool follow = false;   // the model changed in a way that can move the loop point: the PHASE follows it
        const bool value = c.kind == K::Index || c.kind == K::Value;
        switch (c.id)
        {
            case kEdBack: if (! editorContentExternal_) flushShape (v, nowMs); editMode_ = false; qSlots_.forget(); (void) stack; return;   // the PLAY end of the PLAY | EDIT toggle
            case kEdTools: if (c.kind == K::Index) cs.tool = std::clamp (c.index, 0, ui::ShapeTool::kTools - 1); break;
            case kEdUndo:
                if (c.kind == K::Request)
                {
                    ui::lfo::ShapeModel back;
                    if (editor_.undo.pop (back))
                    {
                        editor_.undo.rememberRedo (m);
                        m = back;
                        cs.marks.clear();
                        if (cs.selected >= m.n) cs.selected = -1;
                        cs.selectedSeg = -1;
                        markDirty();
                        follow = true;
                    }
                }
                break;
            case kEdRedo:
                if (c.kind == K::Request)
                {
                    ui::lfo::ShapeModel next;
                    if (editor_.undo.popRedo (next))
                    {
                        editor_.undo.pushUndo (m);
                        m = next;
                        cs.marks.clear();
                        if (cs.selected >= m.n) cs.selected = -1;
                        cs.selectedSeg = -1;
                        markDirty();
                        follow = true;
                    }
                }
                break;
            case kEdDelete:
                if (c.kind == K::Request)
                {
                    int deletable = 0;
                    for (int i = 1; i + 1 < m.n; ++i)
                        deletable += set.has (i) ? 1 : 0;
                    if (deletable > 0)
                    {
                        editor_.undo.push (m);
                        m.removeSet (set);
                        cv.selectOnly (-1);
                        markDirty();
                        follow = true;
                    }
                }
                break;
            case kEdSnap: if (c.kind == K::Index) cs.snap = c.index != 0; break;
            case kEdLoop:
                if (c.kind == K::Index && cs.selected >= 0 && cs.selected < m.n)
                {
                    editor_.undo.push (m);
                    m.loop = c.index != 0 ? cs.selected : -1;
                    markDirty();
                    if (c.index != 0)
                        alignPhase (v, true);
                }
                break;
            case kEdSmooth:
                if (c.kind == K::Index)
                {
                    editor_.undo.push (m);
                    m.smooth = c.index != 0;
                    markDirty();
                }
                break;
            case kEdCycleLink:
                if (c.kind == K::Index)
                {
                    editor_.undo.push (m);
                    m.linkCycleEnds = c.index != 0;
                    markDirty();
                }
                break;
            case kEdLoopLink:
                if (c.kind == K::Index)
                {
                    editor_.undo.push (m);
                    m.linkLoopEnds = c.index != 0;
                    markDirty();
                }
                break;
            case kEdCanvas:
                if (c.kind == K::Index)
                {
                    if (c.index == ui::ShapeCanvas::Edited)
                    {
                        markDirty();
                        follow = true;
                    }
                    else if (c.index == ui::ShapeCanvas::Marker)   // the marker is the PHASE; in the loop modes the model's loop point went with it
                    {
                        const int phaseP = paramOf ("phase");
                        if (phaseP >= 0)
                            uibind::writePlain (v, phaseP, std::clamp (c.value, 0.0, 1.0) * 360.0);
                        if (cs.markerKind == ui::ShapeCanvas::MarkerLoop)
                        {
                            markDirty();
                            phaseBound_ = m.loop >= 0;
                        }
                    }
                }
                break;
            case kEdX: case kEdY:
                if (value && multi)
                {
                    float x0, x1, y0, y1, dx = 0.0f, dy = 0.0f;
                    m.spanOf (set, x0, x1, y0, y1);
                    if (c.id == kEdX) dx = static_cast<float> (c.value) - 0.5f * (x0 + x1); else dy = static_cast<float> (c.value) - 0.5f * (y0 + y1);
                    const ui::lfo::ShapeModel before = m;
                    if (m.moveSet (set, dx, dy))
                    {
                        pushVirtualUndo (before);
                        markDirty();
                        follow = true;
                    }
                }
                else if (value && sel >= 0)
                {
                    pushVirtualUndo (m);
                    if (c.id == kEdX) m.move (sel, static_cast<float> (c.value), m.p[sel].y); else m.move (sel, m.p[sel].x, static_cast<float> (c.value));
                    markDirty();
                    follow = true;
                }
                break;
            case kEdCurve:
                if (value && multi)   // the field is SCALE: the height of the selection
                {
                    const ui::lfo::ShapeModel before = m;
                    if (m.scaleSetY (set, static_cast<float> (c.value)))
                    {
                        pushVirtualUndo (before);
                        markDirty();
                    }
                }
                else if (value && sel >= 0 && sel + 1 < m.n)
                {
                    pushVirtualUndo (m);
                    m.setPower (sel, static_cast<float> (c.value));
                    markDirty();
                }
                break;
            case kEdBend:
                if (value)
                {
                    const ui::lfo::ShapeModel before = m;
                    if (m.bendAll (static_cast<float> (c.value) - m.meanCurve()))
                    {
                        pushVirtualUndo (before);
                        markDirty();
                    }
                }
                break;
            case kEdGridX: case kEdGridY:
                if (value)
                {
                    const int g = std::clamp (static_cast<int> (std::lround (c.value)), ui::lfo::kMinGrid, ui::lfo::kMaxGrid);
                    (c.id == kEdGridX ? cs.gridX : cs.gridY) = g;
                    (c.id == kEdGridX ? gridX_ : gridY_)[lfoNum_ - 1] = g;
                    markGridDirty();
                }
                break;
            case kEdPoint:
                if (value && m.n > 0)
                    cv.selectOnly (std::clamp (static_cast<int> (std::lround (c.value)) - 1, 0, m.n - 1));
                break;
            case kEdMode:
                if (c.kind == K::Index && paramOf ("sync_type") >= 0)
                    uibind::writePlain (v, paramOf ("sync_type"), c.index);
                break;
            case kEdPhase:
                if (value && paramOf ("phase") >= 0)
                {
                    uibind::writePlain (v, paramOf ("phase"), c.value);
                    phaseBound_ = false;
                }
                break;
            case kEdShapes: if (c.kind == K::Request) openEditorList (stack, v, Ed::ShapesRoot); break;
            case kEdMore: if (c.kind == K::Request) openEditorList (stack, v, Ed::ActionsRoot); break;
            default: break;
        }
        if (follow)
            alignPhase (v, false);
        syncEditor (v);
    }
    // ---- the lists of the editor: SHAPES (the shapes, saving), MORE (the actions); the lists are native: the host rows of the lfodetail menu (menu_), the names published as text of the native rows
    enum class Ed : uint8_t { None, ShapesRoot, ShapesFactory, ShapesMine, Confirm, ActionsRoot, ActionsGroup, CopyLfo };
    enum class Verb : uint8_t { Load, Overwrite, Rename, Delete };
    enum class Kb : uint8_t { SaveAs, Rename };
    enum class Pending : uint8_t { SaveOver, OverwriteItem, DeleteItem, ClipAppend };
    enum class Act : uint8_t { SelectAll, FlipH, FlipV, ShiftL, ShiftR, ResetCurves, ClearLoop, Grid4, Grid8, Grid12, Grid16, Grid32, GridHalve, GridDouble, GridFollow, CopyToLfo, FromOscA, FromOscB, FromOscC, FromOscD, ToOscA, ToOscB, ToOscC, ToOscD, FromMpcClip, ToMpcClip };
    struct ActionRow { int group; const char* text; Act act; };
    static constexpr int kActionGroups = 3;
    static const char* actionGroupName (int g) noexcept { static const char* const n[kActionGroups] = { "EDIT", "GRID", "COPY" }; return n[std::clamp (g, 0, kActionGroups - 1)]; }
    /** The rows of the MORE list: a table (a new action is a row). */
    static const std::vector<ActionRow>& actionRows()
    {
        static const std::vector<ActionRow> rows = {
            { 0, "SELECT ALL", Act::SelectAll }, { 0, "FLIP HORIZONTAL", Act::FlipH }, { 0, "FLIP VERTICAL", Act::FlipV }, { 0, "SHIFT LEFT", Act::ShiftL }, { 0, "SHIFT RIGHT", Act::ShiftR },
            { 0, "RESET ALL CURVES", Act::ResetCurves }, { 0, "CLEAR LOOP POINT", Act::ClearLoop },
            { 1, "GRID 4 x 4", Act::Grid4 }, { 1, "GRID 8 x 8", Act::Grid8 }, { 1, "GRID 12 x 12", Act::Grid12 }, { 1, "GRID 16 x 16", Act::Grid16 }, { 1, "GRID 32 x 32", Act::Grid32 },
            { 1, "HALVE THE GRID", Act::GridHalve }, { 1, "DOUBLE THE GRID", Act::GridDouble }, { 1, "GRID FOLLOWS THE POINTS", Act::GridFollow },
            { 2, "COPY TO LFO ...", Act::CopyToLfo }, { 2, "OSC A CYCLE TO THIS LFO", Act::FromOscA }, { 2, "OSC B CYCLE TO THIS LFO", Act::FromOscB }, { 2, "OSC C CYCLE TO THIS LFO", Act::FromOscC }, { 2, "OSC D CYCLE TO THIS LFO", Act::FromOscD },
            { 2, "THIS SHAPE TO OSC A", Act::ToOscA }, { 2, "THIS SHAPE TO OSC B", Act::ToOscB }, { 2, "THIS SHAPE TO OSC C", Act::ToOscC }, { 2, "THIS SHAPE TO OSC D", Act::ToOscD }, { 2, "SELECTED MPC CLIP TO SHAPE", Act::FromMpcClip }, { 2, "PRESET NOTES TO MPC CLIP", Act::ToMpcClip } };
        return rows;
    }
    static std::vector<std::string> userRootsOf (const IInstanceView& v)
    {
        synthyboy::CatalogueSources src;
        v.wavetableSources (src);
        return src.userRoots;
    }
    void openEditorList (UiStack& stack, IInstanceView& v, Ed which)
    {
        listKind_ = ListKind::Editor;
        ed_ = which;
        edGroup_ = -1;
        verb_ = Verb::Load;
        if (which == Ed::ShapesRoot)
        {
            lib_.setRoots (userRootsOf (v));
            lib_.refresh();
        }
        placePageList();
        stack.openDetail (kPageList);
        fillEditorList();
    }

    const char* verbHeader() const noexcept
    {
        switch (verb_)
        {
            case Verb::Overwrite: return "REPLACE WHICH SHAPE?";
            case Verb::Rename: return "RENAME WHICH SHAPE?";
            case Verb::Delete: return "DELETE WHICH SHAPE?";
            default: return "MY SHAPES";
        }
    }
    void fillEditorList()
    {
        ++nativeMenuRevision_;
        edRows_.clear();
        edMap_.clear();
        const char* header = "";
        bool back = false;
        switch (ed_)
        {
            case Ed::ShapesRoot:
                header = "SHAPES";
                for (const char* r : { "FACTORY SHAPES", "MY SHAPES", "SAVE AS ...", "REPLACE A SAVED SHAPE ...", "RENAME A SAVED SHAPE ...", "DELETE A SAVED SHAPE ..." })
                    edRows_.push_back (r);
                break;
            case Ed::ShapesFactory:
                header = "FACTORY SHAPES";
                back = true;
                for (int i = 0; i < ui::lfo::kNumBuiltin; ++i)
                    edRows_.push_back (ui::lfoglyph::name (i));
                break;
            case Ed::ShapesMine:
                header = verbHeader();
                back = true;
                for (const LfoShapeLibrary::Item& it : lib_.items())
                    edRows_.push_back (it.name);
                if (edRows_.empty())
                    edRows_.push_back (lib_.roots().empty() ? "NO CARD OR DRIVE FOUND" : "NO SAVED SHAPES");
                break;
            case Ed::Confirm:
                header = edHeader_.c_str();
                edRows_.push_back (edYes_);
                edRows_.push_back ("CANCEL");
                break;
            case Ed::ActionsRoot:
                header = "MORE";
                for (int g = 0; g < kActionGroups; ++g)
                    edRows_.push_back (actionGroupName (g));
                break;
            case Ed::ActionsGroup:
                header = actionGroupName (edGroup_);
                back = true;
                for (size_t i = 0; i < actionRows().size(); ++i)
                    if (actionRows()[i].group == edGroup_ && (actionRows()[i].act!=Act::ToMpcClip||(content_&&!content_->clip.notes.empty())))
                    {
                        edRows_.push_back (actionRows()[i].text);
                        edMap_.push_back (static_cast<int> (i));
                    }
                break;
            case Ed::CopyLfo:
                header = "COPY THIS SHAPE TO";
                back = true;
                for (int n = 1; n <= kLfos; ++n)
                    if (n != lfoNum_)
                    {
                        edRows_.push_back ("LFO " + std::to_string (n));
                        edMap_.push_back (n);
                    }
                break;
            default: break;
        }
        listText_.clear();
        for (const std::string& r : edRows_)
            listText_.push_back (r);
        menu_.items.clear();
        for (const std::string& r : listText_)
            menu_.items.push_back (r.c_str());
        menu_.header = header;
        menu_.headerBack = back;
        menu_.first = 0;
    }
    /** The header of an editor list was tapped: one level up (the shapes and the actions start at their root). */
    void editorListUp()
    {
        if (ed_ == Ed::ShapesFactory || ed_ == Ed::ShapesMine)
            ed_ = Ed::ShapesRoot;
        else if (ed_ == Ed::ActionsGroup)
            ed_ = Ed::ActionsRoot;
        else if (ed_ == Ed::CopyLfo)
        {
            ed_ = Ed::ActionsGroup;
            edGroup_ = 2;
        }
        verb_ = Verb::Load;
        fillEditorList();
    }
    void askConfirm (UiStack& stack, const std::string& header, const char* yes, Pending what)
    {
        listKind_ = ListKind::Editor;
        ed_ = Ed::Confirm;
        edHeader_ = header;
        edYes_ = yes;
        pending_ = what;
        if (stack.top() != kPageList)
            stack.openDetail (kPageList);
        fillEditorList();
    }
    void openKeyboard (UiStack& stack, Kb purpose, const std::string& initial)
    {
        kbPurpose_ = purpose;
        kbInitial_ = initial;
        stack.openDetail (kPageKeyboard);
    }
    // the name keyboard: the native keyboard of the skin (components/native/keyboard); the text and the OK / CANCEL logic are plain data (kb_), the keys arrive as codes (native_text_entry.h)
    void beginKeyboard (IInstanceView& inst)
    {
        kb_.begin (kbPurpose_ == Kb::SaveAs ? "NAME OF THE SHAPE" : "NEW NAME OF THE SHAPE", kbInitial_.c_str(), kMaxShapeName);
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
        inst.setNativeTextEntry (kbPurpose_ == Kb::SaveAs ? textentry::kCtxShapeSaveAs : textentry::kCtxShapeRename, kb_.title().c_str(),
                                 kb_.display (nativeui::nativetext::kLineLen).c_str());
    }
    void updateKeyboard (IInstanceView& inst, UiStack& stack)
    {
        if (pageTop_ != kPageKeyboard || ! kb_.open())
            return;
        bool edited = false;
        for (int key; (key = inst.takeNativeTextKey()) != 0;)
        {
            const auto outcome = kb_.press (key);
            if (outcome == textentry::Outcome::Edited)
                edited = true;
            else if (outcome == textentry::Outcome::Ok)
            {
                keyboardOk (stack);
                return;
            }
            else if (outcome == textentry::Outcome::Cancel)
            {
                stack.back();
                return;
            }
        }
        if (edited)
            publishKeyboard (inst);
    }
    void doSave (const std::string& name, bool overwrite)
    {
        if (lib_.save (name, editor_.model, overwrite))
            setStatusText ("SAVED " + name);
        else
            setStatusText (lib_.error());
    }
    void keyboardOk (UiStack& stack)
    {
        const std::string name = kb_.text();
        stack.back();
        if (kbPurpose_ == Kb::Rename)
        {
            if (lib_.rename (pendingItem_, name))
                setStatusText ("RENAMED TO " + name);
            else
                setStatusText (lib_.error());
            return;
        }
        pendingName_ = name;
        if (lib_.find (name) >= 0)
            askConfirm (stack, "REPLACE " + name + "?", "REPLACE", Pending::SaveOver);
        else
            doSave (name, false);
    }
    /** A shape loaded or copied into the editor: one undo state, the grid the points lie on, the PHASE of the loop modes follows the loop point. */
    void adoptShape (const ui::lfo::ShapeModel& m, const std::string& shown, IInstanceView& v)
    {
        editor_.undo.push (editor_.model);
        editor_.model = m;
        editor_.canvas.selectOnly (-1);
        const int g = ui::lfo::inferGrid (m);
        editor_.canvas.state.gridX = editor_.canvas.state.gridY = g;
        gridX_[lfoNum_ - 1] = gridY_[lfoNum_ - 1] = g;
        markDirty();
        alignPhase (v, true);
        setStatusText ("LOADED " + shown);
        syncEditor (v);
    }
    void pollClipExport(IInstanceView& v,UiStack& stack)
    {
        if(!clipExportTicket_)return;
        if(stack.element()!=kElementLfo||stack.depth()!=1||!editMode_||clipExportGeneration_!=v.stateGeneration()||clipExportLfo_!=lfoNum_)
        {if(!clipExportWriting_)v.cancelClipPreview();clipExportTicket_=0;clipPreviewTicket_=0;return;}
        auto r=v.clipShapeResult();if(!r||r->ticket!=clipExportTicket_)return;
        clipExportTicket_=0;
        if(!r->ok||r->action==ClipAction::Write){setStatusText(r->status);return;}
        if(r->action!=ClipAction::Preview)return;
        clipPreviewTicket_=r->ticket;
        char title[96];std::snprintf(title,sizeof title,"APPEND %zu NOTES TO TRACK %d ROW %d?",r->plan.notes.size(),r->plan.selection.col+1,r->plan.selection.row);
        askConfirm(stack,title,"APPEND",Pending::ClipAppend);
    }
    void runPending (IInstanceView& v)
    {
        (void) v;
        const int n = lib_.count();
        switch (pending_)
        {
            case Pending::ClipAppend:
                if(clipPreviewTicket_&&clipExportGeneration_==v.stateGeneration()&&clipExportLfo_==lfoNum_)
                    clipExportTicket_=v.confirmClipWrite(clipPreviewTicket_);
                clipExportWriting_=clipExportTicket_!=0;
                clipPreviewTicket_=0;
                setStatusText(clipExportTicket_?"WRITING MPC CLIP":"CLIP APPEND CANCELLED");
                break;
            case Pending::SaveOver: doSave (pendingName_, true); break;
            case Pending::OverwriteItem: if (pendingItem_ >= 0 && pendingItem_ < n) doSave (lib_.items()[static_cast<size_t> (pendingItem_)].name, true); break;
            case Pending::DeleteItem:
                if (pendingItem_ >= 0 && pendingItem_ < n)
                {
                    const std::string name = lib_.items()[static_cast<size_t> (pendingItem_)].name;
                    setStatusText (lib_.remove (pendingItem_) ? "DELETED " + name : lib_.error());
                }
                break;
        }
    }
    void editorListChosen (int index, UiStack& stack, IInstanceView& v)
    {
        switch (ed_)
        {
            case Ed::ShapesRoot:
                if (index == 0) { ed_ = Ed::ShapesFactory; fillEditorList(); }
                else if (index == 2)   // SAVE AS: the keyboard (the list closes first: the keyboard replaces it)
                {
                    if (! lib_.canSave())
                        setStatusText ("NO CARD OR DRIVE FOUND");
                    stack.back();
                    if (lib_.canSave())
                        openKeyboard (stack, Kb::SaveAs, "");
                }
                else if (index >= 1 && index <= 5)
                {
                    verb_ = index == 1 ? Verb::Load : (index == 3 ? Verb::Overwrite : (index == 4 ? Verb::Rename : Verb::Delete));
                    ed_ = Ed::ShapesMine;
                    fillEditorList();
                }
                break;
            case Ed::ShapesFactory:
                if (index >= 0 && index < ui::lfo::kNumBuiltin)
                    adoptShape (ui::lfo::ShapeModel::fromBuiltin (index), ui::lfoglyph::name (index), v);
                stack.back();
                break;
            case Ed::ShapesMine:
                if (index < 0 || index >= lib_.count())
                {
                    ed_ = Ed::ShapesRoot;   // the row that says there is nothing: back to the start
                    fillEditorList();
                    break;
                }
                pendingItem_ = index;
                if (verb_ == Verb::Load)
                {
                    ui::lfo::ShapeModel m;
                    if (lib_.load (index, m))
                        adoptShape (m, lib_.items()[static_cast<size_t> (index)].name, v);
                    else
                        setStatusText (lib_.error());
                    stack.back();
                }
                else if (verb_ == Verb::Rename)
                {
                    stack.back();
                    openKeyboard (stack, Kb::Rename, lib_.items()[static_cast<size_t> (index)].name);
                }
                else if (verb_ == Verb::Overwrite)
                    askConfirm (stack, "REPLACE " + lib_.items()[static_cast<size_t> (index)].name + "?", "REPLACE", Pending::OverwriteItem);
                else
                    askConfirm (stack, "DELETE " + lib_.items()[static_cast<size_t> (index)].name + "?", "DELETE", Pending::DeleteItem);
                break;
            case Ed::Confirm:
                if (index == 0)
                    runPending (v);
                else if(pending_==Pending::ClipAppend){v.cancelClipPreview();clipPreviewTicket_=0;}
                stack.back();
                break;
            case Ed::ActionsRoot:
                edGroup_ = std::clamp (index, 0, kActionGroups - 1);
                ed_ = Ed::ActionsGroup;
                fillEditorList();
                break;
            case Ed::ActionsGroup:
                if (index >= 0 && index < static_cast<int> (edMap_.size()))
                {
                    const Act a = actionRows()[static_cast<size_t> (edMap_[static_cast<size_t> (index)])].act;
                    if (a == Act::CopyToLfo)
                    {
                        ed_ = Ed::CopyLfo;
                        fillEditorList();
                    }
                    else
                    {
                        stack.back();
                        runAction (a, v);
                    }
                }
                break;
            case Ed::CopyLfo:
                if (index >= 0 && index < static_cast<int> (edMap_.size()))
                    copyToLfo (edMap_[static_cast<size_t> (index)], v);
                stack.back();
                break;
            default: stack.back(); break;
        }
    }
    void setGridBoth (int gx, int gy)
    {
        ui::ShapeCanvas::State& cs = editor_.canvas.state;
        cs.gridX = std::clamp (gx, ui::lfo::kMinGrid, ui::lfo::kMaxGrid);
        cs.gridY = std::clamp (gy, ui::lfo::kMinGrid, ui::lfo::kMaxGrid);
        gridX_[lfoNum_ - 1] = cs.gridX;
        gridY_[lfoNum_ - 1] = cs.gridY;
        markGridDirty();
    }
    /** One action of the MORE list. Every change of the shape is ONE undo state (the state before it); the selection is cleared when the points move to other indices. */
    void runAction (Act a, IInstanceView& v)
    {
        ui::lfo::ShapeModel& m = editor_.model;
        ui::ShapeCanvas& cv = editor_.canvas;
        const ui::lfo::ShapeModel before = m;
        bool changed = false;
        switch (a)
        {
            case Act::SelectAll: cv.selectAll(); break;
            case Act::FlipH: m.flipH(); cv.selectOnly (-1); changed = true; break;
            case Act::FlipV: m.flipV(); changed = true; break;
            case Act::ShiftL: case Act::ShiftR:
            {
                const float d = 1.0f / static_cast<float> (std::clamp (cv.state.gridX, ui::lfo::kMinGrid, ui::lfo::kMaxGrid));
                if (m.shift (a == Act::ShiftR ? d : 1.0f - d))
                {
                    cv.selectOnly (-1);
                    changed = true;
                }
                else
                    setStatusText ("CANNOT SHIFT: THE SHAPE HAS TOO MANY POINTS");
                break;
            }
            case Act::ResetCurves: changed = m.resetCurves(); break;
            case Act::ClearLoop: if (m.loop >= 0) { m.loop = -1; changed = true; } break;
            case Act::Grid4: setGridBoth (4, 4); break;
            case Act::Grid8: setGridBoth (8, 8); break;
            case Act::Grid12: setGridBoth (12, 12); break;
            case Act::Grid16: setGridBoth (16, 16); break;
            case Act::Grid32: setGridBoth (32, 32); break;
            case Act::GridHalve: setGridBoth (cv.state.gridX / 2, cv.state.gridY / 2); break;
            case Act::GridDouble: setGridBoth (cv.state.gridX * 2, cv.state.gridY * 2); break;
            case Act::GridFollow: { const int g = ui::lfo::inferGrid (m); setGridBoth (g, g); break; }
            case Act::FromOscA: case Act::FromOscB: case Act::FromOscC: case Act::FromOscD: shapeFromOsc (static_cast<int> (a) - static_cast<int> (Act::FromOscA) + 1, v); return;
            case Act::ToOscA: case Act::ToOscB: case Act::ToOscC: case Act::ToOscD: shapeToOsc (static_cast<int> (a) - static_cast<int> (Act::ToOscA) + 1, v); return;
            case Act::ToMpcClip:
                if(!content_||content_->clip.notes.empty()){setStatusText("NO PRESET CLIP NOTES");return;}
                clipPreviewTicket_=0;
                clipExportGeneration_=v.stateGeneration();clipExportLfo_=lfoNum_;
                clipExportWriting_=false;clipExportTicket_=v.previewClipWrite(content_->clip.notes);
                setStatusText(clipExportTicket_?"CHECKING MPC CLIP":"CLIP BRIDGE BUSY");
                return;
            case Act::FromMpcClip:
                clipImportTicket_=v.requestClipShape();
                clipImportGeneration_=v.stateGeneration();
                clipImportLfo_=lfoNum_;
                clipImportBefore_=editor_.model;
                setStatusText(clipImportTicket_?"READING MPC CLIP":"CLIP IMPORT UNAVAILABLE OR BUSY");
                return;
            case Act::CopyToLfo: return;
        }
        if (changed)
        {
                        pushVirtualUndo (before);
            markDirty();
            alignPhase (v, false);
        }
        syncEditor (v);
    }
    /** The shape of this LFO to LFO `n`: the points, SMOOTH, the loop point, the modulation and the grid; the LFO takes the drawn shape (lfoN.shape = Custom) so that the copy is what plays. */
    void copyToLfo (int n, IInstanceView& v)
    {
        if (n < 1 || n > kLfos || n == lfoNum_)
            return;
        const int gx = editor_.canvas.state.gridX, gy = editor_.canvas.state.gridY;
        v.setLfoShape (n, contentOf (n, editor_.model, gx, gy));
        const int p = uibind::indexOfKey ("lfo" + std::to_string (n) + ".shape");
        if (p >= 0)
            uibind::writePlain (v, p, ui::lfo::kShapeCustom);
        gridX_[n - 1] = gx;
        gridY_[n - 1] = gy;
        setStatusText ("COPIED TO LFO " + std::to_string (n));
    }
    /** One cycle of oscillator `osc` (1 .. 4) as the shape of this LFO (at most 128 points, the error below 0.2 percent of full scale: convert::frameToLfoShape). */
    void shapeFromOsc (int osc, IInstanceView& v)
    {
        synthyboy::ParamValues values = synthyboy::ParamValues::defaults();
        for (size_t i = 0; i < synthyboy::paramCount(); ++i)
            values.plain[i] = v.param (static_cast<int> (i));
        synthyboy::OscCycle cycle;   // allocates (a real oscillator): once per action, on the overlay thread
        const std::shared_ptr<const synthyboy::StateContent> content = v.content();
        cycle.setContent (content != nullptr ? *content : synthyboy::StateContent {}, v.contentStore());
        synthyboy::OscCycle::Request req;
        req.osc = osc;
        req.bpm = v.bpm();
        float cyc[synthyboy::OscCycle::kSamples];
        if (cycle.computeDisplay (values, req, cyc).kind != synthyboy::OscCycle::Kind::wavetable)
        {
            setStatusText ("THAT OSCILLATOR HAS NO WAVETABLE CYCLE");
            return;
        }
        synthyboy::wtedit::Frame frame;
        const int cn = synthyboy::OscCycle::kSamples;
        for (size_t i = 0; i < frame.data.size(); ++i)   // 512 values to the 2048 of a frame (linear, the cycle wraps)
        {
            const float pos = static_cast<float> (i) * static_cast<float> (cn) / static_cast<float> (frame.data.size());
            const int k = std::min (static_cast<int> (pos), cn - 1);
            frame[i] = cyc[k] + (cyc[(k + 1) % cn] - cyc[k]) * (pos - static_cast<float> (k));
        }
        synthyboy::ContentLfoShape cs;
        if (! synthyboy::convert::frameToLfoShape (frame, lfoNum_, cs))
        {
            setStatusText ("CANNOT MAKE A SHAPE OF THAT CYCLE");
            return;
        }
        adoptShape (modelOf (cs), std::string ("OSC ") + static_cast<char> ('A' + osc - 1), v);
    }
    /** This shape as a wavetable of oscillator `osc`: one frame of 2048 samples, a WAV file in SynthyBoy/Wavetables/ (the player's own tables: the browser lists it in the category User) that the plugin loads like a file chosen in
        the browser. A new file every time (the name is not used twice: a preset keeps the hash of the file it was made with). */
    void shapeToOsc (int osc, IInstanceView& v)
    {
        lib_.setRoots (userRootsOf (v));
        const std::string dir = lib_.folderFor ("SynthyBoy/Wavetables", true);
        if (dir.empty())
        {
            setStatusText ("NO CARD OR DRIVE FOUND");
            return;
        }
        synthyboy::wtedit::Frame frame;
        synthyboy::convert::lfoShapeToFrame (contentOf (lfoNum_, editor_.model), frame);
        const std::vector<uint8_t> wav = synthyboy::encodeWav (frame.data.data(), nullptr, frame.data.size(), 48000, 32);
        if (wav.empty())
        {
            setStatusText ("CANNOT ENCODE THE WAVETABLE FILE");
            return;
        }
        std::string stem;
        for (int k = 1; k < 1000; ++k)
        {
            const std::string candidate = "LFO " + std::to_string (lfoNum_) + " Shape" + (k > 1 ? " " + std::to_string (k) : std::string());
            const std::string path = dir + "/" + candidate + ".wav";
            const auto result = safefile::writeNew (path.c_str(), reinterpret_cast<const char*> (wav.data()), wav.size());
            if (result == safefile::NewFileResult::Written)
            {
                stem = candidate;
                break;
            }
            if (result != safefile::NewFileResult::Exists)
            {
                setStatusText ("CANNOT WRITE THE WAVETABLE FILE");
                return;
            }
        }
        if (stem.empty())
        {
            setStatusText ("NO FREE WAVETABLE FILE NAME");
            return;
        }
        synthyboy::ContentFileRef ref;
        ref.pack = synthyboy::kUserWavetablePack;
        ref.file = stem + ".wav";
        ref.name = stem;
        v.requestWavetable (osc, ref);
        setStatusText ("SAVED " + stem + " FOR OSC " + static_cast<char> ('A' + osc - 1));
    }

    // ---- the modulation of the selected points (a page above the editor): which value (time, level, curve), the source, the amount
    struct PointModSelection
    {
        ui::lfo::PointMod common;
        ui::PointSelectionMod mix = ui::PointSelectionMod::Common;
    };

    PointModSelection pointModSelection() const noexcept
    {
        const auto& model = editor_.model;
        const auto selection = editor_.canvas.selection();
        const int first = selection.first();
        if (first < 0 || first >= model.n)
            return {};
        auto modAt = [&] (int i)
        {
            const auto& point = model.p[i];
            return pmTarget_ == 0 ? point.mx : (pmTarget_ == 1 ? point.my : point.mc);
        };
        using Mix = ui::PointSelectionMod;
        PointModSelection result { modAt (first) };
        for (int point = first + 1; point < model.n; ++point)
            if (selection.has (point))
            {
                const auto mod = modAt (point);
                if (mod.source != result.common.source)
                    return { {}, Mix::MixedSource };
                if (mod.amount != result.common.amount)
                    result.mix = Mix::MixedAmount;
            }
        if (result.mix == Mix::MixedAmount)
            result.common.amount = 0.0f;
        return result;
    }

    void loadPointMod (const IInstanceView& v, bool fresh)
    {
        const auto selection = editor_.canvas.selection();
        if (fresh)
        {
            pmTarget_ = 1;
            pmTurnUntilMs_ = 0.0;
            pmPreset_ = v.stateGeneration();
            pmShape_ = nativeEditorShape_;
            pmSelection_ = selection;
        }
        const auto state = pointModSelection();
        pointMod_.load (pmTarget_, state.common.on() ? uibind::sourceName (state.common.source) : "",
                        static_cast<double> (state.common.amount) * 100.0, selection.count(), selection.first(), state.mix);
    }
    /** The source of the modulation of the selected points' value (the choice of the source: the value keeps its amount, else half). */
    void setPointSource (int src, IInstanceView& v)
    {
        ui::lfo::ShapeModel& m = editor_.model;
        const ui::lfo::PointSet set = editor_.canvas.selection();
        if (set.first() < 0 || src < 0 || src > static_cast<int> (synthyboy::modSourceCount()) || editorContentExternal_)
            return;
        const ui::lfo::PointMod cur = pointModSelection().common;
        const ui::lfo::ShapeModel before = m;
        m.setMod (set, pmTarget_, src, src == 0 ? 0.0f : (cur.on() ? cur.amount : 0.5f));
        if (! (m == before))
        {
            editor_.undo.push (before);
            markDirty();
        }
        loadPointMod (v, false);
        editor_.sync();
    }

    bool nativeDetailHit (int x, int y) const noexcept
    {
        namespace n = nativeui::lfodetail;
        if (inlineMod())
            return pointMod_.nativeHit (x, y);
        if (pageTop_ == kPageList)
        {
            if (menu_.headerRect().contains (x, y)) return true;
            for (int row = 0; row < listNativeRows(); ++row)
                if (nativeDetailRect (n::FirstRow + row).contains (x, y)) return true;
        }
        return false;
    }

    nativeui::lfodetail::State nativeDetailView (IInstanceView& v, const UiStack& stack) const
    {
        namespace n = nativeui::lfodetail;
        const bool editorList = pageTop_ == kPageList && listKind_ == ListKind::Editor;
        if ((! page_) || ! v.nativeLfoShapeDetails() || (rnd_ != 0 && editorList) || (editorContentExternal_ && editorList)
            || (stack.depth() <= 1 && ! inlineMod()) || stack.element() != kElementLfo || &ui::theme::L() != &ui::theme::kLook1)
            return {};
        n::State state;
        state.context.editor = nativeEditorContext (v);
        if (inlineMod())
        {
            state.context.view = n::PointMod;
            const auto mod = pointModSelection();
            state.context.pointTarget = pmTarget_;
            state.context.pointSource = mod.common.source;
            using Mix = ui::PointSelectionMod;
            if (! state.context.editor.selection.any())
                state.point = n::NoPoints;
            else if (mod.mix == Mix::MixedSource)
                state.point = n::MixedSources;
            else if (mod.mix == Mix::MixedAmount)
                state.point = n::MixedAmounts;
            else
                state.point = mod.common.on() ? n::Assigned : n::NoMod;
            for (int field = 0; field < n::Header; ++field)
                if (pointMod_.fields[field].enabled)
                    state.fields |= 1u << field;
            state.values[n::Target] = n::rangeOf (n::Target).encode (pmTarget_);
            state.values[n::Amount] = n::rangeOf (n::Amount).encode (state.point == n::Assigned ? pointMod_.fields[ui::PointModModel::kAmount].value : -101.0);
        }
        else if (stack.top() == kPageList && listKind_ != ListKind::None)
        {
            state.context.view = menu_.scrolls() ? n::ScrollingMenu : n::Menu;
            state.context.menu = nativeMenuRevision_;
            state.context.firstRow = menu_.firstRow();
            state.headerBack = menu_.headerBack;
            state.rows = listNativeRows();
            state.names[0] = menu_.header;
            if (state.headerBack || (menu_.header != nullptr && listKind_ != ListKind::Editor))
                state.fields |= 1u << n::Header;
            for (int i = 0; i < state.rows; ++i)
            {
                state.names[i + 1] = menu_.items[static_cast<size_t> (state.context.firstRow + i)];
                state.fields |= 1u << (n::FirstRow + i);
            }
        }
        else
            return {};
        return state;
    }

    void publishNativeDetail (IInstanceView& v, const nativeui::lfodetail::State& state)
    {
        namespace n = nativeui::lfodetail;
        if (state.context.view == n::Hidden && nativeDetailView_ == n::Hidden)
            return;
        menu_.reserveZone = pageTop_ == kPageList;
        v.setNativeLfoDetail (state);
        nativeDetailView_ = state.context.view;
    }

    void updateNativeDetail (IInstanceView& v, UiStack& stack, double nowMs)
    {
        namespace n = nativeui::lfodetail;
        auto state = nativeDetailView (v, stack);
        for (int field = 0; field < n::kCount && state.context.view != n::Hidden; ++field)
        {
            float value;
            if (! v.takeNativeLfoDetail (state, field, value))
                continue;
            if (field == n::Target || field == n::Amount)
            {
                const auto next = n::rangeOf (field).decode (value);
                if (field == n::Target && next != pmTarget_)
                    pointModChange (ui::Change::indexed (kMpTarget, static_cast<int> (next), next), v);
                else if (field == n::Amount && next >= -100.0)
                    pointModChange (ui::Change::normalised (kMpAmount, next), v);
            }
            else if (value >= 0.5f)
            {
                if (field == n::Header)
                    listUp (stack, v);
                else if (field >= n::FirstRow)
                    listChosen (state.context.firstRow + field - n::FirstRow, stack, v);
                else
                    pointModChange (ui::Change::request (kMpRemove), v);
            }
            state = nativeDetailView (v, stack);
        }
        if ((shapeDirty_ || shapeCommitPending_) && ! editorContentExternal_ && ! gestureDown_ && nativeDetailView_ != n::Hidden)
            flushShape (v, nowMs);
        publishNativeDetail (v, state);
    }


    // The host drawer sends source choices and ADD TARGET leaves to the active editor.
    static nativeui::lfoeditor::Range pickRange (int field) noexcept { return nativeui::lfopick::rangeOf (uibind::lfoPickLast (field)); }

    nativeui::lfopick::State nativePickView (IInstanceView& v, const UiStack& stack) const
    {
        namespace n = nativeui::lfopick;
        n::State state;
        if (! v.nativeLfoPick())
            return state;
        const auto bit = [] (int field) { return uint64_t (1) << field; };
        const auto detail = nativeDetailView (v, stack);
        if (detail.context.view == nativeui::lfodetail::PointMod)
        {
            state.context.view = n::PointSource;
            state.context.editor = detail.context.editor;
            state.context.target = pmTarget_;
            state.context.subject = detail.point;   // distinguish NONE from mixed sources (both encode index zero)
            if (detail.allows (nativeui::lfodetail::Target))   // points are selected
                state.fields |= bit (n::Source);
            state.values[n::Source] = pickRange (n::Source).encode (detail.context.pointSource);
        }
        else if (modsNative_.active())
        {
            state.context.view = n::AddSource;
            state.context.subject = modsCtx_.param;
            state.fields |= bit (n::AddSourceChoice);
        }
        else if (targetsNative_.active())
        {
            state.context.view = n::AddTarget;
            state.context.subject = source();
            state.fields |= bit (n::Target);
        }
        else
            return {};
        state.context.owner = page_ ? 1 : 2;
        state.context.slot = slot();
        state.context.preset = v.stateGeneration();
        return state;
    }

    void publishNativePick (IInstanceView& v, const nativeui::lfopick::State& state)
    {
        if (state.context.view == nativeui::lfopick::Hidden && ! pickShown_)
            return;
        v.setNativeLfoPick (state);
        pickShown_ = state.context.view != nativeui::lfopick::Hidden;
    }

    void hideNativePick (IInstanceView& v)
    {
        publishNativePick (v, {});
    }

    void updateNativePick (IInstanceView& v, const UiStack& stack)
    {
        namespace n = nativeui::lfopick;
        auto state = nativePickView (v, stack);
        for (int field = 0; field < n::kCount && state.context.view != n::Hidden; ++field)
        {
            float value;
            if (! v.takeNativeLfoPick (state, field, value))
                continue;
            const int index = static_cast<int> (pickRange (field).decode (value));
            if (field == n::Source)
            {
                setPointSource (index, v);
            }
            else if (field == n::AddSourceChoice)
            {
                if (index > 0)
                    addModulation (v, index);
            }
            else if (field == n::Target && index > 0)
                addTarget (v, index);
            state = nativePickView (v, stack);
        }
        publishNativePick (v, state);
    }

    /** The two knobs of the page, as 0 .. 1: MODULATE (TIME, LEVEL, CURVE: 0, 0.5, 1) and AMOUNT (-100 .. +100 percent; 0.5 while nothing modulates the chosen value: the knob is off then). */
    float pointModVirtualValue (int id) const noexcept
    {
        if (id == kVirtPmTarget)
            return static_cast<float> (pmTarget_) * 0.5f;
        const ui::lfo::PointMod pm = pointModSelection().common;
        return pm.on() ? std::clamp (0.5f + 0.5f * pm.amount, 0.0f, 1.0f) : 0.5f;
    }
    /** A write of the host to one of the two knobs. MODULATE chooses the value (no undo state: it is a choice of the page, like the stepper). AMOUNT sets the amount of the chosen value of EVERY selected point, in whole
        percent like the touch field, and only when that value is modulated (the knob is off otherwise). A turn that changes nothing leaves no undo state; one continuous turn is ONE undo state (the ticks of a turn
        that follow each other within kTurnGapMs share the state pushed by the first: a touch, another knob or a pause starts a new one). */
    void applyPointModVirtual (int id, float x, double nowMs)
    {
        ui::lfo::ShapeModel& m = editor_.model;
        const ui::lfo::PointSet set = editor_.canvas.selection();
        if (set.first() < 0)
            return;
        if (id == kVirtPmTarget)
        {
            const int t = std::clamp (static_cast<int> (std::lround (x * 2.0f)), 0, 2);
            if (t != pmTarget_)
            {
                pmTarget_ = t;
                pmTurnUntilMs_ = 0.0;
            }
            return;
        }
        const ui::lfo::PointMod cur = pointModSelection().common;
        if (! cur.on())
            return;
        const ui::lfo::ShapeModel before = m;
        m.setMod (set, pmTarget_, cur.source, std::round ((x * 2.0f - 1.0f) * 100.0f) / 100.0f);
        if (m == before)
            return;
        if (nowMs > pmTurnUntilMs_)
            editor_.undo.push (before);
        pmTurnUntilMs_ = nowMs + kTurnGapMs;
        markDirty();
    }
    /** True while the left column of the editor shows MODULATION: points are selected (the column follows the selection). */
    bool inlineMod() const noexcept { return editMode_ && canvasLive() && ! editorContentExternal_ && editor_.canvas.selection().count() > 0; }
    /** Once per update of the live editor: the panel follows the selection (a first selected point turns it on, no selected point turns it off), and while it is up the modulation of the selection is loaded,
        the Q knobs MODULATE and AMOUNT are applied and published. */
    void updateInlineMod (IInstanceView& v, double nowMs)
    {
        const bool up = inlineMod();
        if (! up)
        {
            pmInline_ = false;
            return;
        }
        if (! pmInline_)
            pmTurnUntilMs_ = 0.0;
        for (int id = kVirtPmTarget; id <= kVirtPmAmount; ++id)
        {
            float x;
            if (v.takeQVirtual (id, x) && pmInline_)
                applyPointModVirtual (id, x, nowMs);
        }
        loadPointMod (v, ! pmInline_);
        pmInline_ = true;
        for (int id = kVirtPmTarget; id <= kVirtPmAmount; ++id)
            v.setQVirtual (id, pointModVirtualValue (id));
    }
    void pointModChange (const ui::Change& c, IInstanceView& v)
    {
        using K = ui::ChangeKind;
        ui::lfo::ShapeModel& m = editor_.model;
        const ui::lfo::PointSet set = editor_.canvas.selection();
        const int first = set.first();
        if (first < 0 || first >= m.n || editorContentExternal_)
            return;
        pmTurnUntilMs_ = 0.0;   // a touch ends the run of knob ticks that shared one undo state
        const ui::lfo::ShapeModel before = m;
        const ui::lfo::PointMod cur = pointModSelection().common;
        switch (c.id)
        {
            case kMpTarget: if (c.kind == K::Index) pmTarget_ = ((c.index % 3) + 3) % 3; break;
            case kMpAmount: if ((c.kind == K::Index || c.kind == K::Value) && cur.on()) m.setMod (set, pmTarget_, cur.source, static_cast<float> (c.value / 100.0)); break;
            case kMpRemove: if (c.kind == K::Request) m.setMod (set, pmTarget_, 0, 0.0f); break;
            default: break;
        }
        if (! (m == before))
        {
            editor_.undo.push (before);
            markDirty();
        }
        loadPointMod (v, false);
        editor_.sync();
    }

    // ======================================================================================================================================================================
    // the touch of the parts the plugin owns: the canvas of the editor, the name keyboard, the list menu
    Gesture gestureOfPage() const noexcept
    {
        if (stackDepth_ == 0)
            return Gesture::Ground;
        if (canvasLive())
            return Gesture::Canvas;
        if (pageTop_ == kPageList)
            return Gesture::Menu;
        return Gesture::Ground;
    }
    void touchDown (int x, int y, UiStack& stack, IInstanceView& v, double nowMs)
    {
        switch (gesture_)
        {
            case Gesture::Canvas: editor_.canvas.setId (kEdCanvas); handle (editor_.canvas.touchDown (x, y, nowMs), stack, v, nowMs); break;
            case Gesture::Menu:
            {
                const ui::Rect box = menu_.box();
                menuMode_ = ! box.contains (x, y) ? MenuTouch::Backdrop : menu_.scrolls() && menu_.zoneRect().contains (x, y) ? MenuTouch::Zone : MenuTouch::Box;
                menuX0_ = x; menuY0_ = y; menuFirst0_ = menu_.firstRow();
                if (menuMode_ == MenuTouch::Zone)
                    menu_.dragThumb (y);
                break;
            }
            default: break;
        }
    }
    void touchMove (int x, int y, UiStack& stack, IInstanceView& v, double nowMs)
    {
        switch (gesture_)
        {
            case Gesture::Canvas: handle (editor_.canvas.touchMove (x, y), stack, v, nowMs); break;
            case Gesture::Menu:
                if (menuMode_ == MenuTouch::Zone)
                    menu_.dragThumb (y);
                else if (menuMode_ == MenuTouch::Box && std::abs (y - menuY0_) > 12)
                    menu_.first = std::clamp (menuFirst0_ + (menuY0_ - y) / lfolayout::Menu::kRowH, 0, std::max (0, menu_.count() - menu_.visibleRows()));
                break;
            default: break;
        }
    }
    void touchUp (int x, int y, UiStack& stack, IInstanceView& v, double nowMs)
    {
        switch (gesture_)
        {
            case Gesture::Canvas: handle (editor_.canvas.touchUp (x, y), stack, v, nowMs); break;
            case Gesture::Menu:
                if (menuMode_ == MenuTouch::Backdrop && std::abs (x - menuX0_) <= 12 && std::abs (y - menuY0_) <= 12)
                    stack.back();   // a tap on the dimmed ground closes the list
                menuMode_ = MenuTouch::None;
                break;
            default: break;
        }
    }
    void handle (const ui::Change& c, UiStack& stack, IInstanceView& v, double nowMs)
    {
        if (! c)
            return;
        const int id = c.id;
        if (id >= kEdBack && id <= kEdBend && canvasLive())
        {
            editorChange (c, stack, v, nowMs);
            return;
        }
        if (id >= kMpTarget && id <= kMpRemove && inlineMod())
        {
            pointModChange (c, v);
            return;
        }
    }
    void write (const Item& it, const ui::Change& c, IInstanceView& v)
    {
        using K = ui::ChangeKind;
        const int p = it.param;
        if (p < 0)
            return;
        const synthyboy::ParamInfo& pi = uibind::info (p);
        switch (it.type)
        {
            case T::Dial:
                if (c.kind == K::Value)
                    uibind::writeNorm (v, p, c.value);
                break;
            case T::Number: if (c.kind == K::Index || c.kind == K::Value) uibind::writePlain (v, p, c.value); break;
            case T::Choice:
                if (c.kind == K::Index)
                {
                    const int n = pi.numChoices > 0 ? pi.numChoices : static_cast<int> (pi.max - pi.min) + 1;
                    const int idx = n > 0 ? (c.index % n + n) % n : 0;
                    const int was = static_cast<int> (std::lround (v.param (p)));
                    uibind::writePlain (v, p, pi.min + idx);
                    if (rnd_ == 0 && idx == ui::lfo::kShapeCustom && (it.id == kShape || it.id == kPagePicker))
                        ensureCustom (v, was);
                }
                break;
            case T::Toggle: if (c.kind == K::Index) uibind::writePlain (v, p, c.index != 0 ? 1.0 : 0.0); break;
            case T::List: if (c.kind == K::Index) uibind::writePlain (v, p, pi.min + std::clamp (c.index, 0, std::max (0, pi.numChoices - 1))); break;
            case T::Picker:
                if (c.kind == K::Index)
                {
                    const int was = static_cast<int> (std::lround (v.param (p)));
                    uibind::writePlain (v, p, c.index);
                    if (rnd_ == 0 && c.index == ui::lfo::kShapeCustom)
                        ensureCustom (v, was);
                }
                break;
            default: break;
        }
    }
    Item* find (int id) noexcept
    {
        for (Item& it : items_)
            if (it.id == id)
                return &it;
        return nullptr;
    }

    // ======================================================================================================================================================================
    // the Q groups: the four targets the hardware knobs are mapped to
    struct GroupDef
    {
        char name[16] = {};
        int member[4] = { -1, -1, -1, -1 };   // the row id of every member (kMemberRate / kMemberSync: no row), -1 = none
        int block = -1;                       // the block of the bottom band the group stands in (-1: none)
        int numMembers() const noexcept { int n = 0; for (int m : member) n += m >= 0; return n; }
    };
    static constexpr int kMaxGroups = 6;
    mutable GroupDef groups_[kMaxGroups];
    mutable int nGroups_ = 0, keyGroup_ = -1;
    char activeName_[16] = "Rate";

    /** The groups of the page in reading order (the blocks left to right, the members of a block top to bottom): the shape page RATE, [KEY], TIMING, MOTION, SMOOTH; a random LFO RANDOM, [KEY], TRIGGER. The KEY group (TRANSPOSE
        and TUNE, in the first block where the rate knob is not) is there in the key follow sync only. */
    void buildGroups() const
    {
        nGroups_ = 0;
        keyGroup_ = -1;
        auto next = [&] (const char* name, int block, int a, int b = -1, int c = -1, int d = -1)
        {
            GroupDef& g = groups_[nGroups_++];
            std::snprintf (g.name, sizeof g.name, "%s", name);
            g.member[0] = a; g.member[1] = b; g.member[2] = c; g.member[3] = d;
            g.block = block;
        };
        const int pick = page_ ? kPagePicker : kPicker;
        if (! random())
        {
            // PLAY set, at most four groups of at most four members: RATE (RATE or DIVISION, PHASE, DELAY, RISE), TIMING (the five-row timing radio, MODE and, in the key follow, TRANSPOSE and TUNE),
            // MOTION (DIRECTION, MONO, SWING, STEREO), SHAPE (the shape, the SMOOTH switch and its time). A hidden control is no member (MONO only in the envelope and loop modes).
            next ("Rate", 0, keyActive_ ? -1 : kMemberRate, kPhase, kDelay, kRise);
            if (keyActive_)
                next ("Timing", 1, kMemberSync, kMode, kKeyTranspose, kKeyTune);
            else
                next ("Timing", 1, kMemberSync, kMode);
            next ("Motion", 2, kDirection, syncType_ >= 2 ? kMono : -1, kSwing, kStereo);
            next ("Shape", 3, pick, kSmoothPick, kSmoothTime);
        }
        else
        {
            next ("Random", 0, pick, keyActive_ ? -1 : kMemberRate, kMemberSync, kStereoToggle);
            if (keyActive_)
            {
                keyGroup_ = nGroups_;
                next ("Key", 0, kKeyTranspose, kKeyTune);
            }
            next ("Trigger", 0, kModeList);
        }
    }
    int activeGroup() const noexcept
    {
        for (int i = 0; i < nGroups_; ++i)
            if (std::strcmp (groups_[i].name, activeName_) == 0)
                return i;
        return 0;
    }
    void setActiveGroup (int i)
    {
        buildGroups();
        if (i >= 0 && i < nGroups_ && i == keyGroup_ && ! keyActive_)
            i = 0;
        if (i >= 0 && i < nGroups_)
            std::snprintf (activeName_, sizeof activeName_, "%s", groups_[i].name);
    }
    int paramOfMember (int id) const noexcept
    {
        if (id == kMemberRate)
            return syncMode_ == ui::lfo::SyncMode::Bpm ? paramOf ("division") : paramOf ("rate");   // the rate is the division in the BPM sync
        if (id == kMemberSync)
            return paramOf ("sync");   // the HZ / BPM / KEY row is the member: a knob step moves the selection (the sync values: Free, Tempo, dotted, triplet, Key follow)
        if (id == kMono && syncType_ < 2)
            return -1;
        if (id == kSmoothTime && ! smoothOn_)
            return -1;
        if (id < 0)
            return -1;
        for (const Item& it : items_)
            if (it.id == id && it.type != T::Inert)
                return it.param;
        return -1;
    }
public:
    /** The four targets of the RATE (or RANDOM) group of the compact view (the Play view maps the groups of the three thirds together). */
    void compactTargets (int* t) const noexcept
    {
        t[0] = paramOfMember (random() ? kStyle : kShape);
        t[1] = paramOfMember (random() ? kModeList : kMode);
        t[2] = (compactNativeKey_ || syncMode_ == ui::lfo::SyncMode::Key) ? -1 : paramOfMember (kMemberRate);
        t[3] = random() ? -1 : paramOfMember (kRise);
    }
private:
    /** The groups of the page in reading order, published to the sixteen Q slots (q_publish.h): the compact view has RATE (RANDOM); the full screen its blocks (RATE, TIMING, MOTION, KEY when it is there, SHAPE; RANDOM,
        TRIGGER, KEY for a random LFO), the active one on Q 1 .. 4, the next on 5 .. 16; the editor its four virtual knobs; the targets and modulation pages one group per row. */
    void publishQGroup (IInstanceView& v)
    {
        const char* name = "";
        if (stackDepth_ == 0)
            return;   // the main state: the Play view publishes the three groups of the page together (PlayView::publishQ)
        else if (canvasLive() && editMode_)
        {
            const int act = std::clamp (editor_.activeGroup(), 0, ui::ShapeEditorModel::kGroups - 1);
            const bool mod = inlineMod();
            name = act == 0 ? "Edit" : (act == 1 ? "Grid" : (mod ? "Modulation" : "Trigger"));
            // EDIT = the virtual targets 0 .. 3 (POINT, X, Y, CURVE), GRID = 4 .. 6 (GRID X, GRID Y, SNAP), TRIGGER = MODE and PHASE (the parameters of the table) and the virtual 7 (BEND ALL); the active one is on Q 1 .. 4, the others after it
            const int modeP = paramOf ("sync_type"), phaseP = paramOf ("phase");
            qSlots_.publish (v, ui::ShapeEditorModel::kGroups, act, [this, mod, modeP, phaseP] (int g, int* t)
            {
                for (int i = 0; i < 4; ++i)
                    t[i] = -1;
                if (g == 0)
                    for (int i = 0; i < 4; ++i)
                        t[i] = QRouter::encode (i, QRouter::kVirtual);
                else if (g == 1)
                    for (int i = 0; i < 3; ++i)
                        t[i] = QRouter::encode (4 + i, QRouter::kVirtual);
                else if (mod)   // MODULATE and AMOUNT of the selected points
                {
                    t[0] = QRouter::encode (kVirtPmTarget, QRouter::kVirtual);
                    t[1] = pointModSelection().mix == ui::PointSelectionMod::MixedSource ? -1 : QRouter::encode (kVirtPmAmount, QRouter::kVirtual);
                }
                else
                {
                    t[0] = modeP;
                    t[1] = phaseP;
                    t[2] = QRouter::encode (7, QRouter::kVirtual);
                }
            });
        }
        else if (pageTop_ == kPageKeyboard)
        {
            name = "Name";
            qSlots_.publish (v, 0, 0, [] (int, int*) {});
        }
        else if (pageTop_ == kPageTargets || pageTop_ == kPageMods)
        {
            const bool tg = pageTop_ == kPageTargets;
            name = tg ? "Targets" : "Mods";
            const ModRow* rows = tg ? targetRows_ : modRows_;
            const ModRowsPage& view = tg ? targetsView_ : modsView_;
            const int n = view.numRows(), act = view.activeRow();
            qSlots_.publish (v, n, act, [&] (int row, int* t) { modRowTargets (row >= 0 && row < ModRowsPage::kPerPage ? rows[row].slot : -1, t); });
        }
        else if (pageTop_ == kPageList)
        {
            name = "List";
            qSlots_.publish (v, 0, 0, [] (int, int*) {});
        }
        else
        {
            buildGroups();
            const int act = activeGroup();
            name = act >= 0 && act < nGroups_ ? groups_[act].name : "";
            int ids[kMaxGroups], used = 0, pos = -1;
            for (int g = 0; g < nGroups_; ++g)
                if (groups_[g].numMembers() > 0 && ! (g == keyGroup_ && ! keyActive_))   // the KEY block is there only with the key follow sync
                {
                    if (g == act)
                        pos = used;
                    ids[used++] = g;
                }
            {
                int targets[QRouter::kCount];
                QRouter::mapGroups (used, pos, [&] (int k, int* t)
            {
                int n = 0;   // the members that are there close up from the first slot
                for (int i = 0; i < 4; ++i)
                {
                    const int target = paramOfMember (groups_[ids[k]].member[i]);
                    if (target >= 0)
                        t[n++] = target;
                }
                for (; n < 4; ++n)
                    t[n] = -1;
            }, targets);
                qSlots_.publishRaw (v, targets);
            }
        }
        ui::setText (qName_, sizeof qName_, name);
    }

    // ======================================================================================================================================================================
    // what is left to draw: the scroll thumb of a list (a live scroll indicator)
    void drawMenuThumb (gpu::SceneBuilder& sb) const
    {
        const ui::theme::Look& T = ui::theme::L();
        ui::Pen p (sb, true);
        ui::Cell cell (sb, menu_.parent);
        const ui::Rect b = menu_.box();
        const ui::Rect th = menu_.thumbRect();
        p.rrect ({ th.x, b.y + lfolayout::Menu::kPad + menu_.headerH(), lfolayout::Menu::kBarW, b.h - 2 * lfolayout::Menu::kPad - menu_.headerH() }, 5.0f, p.c (T.track, 255));
        p.paintY2 (static_cast<float> (th.y), static_cast<float> (th.bottom()), T.flow[0], T.flow[3], 255);
        p.rrect (th, 5.0f, 255);
        p.paintOff();
    }

    /** The texts of the shape editor and of the point modulation page for the native Labels (an empty text hides the Label): published after every update (a line changes its value only when its text does). */
    void publishTexts (IInstanceView& v)
    {
        namespace t = nativeui::nativetext;
        const bool editorUp = stackDepth_ > 0 && editMode_ && (pageTop_ == 0 || (pageTop_ == kPageList && listKind_ == ListKind::Editor)) && page_ && rnd_ == 0;
        std::array<std::string, 8> next;   // EdSelected, EdHint, EdGrid, EdTrigger, EdInfo, EdStatus, EdMarkerHint, PointModSummary
        if (editorUp)
        {
            next[0] = "SELECTED POINT";
            if (editor_.canvas.selection().count() == 0)
                next[1] = "TAP A POINT OR TURN Q1";
            next[2] = "GRID";
            next[3] = inlineMod() ? pointMod_.title() : "TRIGGER";
            if (inlineMod())
                next[7] = pointMod_.summary();
            next[4] = editor_.info();
            next[5] = editor_.status();
            const auto& cs = editor_.canvas.state;
            if (cs.markerX >= 0.0f && cs.markerKind != ui::ShapeCanvas::MarkerNone && ! editor_.canvas.markerLive())
                next[6] = ui::ShapeCanvas::markerHint (cs.markerKind);
        }
        for (int i = 0; i < 8; ++i)
            v.setNativeText (t::EdSelected + i, next[static_cast<size_t> (i)].c_str());
    }

    // ======================================================================================================================================================================
    enum class MenuTouch : uint8_t { None, Backdrop, Zone, Box };
    MenuTouch menuMode_ = MenuTouch::None;
    int menuX0_ = 0, menuY0_ = 0, menuFirst0_ = 0;
    lfolayout::Full fullG_;
    lfolayout::Compact compG_;
    uint32_t geomKey_ = ~0u;
    ui::ShapeEditorModel editor_;
    ui::PointModModel pointMod_;
    textentry::Model kb_;
    ModRowsPage targetsView_ { ModRowsPage::Kind::Targets }, modsView_ { ModRowsPage::Kind::Modulations };
    lfolayout::Menu menu_;
    LfoShapeLibrary lib_;
    UiStack idle_;                       // an empty stack: the pages are read from it while another element's page is open
    std::vector<Item> items_;
    Gesture gesture_ = Gesture::None;
    bool gestureDown_ = false, virtualUndoActive_ = false, configured_ = false, modsDirty_ = true, shapeDirty_ = false, shapeCommitPending_ = false, editorContentExternal_ = false, editorSentValid_ = false, haveCurve_ = false, displayHot_ = false;
    bool nativePage_ = false, editMode_ = false, editorReady_ = false, keyActive_ = false, smoothOn_ = true;
    int nativeTargets_[nativeui::lfo::kCount] {};
    uint32_t nativeFields_ = 0;
    bool nativePublished_ = false;
    bool compactNativeKey_ = false;
    int sync_ = 0;
    ui::lfo::SyncMode syncMode_ = ui::lfo::SyncMode::Hz;
    uint64_t nativeEditorShape_ = 0;
    nativeui::lfoeditor::State nativeEditorState_ {};
    nativeui::lfodetail::View nativeDetailView_ = nativeui::lfodetail::Hidden;
    bool pickShown_ = false;
    uint64_t nativeMenuRevision_ = 0;
    uint64_t clipImportTicket_=0,clipImportGeneration_=0;
    uint64_t clipExportTicket_=0,clipExportGeneration_=0,clipPreviewTicket_=0;
    int clipExportLfo_=0;
    bool clipExportWriting_=false;
    int clipImportLfo_=0;
    ui::lfo::ShapeModel clipImportBefore_;
    // the editor: the lists (SHAPES, MORE), the name keyboard, the modulation page
    Ed ed_ = Ed::None;
    Verb verb_ = Verb::Load;
    Pending pending_ = Pending::SaveOver;
    Kb kbPurpose_ = Kb::SaveAs;
    int edGroup_ = -1, pendingItem_ = -1, pmTarget_ = 1;
    bool pmInline_ = false;   // the left column of the editor shows MODULATION (see inlineMod)
    double pmTurnUntilMs_ = 0.0;   // the knob ticks of AMOUNT up to this time share the undo state pushed by the first (applyPointModVirtual)
    uint64_t pmPreset_ = 0, pmShape_ = 0;
    ui::lfo::PointSet pmSelection_;
    std::string pendingName_, edHeader_, edYes_, kbInitial_;
    std::vector<std::string> edRows_;
    std::vector<int> edMap_;
    bool phaseBound_ = false;   // the PHASE and the loop point of the model say the same (loop modes): a change of the shape moves the PHASE
    double statusUntilMs_ = 0.0;
    static constexpr double kStatusMs = 3500.0, kTurnGapMs = 600.0;
    static constexpr int kMaxShapeName = 40;
    bool page_ = false, nativeGround_ = false;   // standalone LFO and its confirmed host background
    int w_ = 1280, h_ = 800, lfoNum_ = 1, rnd_ = 0, stackDepth_ = 0, pageTop_ = 0, pageSig_ = -1;
    int targetsPageIndex_ = 0, syncType_ = 0, direction_ = 0, shapeIdx_ = 0, editorShapeIdx_ = -1;
    float swing_ = 0.0f;
    int gridX_[kLfos] = {}, gridY_[kLfos] = {};   // the grid of the editor of every LFO (0: not chosen yet: the grid the shape was drawn on; stored with the shape, state version 5)
    uint64_t modsSig_ = 0;   // the matrix signature the readout was built from (uibind::modsSignature)
    double shapeSentMs_ = -1000.0, curveAtMs_ = -1000.0, traceAtMs_ = -1000.0, displayChangedMs_ = -1000.0, lastNowMs_ = 0.0, bpm_ = 120.0, bpmSeen_ = -1.0;
    std::string prefix_ = "lfo1.";
    static constexpr int kCache = 16;
    mutable const char* cacheKey_[kCache] = {};
    mutable int cacheIdx_[kCache] = {}, nCache_ = 0;
    char qName_[16] = {};
    QSlots qSlots_;
    // the display
    synthyboy::ParamValues values_ = synthyboy::ParamValues::defaults();
    std::vector<int> dispIdx_;
    std::vector<float> seen_;
    std::shared_ptr<const synthyboy::StateContent> content_, contentSeen_;
    std::shared_ptr<const synthyboy::StateContent> editorContent_;
    ui::lfo::ShapeModel editorSentModel_;
    ui::lfo::ShapeModel linkedSnapshot_;
    bool linkedSnapshotValid_ = false;
    float curve_[kCurvePoints] = {};
    std::optional<synthyboy::LfoDisplay::PointSources> curveSources_;
    float trace_[kTracePoints] = {};
    int traceRepeats_ = kTracePoints;   // the initial trace already consists of equal samples
    int traceSource_ = 0;
    bool traceHasSignal_ = false;
    uint64_t traceGeneration_ = 0;
    int styleSeen_ = -1;
    ui::lfodisplay::Data data_;
};

}} // namespace synthyboy_mpc::overlay

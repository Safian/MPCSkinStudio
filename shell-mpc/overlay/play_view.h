// SynthyBoy - MPC overlay: the PLAY view, one composite picture of three panels side by side: the oscillator cycle, the envelope curve with the live dot and the
// LFO shape with the live cursor of the instances the three plugin parameters "Play Osc", "Play Env" and "Play LFO" select (IInstanceView::playSelection). The same picture is on the three
// sub-tabs of the Play function key; the panel of the sub-tab that is on screen (the view's `index`: 1 oscillator, 2 envelope, 3 LFO) has a frame. Every panel has a small title with the
// selected instance ("OSC 2", "ENV 3", "LFO 10"). The picture is drawn once through a sink (CpuSink: the canvas, SceneSink: the GPU helper's display list), so the two renderers
// cannot drift apart.
// Every choice list of the page (the oscillator and envelope selectors, the oscillator's source, type, route, the Sub's wave and octave, the noise sound, the LFO / RND selector, the LFO shape, division, style
// and sync, the standard LFO) is the page's own paged native list (one row tap applies and closes): a skin radio Button writes a code into the "Play List" handle (native_choice_list.h,
// IInstanceView::takePlayListRequest), the page opens the list in the modulation picker's cells (nativeui::choicelist::ChoiceList, the skin modal nativeListModal over an opaque backdrop) and applies the row tapped through
// the same path as the host writing that value into the field's handle; while the list is open the view draws nothing (the GPU plane is above the host's and must not cover it).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>

#include "../list_end.h"
#include "../play_params.h"
#include "../ui/display.h"
#include "env_ui.h"
#include "lfo_ui.h"
#include "macro_names.h"
#include "../native_choice_list.h"
#include "../ui/choice_names.h"
#include "native_marker_covers.h"
#include "osc_display.h"
#include "osc_ui.h"
#include "page_detector.h"
#include "page_view_base.h"
#include "play_osc.h"
#include "play_env_lfo.h"
#include "scene_cpu.h"
#include "synthyboy/env_display.h"
#include "views.h"

namespace synthyboy_mpc { namespace overlay {

namespace play
{
constexpr int kPanels = 3;
constexpr int kOscs = 3, kEnvs = 6, kLfos = 10;                 // the instances of the engine (LiveValues::kNumEnvs / kNumLfos, three wavetable oscillators)
constexpr int kOscSelections = playosc::kInstances;            // the oscillator selector: Sub, A, B, C, Noise (play_osc.h); the picture exists for A, B, C only
constexpr int kPanelW = 400, kPanelGap = 17;                    // 3 * 400 + 2 * 17 = 1234 px: the region of the view
constexpr int kPlotX = 10, kPlotTop = 40, kPlotBottomMargin = 8, kPlotW = 380;
constexpr int kEnvPoints = 256;
constexpr int kOx = 23, kOy = 14, kPanelH = 190;                // the Env and LFO panels as they always were (tab coordinates of the old region)
constexpr int kNativeSelectorY = 10, kNativeSelectorH = 56;     // the host-owned compact Play header row (tab coordinates; 82_play.py)
constexpr int kRegionW = 1280, kRegionH = 800, kTabY = 110, kTabH = 628;   // the region of the view: the whole screen (every coordinate of the pages and of the touch is a screen pixel); the Play tab (the compact oscillator view, the full screen, the Env and LFO panels) is its rows kTabY .. kTabY + kTabH
constexpr int kDisplayPoints = 256;                              // the points of a min / max overview (two polylines of this many vertices)

/** The title of panel p (0 oscillator, 1 envelope, 2 LFO) for the instance n (1 ..). */
inline std::string title (int p, int n)
{
    if (p == 0)
    {
        static const char* const kOscTitles[kOscSelections] = { "OSC A", "OSC B", "OSC C", "OSC D", "NOISE" };
        return kOscTitles[std::clamp (n, 1, kOscSelections) - 1];
    }
    static const char* const kNames[kPanels] = { "OSC ", "ENV ", "LFO " };
    return kNames[p] + std::to_string (n);
}

} // namespace play

class PlayView final : public IView
{
public:
    static constexpr int kW = play::kRegionW, kH = play::kRegionH;

    /** ONE Play page (the sub-tabs Play Env and Play LFO are gone). `highlight`: the third whose Q group is the active one at first (1 oscillator, 2 envelope, 3 LFO; the page starts with 1; a touch on a control
        of a third makes it the active one: on the 4 knob device it moves to Q 1 .. 4 with the others following in reading order, on the 16 knob device the slots stay where they are). The view is named "play1". */
    PlayView (int highlight, double fixedCostMs) : osd_ (fixedCostMs), highlight_ (std::clamp (highlight, 1, 3)), name_ ("play1")
    {
        for (ComputeBudget& b : budget_)
            b.fixedCostMs = fixedCostMs;
        envY_.assign (play::kEnvPoints, 0.0f);
        lfoY_.assign (LfoView::kPoints, 0.0f);
    }

    const char* name() const noexcept override { return name_.c_str(); }
    void targets (std::vector<int>& out) const override
    {
        osd_.targets (out);
        const auto& outputs = outputTargets();
        out.insert (out.end(), outputs.begin(), outputs.end());
    }

    bool update (const ViewInput& in) override
    {
        ++counters_.updates;
        bool changed = false;
        const IInstanceView& inst = instanceOf (in);   // (the generic ViewInput of view.h: SynthyBoy's views take their instance, writable instance and live block back: view_cast.h)
        IInstanceView* const io = ioOf (in);
        const synthyboy::LiveValues* const live = liveOf (in);
        const int want[play::kPanels] = { std::clamp (inst.playSelection (0), 1, play::kOscSelections), std::clamp (inst.playSelection (1), 1, play::kEnvs),
                                           std::clamp (inst.playSelection (2), 1, play::kLfos) };
        std::shared_ptr<const synthyboy::StateContent> content = inst.content();
        names_.load (content.get());   // the names of the macros the chips of the knobs show (macro_names.h)
        const NamesScope scope (names_);
        const double bpm = std::round (inst.bpm() * 10.0) / 10.0;
        const bool usePageUi = io != nullptr && in.ui != nullptr;
        changed |= usePageUi != usePageLfo_;
        usePageLfo_ = usePageUi;
        for (int p = 0; p < play::kPanels; ++p)
        {
            if (want[p] != sel_[p])
            {
                sel_[p] = want[p];
                const char* prefix[play::kPanels] = { "osc", "env", "lfo" };
                if (p > 0)
                {
                    group_[p] = std::make_unique<ParamGroup> (std::string (prefix[p]) + std::to_string (sel_[p]) + ".");
                    forced_[p] = true;
                    have_[p] = false;
                }
                changed = true;
            }
        }
        // ---- oscillator: the picture of the display rectangle of the overlay oscillator UI (osc_display.h: the cycle of a wavetable, the overview of a sample, multisample or granular oscillator, the
        // spectrum of a spectral one, the noise colour, the sub oscillator's waveform, the live read-outs)
        changed = osd_.update (inst, sel_[0], in.targets, live, in.nowMs, counters_) || changed;
        // ---- envelope: the curve (cheap) and the dot
        {
            const bool data = group_[1]->read (inst) || bpm != envBpm_;
            if (data || ! have_[1])
            {
                synthyboy::EnvDisplay::Request req;
                req.env = sel_[1];
                req.bpm = bpm;
                synthyboy::EnvDisplay::compute (group_[1]->values(), req, envGeom_, envY_.data(), play::kEnvPoints);
                group_[1]->accept();
                have_[1] = true;
                forced_[1] = false;
                envBpm_ = bpm;
                changed = true;
            }
            int px = -1;
            double dx = 0.0, dl = 0.0;
            if (live != nullptr && synthyboy::EnvDisplay::dotFor (envGeom_, envY_.data(), play::kEnvPoints, live->envFineStage[sel_[1] - 1], live->envFineFraction[sel_[1] - 1], dx, dl))
                px = static_cast<int> (std::lround (dx * (play::kPlotW - 1)));
            if (px != envDotPx_)
            {
                envDotPx_ = px;
                envDotX_ = dx;
                changed = true;
            }
        }
        // The read-only view supplies its own shape. The interactive page uses LfoUi's plot.
        if (! usePageLfo_)
        {
            const synthyboy::IContentStore* store = inst.contentStore();
            const bool newContent = content != content_ || store != store_;
            const bool data = group_[2]->read (inst) || newContent || bpm != bpm_;
            using LfoDisplay = synthyboy::LfoDisplay;
            const bool custom = std::lround (group_[2]->value ((std::string ("lfo") + std::to_string (sel_[2]) + ".shape").c_str())) == LfoDisplay::kCustomShape;
            const auto sources = LfoDisplay::pointSources (custom ? live : nullptr, content.get(), sel_[2]);
            const bool sourcesChanged = sources != lastSources_;
            if ((data || sourcesChanged || ! have_[2]) && (forced_[2] || ! have_[2] || budget_[2].due (in.nowMs)))
            {
                const auto t0 = std::chrono::steady_clock::now();
                synthyboy::LfoDisplay::Request req;
                req.lfo = sel_[2];
                req.bpm = bpm;
                req.sources = sources ? sources->data() : nullptr;
                synthyboy::LfoDisplay::compute (group_[2]->values(), content.get(), req, lfoY_.data(), LfoView::kPoints);
                budget_[2].spent (in.nowMs, msSince (t0));
                group_[2]->accept();
                lastSources_ = sources;
                have_[2] = true;
                forced_[2] = false;
                content_ = content;
                store_ = store;
                bpm_ = bpm;
                changed = true;
            }
            const float x = live != nullptr ? synthyboy::LfoDisplay::cursorX (live->lfoPhase[sel_[2] - 1]) : -1.0f;
            const int px = x < 0.0f ? -1 : static_cast<int> (std::lround (x * (play::kPlotW - 1)));
            if (px != lfoCursorPx_)
            {
                lfoCursorPx_ = px;
                lfoCursorX_ = x;
                changed = true;
            }
        }
        if (in.panelEdgeX != edgeX_)
        {
            edgeX_ = in.panelEdgeX;
            changed = true;
        }
        // ---- the overlay oscillator pages: they read their parameters and the Q group; what they draw changes the picture
        if (usePageUi)
        {
            io->setNativeText (nativeui::nativetext::OscMessage, osd_.message());
            if (! osc_)
            {
                osc_ = std::make_unique<OscUi>();
                osc_->setCanvas (play::kRegionW, play::kRegionH);
                scratch_ = std::make_unique<gpu::SceneData>();
            }
            if (in.ui->isMain() && osc_ && env_ && lfo_ && osc_->isMain() && env_->isMain() && lfo_->isMain())
            {
                float qv = 0.0f;
                if (io->takeQVirtual (kVirtPlayOsc, qv))
                {
                    const int idx = std::clamp (static_cast<int> (std::lround (qv * (playosc::kInstances - 1))), 0, playosc::kInstances - 1);
                    io->setPlaySelection (0, 1 + idx);
                }
                if (io->takeQVirtual (kVirtPlayEnv, qv))
                {
                    const int idx = std::clamp (static_cast<int> (std::lround (qv * (uibind::kSelEnvs - 1))), 0, uibind::kSelEnvs - 1);
                    uibind::chooseEnv (*io, 1 + idx);
                }
                if (io->takeQVirtual (kVirtPlayLfo, qv))
                {
                    const int idx = std::clamp (static_cast<int> (std::lround (qv * nativeui::playenvlfo::kLastChoice)), 0, nativeui::playenvlfo::kLastChoice);
                    uibind::chooseLfo (*io, 1 + idx);
                }
            }
            const auto pullOsc = [&] { osc_->update (*io, highlight_, *in.ui, in.nowMs, sel_[1], sel_[2]); };
            pullOsc();
            const bool nativeOsc = io->nativePlayOscControls();
            if (nativeOsc)
            {
                nativeOscIo_ = io;
                if (in.ui->isMain() && osc_->syncCompactNative (*io, *in.ui))
                {
                    pullOsc();
                    changed |= osd_.update (inst, sel_[0], in.targets, live, in.nowMs, counters_);
                }
            }
            if (! env_)
                env_ = std::make_unique<EnvUi>();
            env_->update (*io, highlight_, *in.ui, in.nowMs, live);
            if (! lfo_)
                lfo_ = std::make_unique<LfoUi>();
            lfo_->update (*io, *in.ui, in.nowMs, live);
            if (nativeEnvLfo_.take (*io, *in.ui, *env_, *lfo_))
            {
                env_->update (*io, highlight_, *in.ui, in.nowMs, live);
                lfo_->update (*io, *in.ui, in.nowMs, live);
            }
            nativeEnvLfo_.publish (*io, *in.ui, *env_, *lfo_);
            if (nativeOsc)
                osc_->publishCompactNative (*io, in.ui->isMain());
            changed |= updateList (*io, *in.ui);
            if (in.ui->isMain() && osc_->isMain() && env_->isMain() && lfo_->isMain())
            {
                const int oscIdx = std::clamp (osc_->selection() - 1, 0, playosc::kInstances - 1);
                const int envIdx = std::clamp (uibind::selectedEnv (*io) - 1, 0, uibind::kSelEnvs - 1);
                const int lfoIdx = std::clamp (uibind::selectedLfo (*io) - 1, 0, nativeui::playenvlfo::kLastChoice);
                io->setQVirtual (kVirtPlayOsc, static_cast<float> (oscIdx) / static_cast<float> (playosc::kInstances - 1));
                io->setQVirtual (kVirtPlayEnv, static_cast<float> (envIdx) / static_cast<float> (uibind::kSelEnvs - 1));
                io->setQVirtual (kVirtPlayLfo, static_cast<float> (lfoIdx) / static_cast<float> (nativeui::playenvlfo::kLastChoice));
            }
            publishQ (in);
            const uint32_t h = oscUiHash() ^ (env_->drawHash (*scratch_) * 16777619u) ^ (lfo_->drawHash (*scratch_) * 2246822519u);
            if (h != uiHash_)
            {
                uiHash_ = h;
                changed = true;
            }
        }
        // ---- Play compact native PAN / LEVEL modulated deflection & live marker
        {
            namespace po = nativeui::playoscui;
            const bool compact = usePageUi && in.ui->isMain() && osc_ != nullptr && osc_->isMain();
            const int panParam = compact ? osc_->compactFieldParam (po::Pan) : -1;
            const int lvlParam = compact ? osc_->compactFieldParam (po::Level) : -1;
            const bool panOn = panParam >= 0;
            const bool lvlOn = lvlParam >= 0;
            const float panBase = panOn ? static_cast<float> (uibind::normOf (panParam, inst.param (panParam))) : 0.0f;
            const float lvlBase = lvlOn ? static_cast<float> (uibind::normOf (lvlParam, inst.param (lvlParam))) : 0.0f;
            const float panLive = liveOutput (in.targets, panParam, panBase);
            const float lvlLive = liveOutput (in.targets, lvlParam, lvlBase);
            if (panOn != panActive_ || lvlOn != lvlActive_
                || std::fabs (panBase - panBase_) > 1e-4f || std::fabs (panLive - panLive_) > 1e-4f
                || std::fabs (lvlBase - lvlBase_) > 1e-4f || std::fabs (lvlLive - lvlLive_) > 1e-4f)
            {
                panActive_ = panOn;
                lvlActive_ = lvlOn;
                panBase_ = panBase;
                panLive_ = panLive;
                lvlBase_ = lvlBase;
                lvlLive_ = lvlLive;
                changed = true;
            }
        }
        counters_.changes += changed;
        return changed;
    }
    bool valid() const noexcept override { return osd_.valid() && have_[1] && (usePageLfo_ || have_[2]); }

    bool regionOverride (Rect& ui) const override
    {
        ui = { 0, 0, play::kRegionW, play::kRegionH };
        return true;
    }
    bool onTouch (const TouchEvent& ev, UiStack& stack, mpckit::IInstance& base, double nowMs) override
    {
        if (listCode_ != nativeui::choicelist::ChoiceList::PlayNone)
            return false;   // the native list cells and their backdrop take every touch
        IInstanceView& io = static_cast<IInstanceView&> (base);   // every instance of SynthyBoy is an IInstanceView
        const NamesScope scope (names_);
        if (ev.kind == TouchEvent::Down && stack.isMain() && env_ && lfo_
            && nativeEnvLfo_.coversNative (*env_, *lfo_, ev.x, ev.y))
        {
            highlight_ = ev.x < 850 ? 2 : 3;
            return false;
        }
        // The compact Play selectors are native host components.  Let their
        // bound sliderWithFocusMenu instances receive both the tap and the
        // subsequent gesture; the plugin owns this row only when a full page
        // or modal is open (the skin hides the host instances at frame 24).
        if (ev.kind == TouchEvent::Down && stack.isMain() && ev.y >= play::kTabY + play::kNativeSelectorY && ev.y < play::kTabY + play::kNativeSelectorY + play::kNativeSelectorH)
            return false;
        if (ev.kind == TouchEvent::Down && stack.isMain() && ev.y >= play::kTabY && ev.y < play::kTabY + play::kTabH)   // a touch on a third makes its Q group the active one (the same rule as every page: the group that was touched)
            highlight_ = ev.x < 434 ? 1 : (ev.x < 850 ? 2 : 3);
        // the envelope's pages while a finger is down on it; else the oscillator's, else the envelope's compact view (its third)
        if (env_ != nullptr && env_->fingerDown())
            return env_->touch (ev, stack, io, nowMs);
        if (lfo_ != nullptr && lfo_->fingerDown())
            return lfo_->touch (ev, stack, io, nowMs);
        if (osc_ != nullptr && osc_->touch (ev, stack, io, nowMs))
            return true;
        if (env_ != nullptr && env_->touch (ev, stack, io, nowMs))
            return true;
        return lfo_ != nullptr && lfo_->touch (ev, stack, io, nowMs);
    }
    bool onWheel (int x, int y, int notches, UiStack& stack, mpckit::IInstance& base, double nowMs) override
    {
        if (listCode_ != nativeui::choicelist::ChoiceList::PlayNone)
            return false;
        IInstanceView& io = static_cast<IInstanceView&> (base);
        const NamesScope scope (names_);
        if (stack.isMain() && env_ && lfo_ && nativeEnvLfo_.coversNative (*env_, *lfo_, x, y))
            return false;
        if (stack.isMain() && y >= play::kTabY + play::kNativeSelectorY && y < play::kTabY + play::kNativeSelectorY + play::kNativeSelectorH)
            return false;
        // the same routing as a touch: the three panels in turn
        if (osc_ != nullptr && osc_->wheel (x, y, notches, stack, io, nowMs))
            return true;
        if (env_ != nullptr && env_->wheel (x, y, notches, stack, io, nowMs))
            return true;
        return lfo_ != nullptr && lfo_->wheel (x, y, notches, stack, io, nowMs);
    }
    void onTick (UiStack& stack, mpckit::IInstance& base, double nowMs) override
    {
        IInstanceView& io = static_cast<IInstanceView&> (base);
        const NamesScope scope (names_);
        if (osc_ != nullptr) osc_->tick (nowMs, stack, io);
        if (env_ != nullptr) env_->tick (nowMs, stack, io);
        if (lfo_ != nullptr) lfo_->tick (nowMs, stack, io);
    }
    void onShown() override
    {
        qs_.forget();
        if (osc_)
            osc_->forgetQGroup();
        if (env_)
            env_->forgetQGroup();
        if (lfo_)
            lfo_->forgetQGroup();
    }
    void closeOwnedList (UiStack&, mpckit::IInstance&) override { closeList(); }
    bool fingerDown() const noexcept override
    {
        return (osc_ != nullptr && osc_->fingerDown())
            || (env_ != nullptr && env_->fingerDown()) || (lfo_ != nullptr && lfo_->fingerDown());
    }
    void dropGesture() noexcept override
    {
        if (osc_ != nullptr) osc_->dropGesture();
        if (env_ != nullptr) env_->dropGesture();
        if (lfo_ != nullptr) lfo_->dropGesture();
    }
    void onHidden() override
    {
        closeList();
        if (nativeOscIo_ != nullptr)
        {
            osc_->publishCompactNative (*nativeOscIo_, false, true);
            nativeOscIo_ = nullptr;
        }
        nativeEnvLfo_.leave();
        dropGesture();
        if (osc_ != nullptr) osc_->closePopups();
        if (lfo_ != nullptr) lfo_->closePopups();
        qs_.forget();
        if (osc_ != nullptr) osc_->forgetQGroup();
        if (env_ != nullptr) env_->forgetQGroup();
        if (lfo_ != nullptr) lfo_->forgetQGroup();
    }

    uint32_t oscUiHash()
    {
        gpu::SceneBuilder sb (*scratch_);
        sb.begin (gpu::kKindPlay, 0, play::kRegionW, play::kRegionH);
        osc_->draw (sb);
        return page::sceneHash (*scratch_) ^ static_cast<uint32_t> (osc_->displayRect().x * 31 + osc_->displayRect().w);
    }
    void render (uint32_t* cv, int w, int h) override
    {
        // the CPU draws the same scene the GPU helper gets (scene_cpu.h is the reference of its meaning): transparent where nothing is drawn
        const NamesScope scope (names_);
        if (! scratch_)
            scratch_ = std::make_unique<gpu::SceneData>();
        gpu::SceneBuilder sb (*scratch_);
        sb.begin (gpu::kKindPlay, 0, w, h);
        build (sb);
        std::vector<uint32_t> pixels;
        renderScene (*scratch_, pixels);
        std::memcpy (cv, pixels.data(), std::min (pixels.size(), static_cast<size_t> (w) * static_cast<size_t> (h)) * sizeof (uint32_t));
    }
    bool describe (gpu::SceneBuilder& sb, int viewIndex, int w, int h) const override
    {
        if (! valid() || w != kW || h != kH)
            return false;
        const NamesScope scope (names_);
        sb.begin (gpu::kKindPlay, static_cast<uint32_t> (viewIndex), w, h);
        build (sb);
        return ! sb.overflow;
    }
    uint32_t hash() const noexcept override
    {
        uint32_t h = 2166136261u;
        for (int p = 0; p < play::kPanels; ++p)
            h = fnv (h, sel_[p]);
        h = fnv (h, listCode_);   // an open list: the picture is empty
        for (float v : osd_.cycle())
            h = fnv (h, static_cast<int32_t> (std::lround (static_cast<double> (v) * 1000.0)));
        for (float v : envY_)
            h = fnv (h, static_cast<int32_t> (std::lround (static_cast<double> (v) * 1000.0)));
        return mixLfoData (h);
    }
    /** What is drawn for one panel only (the status file and the tests: "the panel follows its selector"). */
    uint32_t panelHash (int p) const noexcept
    {
        uint32_t h = fnv (2166136261u, sel_[p]);
        if (p == 2)
            return mixLfoData (h);
        for (float x : p == 0 ? osd_.cycle() : envY_)
            h = fnv (h, static_cast<int32_t> (std::lround (static_cast<double> (x) * 1000.0)));
        return h;
    }
    int selection (int p) const noexcept { return sel_[p]; }
    /** The code of the open Play list (nativeui::choicelist::ChoiceList::PlayCode), 0 when none is open. */
    int highlight() const noexcept { return highlight_; }
    static constexpr int kGroups = 4;   // oscillator, envelope, LFO, and the extra group (extraTargets)
    static constexpr int kVirtPlayOsc = 1, kVirtPlayEnv = 2, kVirtPlayLfo = 3;
    /** The four groups of the page in reading order (oscillator, envelope, LFO, extra), mapped to the sixteen Q slots together while all three thirds show their compact views: the active third's group on Q 1 .. 4, the next ones on 5 .. 8,
        9 .. 12 and 13 .. 16 (wrapping); on the 16 knob device the order never changes (QRouter::wide). While a full screen is open its own page publishes, and this view publishes again when it closes. */
    void publishQ (const ViewInput& in)
    {
        IInstanceView* const io = ioOf (in);
        if (io == nullptr || osc_ == nullptr || env_ == nullptr || lfo_ == nullptr)
            return;
        if (! (in.ui->isMain() && osc_->isMain() && env_->isMain() && lfo_->isMain()))
        {
            qs_.forget();
            return;
        }
        const int active = highlight_ - 1;
        osc_->setCompactBlock (QRouter::blockOfGroup (kGroups, active, 0));
        qs_.publish (*io, kGroups, active, [&] (int g, int* t)
        {
            if (g == 0) osc_->compactTargets (t); else if (g == 1) env_->compactTargets (t); else if (g == 2) lfo_->compactTargets (t); else extraTargets (t);
        });
    }
    /** The fourth group of the page, on Q 13 .. 16 of the XL and the bank 4 of the Key 61: the four top Play dropdowns [PLAY OSC, OSC FILTER, PLAY ENV, PLAY LFO]. */
    void extraTargets (int* t) const
    {
        t[0] = QRouter::encode (kVirtPlayOsc, QRouter::kVirtual);
        t[1] = osc_->selection() == playosc::kNoise
             ? uibind::indexOfKey ("noise.filter")
             : uibind::indexOfKey ("osc" + std::to_string (playosc::oscNumber (osc_->selection())) + ".destination");
        t[2] = QRouter::encode (kVirtPlayEnv, QRouter::kVirtual);
        t[3] = QRouter::encode (kVirtPlayLfo, QRouter::kVirtual);
    }
    const int* qTargets() const noexcept { return qs_.data(); }
    void writeStatus (std::ostream& o) const override
    {
        char hash[16];
        o << "play_view: " << name_ << "\nplay_highlight: " << highlight_ << "\nplay_osc: " << sel_[0] << "\nplay_env: " << sel_[1] << "\nplay_lfo: " << sel_[2] << "\n";
        const char* names[play::kPanels] = { "osc", "env", "lfo" };
        for (int p = 0; p < play::kPanels; ++p)
        {
            std::snprintf (hash, sizeof hash, "%08x", panelHash (p));
            o << "play_" << names[p] << "_hash: " << hash << "\n";
        }
        o << "play_osc_kind: " << (osd_.kind() == synthyboy::OscCycle::Kind::wavetable ? "wavetable" : (osd_.kind() == synthyboy::OscCycle::Kind::off ? "off" : "other")) << "\nplay_env_dot_x: "
          << (envDotPx_ < 0 ? -1.0 : envDotX_) << "\nplay_lfo_cursor_x: " << statusLfoCursor() << "\nplay_recomputes_total: " << counters_.recomputes << "\n";
        if (osc_ != nullptr)
        {
            o << "osc_ui_instance: " << osc_->selection() << "\nosc_ui_type: " << osc_->typeRaw() << "\nosc_ui_page: " << osc_->topPage() << "\nosc_ui_q_group: " << osc_->qGroupName() << "\nosc_ui_q_targets:";
            for (int k = 0; k < 4; ++k)
                o << " " << (osc_->qTargets()[k] >= 0 ? synthyboy::paramTable()[QRouter::indexOf (osc_->qTargets()[k])].key : "-");
            o << "\n";
        }
        if (env_ != nullptr)
        {
            o << "env_ui_instance: " << env_->selection() << "\nenv_ui_page: " << env_->topPage() << "\nenv_ui_q_group: " << env_->qGroupName() << "\nenv_ui_q_targets:";
            for (int k = 0; k < 4; ++k)
                o << " " << (env_->qTargets()[k] >= 0 ? synthyboy::paramTable()[QRouter::indexOf (env_->qTargets()[k])].key : "-");
            o << "\n";
        }
        if (lfo_ != nullptr)
        {
            o << "lfo_ui_instance: " << (lfo_->random() ? "RND " : "LFO ") << lfo_->selection() << "\nlfo_ui_page: " << lfo_->topPage() << "\nlfo_ui_q_group: " << lfo_->qGroupName() << "\nlfo_ui_q_targets:";
            for (int k = 0; k < 4; ++k)
            {
                const int t = lfo_->qTargets()[k];
                if (t < 0)
                    o << " -";
                else if (QRouter::modeOf (t) == QRouter::kVirtual)
                    o << " virtual" << QRouter::indexOf (t);   // the shape editor's values: not a parameter
                else
                    o << " " << synthyboy::paramTable()[QRouter::indexOf (t)].key;
            }
            o << "\n";
        }
    }
    void writeDump (std::ostream& o) const override
    {
        o << "# view " << name_ << ": highlight " << highlight_ << ", osc " << sel_[0] << " env " << sel_[1] << " lfo " << sel_[2] << "\n# osc cycle\n";
        for (size_t i = 0; i < osd_.cycle().size(); ++i)
            o << i << " " << osd_.cycle()[i] << "\n";
        o << "# env curve\n";
        for (size_t i = 0; i < envY_.size(); ++i)
            o << i << " " << envY_[i] << "\n";
        const auto* d = pageLfoData();
        const bool random = d != nullptr && d->kind == ui::lfodisplay::Data::Kind::Random;
        const float* points = d == nullptr ? lfoY_.data() : (random ? d->trace : d->y);
        const int count = d == nullptr ? static_cast<int> (lfoY_.size()) : (random ? d->traceN : d->n);
        o << (random ? "# rnd trace\n" : "# lfo shape\n");
        if (points != nullptr)
            for (int i = 0; i < count; ++i)
                o << i << " " << points[i] << "\n";
    }

private:
    // ---- the Play lists (native_choice_list.h): one list at a time, in the modulation picker's cells; the data are the page's (the names of a parameter's choices, the LFO names) or the oscillator's
    // source browser (OscUi::openCompactSourceList: the same browsers as the Osc pages' list page)
    /** Every update while the page UI runs: takes one request of the "Play List" handle and opens that list, publishes the open list and takes its gesture; closes it on a final choice, on BACK at the top
        level, on a preset change, when the Play oscillator changes (and a list of an oscillator field when that field is no longer active: the oscillator was switched off), when the
        shown LFO changes (the lists of an LFO field) and while a full screen covers the page. true: a list opened or closed. */
    bool updateList (IInstanceView& io, UiStack& stack)
    {
        using CL = nativeui::choicelist::ChoiceList;
        const int before = listCode_;
        if (listIo_ != nullptr && listIo_ != &io)
            closeList();
        if (! stack.isMain() || osc_ == nullptr || lfo_ == nullptr)
        {
            closeList();
            return before != listCode_;
        }
        if (listCode_ != CL::PlayNone
            && (io.stateGeneration() != listPreset_ || sel_[0] != listOsc_
                || (oscFieldOf (listCode_) >= 0 && fieldListParam (listCode_) != listParam_)
                || (lfoList (listCode_) && uibind::selectedLfo (io) != listLfo_)))
            closeList();
        const int request = io.takePlayListRequest();
        if (request != CL::PlayNone)
            openList (request, io);
        if (listCode_ != CL::PlayNone)
            publishList (io, stack);
        return before != listCode_ || request != CL::PlayNone;
    }
    /** The compact oscillator field (nativeui::playoscui::Field) a list edits, -1 for a list of no oscillator field. */
    static int oscFieldOf (int code) noexcept
    {
        using CL = nativeui::choicelist::ChoiceList;
        namespace n = nativeui::playoscui;
        switch (code)
        {
            case CL::PlayNoiseSound: return n::First;
            case CL::PlayOscRoute: return n::Route;
            default: return -1;
        }
    }
    /** A list of a field of the shown LFO (it closes when the shown LFO changes). */
    static bool lfoList (int code) noexcept
    {
        using CL = nativeui::choicelist::ChoiceList;
        return code == CL::PlayLfoShape || code == CL::PlayLfoStyle || code == CL::PlayLfoSync || code == CL::PlayLfoRetrig;
    }
    /** The parameter a list of a field edits while that field is active for the shown oscillator or LFO (the NativeActive gates of the compact cells: the oscillator is on; the field exists for this
        oscillator or LFO), -1 otherwise: the Type of an oscillator A .. D, the route of A .. D and Noise, the Noise's sound, the shape of a standard LFO, the style and sync of a random LFO,
        the retrig of an LFO (the division of an LFO in BPM mode has no list: the RATE dial sets it). */
    int fieldListParam (int code) const noexcept
    {
        using CL = nativeui::choicelist::ChoiceList;
        namespace n = nativeui::playoscui;
        const int source = osc_->selection();
        const bool abc = nativeui::osc::isAbcSource (source), noise = source == playosc::kNoise;
        switch (code)
        {
            case CL::PlayNoiseSound: return noise ? osc_->compactFieldParam (n::First) : -1;
            case CL::PlayOscRoute: return abc || noise ? osc_->compactFieldParam (n::Route) : -1;
            case CL::PlayLfoShape: return lfo_->random() ? -1 : lfo_->compactNativeTarget (playenvlfo::Shape);
            case CL::PlayLfoStyle: return lfo_->random() ? lfo_->compactNativeTarget (playenvlfo::Style) : -1;
            case CL::PlayLfoSync: return lfo_->random() ? lfo_->compactNativeTarget (playenvlfo::Sync) : -1;
            case CL::PlayLfoRetrig: return lfo_->compactNativeTarget (playenvlfo::Retrig);
            default: return -1;
        }
    }
    /** Opens the list of `code` (the open one closes first) on the page of its current row; nothing opens when the list has no data here (no source field, a field not active for the shown oscillator or
        LFO: fieldListParam). */
    void openList (int code, IInstanceView& io)
    {
        using CL = nativeui::choicelist::ChoiceList;
        closeList();
        int current = -1;
        listParam_ = -1;
        switch (code)
        {
            case CL::PlaySource:
                if (! osc_->openCompactSourceList (io))
                    return;
                current = osc_->compactSourceList().current;
                break;
            case CL::PlayLfoChoose:
                listNames_.assign (CL::playLfoNames(), CL::playLfoNames() + CL::kLfoChooseRows);
                current = uibind::selectedLfo (io) - 1;
                break;
            case CL::PlayLfoStandard:
                listNames_.assign (CL::playLfoNames(), CL::playLfoNames() + CL::kLfoStandardRows);
                current = std::clamp (io.playSelection (2), 1, CL::kLfoStandardRows) - 1;
                break;
            case CL::PlayOscSelect:
                listNames_.assign (CL::playOscSelectNames(), CL::playOscSelectNames() + CL::kOscSelectRows);
                current = std::clamp (io.playSelection (0), 1, CL::kOscSelectRows) - 1;
                break;
            case CL::PlayEnvSelect:
                listNames_.assign (CL::playEnvSelectNames(), CL::playEnvSelectNames() + CL::kEnvSelectRows);
                current = std::clamp (io.playSelection (1), 1, CL::kEnvSelectRows) - 1;
                break;
            case CL::PlayNoiseSound: case CL::PlayOscRoute:
            case CL::PlayLfoShape: case CL::PlayLfoStyle: case CL::PlayLfoSync:
            case CL::PlayLfoRetrig:
                listParam_ = fieldListParam (code);
                if (listParam_ < 0 || ! fieldListNames (code, io, current))
                {
                    listNames_.clear();
                    return;
                }
                break;
            default: return;
        }
        listCode_ = code;
        listIo_ = &io;
        listPreset_ = io.stateGeneration();
        listOsc_ = sel_[0];
        listLfo_ = uibind::selectedLfo (io);
        listCurrent_ = current;
        list_.restart();
        list_.showRow (current);
    }
    /** The rows of the list of a field (listParam_) and its current row: the names of the parameter's choices (ui::shownChoice), the route's seven destinations. false: the parameter has no names for this list. */
    bool fieldListNames (int code, IInstanceView& io, int& current)
    {
        using CL = nativeui::choicelist::ChoiceList;
        namespace osc = nativeui::osc;
        const synthyboy::ParamInfo& pi = synthyboy::paramTable()[listParam_];
        if (pi.choices == nullptr || pi.numChoices < 2)
            return false;
        if (code == CL::PlayOscRoute && pi.numChoices != osc::kLastRoute + 1)
            return false;
        for (int i = 0; i < pi.numChoices; ++i)
            listNames_.push_back (ui::shownChoice (pi.key, i, pi.choices[i]));
        current = static_cast<int> (std::lround (io.param (listParam_) - pi.min));
        return true;
    }
    void publishList (IInstanceView& io, UiStack& stack)
    {
        using CL = nativeui::choicelist::ChoiceList;
        const bool source = listCode_ == CL::PlaySource;
        CL::Data data;
        data.fallbackTitle = CL::playTitle (listCode_);
        OscUi::CompactList src;
        if (source)
        {
            src = osc_->compactSourceList();
            data.header = src.header;
            data.items = src.items;
            data.count = src.count;
            data.current = src.current;
            data.headerBack = src.headerBack;
            data.allRowsOpenLevel = src.allRowsOpenLevel;
            data.rowOpensLevel = src.rowOpensLevel;
            data.markOpenRows = src.markOpenRows;
        }
        else
        {
            data.items = listNames_.data();
            data.count = static_cast<int> (listNames_.size());
            data.current = listCurrent_;
        }
        const std::string header = src.header != nullptr ? src.header : "";
        bool close = false, moved = false;
        list_.publish (io, data,
            [&] (int row)
            {
                if (source)
                {
                    // a type, category or folder row only moves between the levels (nothing is written); a final row wrote the type and the source and is the current row now
                    osc_->chooseCompactSourceRow (row, io);
                    const auto now = osc_->compactSourceList();
                    moved = now.items != src.items || now.count != src.count || header != (now.header != nullptr ? now.header : "");
                }
                else
                {
                    applyListRow (row, data.count, io, stack);
                    listCurrent_ = row;
                    listend::request();   // a flat list: every row is final (list_end.h); the source list closes in OscUi::chooseCompactSourceRow
                }
            },
            [&] { close = true; },
            [&] { moved = source && osc_->compactSourceUp (io); });
        if (close)
            closeList();
        else if (moved)
        {
            const OscUi::CompactList now = osc_->compactSourceList();
            list_.showRow (now.focus >= 0 ? now.focus : now.current);
        }
    }
    /** A row of a flat list: the choice applied through the path of the host writing that value into the field's own handle: the selectors as "Play Osc" / "Play Env" (IInstanceView::setPlaySelection,
        the selector write of setParameter), a compact oscillator field as its native cell (OscUi::applyCompactNativeField: row / (rows - 1), the Type the pictogram index, the route the destination index),
        an LFO field as its native cell (LfoUi::applyCompactNative). Nothing is written when the field is no longer active (fieldListParam). */
    void applyListRow (int row, int count, IInstanceView& io, UiStack& stack)
    {
        using CL = nativeui::choicelist::ChoiceList;
        namespace n = nativeui::playoscui;
        const float value = count > 1 ? static_cast<float> (row) / static_cast<float> (count - 1) : 0.0f;
        if ((oscFieldOf (listCode_) >= 0 || lfoList (listCode_)) && fieldListParam (listCode_) != listParam_)
            return;
        switch (listCode_)
        {
            case CL::PlayLfoChoose: case CL::PlayLfoStandard: uibind::chooseLfo (io, row + 1); break;
            case CL::PlayOscSelect: io.setPlaySelection (0, row + 1); break;
            case CL::PlayEnvSelect: uibind::chooseEnv (io, row + 1); break;
            case CL::PlayNoiseSound:
                osc_->applyCompactNativeField (io, stack, oscFieldOf (listCode_), value);
                break;
            case CL::PlayOscRoute:   // the route handle is the destination index 0 .. kLastRoute
                osc_->applyCompactNativeField (io, stack, n::Route, static_cast<float> (row) / static_cast<float> (nativeui::osc::kLastRoute));
                break;
            case CL::PlayLfoShape: lfo_->applyCompactNative (io, playenvlfo::Shape, value); break;
            case CL::PlayLfoStyle: lfo_->applyCompactNative (io, playenvlfo::Style, value); break;
            case CL::PlayLfoSync: lfo_->applyCompactNative (io, playenvlfo::Sync, value); break;
            case CL::PlayLfoRetrig: lfo_->applyCompactNative (io, playenvlfo::Retrig, value); break;
            default: break;
        }
    }
    void closeList()
    {
        if (listIo_ != nullptr)
            list_.hide (*listIo_);
        if (listCode_ == nativeui::choicelist::ChoiceList::PlaySource && osc_ != nullptr)
            osc_->closeCompactSourceList();
        listCode_ = nativeui::choicelist::ChoiceList::PlayNone;
        listCurrent_ = -1;
        listIo_ = nullptr;
        listNames_.clear();
    }

    const ui::lfodisplay::Data* pageLfoData() const noexcept
    {
        return usePageLfo_ && lfo_ ? &lfo_->displayData() : nullptr;
    }
    uint32_t mixLfoData (uint32_t h) const noexcept
    {
        const auto* d = pageLfoData();
        if (d != nullptr && d->kind == ui::lfodisplay::Data::Kind::Random)
            return fnv (fnv (h, lfo_->selection()), d->style);
        const float* points = d == nullptr ? lfoY_.data() : d->y;
        const int count = d == nullptr ? static_cast<int> (lfoY_.size()) : d->n;
        if (points != nullptr)
            for (int i = 0; i < count; ++i)
                h = fnv (h, static_cast<int32_t> (std::lround (static_cast<double> (points[i]) * 100.0)));
        return h;
    }
    float statusLfoCursor() const noexcept
    {
        const auto* d = pageLfoData();
        if (d != nullptr)
            return d->numCursors > 0 ? d->cx[0] : -1.0f;
        return lfoCursorPx_ < 0 ? -1.0f : lfoCursorX_;
    }


    /** The whole picture of the view as a scene: the Env and LFO panels, then the overlay oscillator UI with the cycle picture in its display rectangle. */
    void build (gpu::SceneBuilder& sb) const
    {
        sb.clear (0u);   // transparent: the GPU helper keeps the last picture until a Clear op, and the host's own widgets of the Env / LFO thirds must show through
        if (listCode_ != nativeui::choicelist::ChoiceList::PlayNone)
            return;   // the native list (host plane) is on the screen: the GPU plane above it stays empty
        if (edgeX_ < play::kRegionW)   // the host draws over the right part of the tab (its Q-Link panel): nothing of ours right of its left edge, the picture is the host's there
            sb.clip (0.0f, 0.0f, static_cast<float> (edgeX_), static_cast<float> (play::kRegionH));
        const bool compact = osc_ != nullptr && osc_->isMain();
        if (compact)
        {
            ui::Cell markers (sb, { 0, play::kTabY, play::kRegionW, play::kNativeSelectorY }, 0);
            drawNativeMarkerCovers (sb, "play1");
        }
        if (osc_ == nullptr || osc_->isMain())
            paintPanels (sb, false);   // the Env and LFO panels (not drawn while a full screen covers them): cached cells
        if (osc_ == nullptr)
        {
            paintPanels (sb, true);
            return;
        }
        // the order is the layers' (scene.h, CellBegin): first every cached cell that lies under the live parts (the page, the picture of the data), then what moves (the running point and the cursor of the panels,
        // the live read-outs over the picture), then the cached cells that lie over them
        const ui::Rect r = osc_->displayRect();
        osc_->drawPage (sb);
        const auto& nativeHeader = osc_->compactNativeHeader();
        const auto* apertures = compact && ! nativeHeader[0].empty() ? &nativeHeader : nullptr;
        if (! r.empty())
            osd_.draw (sb, r, false, osc_->plotArea(), apertures);
        if (osc_ == nullptr || osc_->isMain())
            paintPanels (sb, true);
        if (! r.empty())
            osd_.draw (sb, r, true, osc_->plotArea());
        if (edgeX_ < play::kRegionW)
            sb.clip (0.0f, 0.0f, static_cast<float> (edgeX_), static_cast<float> (play::kRegionH));
        else
            sb.clipOff();
        osc_->drawOnDisplay (sb);
        if (osc_->isMain())
            drawCompactPanLevelLive (sb);
        if (osc_->isMain() && env_ && lfo_)
            nativeEnvLfo_.drawApertures (sb, *env_, *lfo_);
    }

    static const std::array<int, 2 * playosc::kInstances>& outputTargets()
    {
        static const auto ids = []
        {
            std::array<int, 2 * playosc::kInstances> params{};
            for (int source = 1; source <= playosc::kInstances; ++source)
            {
                const std::string prefix = source == playosc::kNoise ? "noise" : "osc" + std::to_string (playosc::oscNumber (source));
                params[2 * (source - 1)] = uibind::indexOfKey (prefix + ".pan");
                params[2 * (source - 1) + 1] = uibind::indexOfKey (prefix + ".level");
            }
            return params;
        }();
        return ids;
    }

    /** Target samples are in the engine's plain units. Native dials use normalised values. */
    static float liveOutput (const float* targets, int param, float base)
    {
        if (targets == nullptr || param < 0)
            return base;
        const auto& outputs = outputTargets();
        const auto found = std::find (outputs.begin(), outputs.end(), param);
        if (found == outputs.end())
            return base;
        const float plain = targets[OscDisplay::kTargetCount + (found - outputs.begin())];
        return std::isfinite (plain) ? static_cast<float> (uibind::normOf (param, plain)) : base;
    }

    /** Draws only the real modulated deflection arc and live marker over the Play compact native PAN / LEVEL knobs (no static dial chrome). */
    void drawCompactPanLevelLive (gpu::SceneBuilder& sb) const
    {
        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kStart = 0.75f * kPi;
        constexpr float kSweep = 1.5f * kPi;
        const float diameter = ui::theme::kStandardDialDiameter;
        const float radius = diameter * (25.5f / 56.0f);
        const float arcWidth = diameter * (2.5f / 56.0f);
        const float centre = 2.0f + diameter / 2.0f;   // the inset of the dial in level.play_dial_rects
        const float cy = play::kTabY + 524 + centre;  // the top of the output row in the Play tab
        const auto drawDial = [&] (float cx, bool active, float base, float live)
        {
            if (! active || std::fabs (live - base) <= 0.002f)
                return;
            const float aBase = kStart + std::clamp (base, 0.0f, 1.0f) * kSweep;
            const float aLive = kStart + std::clamp (live, 0.0f, 1.0f) * kSweep;
            const float a0 = std::min (aBase, aLive);
            const float a1 = std::max (aBase, aLive);
            const uint32_t arcCol = live >= base ? 0x19c6e0d8u : 0xf2705ad8u;
            sb.style (0.8f, true);
            sb.arc (cx, cy, radius, a0, a1, arcWidth, arcCol);
            sb.disc (cx + std::cos (aLive) * radius, cy + std::sin (aLive) * radius, arcWidth, 0xffffffffu);
        };
        drawDial (14 + centre, lvlActive_, lvlBase_, lvlLive_);
        drawDial (222 + centre, panActive_, panBase_, panLive_);
    }

    /** The Env and LFO panels: the live graphs only (env_ui.h, lfo_ui.h); the frames, the ground and the titles are native cells of the Play skin. */
    void paintPanels (gpu::SceneBuilder& sb, bool live) const
    {
        if (env_ != nullptr)
        {
            if (live)
                env_->drawLive (sb);
            else
                env_->drawCompact (sb);
        }
        if (usePageLfo_ && lfo_ != nullptr)
        {
            if (live)
                lfo_->drawLive (sb);
            else
                lfo_->drawCompact (sb);
        }
    }

    OscDisplay osd_;   // the data and the drawing of the oscillator's display (shared with the OSC tab's pages)
    int highlight_;
    std::string name_;
    QSlots qs_;   // what the page published of its sixteen Q slots (the three groups together)
    int sel_[play::kPanels] = { 0, 0, 0 };
    std::unique_ptr<ParamGroup> group_[play::kPanels];
    ComputeBudget budget_[play::kPanels];
    bool have_[play::kPanels] = { false, false, false };
    bool forced_[play::kPanels] = { true, true, true };
    std::shared_ptr<const synthyboy::StateContent> content_;
    MacroNames names_;   // the macro names of the instance on screen, loaded at every update
    const synthyboy::IContentStore* store_ = nullptr;
    double bpm_ = 0.0;
    double envBpm_ = 0.0;
    std::vector<float> envY_, lfoY_;
    std::unique_ptr<OscUi> osc_;
    IInstanceView* nativeOscIo_ = nullptr;
    PlayEnvLfo nativeEnvLfo_;
    std::unique_ptr<EnvUi> env_;
    std::unique_ptr<LfoUi> lfo_;
    bool usePageLfo_ = false;
    std::unique_ptr<gpu::SceneData> scratch_;
    uint32_t uiHash_ = 0;
    int edgeX_ = 1280;   // the key (ViewInput::panelEdgeX)
    std::optional<synthyboy::LfoDisplay::PointSources> lastSources_;
    synthyboy::EnvDisplay::Geometry envGeom_;
    bool panActive_ = false, lvlActive_ = false;
    float panBase_ = 0.0f, panLive_ = 0.0f, lvlBase_ = 0.0f, lvlLive_ = 0.0f;
    int envDotPx_ = -1, lfoCursorPx_ = -1;
    double envDotX_ = 0.0;
    float lfoCursorX_ = -1.0f;
    nativeui::choicelist::ChoiceList list_;                 // the open Play list (list panel)
    int listCode_ = 0;                     // nativeui::choicelist::ChoiceList::PlayCode of the open list, 0: none
    int listCurrent_ = -1;                 // current choice row of a flat Play list
    IInstanceView* listIo_ = nullptr;      // the instance the list is published to
    uint64_t listPreset_ = 0;
    int listOsc_ = 0, listLfo_ = 0, listParam_ = -1;   // what the list was opened for (a change closes it); the parameter of a choice list
    std::vector<const char*> listNames_;   // the rows of a flat list (static names: the LFO names, the engine's or choice_names.h's names of the choices)
};

}} // namespace synthyboy_mpc::overlay

// SynthyBoy - MPC overlay: the DISPLAY of the oscillator UI, shared by the Play page (the compact view of the oscillator third) and the pages of the OSC tab (osc_page.h): the data of
// the picture of the instance a selector names (Sub, A, B, C, Noise) and its drawing in a rectangle (ui/display.h). The data: the cycle of a wavetable (the dimmed ghost table when off) with the frames of
// its table by the view `IInstanceView::tabView(kTabViewWaveView)` names: 0 = 2D, only the current wave (NO frames are computed; a probe of a few frames, on a change of the table only, tells the toggle whether
// the table has frames that differ), 1 = STACK (`Detail::stackFrames` 7/3 frames). A change of the view is an ANIMATION (token `waveViewSwitchMs`, smoothstep):
// the weight of the frame view (ui::display::Data stackWeight) moves from where it is to the new view's; the frames the animation needs are computed when it starts, the frames of
// a view that has faded out are dropped when it ends; while it runs the data is drawn hot (not cached) and every update reports a change (so the page asks for a picture each frame, and the page's scene hash
// follows). The OSC page has one icon button for each view (osc_page.h). Also a faint spectrum, the min / max overview of a sample, multisample
// or granular oscillator, the colour of the noise, the waveform of the sub oscillator; and the live read-outs of the engine (the read heads and grains, the phases of the sub, the read head of a
// sample noise). One implementation: nothing of it is kept twice.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../ui/display.h"
#include "../ui/theme.h"
#include "instance_view.h"
#include "gpu/scene.h"
#include "play_osc.h"
#include "view.h"
#include "views.h"
#include "synthyboy/osc_cycle.h"

namespace synthyboy_mpc { namespace overlay {

class OscDisplay
{
public:
    static constexpr int kOscs = 4;                 // the oscillators of the engine
    static constexpr int kReadoutsPerOsc = 4;
    static constexpr int kTargetCount = kOscs * kReadoutsPerOsc;
    static constexpr int kDisplayPoints = 256;      // the points of a min / max overview (two polylines of this many vertices)
    static constexpr double kStaleMs = 500.0;       // an update after a longer gap means the page was not on screen: a changed view is adopted at once, not animated
    static constexpr int kProbeFrames = ui::display::kStackProbeFrames;
    /** The wave views (the values of `tabView (kTabViewWaveView)`): 0 = 2D (the current wave only), 1 = STACK. The OSC page shows one button for each. */
    static constexpr int kWaveViews = 2;

    explicit OscDisplay (double fixedCostMs = -1.0)
    {
        budget_.fixedCostMs = fixedCostMs;
        cycle_.assign (synthyboy::OscCycle::kSamples, 0.0f);
        cycleMax_.assign (synthyboy::OscCycle::kSamples, 0.0f);
    }

    /** The table indices of the readout of all oscillators (frame, the two warp amounts, the morph amount): what a view that shows this display lists as its targets. */
    static void targets (std::vector<int>& out)
    {
        for (int osc = 1; osc <= kOscs; ++osc)
        {
            int indices[kReadoutsPerOsc];
            synthyboy::OscCycle::readoutIndices (osc, indices);
            out.insert (out.end(), indices, indices + kReadoutsPerOsc);
        }
    }

    /** Reads the instance for the selector value `sel` (1 Sub .. 5 Noise). `targets`: the readout values of targets () (null: none yet); `live`: the engine's live values (null: none yet). true: the picture changed. */
    bool update (const IInstanceView& inst, int sel, const float* targets, const synthyboy::LiveValues* live, double nowMs, ViewCounters& counters, bool holdAnimation = false)
    {
        if (holdAnimation && lastUpdateMs_ > -1.0e8)
        {
            const double dt = std::max (0.0, nowMs - lastUpdateMs_);
            if (animating_)
                animStartMs_ += dt;
            if (dataMs_ > -1.0e8)
                dataMs_ += dt;
        }
        bool changed = false;
        sel = std::clamp (sel, 1, playosc::kInstances);
        const auto snapshot = inst.oscContent();
        const auto& content = snapshot.state;
        const synthyboy::IContentStore* store = inst.contentStore();
        const double bpm = std::round (inst.bpm() * 10.0) / 10.0;
        const bool newContent = content != content_ || store != store_
            || prepared_.owner_before (snapshot.prepared) || snapshot.prepared.owner_before (prepared_);
        if (sel != sel_ || ! group_)
        {
            sel_ = sel;
            shownFrame_ = -1.0f;
            const int osc = playosc::oscNumber (sel_);
            const std::string prefix = sel_ == playosc::kNoise ? "noise." : "osc" + std::to_string (osc) + ".";
            group_ = std::make_unique<ParamGroup> (prefix);
            const auto* frame = synthyboy::findParamByKey ((prefix + "frame").c_str());
            frameIndex_ = frame != nullptr ? static_cast<int> (frame - synthyboy::paramTable()) : -1;
            forced_ = true;
            have_ = false;
            changed = true;
        }
        if (ui::theme::detailLevel() != detailSeen_)   // the level of detail changed: the picture of the oscillator is made again (the stack, the spectrum)
        {
            detailSeen_ = ui::theme::detailLevel();
            forced_ = true;
            have_ = false;
            changed = true;
        }
        const bool forceShape = forced_;
        const int view = std::clamp (inst.tabView (IInstanceView::kTabViewWaveView), 0, kWaveViews - 1);
        if (view != view_)
        {
            // the first picture of a display adopts the view, and so does a display that was not updated for a while (its page was not on screen: the change happened elsewhere); a change seen live animates
            const bool first = view_ < 0 || nowMs - lastUpdateMs_ > kStaleMs;
            view_ = view;
            startSwitch (nowMs, ! first);
            forced_ = true;
            have_ = false;
            changed = true;
        }
        if (stepSwitch (nowMs))
            changed = true;   // the weights moved (or arrived): the picture is described again
        {
            if (! oc_)
                oc_ = std::make_unique<synthyboy::OscCycle>();
            const int osc = sel_ == playosc::kNoise ? synthyboy::kNoiseSampleOsc : playosc::oscNumber (sel_);
            float t[4] = { -1, -1, -1, -1 };
            if (targets != nullptr && osc >= 1 && osc <= kOscs)
                for (int i = 0; i < 4; ++i)
                    t[i] = std::round (targets[(osc - 1) * kReadoutsPerOsc + i] * 100.0f) / 100.0f;
            const bool data = group_->read (inst) || newContent || std::memcmp (t, lastTargets_, sizeof t) != 0;
            if ((data || ! have_) && (forced_ || ! have_ || (newContent && snapshot.prepared) || budget_.due (nowMs)))
            {
                const auto t0 = std::chrono::steady_clock::now();
                if (snapshot.prepared)
                    oc_->setPreparedContent (snapshot.prepared);
                else if (newContent)
                {
                    if (content)
                        oc_->setContent (*content, store);
                    else
                        oc_->setPreparedContent (nullptr);
                }
                synthyboy::OscCycle::Request req;
                req.osc = osc;
                req.bpm = bpm;
                if (targets != nullptr && osc >= 1 && osc <= kOscs)
                {
                    req.framePercent = t[0];
                    req.warpAmountPercent[0] = t[1];
                    req.warpAmountPercent[1] = t[2];
                    req.morphAmountPercent = t[3];
                }
                const int typeIdx = osc != synthyboy::kNoiseSampleOsc
                    ? static_cast<int> (std::lround (group_->value ((std::string ("osc") + std::to_string (osc) + ".type").c_str())))
                    : -1;
                const bool subType = typeIdx == synthyboy::kOscTypeSub;
                const bool wt = typeIdx == synthyboy::kOscTypeWavetable || subType;
                displayPoints_ = wt ? synthyboy::OscCycle::kSamples : kDisplayPoints;
                res_ = oc_->computeDisplay (group_->values(), req, cycle_.data(), cycleMax_.data(), displayPoints_);
                kind_ = res_.kind;
                // an oscillator that is switched off: the picture of its current content (the table, the sample), drawn dim with a small OFF tag, not an empty display (`kind ()` stays off)
                ghost_ = synthyboy::OscCycle::Kind::off;
                synthyboy::ParamValues ghostValues;
                const synthyboy::ParamValues* stackValues = &group_->values();
                if (kind_ == synthyboy::OscCycle::Kind::off)
                {
                    const synthyboy::ParamInfo* on = synthyboy::findParamByKey (osc == synthyboy::kNoiseSampleOsc ? "noise.on" : ("osc" + std::to_string (osc) + ".on").c_str());
                    if (on != nullptr)
                    {
                        ghostValues = group_->values();
                        ghostValues.plain[on - synthyboy::paramTable()] = 1.0f;
                        const synthyboy::OscCycle::Result g = oc_->computeDisplay (ghostValues, req, cycle_.data(), cycleMax_.data(), displayPoints_);
                        if (g.kind != synthyboy::OscCycle::Kind::off && g.kind != synthyboy::OscCycle::Kind::other)
                        {
                            res_ = g;
                            ghost_ = g.kind;
                            stackValues = &ghostValues;
                        }
                    }
                }
                // The frames behind the main trace override its frame position,
                // but must still follow content, warp, morph and every other edit.
                const synthyboy::OscCycle::Kind shownKind = kind_ == synthyboy::OscCycle::Kind::off ? ghost_ : kind_;
                const bool framesKind = typeIdx == synthyboy::kOscTypeWavetable && shownKind == synthyboy::OscCycle::Kind::wavetable;
                // the frames the shown blend needs: a view's frames while its weight is above 0 or it is the view; none in 2D (the compute is saved)
                const int wantStack = framesKind && (view_ == 1 || wStack_ > 0.0f) && ui::theme::D().stackFrames >= 2
                    ? std::min (ui::theme::D().stackFrames, ui::display::kMaxStack) : 0;
                const bool shapeChanged = forceShape || newContent
                    || group_->changedExcept (frameIndex_) || std::memcmp (t + 1, lastTargets_ + 1, 3 * sizeof (float)) != 0;
                if (! framesKind)
                    hasMultiFrame_ = false;
                else if (shapeChanged)
                {
                    computeFrames (probe_, kProbeFrames, *stackValues, req);
                    const float* ptrs[kProbeFrames] {};
                    for (int k = 0; k < kProbeFrames; ++k)
                        ptrs[k] = probe_[static_cast<size_t> (k)].data();
                    hasMultiFrame_ = ui::display::framesDiffer (ptrs, kProbeFrames, std::min (displayPoints_, ui::display::kMaxPoints));
                }
                const int nextStack = hasMultiFrame_ ? wantStack : 0;
                if (shapeChanged || stackN_ != nextStack)
                    computeFrames (stack_, nextStack, *stackValues, req);
                stackN_ = nextStack;
                if (snapshot.prepared)
                    oc_->setPreparedContent (nullptr);   // hidden oscillator pages retain the plotted points, not a previous preset's decoded samples and analysis
                if (wt)
                    computeSpectrum();
                budget_.spent (nowMs, msSince (t0));
                counters.lastComputeMs = budget_.costMs;
                ++counters.recomputes;
                group_->accept();
                shownFrame_ = t[0] < 0.0f && frameIndex_ >= 0 ? group_->values().plain[frameIndex_] : t[0];
                std::memcpy (lastTargets_, t, sizeof t);
                have_ = true;
                forced_ = false;
                prepared_ = snapshot.prepared;
                content_ = content;
                store_ = store;
                changed = true;
                dataMs_ = nowMs;
            }
        }
        // Keep the content identity dirty until the deferred display compute has
        // actually consumed it.  Otherwise a budget miss here would make the
        // next update look clean and leave the old cycle on screen forever.
        // ---- the live read-outs of the engine: the read heads of the newest voices (sample, multisample, the scan of a granular cloud), the grains that sound, the phases of the sub, the read head of a sample noise
        {
            Live nl;
            const int o = playosc::oscNumber (sel_);
            if (live != nullptr)
            {
                if (o >= 1 && o <= kOscs && (kind_ == synthyboy::OscCycle::Kind::sample || kind_ == synthyboy::OscCycle::Kind::multisample || kind_ == synthyboy::OscCycle::Kind::granular))
                {
                    for (int v = 0; v < ui::display::Data::kMaxHeads; ++v)
                        nl.heads[v] = live->voicePos[o - 1][v];
                    if (kind_ == synthyboy::OscCycle::Kind::granular)
                    {
                        nl.numGrains = std::min (live->numGrains[o - 1], static_cast<int> (ui::display::Data::kMaxGrains));
                        for (int g = 0; g < nl.numGrains; ++g)
                        {
                            nl.grainPos[g] = live->grainPos[o - 1][g];
                            nl.grainLife[g] = live->grainLife[o - 1][g];
                        }
                    }
                }
                if (sel_ == playosc::kNoise && kind_ == synthyboy::OscCycle::Kind::sample)
                    nl.heads[0] = live->noisePos;
            }
            if (nl.differs (live_))
            {
                live_ = nl;
                changed = true;
            }
        }
        lastUpdateMs_ = nowMs;
        const bool hot = animating_ || nowMs - dataMs_ < 350.0;   // a view switch draws the data with the picture too (nothing gains by caching a picture that changes every frame)
        if (hot != hot_)
        {
            hot_ = hot;
            changed = true;   // the picture is described again (cached cell or not)
        }
        return changed;
    }

    bool valid() const noexcept { return have_; }
    int selection() const noexcept { return sel_; }
    /** The view the display is at (or animating to): 0 = 2D, 1 = STACK (-1 before the first update). */
    int view() const noexcept { return view_; }
    /** A view switch is running (the weights are between the old view's and the new view's). */
    bool animating() const noexcept { return animating_; }
    /** True while an animation or recent parameter change keeps the display in motion. */
    bool isHot() const noexcept { return hot_; }
    /** True while active voice heads, sub phases, or granular grains are animating inside the display. */
    bool hasLivePlay() const noexcept
    {
        for (int v = 0; v < ui::display::Data::kMaxHeads; ++v)
            if (live_.heads[v] >= 0.0f || live_.phases[v] >= 0.0f)
                return true;
        return live_.numGrains > 0;
    }
    /** The weight of the STACK view as the picture is drawn with it now (0 .. 1; 0 = 2D). */
    float stackWeight() const noexcept { return wStack_; }
    /** The frames that are computed now (0 = none). */
    int stackFrameCount() const noexcept { return stackN_; }
    bool hasFrames() const noexcept
    {
        const auto k = kind_ == synthyboy::OscCycle::Kind::off ? ghost_ : kind_;
        return k == synthyboy::OscCycle::Kind::wavetable && hasMultiFrame_;
    }
    void forceRecompute() noexcept { forced_ = true; have_ = false; }
    synthyboy::OscCycle::Kind kind() const noexcept { return kind_; }
    const std::vector<float>& cycle() const noexcept { return cycle_; }
    /** The hash of the data (the status file): the selector and the cycle. */
    uint32_t hash (uint32_t h = 2166136261u) const noexcept
    {
        h = fnv (h, sel_);
        if (view_ > 0)
            h = fnv (h, view_);
        for (float v : cycle_)
            h = fnv (h, static_cast<int32_t> (std::lround (static_cast<double> (v) * 1000.0)));
        return h;
    }
    float framePosition() const noexcept { return shownFrame_; }
    /** The word the display shows where it has no picture (NOISE, NO SAMPLE, OFF; "" otherwise): published as the text line nativeui::nativetext::OscMessage for the native Label. */
    const char* message() const noexcept
    {
        using K = synthyboy::OscCycle::Kind;
        const K kind = kind_ == K::off ? ghost_ : kind_;
        const bool picture = kind == K::wavetable || kind == K::sample || kind == K::multisample || kind == K::granular || kind == K::spectral
            || (sel_ == playosc::kNoise && (kind == K::noise || kind == K::off));
        if (picture)
            return "";
        return kind == K::noise ? "NOISE" : (kind == K::noSample ? "NO SAMPLE" : (kind == K::off ? "OFF" : ""));
    }

    /** The picture of the oscillator in a rectangle of the canvas: what the data of OscCycle::computeDisplay is, drawn by ui/display.h. `live`: the running parts only. `plotArea`: the rectangle the picture is drawn in (the compact view's, below its header band); empty = the display rectangle. */
    void draw (gpu::SceneBuilder& sb, const ui::Rect& r, bool live, const ui::Rect& plotArea = {},
               const std::array<ui::Rect, 2>* nativeHeader = nullptr, const ui::Rect& nativeHole = ui::Rect {},
               bool hostOwnsFrame = false) const
    {
        using K = synthyboy::OscCycle::Kind;
        ui::display::Data d;
        d.nativeHole = nativeHole;   // a third cut-out of the ground, next to the two of nativeHeader (the two faces of the wave view radio group of the Osc page, inside the frame)
        d.area = plotArea;   // the compact view of the Play page: the picture lies below the header band that holds the buttons (OscUi::plotArea)
        d.nativeHeader = nativeHeader;
        d.hostOwnsFrame = hostOwnsFrame;
        d.dim = kind_ == K::off;   // switched off, with the picture of its content under a veil
        // Gate the live pass: when the oscillator is off, draw disabled content once with cached ground and all data, no live elements
        if (live && kind_ == K::off)
            return;
        const K kind = d.dim ? ghost_ : kind_;
        // the palette keeps the colour of each oscillator (A cyan, B purple, C pink, Noise green); Osc D has the one the Sub had (orange, theme inst.0)
        static constexpr int kPalette[playosc::kInstances] = { 1, 2, 3, 0, 4 };
        d.colour = ui::theme::instanceColour (kPalette[std::clamp (sel_ - 1, 0, playosc::kInstances - 1)]);
        d.n = std::min (displayPoints_, static_cast<int> (cycle_.size()));
        d.cycle = cycle_.data();
        if (kind == K::wavetable)
        {
            d.kind = ui::display::Data::Kind::Wave;
            const int osc = playosc::oscNumber (sel_);
            const std::string oscPrefix = "osc" + std::to_string (osc) + ".";
            const int typeIdx = osc >= 1 && osc <= kOscs
                ? static_cast<int> (std::lround (group_->value ((oscPrefix + "type").c_str())))
                : synthyboy::kOscTypeWavetable;
            if (typeIdx != synthyboy::kOscTypeSub)
            {
                const std::string base = oscPrefix + "unison.";
                d.voices = std::clamp (static_cast<int> (group_->value ((base + "voices").c_str()) + 0.5f), 1, 16);
                d.detune = std::clamp (group_->value ((base + "detune").c_str()) / 100.0f, 0.0f, 1.0f);
                d.blend = std::clamp (group_->value ((base + "blend").c_str()) / 100.0f, 0.0f, 1.0f);
                d.pos = std::clamp (framePosition() / 100.0f, 0.0f, 1.0f);
                d.numStack = stackN_;
                d.stackWeight = wStack_;
                for (int i = 0; i < stackN_; ++i)
                    d.stack[i] = stack_[static_cast<size_t> (i)].data();
            }
            d.spectrum = spectrum_.data();
            d.numSpectrum = static_cast<int> (spectrum_.size());
        }
        else if (kind == K::sample || kind == K::multisample || kind == K::granular)
        {
            d.kind = ui::display::Data::Kind::MinMax;
            d.cycle = cycle_.data();
            d.cycleMax = cycleMax_.data();
            d.loopOn = res_.loopOn;
            d.loopStart = res_.loopStart;
            d.loopEnd = res_.loopEnd;
            d.grain = kind == K::granular && res_.grainSize > 0.0f;
            d.grainPos = res_.grainPosition;
            d.grainSize = res_.grainSize;
            for (int v = 0; v < ui::display::Data::kMaxHeads; ++v)   // live: where the newest voices read their file (the grains that sound and the scan of a cloud included)
                d.heads[v] = live_.heads[v];
            d.numGrainsLive = live_.numGrains;
            for (int g = 0; g < live_.numGrains; ++g)
            {
                d.liveGrainPos[g] = live_.grainPos[g];
                d.liveGrainLife[g] = live_.grainLife[g];
            }
        }
        else if (kind == K::spectral)
            d.kind = ui::display::Data::Kind::Spectrum;
        else if (sel_ == playosc::kNoise && (kind == K::noise || kind == K::off))
        {
            // the noise: the picture of its colour (faint while the source is switched off), never the word OFF
            d.kind = ui::display::Data::Kind::Noise;
            d.noiseColour = std::clamp (static_cast<int> (group_->value ("noise.sample") + 0.5f), 0, 8);
            d.dim = kind_ == K::off;
        }
        else
        {
            d.kind = ui::display::Data::Kind::Message;
            d.message = "";   // the word (NOISE / NO SAMPLE / OFF) is a native Label of the skin (message ())
        }
        // while the data changes every picture (a knob dragged along the wavetable) it is drawn with the picture, not into a layer: the ground stays a cell where it is, the data comes with the live parts (after every
        // cell of the page), so the groups of the cell plan are the same hot and settled
        // A disabled source keeps its ghost picture, but its read heads/phases/grains
        // must stop moving until POWER is restored.
        const bool running = live && kind_ != K::off;
        if (running)
        {
            if (hot_)
                ui::display::draw (sb, r, d, false, ui::display::Part::Data);
            ui::display::drawLive (sb, r, d);
        }
        else if (nativeHeader != nullptr)
        {
            // The frame and ground are the overlay's own, the same recipe as the Env graph and the LFO curve (ui::drawNativeGraphFrame: the native canvas, the
            // keyline, the block radius, cut around the native header cells); the host skin has no oscillator frame since the baked background was removed. The
            // ground is a cached cell, never dimmed; only the curve is dimmed when OFF.
            ui::display::draw (sb, r, d, true, ui::display::Part::Ground);
            if (! hot_ || kind_ == K::off)
                ui::display::draw (sb, r, d, true, ui::display::Part::Data);
        }
        else
            ui::display::draw (sb, r, d, ! hot_ || kind_ == K::off, hot_ && kind_ != K::off ? ui::display::Part::Ground : ui::display::Part::All);
    }

private:
    /** Computes `count` frames of the table at the fixed positions k / (count - 1) into `frames` (resized here, in update: never in draw); count 0 drops them (the buffers stay for the next switch). */
    void computeFrames (std::vector<std::vector<float>>& frames, int count, const synthyboy::ParamValues& values, const synthyboy::OscCycle::Request& req)
    {
        if (count <= 0)
            return;
        frames.resize (static_cast<size_t> (count));
        for (int k = 0; k < count; ++k)
        {
            auto& points = frames[static_cast<size_t> (k)];
            points.resize (static_cast<size_t> (displayPoints_));
            synthyboy::OscCycle::Request fixed = req;
            fixed.framePercent = 100.0f * static_cast<float> (k) / static_cast<float> (count - 1);
            oc_->computeDisplay (values, fixed, points.data(), nullptr, displayPoints_);
        }
    }

    /** A new view: the animation starts from the weight as it is now (a switch in the middle of another one continues from where the picture is), or the weight jumps to the view's (no animation). */
    void startSwitch (double nowMs, bool animate) noexcept
    {
        const float target = view_ == 1 ? 1.0f : 0.0f;
        if (! animate || ui::theme::L().waveViewSwitchMs <= 0)
        {
            wStack_ = target;
            animating_ = false;
            return;
        }
        wStack0_ = wStack_;
        animStartMs_ = nowMs;
        animating_ = true;
    }

    /** Moves the weight of a running switch to `nowMs` (smoothstep over waveViewSwitchMs); at its end the weight is the view's exactly and the frames of a view that faded out are dropped. true: it changed. */
    bool stepSwitch (double nowMs) noexcept
    {
        const float target = view_ == 1 ? 1.0f : 0.0f;
        bool moved = false;
        if (animating_)
        {
            const double ms = static_cast<double> (std::max (1, ui::theme::L().waveViewSwitchMs));
            const float a = static_cast<float> (std::clamp ((nowMs - animStartMs_) / ms, 0.0, 1.0));
            const float e = a * a * (3.0f - 2.0f * a);
            const float next = a >= 1.0f ? target : wStack0_ + (target - wStack0_) * e;
            moved = next != wStack_;
            wStack_ = next;
            if (a >= 1.0f)
            {
                animating_ = false;
                moved = true;
            }
        }
        if (! animating_ && wStack_ <= 0.0f && view_ != 1)
            stackN_ = 0;   // a faded out view's frames are not kept (2D computes none)
        return moved;
    }

    /** The magnitudes of the first harmonics of the cycle (0 .. 1, a square root so that the weak ones show): the faint spectrum under the wave. */
    void computeSpectrum()
    {
        const int n = std::min (displayPoints_, static_cast<int> (cycle_.size()));
        spectrum_.assign (static_cast<size_t> (ui::display::kMaxSpectrum), 0.0f);
        if (! ui::theme::D().spectrum || n < 64 || kind_ == synthyboy::OscCycle::Kind::off)
            return;
        for (int k = 1; k <= ui::display::kMaxSpectrum; ++k)
        {
            double re = 0.0, im = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double a = 6.283185307179586 * static_cast<double> (k) * static_cast<double> (i) / static_cast<double> (n);
                re += static_cast<double> (cycle_[static_cast<size_t> (i)]) * std::cos (a);
                im -= static_cast<double> (cycle_[static_cast<size_t> (i)]) * std::sin (a);
            }
            spectrum_[static_cast<size_t> (k - 1)] = static_cast<float> (std::sqrt (std::min (1.0, std::sqrt (re * re + im * im) / (0.5 * n))));
        }
    }

    /** The live read-outs shown in the display (a change of one pixel or of a grain's step is a change of the picture). */
    struct Live
    {
        float heads[ui::display::Data::kMaxHeads], phases[ui::display::Data::kMaxHeads], grainPos[ui::display::Data::kMaxGrains], grainLife[ui::display::Data::kMaxGrains];
        int numGrains = 0;
        Live() { std::fill (heads, heads + ui::display::Data::kMaxHeads, -1.0f); std::fill (phases, phases + ui::display::Data::kMaxHeads, -1.0f); std::fill (grainPos, grainPos + ui::display::Data::kMaxGrains, 0.0f); std::fill (grainLife, grainLife + ui::display::Data::kMaxGrains, 0.0f); }
        static bool far (float a, float b, float tol) noexcept { return (a < 0.0f) != (b < 0.0f) || std::fabs (a - b) > tol; }
        bool differs (const Live& o) const noexcept
        {
            for (int v = 0; v < ui::display::Data::kMaxHeads; ++v)
                if (far (heads[v], o.heads[v], 0.0025f) || far (phases[v], o.phases[v], 0.0025f))
                    return true;
            if (numGrains != o.numGrains)
                return true;
            for (int g = 0; g < numGrains; ++g)
                if (far (grainPos[g], o.grainPos[g], 0.0025f) || far (grainLife[g], o.grainLife[g], 0.04f))
                    return true;
            return false;
        }
    };

    int sel_ = 0;
    int frameIndex_ = -1;
    std::unique_ptr<ParamGroup> group_;
    ComputeBudget budget_;
    bool have_ = false, forced_ = true, hot_ = false, animating_ = false, hasMultiFrame_ = false;
    int view_ = -1;                        // the wave view (0 .. kWaveViews - 1), -1 until the first update
    float wStack_ = 0.0f;   // the weight of the STACK frames now; wStack0_: where the running switch started
    float wStack0_ = 0.0f;
    double animStartMs_ = 0.0, lastUpdateMs_ = -1.0e9;
    double dataMs_ = -1.0e9;   // when the data last changed
    std::unique_ptr<synthyboy::OscCycle> oc_;
    std::shared_ptr<const synthyboy::StateContent> content_;
    std::weak_ptr<const synthyboy::synth::ContentSet> prepared_;
    const synthyboy::IContentStore* store_ = nullptr;
    std::vector<float> cycle_, cycleMax_, spectrum_;
    std::vector<std::vector<float>> stack_, probe_;   // the frames of the STACK view, the probe of the 2D view
    int stackN_ = 0, detailSeen_ = 1;
    int displayPoints_ = synthyboy::OscCycle::kSamples;
    synthyboy::OscCycle::Result res_;
    synthyboy::OscCycle::Kind kind_ = synthyboy::OscCycle::Kind::other, ghost_ = synthyboy::OscCycle::Kind::off;   // ghost_: the kind of the content an oscillator that is off still shows (off: none)
    float shownFrame_ = -1.0f;
    float lastTargets_[4] = { -1, -1, -1, -1 };
    Live live_;
};

}} // namespace synthyboy_mpc::overlay

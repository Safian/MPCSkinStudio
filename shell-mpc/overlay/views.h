// SynthyBoy - MPC overlay: the views. FilterView (the response curve of filter 1) and LfoView (the shape of an LFO with the live cursor). Each reads its data through IInstanceView / the engine's readout, keeps its own
// recompute budget, draws a whole picture with draw.h and reports its own counters.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "curve_source.h"
#include "draw.h"
#include "overlay_layout.h"
#include "renderer.h"
#include "synthyboy/lfo_display.h"
#include "synthyboy/osc_cycle.h"
#include "view.h"
#include "view_cast.h"

namespace synthyboy_mpc { namespace overlay {

/** The share of one core a view's own computations may use while its data moves, and the least gap between two of them. */
constexpr double kViewBudget = 0.08;
constexpr double kViewMinGapMs = 15.0;

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------
class FilterView final : public IView
{
public:
    FilterView (ICurveRenderer& renderer, double fixedCostMs) : renderer_ (renderer), fixedCost_ (fixedCostMs) {}

    const char* name() const noexcept override { return "filter1"; }
    void targets (std::vector<int>& out) const override
    {
        int idx[2];
        synthyboy::FilterResponse::readoutIndices (1, idx);
        out.push_back (idx[0]);
        out.push_back (idx[1]);
    }
    bool update (const ViewInput& in) override
    {
        if (! curve_ || in.instance->sampleRate() != rate_)
        {
            CurveSource::Config cfg;
            cfg.sampleRate = in.instance->sampleRate();
            cfg.fixedCostMs = fixedCost_;
            cfg.filter = 1;
            curve_ = std::make_unique<CurveSource> (cfg);
            rate_ = cfg.sampleRate;
            fresh_ = true;
        }
        const unsigned long before = curve_->stats().fullComputes;
        bool changed = curve_->update (instanceOf (in), in.targets, in.nowMs);
        ++counters_.updates;
        counters_.recomputes += curve_->stats().fullComputes - before;
        counters_.lastComputeMs = curve_->stats().lastComputeMs;
        if (fresh_ && curve_->valid())
            changed = true, fresh_ = false;
        counters_.changes += changed;
        return changed;
    }
    bool valid() const noexcept override { return curve_ && curve_->valid(); }
    void render (uint32_t* canvas, int w, int h) override { renderer_.render (curve_->curve(), curve_->points(), canvas, w, h, layout::kBackgroundRgb, nullptr, 0); }
    bool describe (gpu::SceneBuilder& sb, int viewIndex, int w, int h) const override
    {
        if (! valid() || w < 2 || h < 8)
            return false;
        using R = CpuCurveRenderer;
        sb.begin (gpu::kKindFilter, static_cast<uint32_t> (viewIndex), w, h);
        sb.clear (gpu::rgba8FromRgb (layout::kBackgroundRgb, 255));
        const double fs[3] = { 100.0, 1000.0, 10000.0 };
        for (double f : fs)
            sb.rect (static_cast<float> (R::gridX (f, w)), 0.0f, static_cast<float> (R::gridX (f, w) + 1), static_cast<float> (h), gpu::rgba8 (255, 255, 255, 40));
        const int zy = static_cast<int> (R::zeroLineY (h));
        sb.rect (0.0f, static_cast<float> (zy), static_cast<float> (w), static_cast<float> (zy + 1), gpu::rgba8 (255, 255, 255, 90));
        float rows[gpu::kMaxCurve];
        const int n = std::min (curve_->points(), gpu::kMaxCurve);
        for (int i = 0; i < n; ++i)
            rows[i] = static_cast<float> (std::clamp (R::dbToY (static_cast<double> (curve_->curve()[i]), h), -60.0, h + 60.0));
        sb.polyline (rows, n);
        sb.fill (static_cast<float> (h), gpu::rgba8 (0xd3, 0x11, 0x45, 64));
        sb.stroke (static_cast<float> (R::kHalfWidth), gpu::rgba8 (0xff, 0x2e, 0x63, 255));
        return ! sb.overflow;
    }
    uint32_t hash() const noexcept override { return curve_ ? curve_->hash() : 0u; }
    void writeStatus (std::ostream& o) const override
    {
        if (! curve_)
            return;
        const CurveSource::Stats& s = curve_->stats();
        o << "last_compute_ms: " << s.lastComputeMs << "\nfull_computes_total: " << s.fullComputes << "\ntranslations_total: " << s.translations << "\n";
        o << "live_cutoff_hz: " << s.cutoffHz << "\nlive_resonance_percent: " << s.resonancePercent << "\n";
        if (curve_->valid())
        {
            float lo, hi;
            curve_->minMax (lo, hi);
            char hash[16];
            std::snprintf (hash, sizeof hash, "%08x", curve_->hash());
            o << "curve_min_db: " << lo << "\ncurve_max_db: " << hi << "\ncurve_hash: " << hash << "\n";
        }
    }
    void writeDump (std::ostream& o) const override
    {
        if (! valid())
            return;
        o << "# view " << name() << ": index shown_db exact_db (point i = 20 Hz * 1000 ^ (i / 255)), cutoff_hz " << curve_->stats().cutoffHz << " resonance_percent " << curve_->stats().resonancePercent << "\n";
        for (int i = 0; i < curve_->points(); ++i)
            o << i << " " << curve_->curve()[i] << " " << curve_->exactCurve()[i] << "\n";
    }
    const CurveSource* curve() const noexcept { return curve_.get(); }

private:
    ICurveRenderer& renderer_;
    double fixedCost_;
    std::unique_ptr<CurveSource> curve_;
    double rate_ = 0.0;
    bool fresh_ = false;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------
/** What the LFO and the oscillator views share: the parameters of one group (every key that starts with `prefix`), their change detection and the budget of recomputes. */
class ParamGroup
{
public:
    explicit ParamGroup (const std::string& prefix)
    {
        const synthyboy::ParamInfo* table = synthyboy::paramTable();
        for (size_t i = 0; i < synthyboy::paramCount(); ++i)
            if (std::strncmp (table[i].key, prefix.c_str(), prefix.size()) == 0)
                idx_.push_back (static_cast<int> (i));
        values_ = synthyboy::ParamValues::defaults();
        seen_.assign (idx_.size(), 0.0f);
    }
    /** Reads the group from the instance; true when any value differs from the one of the last accepted () call. */
    bool read (const IInstanceView& v)
    {
        bool changed = ! accepted_;
        for (size_t k = 0; k < idx_.size(); ++k)
        {
            const float x = v.param (idx_[k]);
            values_.plain[idx_[k]] = x;
            changed = changed || x != seen_[k];
        }
        return changed;
    }
    /** Changes in the last read, excluding one parameter that the consumer overrides. */
    bool changedExcept (int ignoredIndex) const noexcept
    {
        if (! accepted_)
            return true;
        for (size_t k = 0; k < idx_.size(); ++k)
            if (idx_[k] != ignoredIndex && values_.plain[idx_[k]] != seen_[k])
                return true;
        return false;
    }
    void accept() noexcept
    {
        for (size_t k = 0; k < idx_.size(); ++k)
            seen_[k] = values_.plain[idx_[k]];
        accepted_ = true;
    }
    const synthyboy::ParamValues& values() const noexcept { return values_; }
    synthyboy::ParamValues& values() noexcept { return values_; }
    float value (const char* key) const
    {
        const synthyboy::ParamInfo* p = synthyboy::findParamByKey (key);
        return p ? values_.plain[synthyboy::findParamIndex (p->id)] : 0.0f;
    }

private:
    std::vector<int> idx_;
    synthyboy::ParamValues values_;
    std::vector<float> seen_;
    bool accepted_ = false;
};

/** The gap rule of the full computations of a view: at least kViewMinGapMs and cost / kViewBudget after the last one. */
struct ComputeBudget
{
    double costMs = 0.0, lastMs = -1.0e9, fixedCostMs = -1.0;
    bool due (double nowMs) const noexcept { return nowMs - lastMs >= std::max (kViewMinGapMs, (fixedCostMs >= 0.0 ? fixedCostMs : costMs) / kViewBudget); }
    void spent (double nowMs, double ms) noexcept { costMs = lastMs < -1.0e8 ? ms : 0.7 * costMs + 0.3 * ms; lastMs = nowMs; }
};

inline double msSince (std::chrono::steady_clock::time_point t0) { return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count(); }

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------
class LfoView final : public IView
{
public:
    static constexpr int kPoints = 300;            // values of the shape (the region is 600 px wide)
    static constexpr double kMargin = 16.0;        // px above +1 and below -1
    LfoView (int lfo, double fixedCostMs) : lfo_ (lfo), group_ ("lfo" + std::to_string (lfo) + "."), name_ ("lfo" + std::to_string (lfo))
    {
        budget_.fixedCostMs = fixedCostMs;
        shape_.assign (kPoints, 0.0f);
    }

    const char* name() const noexcept override { return name_.c_str(); }
    void targets (std::vector<int>&) const override {}
    bool update (const ViewInput& in) override
    {
        ++counters_.updates;
        bool changed = false;
        const IInstanceView& inst = instanceOf (in);
        const synthyboy::LiveValues* live = liveOf (in);
        std::shared_ptr<const synthyboy::StateContent> content = inst.content();
        const double bpm = std::round (inst.bpm() * 10.0) / 10.0;
        bool dataChanged = group_.read (inst) || content != content_ || bpm != bpm_;
        // the sources a custom shape's points follow (point modulation): only that shape reads them
        using LfoDisplay = synthyboy::LfoDisplay;
        const bool custom = std::lround (group_.value ((name_ + ".shape").c_str())) == LfoDisplay::kCustomShape;
        const auto sources = LfoDisplay::pointSources (custom ? live : nullptr, content.get(), lfo_);
        const bool sourcesChanged = sources != lastSources_;
        if ((dataChanged || sourcesChanged || ! have_) && (! have_ || budget_.due (in.nowMs)))
        {
            const auto t0 = std::chrono::steady_clock::now();
            synthyboy::LfoDisplay::Request req;
            req.lfo = lfo_;
            req.bpm = bpm;
            req.sources = sources ? sources->data() : nullptr;
            synthyboy::LfoDisplay::compute (group_.values(), content.get(), req, shape_.data(), kPoints);
            budget_.spent (in.nowMs, msSince (t0));
            counters_.lastComputeMs = budget_.costMs;
            ++counters_.recomputes;
            group_.accept();
            content_ = content;
            bpm_ = bpm;
            lastSources_ = sources;
            have_ = true;
            baseDirty_ = true;
            changed = true;
        }
        const float x = live != nullptr ? synthyboy::LfoDisplay::cursorX (live->lfoPhase[lfo_ - 1]) : -1.0f;
        const int px = x < 0.0f ? -1 : static_cast<int> (std::lround (x * 599.0f));
        if (px != cursorPx_)
        {
            cursorPx_ = px;
            cursorX_ = x;
            changed = true;
        }
        counters_.changes += changed;
        return changed;
    }
    bool valid() const noexcept override { return have_; }

    static double valueToY (double v, int h) noexcept { return kMargin + (1.0 - v) * 0.5 * (h - 2.0 * kMargin); }

    void render (uint32_t* cv, int w, int h) override
    {
        if (static_cast<int> (base_.size()) != w * h)
            baseDirty_ = true;
        if (baseDirty_)
        {
            base_.assign (static_cast<size_t> (w) * static_cast<size_t> (h), 0u);
            draw::setRect (base_.data(), w, h, 0, 0, w, h, draw::opaque (layout::kBackgroundRgb));
            const int zy = static_cast<int> (valueToY (0.0, h));
            draw::fillRect (base_.data(), w, h, 0, zy, w, zy + 1, draw::premultiplied (255, 255, 255, 90));
            for (int q = 1; q < 4; ++q)
                draw::fillRect (base_.data(), w, h, (w - 1) * q / 4, 0, (w - 1) * q / 4 + 1, h, draw::premultiplied (255, 255, 255, 40));
            draw::sampleColumns (ys_, shape_.data(), kPoints, w, h, [h] (double v) { return valueToY (v, h); }, 4);
            draw::fillToBaseline (base_.data(), w, h, ys_, 4, valueToY (0.0, h), draw::premultiplied (0xd3, 0x11, 0x45, 64));
            draw::strokeCurve (base_.data(), w, h, ys_, 4, 2.0, draw::premultiplied (0xff, 0x2e, 0x63, 255));
            baseDirty_ = false;
        }
        std::memcpy (cv, base_.data(), static_cast<size_t> (w) * static_cast<size_t> (h) * 4);
        if (cursorPx_ >= 0)
        {
            const double x = cursorX_ * (w - 1);
            draw::vline (cv, w, h, x + 0.5, 0, h, 2.0, draw::premultiplied (255, 255, 255, 150));
            const double pos = std::clamp (static_cast<double> (cursorX_), 0.0, 1.0) * (kPoints - 1);
            const int i = std::min (static_cast<int> (pos), kPoints - 2);
            const double v = shape_[static_cast<size_t> (i)] * (1.0 - (pos - i)) + shape_[static_cast<size_t> (i) + 1] * (pos - i);
            draw::disc (cv, w, h, x + 0.5, valueToY (v, h), 7.0, draw::premultiplied (255, 255, 255, 255));
            draw::disc (cv, w, h, x + 0.5, valueToY (v, h), 4.5, draw::premultiplied (0xff, 0x2e, 0x63, 255));
        }
    }
    bool describe (gpu::SceneBuilder& sb, int viewIndex, int w, int h) const override
    {
        if (! have_ || w < 2 || h < 8)
            return false;
        sb.begin (gpu::kKindLfo, static_cast<uint32_t> (viewIndex), w, h);
        sb.clear (gpu::rgba8FromRgb (layout::kBackgroundRgb, 255));
        sb.cellBegin (0.0f, 0.0f, static_cast<float> (w), static_cast<float> (h));
        const int zy = static_cast<int> (valueToY (0.0, h));
        sb.rect (0.0f, static_cast<float> (zy), static_cast<float> (w), static_cast<float> (zy + 1), gpu::rgba8 (255, 255, 255, 90));
        for (int q = 1; q < 4; ++q)
            sb.rect (static_cast<float> ((w - 1) * q / 4), 0.0f, static_cast<float> ((w - 1) * q / 4 + 1), static_cast<float> (h), gpu::rgba8 (255, 255, 255, 40));
        float rows[gpu::kMaxCurve];
        for (int i = 0; i < kPoints; ++i)
            rows[i] = static_cast<float> (std::clamp (valueToY (static_cast<double> (shape_[static_cast<size_t> (i)]), h), -60.0, h + 60.0));
        sb.polyline (rows, kPoints);
        sb.fill (static_cast<float> (valueToY (0.0, h)), gpu::rgba8 (0xd3, 0x11, 0x45, 64));
        sb.stroke (2.0f, gpu::rgba8 (0xff, 0x2e, 0x63, 255));
        sb.cellEnd();
        if (cursorPx_ >= 0)
        {
            const double x = cursorX_ * (w - 1);
            sb.vline (static_cast<float> (x + 0.5), 0.0f, static_cast<float> (h), 2.0f, gpu::rgba8 (255, 255, 255, 150));
            const double pos = std::clamp (static_cast<double> (cursorX_), 0.0, 1.0) * (kPoints - 1);
            const int i = std::min (static_cast<int> (pos), kPoints - 2);
            const double v = shape_[static_cast<size_t> (i)] * (1.0 - (pos - i)) + shape_[static_cast<size_t> (i) + 1] * (pos - i);
            sb.disc (static_cast<float> (x + 0.5), static_cast<float> (valueToY (v, h)), 7.0f, gpu::rgba8 (255, 255, 255, 255));
            sb.disc (static_cast<float> (x + 0.5), static_cast<float> (valueToY (v, h)), 4.5f, gpu::rgba8 (0xff, 0x2e, 0x63, 255));
        }
        return ! sb.overflow;
    }
    uint32_t hash() const noexcept override
    {
        uint32_t h = 2166136261u;
        for (float v : shape_)
            h = fnv (h, static_cast<int32_t> (std::lround (static_cast<double> (v) * 100.0)));
        return h;
    }
    float cursor() const noexcept { return cursorX_; }
    const std::vector<float>& shape() const noexcept { return shape_; }
    void writeStatus (std::ostream& o) const override
    {
        char hash[16];
        std::snprintf (hash, sizeof hash, "%08x", this->hash());
        o << "lfo_shape_hash: " << hash << "\nlfo_cursor_x: " << (cursorPx_ < 0 ? -1.0f : cursorX_) << "\nlfo_recomputes_total: " << counters_.recomputes << "\nlfo_compute_ms: " << counters_.lastComputeMs << "\n";
    }
    void writeDump (std::ostream& o) const override
    {
        o << "# view " << name_ << ": index value (-1 .. 1, x = i / " << (kPoints - 1) << " cycles since the note start), cursor_x " << (cursorPx_ < 0 ? -1.0f : cursorX_) << "\n";
        for (int i = 0; i < kPoints; ++i)
            o << i << " " << shape_[static_cast<size_t> (i)] << "\n";
    }

private:
    int lfo_;
    ParamGroup group_;
    std::string name_;
    ComputeBudget budget_;
    std::vector<float> shape_;
    std::shared_ptr<const synthyboy::StateContent> content_;
    double bpm_ = 0.0;
    std::optional<synthyboy::LfoDisplay::PointSources> lastSources_;
    bool have_ = false, baseDirty_ = true;
    int cursorPx_ = -1;
    float cursorX_ = -1.0f;
    std::vector<uint32_t> base_;
    std::vector<double> ys_;
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------
/** A view without data (a kind that is not built yet): never valid, so the plane stays off. */
class NullView final : public IView
{
public:
    explicit NullView (const char* name) : name_ (name) {}
    const char* name() const noexcept override { return name_; }
    void targets (std::vector<int>&) const override {}
    bool update (const ViewInput&) override { ++counters_.updates; return false; }
    bool valid() const noexcept override { return false; }
    void render (uint32_t*, int, int) override {}
    uint32_t hash() const noexcept override { return 0; }
    void writeStatus (std::ostream&) const override {}
    void writeDump (std::ostream&) const override {}

private:
    const char* name_;
};

/** An ICurveRenderer that draws nothing: for the code that only asks a FilterView for its readout targets. */
struct FilterRendererStub final : ICurveRenderer
{
    void render (const float*, int, uint32_t*, int, int, uint32_t, const Rect*, int) override {}
};

}} // namespace synthyboy_mpc::overlay

// SynthyBoy - the GPU helper of the MPC overlay: the measuring scene (SYNTHYBOY_OVERLAY_BENCH builds only).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "helper.h"

#ifdef SYNTHYBOY_OVERLAY_BENCH

namespace gpuhelper
{
std::string Helper::benchValue (const std::string& text, const char* key, const std::string& def)
{
    const std::string k = std::string (key) + "=";
    size_t at = 0;
    while ((at = text.find (k, at)) != std::string::npos)
    {
        if (at == 0 || text[at - 1] == '\n' || text[at - 1] == ' ')
        {
            size_t e = text.find_first_of ("\n ", at);
            return text.substr (at + k.size(), (e == std::string::npos ? text.size() : e) - at - k.size());
        }
        ++at;
    }
    return def;
}

void Helper::benchPoll()
{
    const double t = nowMs();
    if (t - benchLastPoll_ < 400.0)
        return;
    benchLastPoll_ = t;
    struct stat st;
    if (::stat ("/tmp/sb-bench.conf", &st) != 0 || (st.st_mtime == benchMtime_ && st.st_mtim.tv_nsec == benchMtimeNs_))
    {
        if (benchActive_ && t - benchWindowStart_ >= benchCfg_.window * 1000.0 && ! benchReported_)
            benchReport();
        return;
    }
    benchMtime_ = st.st_mtime;
    benchMtimeNs_ = st.st_mtim.tv_nsec;
    std::string text;
    if (FILE* f = std::fopen ("/tmp/sb-bench.conf", "r"))
    {
        char buf[1024];
        size_t n;
        while ((n = std::fread (buf, 1, sizeof buf, f)) > 0)
            text.append (buf, n);
        std::fclose (f);
    }
    if (benchActive_ && ! benchReported_)
        benchReport();
    BenchCfg c;
    c.id = benchValue (text, "id", "run");
    c.curves = std::atoi (benchValue (text, "curves", "0").c_str());
    c.points = std::min (kMaxCurve, std::max (2, std::atoi (benchValue (text, "points", "800").c_str())));
    c.half = static_cast<float> (std::atof (benchValue (text, "half", "0.5").c_str()));
    c.soft = static_cast<float> (std::atof (benchValue (text, "soft", "1").c_str()));
    c.layers = std::atoi (benchValue (text, "layers", "0").c_str());
    c.glow = std::atoi (benchValue (text, "glow", "0").c_str());
    c.feedback = std::atoi (benchValue (text, "feedback", "0").c_str());
    c.text = std::atoi (benchValue (text, "text", "0").c_str());
    c.rrects = std::atoi (benchValue (text, "rrects", "0").c_str());
    c.bands = std::atoi (benchValue (text, "bands", "0").c_str());
    c.stride = std::atoi (benchValue (text, "stride", "0").c_str());
    c.window = static_cast<float> (std::atof (benchValue (text, "window", "6").c_str()));
    benchCfg_ = c;
    if (c.stride >= 1 && c.stride <= 4 && c.stride != stride_)
    {
        stride_ = c.stride;
        pacer_ = std::make_unique<FramePacer> (*clock_, periodMs_, stride_, (flags_ & kFlagVblank) != 0);
    }
    benchActive_ = true;
    benchReported_ = false;
    benchWindowStart_ = nowMs() + 700.0;   // the first 0.7 s (the new scene's first pictures, the pace grid settling) are not counted
    benchRender_.clear();
    benchGen_.clear(); benchBuild_.clear(); benchSubmit_.clear(); benchFinish_.clear();
    benchSet_.clear();
    benchInterval_.clear();
    benchSkippedStart_ = skipped_;
    benchLateStart_ = late_;
    benchFramesStart_ = frames_;
    benchPhase_ = 0.0f;
}

double Helper::benchPercentile (std::vector<float>& v, double q)
{
    if (v.empty()) return 0.0;
    std::sort (v.begin(), v.end());
    return v[std::min (v.size() - 1, static_cast<size_t> (q * static_cast<double> (v.size())))];
}

void Helper::benchReport()
{
    benchReported_ = true;
    if (FILE* f = std::fopen ("/tmp/sb-pace-trace.txt", "w"))
    {
        std::fprintf (f, "# id=%s stride=%d noslot=%d; ms since the first picture: render start, render end, SETPLANE call, SETPLANE return, vblank counter at the return\n", benchCfg_.id.c_str(), stride_, noSlot_ ? 1 : 0);
        const double b = benchTrace_.empty() ? 0.0 : benchTrace_[0][0];
        for (const auto& r : benchTrace_)
            std::fprintf (f, "%.2f %.2f %.2f %.2f %.0f\n", r[0] - b, r[1] - b, r[2] - b, r[3] - b, r[4]);
        std::fclose (f);
    }
    benchTrace_.clear();
    const double secs = std::max (0.001, (nowMs() - benchWindowStart_) / 1000.0);
    double avg = 0.0, avgSet = 0.0, avgInt = 0.0;
    for (float v : benchRender_) avg += v;
    for (float v : benchSet_) avgSet += v;
    for (float v : benchInterval_) avgInt += v;
    const size_t n = benchRender_.size();
    if (n) { avg /= static_cast<double> (n); avgSet /= static_cast<double> (n); }
    if (! benchInterval_.empty()) avgInt /= static_cast<double> (benchInterval_.size());
    auto mean = [] (const std::vector<float>& v) { double a = 0.0; for (float x : v) a += x; return v.empty() ? 0.0 : a / static_cast<double> (v.size()); };
    const double gen = mean (benchGen_), bld = mean (benchBuild_), sub = mean (benchSubmit_), fin = mean (benchFinish_), finP99 = benchPercentile (benchFinish_, 0.99);
    const double p99 = benchPercentile (benchRender_, 0.99), mx = benchRender_.empty() ? 0.0 : benchRender_.back();
    const double ip99 = benchPercentile (benchInterval_, 0.99);
    if (FILE* f = std::fopen ("/tmp/sb-bench-stats.txt", "a"))
    {
        std::fprintf (f, "id=%s frames=%zu seconds=%.2f fps=%.2f render_avg_ms=%.3f render_p99_ms=%.3f render_max_ms=%.3f setplane_avg_ms=%.3f interval_avg_ms=%.3f interval_p99_ms=%.3f skipped_vblanks=%lu late_setplane=%lu stride=%d verts=%zu draws=%zu msaa=%d gen_ms=%.3f build_ms=%.3f submit_ms=%.3f finish_ms=%.3f finish_p99_ms=%.3f\n",
                      benchCfg_.id.c_str(), n, secs, static_cast<double> (n) / secs, avg, p99, mx, avgSet, avgInt, ip99, skipped_ - benchSkippedStart_, late_ - benchLateStart_, stride_, verts_.size(), draws_.size(), wantSamples_, gen, bld, sub, fin, finP99);
        std::fclose (f);
    }
}

void Helper::benchRecord (double renderMs, double setMs, double intervalMs)
{
    if (! benchActive_ || benchReported_ || nowMs() < benchWindowStart_)
        return;
    if (benchRender_.size() < 20000)
    {
        benchRender_.push_back (static_cast<float> (renderMs));
        benchSet_.push_back (static_cast<float> (setMs));
        benchInterval_.push_back (static_cast<float> (intervalMs));
    }
}

void Helper::benchScene (SceneData& sd)
{
    const BenchCfg& c = benchCfg_;
    SceneBuilder sb (sd);
    sb.begin (kKindUi, 0, w_, h_);
    sb.clear (rgba8 (0x0b, 0x10, 0x26, 255));
    benchPhase_ += 0.07f;
    const float W = static_cast<float> (std::min (w_, 800)), x0 = static_cast<float> ((w_ - static_cast<int> (W)) / 2), H = static_cast<float> (h_);
    std::vector<float> rows (static_cast<size_t> (c.points)), rows2 (static_cast<size_t> (c.points));
    for (int l = 0; l < c.layers; ++l)
    {
        const float flat[2] = { 0.0f, 0.0f };
        sb.curve (flat, 2, 0, w_);
        sb.fillGradient (H, 0.0f, H, rgba8 (0x2e, 0xe6, 0xf0, 18), rgba8 (0xb4, 0x5c, 0xff, 18));
    }
    if (c.feedback)
    {
        sb.rect (x0, 0.0f, x0 + W, H, rgba8 (0x0b, 0x10, 0x26, 255));
        sb.feedback (x0, 0.0f, x0 + W, H, 0.82f);
    }
    for (int r = 0; r < c.rrects; ++r)
    {
        const float rx = 8.0f + static_cast<float> ((r * 37) % std::max (1, w_ - 120)), ry = 8.0f + static_cast<float> ((r * 53) % std::max (1, h_ - 60));
        sb.rrect (rx, ry, rx + 100.0f, ry + 44.0f, 10.0f, rgba8 (0x14, 0x1a, 0x38, 200));
        sb.rrect (rx, ry, rx + 100.0f, ry + 44.0f, 10.0f, rgba8 (0x6c, 0x7b, 0xff, 255), 1.5f);
    }
    auto build = [&] (int i)
    {
        for (int k = 0; k < c.points; ++k)
        {
            const float t = static_cast<float> (k) / static_cast<float> (c.points - 1);
            const float amp = 0.30f * H / static_cast<float> (1 + (i % 4)), cy = 0.5f * H + (static_cast<float> (i % 7) - 3.0f) * 0.04f * H;
            rows[static_cast<size_t> (k)] = cy + amp * std::sin (6.2832f * (t * static_cast<float> (2 + i % 5) + benchPhase_ * 0.1f * static_cast<float> (1 + i % 3))) * (0.6f + 0.4f * std::sin (13.0f * t + benchPhase_ + static_cast<float> (i)));
            rows2[static_cast<size_t> (k)] = rows[static_cast<size_t> (k)] + 6.0f + 4.0f * std::sin (9.0f * t + static_cast<float> (i));
        }
    };
    std::vector<int> firsts;
    auto drawCurves = [&] (bool glowSource, bool again)
    {
        for (int i = 0; i < c.curves; ++i)
        {
            if (again)
                sb.curveAt (firsts[static_cast<size_t> (i)], c.points, static_cast<int> (x0), static_cast<int> (W));
            else
            {
                build (i);
                const int first = sb.curve (rows.data(), c.points, static_cast<int> (x0), static_cast<int> (W));
                firsts.push_back (first);
            }
            sb.paintX (x0, x0 + W, rgba8 (0x2e, 0xe6, 0xf0, 255), rgba8 (0x6c, 0x7b, 0xff, 255), rgba8 (0xb4, 0x5c, 0xff, 255), rgba8 (0xff, 0x4f, 0xc3, 255));
            if (glowSource)
            {
                sb.style (1.0f, false);
                sb.stroke (std::max (c.half, 1.5f), 255);
            }
            else
            {
                if (c.glow == 1)
                {
                    sb.style (8.0f, false);
                    sb.stroke (3.0f, 60);
                }
                sb.style (c.soft, false);
                sb.stroke (c.half, 255);
            }
        }
        sb.paintOff();
        sb.style (1.0f, false);
    };
    for (int i = 0; i < c.bands; ++i)
    {
        build (i);
        sb.paintY (0.0f, H, rgba8 (0x2e, 0xe6, 0xf0, 255), rgba8 (0x6c, 0x7b, 0xff, 255), rgba8 (0xb4, 0x5c, 0xff, 255), rgba8 (0xff, 0x4f, 0xc3, 255));
        sb.band (rows.data(), rows2.data(), c.points, static_cast<int> (x0), static_cast<int> (W), 140);
        sb.paintOff();
    }
    if (c.glow == 2 && c.curves > 0)
    {
        sb.glowBegin (4);
        drawCurves (true, false);
        sb.glowEnd (1.6f, 1.0f);
        drawCurves (false, true);
    }
    else
        drawCurves (false, false);
    for (int t = 0; t < c.text; ++t)
        sb.text (12.0f + static_cast<float> ((t * 71) % std::max (1, w_ - 200)), 30.0f + static_cast<float> ((t * 29) % std::max (1, h_ - 40)), 14.0f + static_cast<float> (t % 5) * 4.0f, "Wavetable Position 1.25 Hz", rgba8 (0xe6, 0xe6, 0xf2, 230));
}
} // namespace gpuhelper
#endif

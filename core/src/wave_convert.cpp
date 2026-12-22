// SynthyBoy - core: conversions between wavetable frames and LFO shapes (see wave_convert.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "synthyboy/wave_convert.h"

#include <algorithm>
#include <cmath>
#include <queue>

#include "synthyboy/shapes/shape.h"
#include "synthyboy/user_content.h"

namespace synthyboy::convert
{
bool frameToLfoShape (const wtedit::Frame& frame, int lfo, ContentLfoShape& out, float tolerance, int maxPoints, float* error)
{
    if (maxPoints < 2)
        return false;
    maxPoints = std::min (maxPoints, kMaxLfoShapePoints);
    constexpr int n = static_cast<int> (wtedit::kWaveformSize);
    float peak = 1.0f;
    for (size_t i = 0; i < wtedit::kWaveformSize; ++i)
        peak = std::max (peak, std::fabs (frame[i]));
    std::vector<float> y (static_cast<size_t> (n) + 1);
    for (int i = 0; i < n; ++i)
        y[static_cast<size_t> (i)] = std::isfinite (frame[static_cast<size_t> (i)]) ? 0.5f + 0.5f * frame[static_cast<size_t> (i)] / peak : 0.5f;
    y[static_cast<size_t> (n)] = y[0]; // the cycle closes on its first sample

    struct Segment
    {
        float err;
        int lo, hi, at;
        bool operator< (const Segment& other) const noexcept { return err < other.err; }
    };
    const auto worst = [&y] (int lo, int hi) -> Segment
    {
        Segment s { 0.0f, lo, hi, lo };
        for (int i = lo + 1; i < hi; ++i)
        {
            const float t = static_cast<float> (i - lo) / static_cast<float> (hi - lo);
            const float d = std::fabs (y[static_cast<size_t> (i)] - (y[static_cast<size_t> (lo)] + t * (y[static_cast<size_t> (hi)] - y[static_cast<size_t> (lo)])));
            if (d > s.err)
            {
                s.err = d;
                s.at = i;
            }
        }
        return s;
    };
    std::vector<int> keep { 0, n };
    std::priority_queue<Segment> queue;
    queue.push (worst (0, n));
    float reached = 0.0f;
    while (! queue.empty())
    {
        const Segment top = queue.top();
        queue.pop();
        if (top.err <= tolerance || top.at <= top.lo || top.at >= top.hi || static_cast<int> (keep.size()) >= maxPoints)
        {
            reached = std::max (reached, top.err);
            continue; // indivisible or at/below tolerance (cannot loop or insert duplicate x on tolerance <= 0)
        }
        keep.push_back (top.at);
        queue.push (worst (top.lo, top.at));
        queue.push (worst (top.at, top.hi));
    }
    while (! queue.empty()) // the rest that stayed above the budget
    {
        reached = std::max (reached, queue.top().err);
        queue.pop();
    }
    std::sort (keep.begin(), keep.end());
    ContentLfoShape shape;
    shape.lfo = lfo;
    shape.smooth = false;
    shape.loopPoint = -1;
    shape.name = "Wavetable frame";
    for (const int i : keep)
        shape.points.emplace_back (static_cast<float> (i) / static_cast<float> (n), y[static_cast<size_t> (i)], 0.0f);
    out = std::move(shape);
    if (error != nullptr)
        *error = reached;
    return true;
}

void lfoShapeToFrame (const ContentLfoShape& shape, wtedit::Frame& out)
{
    shapes::ShapeData d;
    d.numPoints = std::min<size_t> (shape.points.size(), shapes::ShapeData::kMaxPoints);
    for (size_t i = 0; i < d.numPoints; ++i)
    {
        d.points[i].x = shape.points[i].x;
        d.points[i].y = shape.points[i].y;
        d.points[i].curve = shape.points[i].power;
        d.points[i].smooth = shape.smooth;
    }
    d.sanitize();
    for (size_t i = 0; i < wtedit::kWaveformSize; ++i)
        out[i] = std::clamp (2.0f * d.evaluate (static_cast<float> (i) / static_cast<float> (wtedit::kWaveformSize)) - 1.0f, -1.0f, 1.0f);
}
} // namespace synthyboy::convert

// SynthyBoy - core: the shape of an LFO of the engine as the voice plays it (see lfo_display.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "synthyboy/lfo_display.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "synthyboy/content_state.h"
#include "synthyboy/params.h"
#include "synthyboy/readout.h"
#include "env_lfo/lfo_eval.h"
#include "voice/param_index.h"

namespace synthyboy
{
namespace
{
constexpr int kSubSteps = 4;       // smoothing: steps per output point
constexpr int kCycles = 3;         // smoothing: cycles run until the filter has settled

const ContentLfoShape* customShape (const StateContent* content, int lfo)
{
    if (content != nullptr)
        for (const auto& shape : content->lfoShapes)
            if (shape.lfo == lfo && shape.points.size() >= 2)
                return &shape;
    return nullptr;
}
}

std::optional<LfoDisplay::PointSources> LfoDisplay::pointSources (const LiveValues* live, const StateContent* content, int lfo) noexcept
{
    static_assert (kNumModSources <= LiveValues::kMaxSources);
    static_assert (kNumModSources + 1 == synth::kNumSourceIds);
    if (live == nullptr)
        return std::nullopt;
    const auto* shape = customShape (content, lfo);
    const auto modulated = [] (const ContentModRef& ref) { return ref.present && ref.amount != 0.0f; };
    if (shape == nullptr || std::none_of (shape->points.begin(), shape->points.end(), [&] (const ContentPoint& p)
        { return modulated (p.modX) || modulated (p.modY) || modulated (p.modCurve); }))
        return std::nullopt;

    PointSources result{};
    const auto* sources = modSourceTable();
    for (int i = 0; i < kNumModSources; ++i)
    {
        const float value = live->source[i];
        if (std::isfinite (value))
            result[i + 1] = sources[i].signedReadout ? 0.5f + 0.5f * value : value;
    }
    return result;
}

float LfoDisplay::cursorX (float readout) noexcept
{
    if (!(readout >= 0.0f))
        return -1.0f;
    return std::min (readout, 1.0f);
}

bool LfoDisplay::compute (const ParamValues& values, const StateContent* content, const Request& r, float* out, int n) noexcept
{
    if (out == nullptr || n < 2)
        return false;
    std::fill (out, out + n, 0.0f);
    if (r.lfo < 1 || r.lfo > 10)
        return false;
    const int l = r.lfo - 1;
    const synth::LfoIdx& li = synth::paramIndex().lfo[l];
    if (li.shape < 0 || li.sync < 0 || li.syncType < 0 || li.phase < 0)
        return false;
    const ParamInfo* table = paramTable();
    auto P = [&] (int i, float fallback = 0.0f)
    {
        if (i < 0)
            return fallback;
        const float x = values.plain[i];
        return std::isfinite (x) ? std::clamp (x, table[i].min, table[i].max) : table[i].def;
    };
    const int shape = static_cast<int> (P (li.shape) + 0.5f);
    const int sync = static_cast<int> (P (li.sync) + 0.5f);
    const int syncType = std::clamp (static_cast<int> (P (li.syncType) + 0.5f), 0, 5);
    const float knob = P (li.phase) * (1.0f / 360.0f);
    const float stereo = P (li.stereo) * (1.0f / 720.0f);
    const float swing = li.swing >= 0 ? synth::clamp01 (P (li.swing) * 0.01f) : 0.0f;
    const int dir = static_cast<int> (P (li.direction) + 0.5f);
    const bool smooth = P (li.smooth) >= 0.5f;
    const float half = 0.2f * P (li.smoothTime) * 0.001f;
    const double bpm = (std::isfinite (r.bpm) && r.bpm >= 1.0) ? r.bpm : 120.0;
    const float rate = synth::lfoRateHz (sync, P (li.rate), static_cast<int> (P (li.division) + 0.5f), bpm, 440.0f, 60.0f, P (li.keyTranspose), P (li.keyTune));

    synth::CompiledShape custom;
    const auto* authored = shape == kCustomShape ? customShape (content, r.lfo) : nullptr;
    if (authored != nullptr)
        synth::ContentHub::compileLfoShape (*authored, custom);
    const bool haveCustom = authored != nullptr;
    shapes::ShapeData scratch;
    const bool wrap = syncType <= 1;

    // the position the shape is read at for the time x (cycles since the start of the note), by the sync type (the engine's LfoCore::position)
    auto positionAt = [&] (float x)
    {
        switch (syncType)
        {
            case 2: return std::min (x + knob, 1.0f);
            case 3: case 4: case 5: return std::min (x, 1.0f);
            default: return x + knob;
        }
    };
    auto laneAt = [&] (float x) noexcept // -1 .. 1
    {
        const float u = synth::lfoEnvelopeHoldPosition (positionAt (x), syncType, haveCustom ? &custom : nullptr) + stereo;
        const float v = 2.0f * synth::lfoShapeAt (shape, u, wrap, swing, dir, haveCustom ? &custom : nullptr, r.sources, scratch, 0u) - 1.0f;
        return std::isfinite (v) ? v : 0.0f;
    };

    // the smoothing runs in time: the picture of it needs the rate. In the key follow sync (4) the rate is the note's (the engine computes it per voice from the key), so there is no rate the picture could be drawn at:
    // it shows the SHAPE (the picture used to apply the smoothing at the rate of a made-up note, which rounded a cycle of a few ms into a small shifted wave at 45 % of the height)
    const bool filtered = smooth && half >= 0.0002f && std::isfinite (rate) && rate > 0.0f && sync != 4;
    if (! filtered)
    {
        const float invN = 1.0f / static_cast<float> (n - 1);
        for (int i = 0; i < n; ++i)
            out[i] = laneAt (static_cast<float> (i) * invN);
        return true;
    }
    // the one pole smoothing in time: steps of dt = 1 / (rate * steps per cycle), cycles run one after the other (the free types), the last one is shown
    const int stepsPerCycle = kSubSteps * (n - 1);
    const float invSteps = 1.0f / static_cast<float> (stepsPerCycle);
    const float dt = invSteps / rate;
    const float k = 1.0f - std::exp2 (-dt / half);
    const int cycles = wrap ? kCycles : 1;
    float state = 0.0f;
    float prevY = 0.0f;
    int outIdx = 0;
    for (int c = 0; c < cycles; ++c)
        for (int s = 0; s <= stepsPerCycle; ++s)
        {
            if (s == stepsPerCycle && c + 1 < cycles)
                break; // the first step of the next cycle is this position
            const float x = static_cast<float> (s) * invSteps;
            const float target = laneAt (x);
            state += (target - state) * k; // the voice's first period already moves towards the shape
            prevY = state;
            if (c == cycles - 1 && s % kSubSteps == 0 && outIdx < n)
                out[outIdx++] = prevY;
        }
    while (outIdx < n)
        out[outIdx++] = prevY;
    return true;
}
} // namespace synthyboy

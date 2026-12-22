// SynthyBoy - engine: the `content` of the state that the voice reads (custom LFO shapes with point modulation, per slot modulation curves) (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "synthyboy/content_state.h"
#include "synthyboy/modulation.h"
#include "synthyboy/shapes/shape.h"

namespace synthyboy
{
namespace synth
{
struct PointMod
{
    int source = 0;      // choice value of the modulation source (0 = none)
    float amount = 0.0f; // -1 .. 1
};

struct CompiledPoint
{
    shapes::Point point;
    PointMod x, y, curve;
};

struct CompiledShape
{
    bool present = false, anyMod = false;
    float envelopeEndPhase = 1.0f;
    int num = 0;
    std::array<CompiledPoint, shapes::ShapeData::kMaxPoints> points {};
    shapes::ShapeData fixed; // the shape without the modulation
};

struct CompiledModCurve
{
    bool present = false;
    int num = 0;
    std::array<float, 2048> table {};
};

/** The imported velocity curve is indexed by MIDI velocity / 128, with full velocity at its endpoint.
    Zone selection, SFZ gain and oscillator velocity modulation read the same quantized curve output. */
inline float classicVelocity (float velocity, const CompiledModCurve* curve) noexcept
{
    const float x = velocity >= 1.0f ? 1.0f : velocity * (127.0f / 128.0f);
    const float y = curve != nullptr && curve->present ? shapes::ShapeData::evaluateTable (curve->table.data(), curve->table.size(), x) : x;
    return static_cast<float> (std::clamp (static_cast<int> (y * 127.0f + 0.5f), 1, 127)) * (1.0f / 127.0f);
}

inline double computeSequencerStepBeats (float normRate, bool dotted) noexcept
{
    const int k = std::clamp (static_cast<int> (std::llround (9.0 * static_cast<double> (normRate) + 0.5)), 0, 9);
    const double beats = 4.0 * std::exp2 (1 - k);
    return dotted ? beats * 0.75 : beats;
}

inline double computeSequencerFreeHz (float normRate) noexcept
{
    return std::pow (10.0, 2.0 * std::clamp (static_cast<double> (normRate), 0.0, 1.0));
}

struct CompiledArp
{
    bool enabled = false;
    int mode = 0;
    bool beatSync = true, dotted = false;
    float gatePercent = 100.0f, chancePercent = 100.0f;
    int transposeRange = 0, transposeShift = 12, transpose = 0;
    int keyZoneMin = 0, keyZoneMax = 127;
    int wrapRange = 0, wrapTranspose = 12, wrapPhantomNote = 60;
    bool wrapPhantom = false, stepChord = false;
    double stepBeats = 0.25, freeHz = 10.0;
    double regionEndBeats = 0.0;
    std::vector<ContentClipNote> pattern;
};

struct CompiledClip
{
    bool enabled = false;
    int playbackMode = 0, spanMode = 0;
    int root = 60, transpose = 0;
    bool beatSync = true, noteGate = true;
    double stepBeats = 0.25, freeHz = 10.0;
    double regionEndBeats = 0.0;
    std::vector<ContentClipNote> notes;
};

/** What the audio thread reads: built on the message thread, never changed after it was published. */
struct VoiceContent
{
    std::array<CompiledShape, 10> lfo {};
    std::array<CompiledModCurve, 64> modCurve {};
    std::array<std::unique_ptr<CompiledModCurve>, 64> auxCurve {};
    CompiledModCurve velocityCurve, noteCurve;   // content.curves.velocity / .note (the curves the sources `velocity` and `note` read through); absent = identity
    CompiledArp arp;
    CompiledClip clip;
};

/** A serialized publisher and one audio consumer exchange ownership of three slots.
    The audio consumer keeps its slot until it acquires a newer snapshot. */
class ContentHub
{
public:
    struct Snapshot
    {
        const VoiceContent* content = nullptr;
        uint64_t generation = 0;
    };

    void publish (const StateContent& c)
    {
        auto o = std::make_unique<VoiceContent>();
        for (const auto& s : c.lfoShapes)
        {
            if (s.lfo < 1 || s.lfo > 10 || s.points.size() < 2)
                continue;
            compileLfoShape (s, o->lfo[static_cast<size_t> (s.lfo - 1)]);
        }
        auto compileCurve = [] (const std::vector<ContentPoint>& pts, CompiledModCurve& d)
        {
            if (pts.size() < 2)
                return;
            d.present = true;
            shapes::ShapeData sd;
            sd.numPoints = std::min<size_t> (pts.size(), shapes::ShapeData::kMaxPoints);
            for (size_t i = 0; i < sd.numPoints; ++i)
            {
                sd.points[i].x = pts[i].x;
                sd.points[i].y = pts[i].y;
                sd.points[i].curve = pts[i].power;
            }
            sd.sanitize();
            sd.bake (d.table.data(), d.table.size());
        };
        for (const auto& m : c.modCurves)
            if (m.slot >= 1 && m.slot <= 64)
            {
                const auto slot = static_cast<size_t> (m.slot - 1);
                compileCurve (m.points, o->modCurve[slot]);
                if (!m.auxPoints.empty())
                {
                    o->auxCurve[slot] = std::make_unique<CompiledModCurve>();
                    compileCurve (m.auxPoints, *o->auxCurve[slot]);
                }
            }
        compileCurve (c.velocityCurve, o->velocityCurve);
        compileCurve (c.noteCurve, o->noteCurve);

        {
            const auto& a = c.arp;
            CompiledArp& ca = o->arp;
            ca.enabled = a.enabled;
            ca.mode = a.mode;
            ca.beatSync = a.beatSync;
            ca.dotted = a.dotted;
            ca.gatePercent = a.gatePercent;
            ca.chancePercent = a.chancePercent;
            ca.transposeRange = a.transposeRange;
            ca.transposeShift = a.transposeShift;
            ca.transpose = a.transpose;
            ca.keyZoneMin = a.keyZoneMin;
            ca.keyZoneMax = a.keyZoneMax;
            ca.wrapRange = a.wrapRange;
            ca.wrapTranspose = a.wrapTranspose;
            ca.wrapPhantom = a.wrapPhantom;
            ca.wrapPhantomNote = a.wrapPhantomNote;
            ca.stepChord = a.stepChord;
            ca.stepBeats = computeSequencerStepBeats (a.rate, a.dotted);
            ca.freeHz = computeSequencerFreeHz (a.rate);
            ca.pattern = a.pattern;
            if (a.regionEndBeats > 0.0f)
                ca.regionEndBeats = static_cast<double> (a.regionEndBeats);
            else if (! a.pattern.empty())
            {
                double maxBeat = 0.0;
                for (const auto& n : a.pattern)
                    maxBeat = std::max (maxBeat, static_cast<double> (n.beat) + ca.stepBeats);
                ca.regionEndBeats = std::max (ca.stepBeats, maxBeat);
            }
        }
        {
            const auto& cl = c.clip;
            CompiledClip& cc = o->clip;
            cc.enabled = cl.enabled;
            cc.playbackMode = cl.playbackMode;
            cc.spanMode = cl.spanMode;
            cc.root = cl.root;
            cc.transpose = cl.transpose;
            cc.beatSync = cl.beatSync;
            cc.noteGate = cl.noteGate;
            cc.stepBeats = computeSequencerStepBeats (cl.rate, false);
            cc.freeHz = computeSequencerFreeHz (cl.rate);
            cc.notes = cl.notes;
            if (cl.regionEndBeats > 0.0f)
                cc.regionEndBeats = static_cast<double> (cl.regionEndBeats);
            else if (! cl.notes.empty())
            {
                double maxBeat = 0.0;
                for (const auto& n : cl.notes)
                    maxBeat = std::max (maxBeat, static_cast<double> (n.beat + n.length));
                cc.regionEndBeats = std::max (0.25, maxBeat);
            }
        }

        std::lock_guard<std::mutex> lock (publishMutex);
        slots[writerSlot] = { std::move (o), ++publishedGeneration };
        writerSlot = exchangeSlot.exchange (writerSlot | kReady, std::memory_order_acq_rel) & kSlotMask;
        slots[writerSlot] = {}; // Reclaim the replaced snapshot only on the publisher.
    }

    /** One custom LFO shape of the content as the voice reads it (also used by the LFO display). */
    static void compileLfoShape (const ContentLfoShape& s, CompiledShape& d)
    {
        d = CompiledShape();
        d.present = true;
        d.envelopeEndPhase = s.envelopeEndPhase;
        d.num = static_cast<int> (std::min<size_t> (s.points.size(), shapes::ShapeData::kMaxPoints));
        for (int i = 0; i < d.num; ++i)
        {
            const ContentPoint& p = s.points[static_cast<size_t> (i)];
            CompiledPoint& q = d.points[static_cast<size_t> (i)];
            q.point.x = p.x;
            q.point.y = p.y;
            q.point.curve = p.power;
            q.point.smooth = s.smooth;
            q.x = resolve (p.modX);
            q.y = resolve (p.modY);
            q.curve = resolve (p.modCurve);
            d.anyMod = d.anyMod || q.x.source != 0 || q.y.source != 0 || q.curve.source != 0;
        }
        d.fixed.numPoints = static_cast<size_t> (d.num);
        for (int i = 0; i < d.num; ++i)
            d.fixed.points[static_cast<size_t> (i)] = d.points[static_cast<size_t> (i)].point;
        d.fixed.sanitize();
    }

    /** Audio thread only. The relaxed load checks for work. The exchange acquires the
        published snapshot and releases the previously held slot to the publisher. */
    Snapshot acquire() noexcept
    {
        if ((exchangeSlot.load (std::memory_order_relaxed) & kReady) != 0)
            readerSlot = exchangeSlot.exchange (readerSlot, std::memory_order_acq_rel) & kSlotMask;
        const auto& slot = slots[readerSlot];
        return { slot.content.get(), slot.generation };
    }

private:
    static PointMod resolve (const ContentModRef& r)
    {
        PointMod m;
        if (!r.present)
            return m;
        for (size_t i = 0; i < modSourceCount(); ++i)
            if (r.source == modSourceTable()[i].key)
            {
                m.source = static_cast<int> (i + 1);
                m.amount = std::clamp (r.amount, -1.0f, 1.0f);
                break;
            }
        return m;
    }

    struct Slot
    {
        std::unique_ptr<const VoiceContent> content;
        uint64_t generation = 0;
    };

    static constexpr unsigned kSlotMask = 3;
    static constexpr unsigned kReady = 4;
    static_assert (std::atomic<unsigned>::is_always_lock_free);

    std::array<Slot, 3> slots;
    alignas(64) std::atomic<unsigned> exchangeSlot { 1 };
    alignas(64) unsigned readerSlot = 0;
    alignas(64) std::mutex publishMutex;
    unsigned writerSlot = 2;
    uint64_t publishedGeneration = 0;
};
} // namespace synth
} // namespace synthyboy

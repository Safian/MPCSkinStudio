// SynthyBoy - engine: the effect racks and the instance pool.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include "fx_chain.h"
#include "../dsp/section_timing.h"
#include "../dsp/peak.h"
#include "fx_dsp.h"

#include <algorithm>

#include <cstdarg>
#include <cstdio>

namespace synthyboy
{
namespace synth
{
namespace
{
int K (const char* fmt, ...)
{
    char key[96];
    va_list ap;
    va_start (ap, fmt);
    std::vsnprintf (key, sizeof key, fmt, ap);
    va_end (ap);
    return findParamIndex (hashKey (key));
}

FxIndex build()
{
    FxIndex f {};
    for (int i = 0; i < 16; ++i)
        f.order[i] = K ("fx.order.%d", i + 1);
    static const char* const prefixes[16] = { "chorus", "compressor", "delay", "distortion", "eq", "fxfilter", "flanger", "phaser", "reverb", "hyperdim", "utility",
                                              "bode", "convolve", "splitter_lh", "splitter_lmh", "splitter_ms" };
    for (int i = 0; i < 16; ++i)
    {
        f.rack[i] = K ("%s.rack", prefixes[i]);
        f.on[i] = K ("%s.on", prefixes[i]);
        f.level[i] = K ("%s.level", prefixes[i]);
    }
    f.classicCutoffDepth = K ("filter.classic_cutoff_depth");
    f.filterCutoff = K ("fxfilter.cutoff");
    f.classicLimit = K ("compressor.classic_limit");
    const auto& dist = fxTypeDescriptor (kFxTypeDistortion);
    const int curve = K ("distortion.classic_curve"), classicMix = K ("distortion.classic_mix"), type = K ("distortion.type");
    for (int k = 0; k < dist.count; ++k)
    {
        if (dist.source[k] == type) f.distTypeSlot = k;
        if (dist.source[k] == curve) f.distCurveSlot = k;
        if (dist.source[k] == classicMix) f.distClassicMixSlot = k;
    }
    f.reverbType = K ("reverb.type");
    f.reverbHighShelf = K ("reverb.high_shelf_gain");
    f.reverbPreHighCut = K ("reverb.pre_high_cut");
    f.reverbPreLowCut = K ("reverb.pre_low_cut");
    const ParamInfo* const table = paramTable();
    f.routeOctaves.assign (paramCount(), 0.0f);
    for (size_t i = 0; i < f.routeOctaves.size(); ++i)
        f.routeOctaves[i] = classicRouteOctaves (table[i].key);
    f.lhFreq = K ("splitter_lh.freq"); f.lhLow = K ("splitter_lh.low_bypass"); f.lhHigh = K ("splitter_lh.high_bypass");
    f.lmhFreqLow = K ("splitter_lmh.freq_low"); f.lmhFreqHigh = K ("splitter_lmh.freq_high"); f.lmhLow = K ("splitter_lmh.low_bypass");
    f.lmhMid = K ("splitter_lmh.mid_bypass"); f.lmhHigh = K ("splitter_lmh.high_bypass"); f.msMid = K ("splitter_ms.mid_bypass"); f.msSide = K ("splitter_ms.side_bypass");
    return f;
}

bool finiteBlock (const float* l, const float* r, int n) noexcept
{
    int i = 0;
#if SB_PEAK_NEON
    if (n >= 4)
    {
        const uint32x4_t expMask = vdupq_n_u32 (0x7f800000u);
        uint32x4_t bad = vdupq_n_u32 (0u);
        for (; i + 4 <= n; i += 4)
        {
            const uint32x4_t el = vandq_u32 (vreinterpretq_u32_f32 (vld1q_f32 (l + i)), expMask);
            const uint32x4_t er = vandq_u32 (vreinterpretq_u32_f32 (vld1q_f32 (r + i)), expMask);
            bad = vorrq_u32 (bad, vorrq_u32 (vceqq_u32 (el, expMask), vceqq_u32 (er, expMask)));
        }
        const uint32x2_t any = vorr_u32 (vget_low_u32 (bad), vget_high_u32 (bad));
        if ((vget_lane_u32 (any, 0) | vget_lane_u32 (any, 1)) != 0u)
            return false;
    }
#endif
    for (; i < n; ++i)
    {
        uint32_t ul, ur;
        std::memcpy (&ul, l + i, 4);
        std::memcpy (&ur, r + i, 4);
        if ((ul & 0x7f800000u) == 0x7f800000u || (ur & 0x7f800000u) == 0x7f800000u)
            return false;
    }
    return true;
}
} // namespace

const FxIndex& fxIndex() noexcept
{
    static const FxIndex index = build();
    return index;
}

// ---------------------------------------------------------------------------------------------------------------------------------- pool
FxPool::~FxPool()
{
    for (auto& s : slots)
    {
        delete s.pending.exchange (nullptr);
        for (auto& g : s.grave)
            delete g.exchange (nullptr);
        if (s.from != nullptr && s.from != s.cur)
            delete s.from;
        delete s.cur;
    }
}

void FxPool::prepare (double sampleRate, const int* types)
{
    sr = sampleRate;
    for (int i = 0; i < kSlots; ++i)
    {
        Slot& s = slots[static_cast<size_t> (i)];
        // the modules are rebuilt for the new rate: the old ones go
        delete s.pending.exchange (nullptr);
        for (auto& g : s.grave)
            delete g.exchange (nullptr);
        if (s.from != nullptr && s.from != s.cur)
            delete s.from;
        delete s.cur;
        s.cur = s.running = s.from = nullptr;
        s.delayedDry = false;
        s.fading = false;
        s.curType = 0;
        const int t = std::clamp (types[i], 0, kNumFxInstanceTypes - 1);
        {
            std::lock_guard<std::mutex> lock (typeMutex);
            s.typeSeen = 0;
            s.handedOver = false;
        }
        prepared.store (true);
        if (t > 0)
            typeChanged (i, t);
    }
    prepared.store (true);
}

void FxPool::collect (int slot) noexcept
{
    Slot& s = slots[static_cast<size_t> (slot)];
    for (auto& g : s.grave)
        delete g.exchange (nullptr);
}

void FxPool::retire (Slot& s, FxModule* m) noexcept
{
    if (m == nullptr)
        return;
    for (auto& g : s.grave)
    {
        FxModule* expected = nullptr;
        if (g.compare_exchange_strong (expected, m))
            return;
    }
    // the graveyard is full: the module is leaked rather than freed on the audio thread
}

void FxPool::typeChanged (int slot, int type)
{
    if (slot < 0 || slot >= kSlots)
        return;
    Slot& s = slots[static_cast<size_t> (slot)];
    collect (slot);
    type = std::clamp (type, 0, kNumFxInstanceTypes - 1);
    std::lock_guard<std::mutex> lock (typeMutex);
    // `handedOver` replaces the old `s.pending.load() != nullptr || s.cur != nullptr`: `cur` is the audio thread's (FxChain::configureSlot writes it), reading it here was a data race
    if (type == s.typeSeen && (type == 0 || s.handedOver))
        return;
    s.typeSeen = type;
    s.handedOver = false;
    if (!prepared.load())
        return;
    std::unique_ptr<FxModule> m;
    if (type > 0)
    {
        m = makeFxModule (type - 1);
        if (m != nullptr)
        {
            m->prepare (sr);
            m->setSampleRate (sr);
            m->typeKey = type;
        }
    }
    s.handedOver = m != nullptr;
    FxModule* old = s.pending.exchange (m.release(), std::memory_order_acq_rel);
    delete old;
}

void FxPool::resetAll() noexcept
{
    for (auto& s : slots)
    {
        if (s.cur != nullptr)
            s.cur->reset();
        if (s.from != nullptr && s.from != s.cur)
            retire (s, s.from); // do not leak an outgoing crossfade module on reset/silence
        s.delayedDry = false;
        s.fading = false;
        s.from = nullptr;
        s.running = nullptr;
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------- chain
FxChain::FxChain() = default;
FxChain::~FxChain() = default;

void FxChain::prepare (double sampleRate, int maxBlk)
{
    sr = sampleRate;
    maxBlock = maxBlk;
    for (int m = 0; m < kNumFxModules; ++m)
    {
        inst[m] = makeFxModule (m);
        inst[m]->prepare (sr);
        inst[m]->setSampleRate (sr);
    }
    splitLh.prepare (sr, std::max (maxBlk, kControlPeriod));
    splitLmh.prepare (sr, std::max (maxBlk, kControlPeriod));
    splitMs.prepare (sr, std::max (maxBlk, kControlPeriod));
    vbase.assign (paramCount(), 0.0f);
    for (auto& m : meter) m.prepare (sr);
    for (auto& m : slotMeter) m.prepare (sr);
    for (auto& d : dlLh) d.prepare();
    for (auto& d : dlLmh) d.prepare();
    for (auto& d : dlMs) d.prepare();
    reset();
}

void FxChain::reset() noexcept
{
    for (auto& m : inst)
        if (m != nullptr)
            m->reset();
    splitLh.reset();
    splitLmh.reset();
    splitMs.reset();
    for (auto& d : dlLh) { d.set (0); d.clear(); }
    for (auto& d : dlLmh) { d.set (0); d.clear(); }
    for (auto& d : dlMs) { d.set (0); d.clear(); }
    for (int i = 0; i < 7; ++i) bandMuted[i] = prevBandMuted[i] = false;
    idleSettled = 0;
    for (int& a : awakeBehind) a = 0;
    quietRun = 0;
    asleepNow = false;
    derivedSettled = 0;
    derivedKeyValid = false;
    latencyKeyValid = false;
    for (int i = 0; i < 16; ++i)
    {
        levelGain[i] = levelGainPrev[i] = 1.0f;
        prevOn[i] = false;
        fadeIn[i] = false;
        fadeOut[i] = false;
        fadeOutPos[i] = fadeOutLen[i] = fadeOutRack[i] = 0;
        bypassed[i] = makeupSeen[i] = false;
        makeupNow[i] = makeupPrev[i] = 1.0f;
    }
    for (int r = 0; r < 10; ++r)
    {
        plan[r].count = pendingPlan[r].count = 0;
        planValid[r] = false;
        reorderState[r] = reorderPos[r] = reorderLen[r] = 0;
    }
    for (int s = 0; s < FxPool::kSlots; ++s)
    {
        slotBypassed[s] = slotMakeupSeen[s] = false;
        slotMakeupNow[s] = slotMakeupPrev[s] = 1.0f;
        slotMeter[s].reset();
    }
    for (auto& m : meter)
        m.reset();
    for (auto& m : inst)
        if (m != nullptr)
            m->clearLevel();
    if (pool != nullptr && rackId == 0)
        pool->resetAll();
}

bool FxChain::slotRuns (int s) const noexcept
{
    const FxPool::Slot& sl = pool->slot (s);
    return sl.running != nullptr;
}

void FxChain::configureSlot (int s, const float* base, const float* delta, const FxFrame& frame, uint32_t fxMask) noexcept
{
    FxPool::Slot& sl = pool->slot (s);
    const FxInstanceKeys& keys = fxInstanceKeys (s);
    const int typeKey = std::clamp (static_cast<int> (base[keys.type] + 0.5f), 0, kNumFxInstanceTypes - 1);
    slotType[s] = typeKey;
    slotOn[s] = base[keys.on] >= 0.5f;
    slotRack[s] = std::clamp (static_cast<int> (base[keys.rack] + 0.5f), 0, kNumPoolRacks - 1);
    slotOrder[s] = std::clamp (static_cast<int> (base[keys.order] + 0.5f), 0, kFxOrderMax);
    slotMine[s] = slotRack[s] == rackId;
    if (!slotMine[s])
    {
        slotBypassed[s] = false;
        return;
    }
    const auto& idx = fxIndex();
    const bool delayed = typeKey == kFxTypeDistortion && idx.distClassicMixSlot >= 0 && idx.distCurveSlot >= 0 && idx.distTypeSlot >= 0
                      && base[keys.p[idx.distClassicMixSlot]] >= 0.5f
                      && classicDistortionHasTransport (static_cast<int> (fxInstancePlain (typeKey, idx.distTypeSlot, base[keys.p[idx.distTypeSlot]]) + 0.5f),
                                                        static_cast<int> (fxInstancePlain (typeKey, idx.distCurveSlot, base[keys.p[idx.distCurveSlot]]) + 0.5f));
    if (delayed && !sl.delayedDry)
    {
        for (auto& side : sl.dryHistory) std::fill_n (side, ClassicSoftSaturation4x::kLatency, 0.0f);
        sl.dryPos = 0;
        sl.dryStarted = false;
    }
    sl.delayedDry = delayed;
    // a slot without a type that is not running, not fading, has nothing waiting to be taken over and has no makeup state: everything below would find nothing to do (no module to
    // take over, `want` and `prevRunning` both null, no bypass, the makeup state already at rest), so the atomic exchange and the rest are left out
    if (typeKey == 0 && sl.running == nullptr && !sl.fading && sl.pending.load (std::memory_order_acquire) == nullptr && (sl.cur == nullptr || sl.curType != typeKey)
        && !slotMakeupSeen[s] && slotMakeupNow[s] == 1.0f && slotMakeupPrev[s] == 1.0f)
    {
        slotBypassed[s] = false;
        return;
    }
    // the module the audio thread works with: take over a freshly created one
    FxModule* prevRunning = sl.running;
    if (FxModule* fresh = sl.pending.exchange (nullptr, std::memory_order_acq_rel))
    {
        const int t = fresh->typeKey;
        if (sl.cur != nullptr && sl.cur != prevRunning && sl.cur != sl.from)
            pool->retire (sl, sl.cur); // the old module was not sounding: it can go
        sl.cur = fresh;
        sl.curType = t;
        sl.running = nullptr;
    }
    const bool maskOk = typeKey > 0 && (fxMask & (1u << (typeKey - 1))) != 0 && (overSlots & (1u << s)) == 0; // (the FX budget bypasses an instance like the mask does)
    const bool shouldRun = slotOn[s] && maskOk && sl.cur != nullptr && sl.curType == typeKey;
    FxModule* want = shouldRun ? sl.cur : nullptr;
    if (want != prevRunning)
    {
        // linear 10 ms crossfade from the module that sounded (nullptr: the dry input) to the new one; a change within the previous fade drops the earlier outgoing module at once
        if (sl.fading && sl.from != nullptr && sl.from != prevRunning && sl.from != sl.cur)
            pool->retire (sl, sl.from);
        sl.from = prevRunning;
        sl.fading = true;
        sl.fadePos = 0;
        sl.fadeLen = std::max (1, static_cast<int> (sr * 0.01));
        if (want != nullptr)
        {
            want->reset();
            want->clearLevel();
        }
        sl.running = want;
    }
    // an effect of the slot that is on but bypassed by the mask leaves its loudness behind (Quality::fxMakeup)
    const bool bypass = frame.makeup && slotOn[s] && !maskOk && sl.cur != nullptr && sl.curType == typeKey && sl.cur->hasMakeup();
    slotBypassed[s] = bypass;
    if (sl.running != nullptr || bypass)
    {
        // The pool parameters normally add modulation in the normalized domain.
        const auto& index = fxIndex();
        const bool classicCutoff = typeKey == kFxTypeFilter && base[index.classicCutoffDepth] >= 0.5f;
        const FxTypeDescriptor& d = fxTypeDescriptor (typeKey);
        const ParamInfo* const ptbl = paramTable();
        const int levelKey = sl.cur != nullptr ? sl.cur->levelKey() : -1;
        int levelK = -1;
        float levelDval = 0.0f;
        int cutK[8];
        float cutD[8];
        int cutN = 0;
        int lowCutK = -1;
        float lowCutD = 0.0f;
        int shelfK = -1;
        float shelfD = 0.0f;
        for (int k = 0; k < d.count; ++k)
        {
            const int pk = keys.p[k];
            const float dval = delta != nullptr ? delta[pk] : 0.0f;
            if (levelKey >= 0 && d.source[k] == levelKey)
            {
                levelK = k;
                levelDval = dval;
            }
            if (dval != 0.0f && d.source[k] == index.reverbPreHighCut)
            {
                shelfK = k;
                shelfD = dval;
            }
            if (dval != 0.0f && d.source[k] == index.reverbPreLowCut)
            {
                lowCutK = k;
                lowCutD = dval;
            }
            if (dval != 0.0f && cutN < 8 && index.routeOctaves[static_cast<size_t> (d.source[k])] > 0.0f)
            {
                cutK[cutN] = k;
                cutD[cutN++] = dval;
            }
            if (classicCutoff && d.source[k] == index.filterCutoff && dval != 0.0f)
            {
                const auto& cutoff = ptbl[index.filterCutoff];
                const float hz = fxInstancePlain (typeKey, k, base[pk]);
                vbase[index.filterCutoff] = std::clamp (hz * semitonesToRatio (kClassicFilterCutoffSpan * dval), cutoff.min, cutoff.max);
                continue;
            }
            const float norm = clamp01 (dval == 0.0f ? base[pk] : modulatedValue (ptbl[static_cast<size_t> (pk)], destLawOf (static_cast<size_t> (pk)), base[pk], dval));
            vbase[static_cast<size_t> (d.source[k])] = fxInstancePlain (typeKey, k, norm);
        }
        // the cutoff-type destinations of an imported unit: the route moves them in octaves (classicRouteOctaves), not over the pool's normalized scale
        if (cutN > 0 && sl.cur->classicLevel (vbase.data()))
            for (int i = 0; i < cutN; ++i)
            {
                const size_t src = static_cast<size_t> (d.source[cutK[i]]);
                const float hz = fxInstancePlain (typeKey, cutK[i], base[keys.p[cutK[i]]]);
                vbase[src] = std::clamp (hz * std::exp2 (index.routeOctaves[src] * cutD[i]), ptbl[src].min, ptbl[src].max);
            }
        if (lowCutK >= 0 && sl.cur->classicLevel (vbase.data()))
        {
            const size_t src = static_cast<size_t> (d.source[lowCutK]);
            vbase[src] = classicReverbLowCut (vbase[static_cast<size_t> (index.reverbType)], fxInstancePlain (typeKey, lowCutK, base[keys.p[lowCutK]]), lowCutD);
        }
        // the High Cut route of an imported Hall or Vintage (FreqB) moves the damping shelf, the pre cut stays at its stored value
        const auto isShelfReverb = [] (float type) { return std::lround (type) == 2 || std::lround (type) == 3; };
        if (shelfK >= 0 && sl.cur->classicLevel (vbase.data()) && isShelfReverb (vbase[static_cast<size_t> (index.reverbType)]))
        {
            const size_t shelf = static_cast<size_t> (index.reverbHighShelf);
            vbase[shelf] = classicReverbHallShelf (vbase[shelf], shelfD);
            vbase[static_cast<size_t> (d.source[shelfK])] = fxInstancePlain (typeKey, shelfK, base[keys.p[shelfK]]);
        }
        // the Level knob of an imported unit: the route moves the source knob (gain (2 v)^2), not the dB value (classicLevelDb)
        if (levelK >= 0 && levelDval != 0.0f && sl.cur->classicLevel (vbase.data()))
            vbase[static_cast<size_t> (levelKey)] = classicLevelDb (fxInstancePlain (typeKey, levelK, base[keys.p[levelK]]), levelDval);
        if (typeKey == kFxTypeCompressor && index.classicLimit >= 0)
            vbase[static_cast<size_t> (index.classicLimit)] = base[index.classicLimit];
        if (sl.running != nullptr)
        {
            FxFrame f = frame;
            f.sampleRate = sr;
            sl.running->update (f, vbase.data(), nullptr);
        }
        else
        {
            slotMakeupPrev[s] = slotMakeupNow[s];
            slotMeter[s].endPeriod (frame.period);
            float g, pw, co;
            sl.cur->makeup (frame, vbase.data(), nullptr, slotMeter[s].desc(), g, pw, co);
            slotMakeupPow[s] = pw;
            slotMakeupCoh[s] = co;
            stepMakeup (g, slotMakeupSeen[s], slotMakeupPrev[s], slotMakeupNow[s], frame);
        }
    }
    if (!bypass)
    {
        slotMakeupSeen[s] = false;
        slotMakeupPrev[s] = slotMakeupNow[s] = 1.0f;
    }
}

void FxChain::stepMakeup (float target, bool& seen, float& prev, float& now, const FxFrame& frame) const noexcept
{
    target = std::clamp (target, 0.03f, 16.0f); // -30 .. +24 dB: a model that is far off must not silence or blow up the sound
    if (!seen)
    {
        prev = 1.0f; // the effect has just been bypassed (a preset load, a mask change): the gain comes in across one control period
        now = target;
        seen = true;
    }
    else if (frame.noSmoothing)
        prev = now = target;
    else
    {
        // 20 ms: a knob that moves the model's inputs, the build of an impulse that comes in late (the constant is made again only when the period or the rate changes)
        if (smoothPeriod != frame.period || smoothRate != sr)
        {
            smoothStep = 1.0f - std::exp (-static_cast<float> (frame.period) / (0.02f * static_cast<float> (sr)));
            smoothPeriod = frame.period;
            smoothRate = sr;
        }
        now += (target - now) * smoothStep;
    }
}

template <typename PlanT>
static bool plansReordered (const PlanT& prev, const PlanT& next) noexcept
{
    int prevPos[2][16];
    for (int p = 0; p < 2; ++p)
        for (int i = 0; i < 16; ++i)
            prevPos[p][i] = -1;
    for (int i = 0; i < prev.count; ++i)
        if (!prev.item[static_cast<size_t> (i)].bypass)
            prevPos[prev.item[static_cast<size_t> (i)].pool ? 1 : 0][prev.item[static_cast<size_t> (i)].index] = i;
    int lastSeen = -1;
    int shared = 0;
    for (int i = 0; i < next.count; ++i)
    {
        const auto& it = next.item[static_cast<size_t> (i)];
        if (it.bypass)
            continue;
        const int p = prevPos[it.pool ? 1 : 0][it.index];
        if (p < 0)
            continue;
        ++shared;
        if (p < lastSeen && shared >= 2)
            return true;
        lastSeen = p;
    }
    return false;
}

void FxChain::buildPlan (const float*) noexcept
{
    for (auto& p : pendingPlan)
        p.count = 0;
    auto add = [&] (int rack, bool isPool, int index, int key, bool bypass = false)
    {
        Plan& p = pendingPlan[static_cast<size_t> (rack)];
        if (p.count >= 32)
            return;
        Item it { isPool, index, key, bypass };
        int at = p.count;
        // stable insertion: ascending key; on a tie the module of instance 0 first, then the slots by number
        while (at > 0)
        {
            const Item& prev = p.item[static_cast<size_t> (at - 1)];
            const bool before = it.key < prev.key || (it.key == prev.key && !it.pool && prev.pool);
            if (!before)
                break;
            p.item[static_cast<size_t> (at)] = prev;
            --at;
        }
        p.item[static_cast<size_t> (at)] = it;
        ++p.count;
    };
    for (int pos = 0; pos < 16; ++pos)
    {
        const int m = order[pos];
        if (on[m])
            add (moduleRack[m], false, m, fxModuleSortKey (pos));
        else if (fadeOut[m])
            add (fadeOutRack[m], false, m, fxModuleSortKey (pos));
        else if (bypassed[m])
            add (moduleRack[m], false, m, fxModuleSortKey (pos), true); // the gain of the bypassed effect, at its place in the chain
    }
    if (pool != nullptr)
        for (int s = 0; s < FxPool::kSlots; ++s)
        {
            if (slotMine[s] && (pool->slot (s).running != nullptr || pool->slot (s).fading || pool->slot (s).delayedDry))
                add (slotRack[s], true, s, slotOrder[s]);
            else if (slotMine[s] && slotBypassed[s])
                add (slotRack[s], true, s, slotOrder[s], true);
        }
}

void FxChain::update (const float* base, const float* delta, const FxFrame& frame, uint32_t fxMask, bool inputsSame) noexcept
{
    SB_SECTION (sections::fxUpdate);
    if (inputsSame && idleSettled >= 2 && !active && (pool == nullptr || !pool->anyPending()))
    {
        configured = false; // nothing is on, nothing changed, and the bookkeeping below has already reached its fixed point
        return;
    }
    // The derivation below (the order, which modules are on and where, the makeup state of bypassed modules, the pool slots, the splitter settings, the plan of the racks, the latency
    // delays, the echo scan) is a function of the parameters, the modulation, the mask, the budget and a few fields of the frame, and of state that is quiet when nothing is bypassed,
    // no pool slot has a type and no splitter is on. After two periods in a row with the same inputs it has reached its fixed point (the level gains' previous value equals the current
    // one), and it is not redone: only the modules' own update () runs (it reads the song position, the last note and the note counter, which move every period).
    DerivedKey key;
    key.mask = fxMask;
    key.overModules = overModules;
    key.overSlots = overSlots;
    key.period = frame.period;
    key.makeup = frame.makeup;
    key.noSmoothing = frame.noSmoothing;
    key.distOs2 = frame.distOs2;
    key.rate = sr;
    const bool keySame = derivedKeyValid && key == derivedKey;
    if (inputsSame && keySame && derivedSettled >= 2 && !derivedBusy && (pool == nullptr || !pool->anyPending()))
    {
        FxFrame f = frame;
        f.sampleRate = sr;
        for (int m = 0; m < kNumFxModules; ++m)
            if (on[m])
                inst[m]->update (f, base, delta);
        // what the modules report is not part of the derivation (a latency can follow the content or the quality), so it is compared here: the engine derives the latency plan again only when it moved
        const bool latencyMoved = refreshLatencyKey();
        configured = latencyMoved || !latencyKeyOn;
        idleSettled = (inputsSame && !active) ? idleSettled + 1 : 0;
        return;
    }
    configured = true;
    const FxIndex& f = fxIndex();
    period = frame.period;
    active = false;
    // fx.order: a position holds one module; a repeated choice is repaired (the lowest free module takes the position)
    bool used[16] = {};
    for (int i = 0; i < 16; ++i)
    {
        int m = f.order[i] >= 0 ? std::clamp (static_cast<int> (base[f.order[i]] + 0.5f), 0, 15) : i;
        if (used[m])
        {
            m = 0;
            while (m < 16 && used[m])
                ++m;
        }
        used[std::min (m, 15)] = true;
        order[i] = std::min (m, 15);
    }
    bool maskedOut[16] = {}; // on in the preset, switched off by the mask
    for (int m = 0; m < 16; ++m)
    {
        const bool presetOn = f.on[m] >= 0 && base[f.on[m]] >= 0.5f;
        const bool allowed = (fxMask & (1u << m)) != 0 && (overModules & (1u << m)) == 0; // the mask, and the FX budget (fx_budget.h) that bypasses an instance the same way
        on[m] = presetOn && allowed;
        maskedOut[m] = presetOn && !allowed;
    }
    // the rack of every module (the splitters only sit in a bus: a band value clamps to Main) and who owns it: this chain, if the module sits in this rack, or
    // in the band of a splitter that is on and sits in this rack
    for (int m = 0; m < 16; ++m)
    {
        int r = f.rack[m] >= 0 ? std::clamp (static_cast<int> (base[f.rack[m]] + 0.5f), 0, 9) : 0;
        if (m >= 13 && r >= 3)
            r = 0;
        moduleRack[m] = r;
    }
    bool splitterHere[3] = {};
    for (int s = 0; s < 3; ++s)
        splitterHere[s] = on[13 + s] && moduleRack[13 + s] == rackId;
    for (int m = 0; m < 16; ++m)
    {
        const int r = moduleRack[m];
        bool mine = r == rackId;
        if (r >= 3)
            mine = (r <= 4 && splitterHere[0]) || (r >= 5 && r <= 7 && splitterHere[1]) || (r >= 8 && splitterHere[2]);
        on[m] = on[m] && mine;
        bypassed[m] = frame.makeup && m < kNumFxModules && maskedOut[m] && mine && inst[m]->hasMakeup();
        if (m >= 13)
        {
            levelGainPrev[m] = levelGain[m];
            if (f.level[m] >= 0)
            {
                // the power of ten is made again only when the dB value changed (the exact bits; a splitter that is off is looked at every period too)
                const float db = fxValue (base, delta, f.level[m]);
                if (!levelKeyValid[m] || std::memcmp (&db, &levelDbKey[m], 4) != 0)
                {
                    levelGainKey[m] = dbToGain (db);
                    levelDbKey[m] = db;
                    levelKeyValid[m] = true;
                }
                levelGain[m] = levelGainKey[m];
            }
            else
                levelGain[m] = 1.0f;
        }
        active = active || on[m];
    }
    // the effects that are on in the preset but bypassed by the mask leave their loudness behind as a gain (Quality::fxMakeup, fx_makeup.h)
    for (int m = 0; m < kNumFxModules; ++m)
    {
        makeupPrev[m] = makeupNow[m];
        if (bypassed[m])
        {
            meter[m].endPeriod (frame.period);
            float g, pw, co;
            inst[m]->makeup (frame, base, delta, meter[m].desc(), g, pw, co);
            makeupPow[m] = pw;
            makeupCoh[m] = co;
            stepMakeup (g, makeupSeen[m], makeupPrev[m], makeupNow[m], frame);
            active = true;
        }
        else
        {
            if (makeupSeen[m])
                meter[m].reset();
            makeupSeen[m] = false;
            makeupPrev[m] = makeupNow[m] = 1.0f;
        }
    }
    // modules: configure the ones that are on (a module that was off starts clean and fades in over one period; turning off fades out over 10 ms)
    FxFrame modFrame = frame;
    modFrame.sampleRate = sr;
    for (int m = 0; m < kNumFxModules; ++m)
    {
        if (on[m])
        {
            if (!prevOn[m] && !fadeOut[m])
            {
                inst[m]->reset();
                inst[m]->clearLevel();
                fadeIn[m] = true;
            }
            fadeOut[m] = false;
            fadeOutRack[m] = moduleRack[m];
            inst[m]->update (modFrame, base, delta);
        }
        else if (prevOn[m] && !frame.noSmoothing)
        {
            fadeOut[m] = true;
            fadeOutPos[m] = 0;
            fadeOutLen[m] = std::max (1, static_cast<int> (sr * 0.01));
            fadeIn[m] = false;
            inst[m]->update (modFrame, base, delta);
        }
        else if (fadeOut[m])
        {
            inst[m]->update (modFrame, base, delta);
        }
        if (fadeOut[m])
            active = true;
        prevOn[m] = on[m];
    }
    for (int m = 13; m < 16; ++m)
    {
        if (on[m])
        {
            fadeOut[m] = false;
            fadeOutRack[m] = moduleRack[m];
        }
        else if (prevOn[m] && !frame.noSmoothing)
        {
            fadeOut[m] = true;
            fadeOutPos[m] = 0;
            fadeOutLen[m] = std::max (1, static_cast<int> (sr * 0.01));
        }
        if (fadeOut[m])
            active = true;
        prevOn[m] = on[m];
    }
    // the pool
    if (pool != nullptr)
        for (int s = 0; s < FxPool::kSlots; ++s)
        {
            configureSlot (s, base, delta, frame, fxMask);
            if (slotMine[s] && (pool->slot (s).running != nullptr || pool->slot (s).fading || pool->slot (s).delayedDry || slotBypassed[s]))
                active = true;
        }
    if (on[13])
    {
        fx::SplitterLH::Params p;
        p.enabled = true;
        p.splitFreq = fxValue (base, delta, f.lhFreq);
        p.lowBypass = base[f.lhLow] >= 0.5f;
        p.highBypass = base[f.lhHigh] >= 0.5f;
        splitLh.setParams (p);
        prevBandMuted[0] = bandMuted[0]; prevBandMuted[1] = bandMuted[1];
        bandMuted[0] = p.lowBypass; bandMuted[1] = p.highBypass;
        if (prevBandMuted[0] && !bandMuted[0]) dlLh[0].clear();
        if (prevBandMuted[1] && !bandMuted[1]) dlLh[1].clear();
    }
    else
        bandMuted[0] = bandMuted[1] = prevBandMuted[0] = prevBandMuted[1] = false;
    if (on[14])
    {
        fx::SplitterLMH::Params p;
        p.enabled = true;
        p.splitFreq1 = fxValue (base, delta, f.lmhFreqLow);
        p.splitFreq2 = fxValue (base, delta, f.lmhFreqHigh);
        p.lowBypass = base[f.lmhLow] >= 0.5f;
        p.midBypass = base[f.lmhMid] >= 0.5f;
        p.highBypass = base[f.lmhHigh] >= 0.5f;
        splitLmh.setParams (p);
        prevBandMuted[2] = bandMuted[2]; prevBandMuted[3] = bandMuted[3]; prevBandMuted[4] = bandMuted[4];
        bandMuted[2] = p.lowBypass; bandMuted[3] = p.midBypass; bandMuted[4] = p.highBypass;
        if (prevBandMuted[2] && !bandMuted[2]) dlLmh[0].clear();
        if (prevBandMuted[3] && !bandMuted[3]) dlLmh[1].clear();
        if (prevBandMuted[4] && !bandMuted[4]) dlLmh[2].clear();
    }
    else
        bandMuted[2] = bandMuted[3] = bandMuted[4] = prevBandMuted[2] = prevBandMuted[3] = prevBandMuted[4] = false;
    if (on[15])
    {
        fx::SplitterMS::Params p;
        p.enabled = true;
        p.midBypass = base[f.msMid] >= 0.5f;
        p.sideBypass = base[f.msSide] >= 0.5f;
        splitMs.setParams (p);
        prevBandMuted[5] = bandMuted[5]; prevBandMuted[6] = bandMuted[6];
        bandMuted[5] = p.midBypass; bandMuted[6] = p.sideBypass;
        if (prevBandMuted[5] && !bandMuted[5]) dlMs[0].clear();
        if (prevBandMuted[6] && !bandMuted[6]) dlMs[1].clear();
    }
    else
        bandMuted[5] = bandMuted[6] = prevBandMuted[5] = prevBandMuted[6] = false;
    buildPlan (base);
    for (int r = 0; r < 10; ++r)
    {
        if (!planValid[r] || frame.noSmoothing)
        {
            plan[r] = pendingPlan[r];
            planValid[r] = true;
            reorderState[r] = 0;
        }
        else if (reorderState[r] == 0)
        {
            if (plansReordered (plan[r], pendingPlan[r]))
            {
                reorderState[r] = 1;
                reorderPos[r] = 0;
                reorderLen[r] = std::max (1, static_cast<int> (sr * 0.005));
            }
            else
                plan[r] = pendingPlan[r];
        }
        else if (reorderState[r] == 2)
            plan[r] = pendingPlan[r];
        if (reorderState[r] != 0)
            active = true;
    }
    {
        const int l0 = rackLatency (3, false), l1 = rackLatency (4, false), mx = std::max (l0, l1);
        dlLh[0].set (mx - l0);
        dlLh[1].set (mx - l1);
    }
    {
        const int l0 = rackLatency (5, false), l1 = rackLatency (6, false), l2 = rackLatency (7, false);
        const int mx = std::max ({ l0, l1, l2 });
        dlLmh[0].set (mx - l0);
        dlLmh[1].set (mx - l1);
        dlLmh[2].set (mx - l2);
    }
    {
        const int l0 = rackLatency (8, false), l1 = rackLatency (9, false), mx = std::max (l0, l1);
        dlMs[0].set (mx - l0);
        dlMs[1].set (mx - l1);
    }
    {
        // uniform 20 s tail hold before the silent rack skip (covers long delays, reverbs, IRs, and high-feedback tails)
        holdSamples = static_cast<int> (20.0 * sr);
    }
    idleSettled = (inputsSame && !active) ? idleSettled + 1 : 0;
    // the derivation is settled once it ran twice in a row on the same inputs with nothing in the state that moves on its own: no bypassed module (its makeup follows the program), no
    // slot that has a type, runs, fades or holds a makeup, no splitter on (its bands' racks and delays)
    bool busy = on[13] || on[14] || on[15];
    for (int m = 0; m < 16 && !busy; ++m)
        busy = fadeOut[m];
    for (int r = 0; r < 10 && !busy; ++r)
        busy = reorderState[r] != 0;
    for (int m = 0; m < kNumFxModules && !busy; ++m)
        busy = bypassed[m] || makeupSeen[m];
    if (pool != nullptr)
        for (int s = 0; s < FxPool::kSlots && !busy; ++s)
        {
            const FxPool::Slot& sl = pool->slot (s);
            busy = slotMine[s] && (slotType[s] > 0 || sl.running != nullptr || sl.fading || slotBypassed[s] || slotMakeupSeen[s]);
        }
    derivedBusy = busy;
    derivedSettled = (inputsSame && keySame && !busy) ? derivedSettled + 1 : 0;
    derivedKey = key;
    derivedKeyValid = true;
    refreshLatencyKey();
}

bool FxChain::refreshLatencyKey() noexcept
{
    const int now[2] = { rackLatency (rackId, false), rackLatency (rackId, true) };
    const bool moved = !latencyKeyValid || now[0] != latencyKey[0] || now[1] != latencyKey[1];
    latencyKey[0] = now[0];
    latencyKey[1] = now[1];
    latencyKeyValid = true;
    return moved;
}

int FxChain::rackLatency (int rack, bool reported) const noexcept
{
    if (rack < 0 || rack >= 10)
        return 0;
    int sum = 0;
    const Plan& p = plan[static_cast<size_t> (rack)];
    for (int i = 0; i < p.count; ++i)
    {
        const Item& it = p.item[static_cast<size_t> (i)];
        if (it.bypass)
            continue; // the gain of a bypassed effect has no latency
        if (it.pool)
        {
            const FxPool::Slot& sl = pool->slot (it.index);
            if (sl.running != nullptr && (!reported || sl.running->latencyReported()))
                sum += sl.running->latency();
            else if (!sl.running && sl.delayedDry)
                sum += ClassicSoftSaturation4x::kLatency;
        }
        else if (it.index < kNumFxModules)
        {
            const FxModule& m = *inst[it.index];
            if (!reported || m.latencyReported())
                sum += m.latency();
        }
        else if (it.index == 13)
            sum += std::max (rackLatency (3, reported), rackLatency (4, reported));
        else if (it.index == 14)
            sum += std::max ({ rackLatency (5, reported), rackLatency (6, reported), rackLatency (7, reported) });
        else if (it.index == 15)
            sum += std::max (rackLatency (8, reported), rackLatency (9, reported));
    }
    return rack == rackId ? sum + latencyOffsetForTest : sum;
}

void FxChain::resetSplitter (int m, float* l, float* r, int n) noexcept
{
    std::fill (l, l + n, 0.0f);
    std::fill (r, r + n, 0.0f);
    if (m == 13) { splitLh.reset(); for (auto& d : dlLh) d.clear(); }
    else if (m == 14) { splitLmh.reset(); for (auto& d : dlLmh) d.clear(); }
    else if (m == 15) { splitMs.reset(); for (auto& d : dlMs) d.clear(); }
}

void FxChain::runModule (int m, float* l, float* r, int n, int t0, int depth) noexcept
{
    if (m < kNumFxModules)
    {
        SB_SECTION (static_cast<sections::Id> (sections::fxModule0 + m));
        if (fadeIn[m])
        {
            float dl[kControlPeriod], dr[kControlPeriod];
            std::copy (l, l + n, dl);
            std::copy (r, r + n, dr);
            inst[m]->process (l, r, n, t0, period);
            const float invP = 1.0f / static_cast<float> (period);
            for (int i = 0; i < n; ++i)
            {
                const float t = clamp01 (static_cast<float> (t0 + i + 1) * invP); // the mix starts at 0 and reaches its value across the first period
                l[i] = dl[i] + (l[i] - dl[i]) * t;
                r[i] = dr[i] + (r[i] - dr[i]) * t;
            }
            if (t0 + n >= period)
                fadeIn[m] = false;
        }
        else if (fadeOut[m])
        {
            float dl[kControlPeriod], dr[kControlPeriod];
            std::copy (l, l + n, dl);
            std::copy (r, r + n, dr);
            inst[m]->process (l, r, n, t0, period);
            const float inv = 1.0f / static_cast<float> (fadeOutLen[m]);
            for (int i = 0; i < n; ++i)
            {
                const float t = clamp01 (static_cast<float> (fadeOutPos[m] + i + 1) * inv);
                l[i] = l[i] * (1.0f - t) + dl[i] * t;
                r[i] = r[i] * (1.0f - t) + dr[i] * t;
            }
            fadeOutPos[m] += n;
            if (fadeOutPos[m] >= fadeOutLen[m])
                fadeOut[m] = false;
        }
        else
            inst[m]->process (l, r, n, t0, period);
        if (!finiteBlock (l, r, n))
        {
            std::fill (l, l + n, 0.0f);
            std::fill (r, r + n, 0.0f);
            inst[m]->reset();
        }
        return;
    }
    SB_SECTION (sections::fxSplitters);
    float splitDryL[kControlPeriod], splitDryR[kControlPeriod];
    if (fadeOut[m])
    {
        std::copy (l, l + n, splitDryL);
        std::copy (r, r + n, splitDryR);
    }
    auto runBand = [&] (int muteIdx, int rack, float* bl, float* br, IntDelay& dl) noexcept
    {
        if (bandMuted[muteIdx] && prevBandMuted[muteIdx])
        {
            std::fill (bl, bl + n, 0.0f);
            std::fill (br, br + n, 0.0f);
            idleRack (rack, n, depth + 1);
            return;
        }
        runRack (rack, bl, br, n, t0, depth + 1);
        dl.process (bl, br, n);
    };
    // a NaN or an infinity at the input would stay in the crossover filters (the band racks reset their own modules and hide it from the merge): clean state and a silent block
    if (!finiteBlock (l, r, n))
    {
        resetSplitter (m, l, r, n);
        std::fill (splitDryL, splitDryL + n, 0.0f);
        std::fill (splitDryR, splitDryR + n, 0.0f);
    }
    switch (m)
    {
        case 13: // splitter L/H: the bands run through their racks (3 low, 4 high) and are summed again
        {
            float bl[2][kControlPeriod], br[2][kControlPeriod];
            splitLh.split (l, r, bl[0], br[0], bl[1], br[1], n);
            runBand (0, 3, bl[0], br[0], dlLh[0]);
            runBand (1, 4, bl[1], br[1], dlLh[1]);
            splitLh.merge (bl[0], br[0], bl[1], br[1], l, r, n);
            break;
        }
        case 14:
        {
            float bl[3][kControlPeriod], br[3][kControlPeriod];
            splitLmh.split (l, r, bl[0], br[0], bl[1], br[1], bl[2], br[2], n);
            runBand (2, 5, bl[0], br[0], dlLmh[0]);
            runBand (3, 6, bl[1], br[1], dlLmh[1]);
            runBand (4, 7, bl[2], br[2], dlLmh[2]);
            splitLmh.merge (bl[0], br[0], bl[1], br[1], bl[2], br[2], l, r, n);
            break;
        }
        case 15:
        {
            float bl[2][kControlPeriod], br[2][kControlPeriod];
            splitMs.split (l, r, bl[0], br[0], bl[1], br[1], n);
            runBand (5, 8, bl[0], br[0], dlMs[0]);
            runBand (6, 9, bl[1], br[1], dlMs[1]);
            splitMs.merge (bl[0], br[0], bl[1], br[1], l, r, n);
            break;
        }
        default: break;
    }
    if (!finiteBlock (l, r, n))
        resetSplitter (m, l, r, n);   // a splitter's own filters produced a NaN or an infinity
    if (levelGain[m] != 1.0f || levelGainPrev[m] != 1.0f)
    {
        if (levelGainPrev[m] == levelGain[m])
        {
            const float g = levelGain[m];
            for (int i = 0; i < n; ++i)
            {
                l[i] *= g;
                r[i] *= g;
            }
        }
        else
        {
            const float invP = 1.0f / static_cast<float> (period);
            for (int i = 0; i < n; ++i)
            {
                const float g = lerp (levelGainPrev[m], levelGain[m], static_cast<float> (t0 + i + 1) * invP);
                l[i] *= g;
                r[i] *= g;
            }
        }
    }
    if (fadeOut[m])
    {
        const float inv = 1.0f / static_cast<float> (fadeOutLen[m]);
        for (int i = 0; i < n; ++i)
        {
            const float t = clamp01 (static_cast<float> (fadeOutPos[m] + i + 1) * inv);
            l[i] = l[i] * (1.0f - t) + splitDryL[i] * t;
            r[i] = r[i] * (1.0f - t) + splitDryR[i] * t;
        }
        fadeOutPos[m] += n;
        if (fadeOutPos[m] >= fadeOutLen[m])
            fadeOut[m] = false;
    }
}

bool FxChain::busMakeup (float& power, float& coherent, float& amplitude) const noexcept
{
    const Plan& p = plan[static_cast<size_t> (rackId)];
    bool any = false;
    power = coherent = amplitude = 1.0f;
    for (int i = 0; i < p.count; ++i)
    {
        const Item& it = p.item[static_cast<size_t> (i)];
        if (!it.bypass)
            continue;
        any = true;
        power *= it.pool ? slotMakeupPow[it.index] : makeupPow[it.index];
        coherent *= it.pool ? slotMakeupCoh[it.index] : makeupCoh[it.index];
        amplitude *= it.pool ? slotMakeupNow[it.index] : makeupNow[it.index];
    }
    return any;
}

void FxChain::runMakeup (float prev, float now, float* l, float* r, int n, int t0, makeup::ProgramMeter& meter) noexcept
{
    meter.accumulate (l, r, n); // the input of the gain: the program the effect would have seen
    if (prev == 1.0f && now == 1.0f)
        return;
    if (prev == now)
    {
        for (int i = 0; i < n; ++i)
        {
            l[i] *= now;
            r[i] *= now;
        }
        return;
    }
    const float invP = 1.0f / static_cast<float> (period);
    for (int i = 0; i < n; ++i)
    {
        const float g = lerp (prev, now, static_cast<float> (t0 + i + 1) * invP);
        l[i] *= g;
        r[i] *= g;
    }
}

/** A slot: a linear 10 ms crossfade between the outgoing and the incoming module (nullptr = the dry input), both fed with the same input. */
void FxChain::runSlot (int s, float* l, float* r, int n, int t0) noexcept
{
    SB_SECTION (sections::fxPool);
    FxPool::Slot& sl = pool->slot (s);
    auto runOne = [&] (FxModule* m, float* a, float* b)
    {
        m->process (a, b, n, t0, period);
        if (!finiteBlock (a, b, n))
        {
            std::fill (a, a + n, 0.0f);
            std::fill (b, b + n, 0.0f);
            m->reset();
        }
    };
    if (!sl.fading)
    {
        if (sl.delayedDry)
            sl.clockDry (l, r, sl.running ? nullptr : l, sl.running ? nullptr : r, n);
        if (sl.running != nullptr)
            runOne (sl.running, l, r);
        return;
    }
    float* fa = scratchA[0];
    float* fb = scratchA[1];
    float* ta = scratchB[0];
    float* tb = scratchB[1];
    std::copy (l, l + n, fa);
    std::copy (r, r + n, fb);
    std::copy (l, l + n, ta);
    std::copy (r, r + n, tb);
    if (sl.delayedDry)
        sl.clockDry (l, r, !sl.from ? fa : !sl.running ? ta : nullptr, !sl.from ? fb : !sl.running ? tb : nullptr, n);
    if (sl.from != nullptr)
        runOne (sl.from, fa, fb);
    if (sl.running != nullptr)
        runOne (sl.running, ta, tb);
    const float inv = 1.0f / static_cast<float> (sl.fadeLen);
    for (int i = 0; i < n; ++i)
    {
        const float t = clamp01 (static_cast<float> (sl.fadePos + i + 1) * inv);
        l[i] = fa[i] * (1.0f - t) + ta[i] * t;
        r[i] = fb[i] * (1.0f - t) + tb[i] * t;
    }
    sl.fadePos += n;
    if (sl.fadePos >= sl.fadeLen)
    {
        sl.fading = false;
        if (sl.from != nullptr && sl.from != sl.cur)
            pool->retire (sl, sl.from);
        sl.from = nullptr;
    }
}

/** The modules of one rack in the order of their sort keys (a module at position q of fx.order sorts as 64 q + 32, a slot by its order value). */
void FxChain::runRack (int rack, float* l, float* r, int n, int t0, int depth) noexcept
{
    if (depth > 2)
        return;
    const Plan& p = plan[static_cast<size_t> (rack)];
    const bool clock = depth == 0 && rack == rackId; // the imported rack clock follows the units of the main rack only
    int lastOut[32];
    for (int& v : lastOut)
        v = -1;
    for (int i = 0; i < p.count; ++i)
    {
        const Item& it = p.item[static_cast<size_t> (i)];
        if (clock && !it.bypass)
        {
            if (it.pool)
            {
                if (pool->slot (it.index).running != nullptr)
                    pool->slot (it.index).running->rackAwakeSamples = awakeBehind[i];
            }
            else if (it.index < kNumFxModules)
                inst[it.index]->rackAwakeSamples = awakeBehind[i];
        }
        if (it.bypass)
        {
            const bool defer = busDeferred && rack == rackId && depth == 0; // the engine applies the gain of a bus rack (busMakeup)
            if (it.pool)
                runMakeup (defer ? 1.0f : slotMakeupPrev[it.index], defer ? 1.0f : slotMakeupNow[it.index], l, r, n, t0, slotMeter[it.index]);
            else
                runMakeup (defer ? 1.0f : makeupPrev[it.index], defer ? 1.0f : makeupNow[it.index], l, r, n, t0, meter[it.index]);
        }
        else if (it.pool)
            runSlot (it.index, l, r, n, t0);
        else
            runModule (it.index, l, r, n, t0, depth);
        if (clock && !it.bypass)
            lastOut[i] = lastAboveRest (l, r, n);
    }
    if (clock)
    {
        const int hold = static_cast<int> (kRackHoldSec * static_cast<float> (sr));
        int later = -1; // the last sample of this block with signal above the rest level at the output of a unit behind the place i
        for (int i = p.count - 1; i >= 0; --i)
        {
            awakeBehind[i] = later >= 0 ? std::max (0, hold - (n - later)) : std::max (0, awakeBehind[i] - n);
            later = std::max (later, lastOut[i]);
        }
    }
    const int rState = reorderState[rack];
    if (rState != 0)
    {
        const float inv = 1.0f / static_cast<float> (reorderLen[rack]);
        if (rState == 1)
        {
            for (int i = 0; i < n; ++i)
            {
                const float g = 1.0f - clamp01 (static_cast<float> (reorderPos[rack] + i + 1) * inv);
                l[i] *= g;
                r[i] *= g;
            }
            reorderPos[rack] += n;
            if (reorderPos[rack] >= reorderLen[rack])
            {
                plan[rack] = pendingPlan[rack];
                reorderState[rack] = 2;
                reorderPos[rack] = 0;
            }
        }
        else
        {
            for (int i = 0; i < n; ++i)
            {
                const float g = clamp01 (static_cast<float> (reorderPos[rack] + i + 1) * inv);
                l[i] *= g;
                r[i] *= g;
            }
            reorderPos[rack] += n;
            if (reorderPos[rack] >= reorderLen[rack])
                reorderState[rack] = 0;
        }
    }
}

void FxChain::idleRack (int rack, int n, int depth) noexcept
{
    if (depth > 2)
        return;
    const Plan& p = plan[static_cast<size_t> (rack)];
    for (int i = 0; i < p.count; ++i)
    {
        const Item& it = p.item[static_cast<size_t> (i)];
        if (it.bypass)
            continue;
        if (it.pool)
        {
            auto& sl = pool->slot (it.index);
            if (sl.delayedDry) sl.clockDry (nullptr, nullptr, nullptr, nullptr, std::min (n, ClassicSoftSaturation4x::kLatency));
            if (sl.running) sl.running->idleAdvance (n);
        }
        else if (it.index < kNumFxModules)
            inst[it.index]->idleAdvance (n);
        else if (it.index == 13)
            idleRack (3, n, depth + 1), idleRack (4, n, depth + 1);
        else if (it.index == 14)
            idleRack (5, n, depth + 1), idleRack (6, n, depth + 1), idleRack (7, n, depth + 1);
        else if (it.index == 15)
            idleRack (8, n, depth + 1), idleRack (9, n, depth + 1);
    }
}

int FxChain::lastAboveRest (const float* l, const float* r, int n) const noexcept
{
    for (int i = n - 1; i >= 0; --i)
        if (std::max (std::fabs (l[i]), std::fabs (r[i])) > kRackRestLevel)
            return i;
    return -1;
}

void FxChain::process (float* l, float* r, int n, int t0) noexcept
{
    if (!active)
    {
        asleepNow = false;
        return;
    }
    if (!silentSkip)
    {
        asleepNow = false;
        runRack (rackId, l, r, n, t0, 0);
        return;
    }
    const float peakIn = peak::peakAbsPair (l, r, n);
    bool settling = false; // a crossfade of a slot or a fade in/out or reorder of a module in progress needs every block
    for (int m = 0; m < 16 && !settling; ++m)
        settling = fadeIn[m] || fadeOut[m];
    for (int r = 0; r < 10 && !settling; ++r)
        settling = reorderState[r] != 0;
    if (pool != nullptr)
        for (int s = 0; s < FxPool::kSlots && !settling; ++s)
            settling = slotMine[s] && pool->slot (s).fading;
    if (peakIn == 0.0f && !settling && quietRun >= holdSamples)
    {
        idleRack (rackId, n, 0); // the input is zero, the output would be below -120 dBFS: it stays as it is (zero)
        asleepNow = true;
        return;
    }
    asleepNow = false;
    runRack (rackId, l, r, n, t0, 0);
    const float peakOut = peak::peakAbsPair (l, r, n);
    quietRun = (peakIn == 0.0f && peakOut < 1.0e-6f) ? std::min (quietRun + n, holdSamples + kControlPeriod) : 0;
}
} // namespace synth
} // namespace synthyboy

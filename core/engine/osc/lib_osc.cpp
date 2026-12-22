// SynthyBoy - engine: the sample, granular, spectral and multisample oscillator types of one oscillator slot of a voice.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "lib_osc.h"
#include "classic_unison_law.h"
#include "synthyboy/measure_switch.h"
#include "../dsp/section_timing.h"
#include "../dsp/simd.h"

#include <cstdio>

#include "synthyboy/aa_switch.h"
#include "synthyboy/hash.h"
#include "synthyboy/params.h"

namespace synthyboy
{
namespace synth
{
namespace
{
constexpr float kSpectralGain = 1.957f; // calibrated on vector S4 (-2.90 dB): the library voice is 8.7 dB below the sample level, the vector wants -2.90
constexpr float kGranularGain = 1.0f; // S4: -1.52 dB measured against the vector -1.49 dB
constexpr int kFirstSpectralWarp = 76, kLastSpectralWarp = 98;

float shapeFn (int type, float x, float amount)
{
    return warpSample (type, x, amount, 0.0f);
}

bool isPointwiseWarp (int t) noexcept
{
    return t == kWarpQuantize || (t >= kWarpDistTube && t <= kWarpDistSoftSat);
}

float divisionBeats (int idx) noexcept
{
    idx = std::clamp (idx, 0, 23);
    const float whole = 4.0f / static_cast<float> (1 << (idx / 3));
    const int m = idx % 3;
    return whole * (m == 1 ? 2.0f / 3.0f : (m == 2 ? 1.5f : 1.0f));
}

const float* extHannWindow() noexcept
{
    static const struct Table
    {
        float w[spectral::kFftSize];
        Table() noexcept
        {
            for (int i = 0; i < spectral::kFftSize; ++i)
                w[i] = 0.5f - 0.5f * std::cos (kTwoPif * static_cast<float> (i) / 2048.0f);
        }
    } table;
    return table.w;
}


/** d[k] += a[k] * lerp (g0, g1, (t0 + k + 1) * invP) for k < n (n <= kControlPeriod): the lane mix of a library player into the slot. With NEON (the ARM builds) four samples at a time, the same operations in
    every lane (simd.h: separate multiply and add), so the same bits; elsewhere the scalar loop as it always was. */
inline void mixLane (float* d, const float* a, float g0, float g1, int t0, int n, float invP) noexcept
{
#if SB_NEON
    if (g0 == g1)
    {
        const float32x4_t vg = vdupq_n_f32 (g0);
        int k = 0;
        for (; k + 4 <= n; k += 4)
            vst1q_f32 (d + k, vaddq_f32 (vld1q_f32 (d + k), vmulq_f32 (vld1q_f32 (a + k), vg)));
        for (; k < n; ++k)
            d[k] += a[k] * g0;
        return;
    }
    if (n <= kControlPeriod)
    {
        float gk[kControlPeriod];
        simd::rampLerp (gk, g0, g1, t0, n, invP);
        simd::mulAddTo (d, a, gk, n);
        return;
    }
#endif
    for (int k = 0; k < n; ++k)
        d[k] += a[k] * lerp (g0, g1, static_cast<float> (t0 + k + 1) * invP);
}

void panLaw (float p, float& l, float& r) noexcept
{
    p = std::clamp (p, -1.0f, 1.0f);
    l = 1.41421356f * std::sin (kPif * 0.25f * (1.0f - p));
    r = 1.41421356f * std::sin (kPif * 0.25f * (1.0f + p));
}
} // namespace


/** The magnitude spectrum of external source `e` as of its refresh point: the Hann windowed 2048 samples the ring held then. The refresh point lies extSamples[e] samples
    back; the samples the ring has lost since are the kept ones (render ()), so the window is the one a transform at the refresh point itself would have read. */
void LibOsc::computeExternalSpectrum (int e) noexcept
{
    extStale[e] = false;
    const float* hann = extHannWindow();
    const int kept = extSamples[e];
    const int pos0 = (ringPos - kept) & 2047;
    float re[spectral::kFftSize], im[spectral::kFftSize];
    const float* r = ring.data() + e * 2048;
    const float* keep = ring.data() + 3 * 2048 + e * kExtKeep;
    for (int i = 0; i < kept; ++i)
    {
        re[i] = keep[i] * hann[i];
        im[i] = 0.0f;
    }
    for (int i = kept; i < 2048; ++i)
    {
        re[i] = r[(pos0 + i) & 2047] * hann[i];
        im[i] = 0.0f;
    }
    spectral::Fft::instance().forward (re, im);
    float* mag = extMag.data() + e * spectral::kBins;
    for (int i = 0; i < spectral::kBins; ++i)
        mag[i] = std::sqrt (re[i] * re[i] + im[i] * im[i]);
}

float LibOsc::ratioOf (Unison& un) const noexcept
{
    if (! (un.semis == un.ratioSemis))
    {
        un.ratio = semitonesToRatio (un.semis);
        un.ratioSemis = un.semis;
    }
    return un.ratio;
}

namespace
{
std::atomic<bool> gLibKeysBuilt { false };
}

bool libKeysBuilt() noexcept { return gLibKeysBuilt.load (std::memory_order_acquire); }

const LibKeys& libKeys (int osc) noexcept
{
    static const struct All
    {
        LibKeys k[4];
        All()
        {
            static const char* const names[kLibKeyCount] = {
#define X(name, str) str,
                SB_LIB_KEYS (X)
#undef X
            };
            for (int o = 0; o < 4; ++o)
                for (int i = 0; i < kLibKeyCount; ++i)
                {
                    char key[96];
                    std::snprintf (key, sizeof key, "osc%d.%s", o + 1, names[i]);
                    k[o].idx[i] = findParamIndex (hashKey (key));
                }
            gLibKeysBuilt.store (true, std::memory_order_release);
        }
    } all;
    return all.k[std::clamp (osc, 0, 3)];
}

LibOsc::LibOsc() = default;
LibOsc::~LibOsc() = default;
LibOsc::LibOsc (LibOsc&&) noexcept = default;
LibOsc& LibOsc::operator= (LibOsc&&) noexcept = default;

LibOsc::TypePayload LibOsc::makeTypePayload (double sampleRate, int maxUnison, int type)
{
    TypePayload p;
    p.type = type;
    const int cappedU = std::clamp (maxUnison, 1, kMaxU);
    if (type == kOscTypeSample)
    {
        p.sampleVoices.assign (static_cast<size_t> (cappedU), sampleosc::SampleVoice());
        for (auto& v : p.sampleVoices)
            v.prepare (sampleRate, 64);
    }
    else if (type == kOscTypeGranular)
    {
        p.grainVoices.assign (static_cast<size_t> (cappedU), granular::GranularVoice());
        for (auto& v : p.grainVoices)
            v.prepare (sampleRate);
    }
    else if (type == kOscTypeSpectral)
    {
        p.specVoices.assign (static_cast<size_t> (std::min (kSpecU, cappedU)), spectral::SpectralVoice());
        for (auto& v : p.specVoices)
            v.prepare (sampleRate);
        p.filterGain.assign (spectral::kBins, 1.0f);
        p.ring.assign (3 * 2048 + 3 * kExtKeep, 0.0f);   // the three rings, then the kept samples of each (computeExternalSpectrum ())
        p.extMag.assign (3 * spectral::kBins, 0.0f);
    }
    else if (type == kOscTypeMultisample)
    {
        p.layers.resize (static_cast<size_t> (kSlots * cappedU));
        for (auto& l : p.layers)
            l.voice.prepare (sampleRate);
    }
    return p;
}

void LibOsc::adoptTypePayload (TypePayload&& p) noexcept
{
    const uint8_t bit = typeBit (p.type);
    if (bit == 0)
        return;
    if (p.type == kOscTypeSample)
    {
        if (sampleVoices.empty())
            sampleVoices = std::move (p.sampleVoices);
    }
    else if (p.type == kOscTypeGranular)
    {
        if (grainVoices.empty())
            grainVoices = std::move (p.grainVoices);
    }
    else if (p.type == kOscTypeSpectral)
    {
        if (specVoices.empty())
            specVoices = std::move (p.specVoices);
        if (filterGain.empty())
            filterGain = std::move (p.filterGain);
        if (ring.empty())
            ring = std::move (p.ring);
        if (extMag.empty())
            extMag = std::move (p.extMag);
    }
    else if (p.type == kOscTypeMultisample)
    {
        if (layers.empty())
            layers = std::move (p.layers);
    }
    preparedTypes_ = static_cast<uint8_t> (preparedTypes_ | bit);
}

void LibOsc::prepareTypes (uint8_t typesMask)
{
    for (int type = kOscTypeSample; type <= kOscTypeMultisample; ++type)
    {
        if ((typesMask & typeBit (type)) == 0)
            continue;
        const bool already = hasType (type);
        if (already)
        {
            if (type == kOscTypeSample)
                for (auto& v : sampleVoices)
                    v.prepare (sr, 64);
            else if (type == kOscTypeGranular)
                for (auto& v : grainVoices)
                    v.prepare (sr);
            else if (type == kOscTypeSpectral)
                for (auto& v : specVoices)
                    v.prepare (sr);
            else if (type == kOscTypeMultisample)
                for (auto& l : layers)
                    l.voice.prepare (sr);
            continue;
        }
        adoptTypePayload (makeTypePayload (sr, maxUnison_, type));
    }
}

void LibOsc::prepare (double sampleRate, int maxUnison, uint8_t typesMask)
{
    sr = sampleRate;
    const int cappedU = std::clamp (maxUnison, 1, kMaxU);
    if (cappedU != maxUnison_)
    {
        sampleVoices.clear();
        grainVoices.clear();
        specVoices.clear();
        layers.clear();
        preparedTypes_ = 0;
        maxUnison_ = cappedU;
    }
    spectralGain_ = kSpectralGain * std::pow (static_cast<float> (sr / 48000.0), 1.457f);
    prepareTypes (static_cast<uint8_t> (typesMask | preparedTypes_));

    fadeTotal = std::max (1, static_cast<int> (0.010 * sampleRate));
    ringPos = 0;
    for (int e = 0; e < 3; ++e)
    {
        extSamples[e] = 0;
        extValid[e] = false;
        extStale[e] = false;
    }
}

void LibOsc::stopAll() noexcept
{
    playersUsed = false;
    for (auto& v : sampleVoices)
        v.reset();
    for (auto& v : grainVoices)
        v.reset();
    for (auto& v : specVoices)
        v.reset();
    for (auto& l : layers)
        l.voice.reset();
    for (auto& s : noteStarted)
        s = true; // a stopped player is not restarted before the next note
    specPending_ = 0;
    specReleasePending_ = false;
    from = -1;
    for (auto& lane : postAa)
        for (auto& ch : lane)
            for (auto& slot : ch)
                slot = warpadaa::State();
}

void LibOsc::resetForNote() noexcept
{
    // The players (up to 68 per slot) are reset only if a library type has run on this slot since the last reset: a slot that plays
    // wavetables never touches them. A reset clears flags only (the spectral voice's 37 KB of buffers and the 48 grains of a cloud are not
    // written again: a note start clears or writes what it reads, tests in core/spectral and core/granular).
    if (playersUsed)
    {
        SB_SECTION (sections::libReset);
        stopAll();
    }
    for (auto& s : noteStarted)
        s = false;
    loopExited_ = false;
    specPending_ = 0;
    specReleasePending_ = false;
    cur = 0;
    from = -1;
    fadePos = 0;
    boundSet = nullptr;
    for (auto& u : uni)
        u = Unison();
    anyPlaying = false;   // with the lanes cleared: the first update of the note sets the lane gains at once, on every note as on the first one of the engine
    lastCut = lastMix = 1.0e9f;
    for (int e = 0; e < 3; ++e)
    {
        extSamples[e] = 0;
        extValid[e] = false;
        extStale[e] = false;
    }
    for (auto& lane : postAa)
        for (auto& ch : lane)
            for (auto& slot : ch)
                slot = warpadaa::State();
}

void LibOsc::setType (int newType, bool fresh) noexcept
{
    newType = std::clamp (newType, 0, 4);
    if (newType != cur && newType != kOscTypeSpectral)
    {
        specPending_ = 0;   // a Spectral voice that is still waiting for its start never starts once the type is another
        specReleasePending_ = false;
    }
    if (fresh)
    {
        cur = newType;
        from = -1;
        return;
    }
    if (newType == cur)
        return;
    from = cur;
    cur = newType;
    fadePos = 0;
    noteStarted[cur] = false;
}

void LibOsc::wavetableWeights (int /*t0*/, int n, float& w0, float& w1) const noexcept
{
    if (from < 0)
    {
        w0 = w1 = cur == 0 ? 1.0f : 0.0f;
        return;
    }
    const float r0 = clamp01 (static_cast<float> (fadePos) / static_cast<float> (fadeTotal));
    const float r1 = clamp01 (static_cast<float> (fadePos + n) / static_cast<float> (fadeTotal));
    if (cur == 0)
    {
        w0 = r0;
        w1 = r1;
    }
    else if (from == 0)
    {
        w0 = 1.0f - r0;
        w1 = 1.0f - r1;
    }
    else
        w0 = w1 = 0.0f;
}

void LibOsc::update (const OscTick& t, const LibParams& p, const ContentSet* content, int oscIndex) noexcept
{
    tick = t;
    for (int s = 0; s < 2; ++s)
    {
        tick.warpSrc[s] = warpCrossSource (t.warp[s]);
        tick.warp[s] = warpFamily (t.warp[s]);
    }
    lp = p;
    oscIdx = oscIndex;
    if (boundSet != content)
    {
        if (boundSet != nullptr)
            stopAll();
        boundSet = content;
    }
    if (cur == 0 && from <= 0)
        return;
    playersUsed = true;
    const float* v = lp.v;
    const ContentSet::Sample* smp = content != nullptr && oscIndex >= 0 && oscIndex < 4 ? &content->sample[oscIndex] : nullptr;
    const bool haveSample = smp != nullptr && smp->valid;
    const int type = cur;
    // ---- the X|Y control: the Y value takes over the parameter of the axis
    float yLevel = 1.0f;
    {
        const bool gr = type == kOscTypeGranular, sp = type == kOscTypeSpectral;
        const int axis = gr ? static_cast<int> (lp.v[lk_gYAxis] + 0.5f) : (sp ? static_cast<int> (lp.v[lk_pYAxis] + 0.5f) : 0);
        const float y = clamp01 ((gr ? lp.v[lk_gXyY] : lp.v[lk_pXyY]) * 0.01f);
        if (axis > 0)
        {
            float* w = lp.v;
            if (axis == 1)
                yLevel = y;
            else if (axis == 2 || axis == 3)
                tick.warpAmount[axis - 2] = y;
            else if (gr)
            {
 auto cachedXyPow = [&] (int key, float (*fn) (float)) noexcept -> float
 {
 if (! cache_.xyPow || cache_.xyPowKey != key || ! (cache_.xyPowY == y))
 {
 cache_.xyPowVal = fn (y);
 cache_.xyPowKey = key;
 cache_.xyPowY = y;
 cache_.xyPow = true;
 }
 return cache_.xyPowVal;
 };
                switch (axis)
                {
 case 4: w[lk_gDensity] = cachedXyPow (4, [] (float yy) { return 0.1f * std::pow (10.0f, 4.0f * yy); }); break;
 case 5: w[lk_gLength] = cachedXyPow (5, [] (float yy) { return std::pow (4000.0f, yy); }); break;
                    case 6: w[lk_gWindowAmount] = 100.0f * y; break;
                    case 7: w[lk_gWindowSkew] = 100.0f * (2.0f * y - 1.0f); break;
                    case 8: w[lk_gRandOffset] = 100.0f * y; break;
                    case 9: w[lk_gRandDir] = 100.0f * y; break;
                    case 10: w[lk_gRandPitch] = 24.0f * y; break;
                    case 11: w[lk_gRandLength] = 100.0f * y; break;
                    case 12: w[lk_gRandPan] = 100.0f * y; break;
                    case 13: w[lk_gRandLevel] = 100.0f * y; break;
                    case 14: w[lk_gRandWindow] = 100.0f * y; break;
                    case 15: w[lk_gRandSkew] = 100.0f * y; break;
                    case 16: w[lk_gRandWarp] = 100.0f * y; break;
                    case 17: w[lk_gRandWarp2] = 100.0f * y; break;
                    default: break;
                }
            }
            else
            {
                switch (axis)
                {
                    case 4: w[lk_pCut] = 100.0f * (2.0f * y - 1.0f); break;
                    case 5: w[lk_pMix] = 100.0f * y; break;
 case 6: case 7:
 {
 if (! cache_.xyPow || cache_.xyPowKey != 106 || ! (cache_.xyPowY == y))
 {
 cache_.xyPowVal = 20.0f * std::pow (1000.0f, y);
 cache_.xyPowKey = 106;
 cache_.xyPowY = y;
 cache_.xyPow = true;
 }
 w[axis == 6 ? lk_pFreqLo : lk_pFreqHi] = cache_.xyPowVal;
 break;
 }
                    default: break;
                }
            }
        }
    }
    if (cur == kOscTypeSample && !noteStarted[kOscTypeSample])
    {
        // slices: the key chooses a slice and pitch tracking is off
        sliced = false;
        sliceSilent = false;
        sparams.startOffset = clamp01 (v[lk_sStart] * 0.01f);
        sparams.endOffset = clamp01 (v[lk_sEnd] * 0.01f);
        const int sm = static_cast<int> (v[lk_sSliceMode] + 0.5f);
        if (sm != 0 && haveSample)
        {
            float arr[130];
            int n = 0;
            if (sm == 1)
            {
                arr[n++] = 0.0f;
                const float need = 1.0f - clamp01 (v[lk_sSliceThreshold] * 0.01f);
                for (const auto& on : smp->onsets)
                    if (on.strength >= need && on.position > 0.0f && n < 128)
                        arr[n++] = on.position;
            }
            else
                for (float f : smp->manualSlices)
                    if (n < 128)
                        arr[n++] = f;
            if (n > 0)
            {
                const bool single = v[lk_sSlicePlay] >= 0.5f;
                int idx = lp.key - static_cast<int> (v[lk_sSliceRoot] + 0.5f);
                if (single)
                    idx += static_cast<int> (std::lround (v[lk_sSlice] * 0.01f * static_cast<float> (n - 1)));
                // imported mode: with the loop mode off or tailed a slice ends at the next marker; with a loop it plays on
                const int sliceLoop = static_cast<int> (v[lk_sLoopMode] + 0.5f);
                const bool toNextMarker = single || (tick.law == 1 && (sliceLoop == 0 || sliceLoop == 4));
                // imported mode: a key below the root or beyond the last slice plays nothing; the native Auto mode clamps to the first / last slice
                sliceSilent = tick.law == 1 && (idx < 0 || idx >= n);
                idx = std::clamp (idx, 0, n - 1);
                sparams.startOffset = arr[idx];
                if (toNextMarker)
                    sparams.endOffset = idx + 1 < n ? arr[idx + 1] : 1.0f;
                sliced = true;
            }
        }
    }
    // ---- pitch relative to the root of the recorded sample (the zone centre for the multisample type)
    const float root = type == kOscTypeMultisample ? 0.0f : v[lk_sRoot];
    const bool keyTrack = lp.pitchTrack && (type == kOscTypeMultisample || v[lk_sKeytrack] >= 0.5f) && !sliced;
    float semis = lp.transposeTune;
    if (keyTrack)
        semis += lp.noteSemis - root;
    else if (lp.bendTrack && !sliced)
        semis += lp.noteSemis - lp.noteRaw;
    // ---- unison
    const int maxU = std::min (maxUnison_, type == kOscTypeSpectral ? kSpecU : kMaxU);
    U = std::clamp (tick.voices, 1, maxU);
    if (! cache_.pan || ! (tick.pan == cache_.panIn) || ! (tick.panRight == cache_.panRightIn))
    {
        float panL2, panR2;
        panLaw (tick.pan, cache_.panL, panL2);
        panLaw (tick.panRight, panR2, cache_.panR);
        // the left lane drives the left channel, the right lane the right channel (as in the wavetable oscillator)
        (void) panL2;
        (void) panR2;
        cache_.panIn = tick.pan;
        cache_.panRightIn = tick.panRight;
        cache_.pan = true;
    }
    const float panL = cache_.panL, panR = cache_.panR;
    const float blend = clamp01 (tick.blend);
    const bool classicUnison = tick.law == 1 && (type == kOscTypeSample || type == kOscTypeGranular || type == kOscTypeMultisample);
    float sumSq = 0.0f;
    float w[kMaxU];
    float tt[kMaxU];
    for (int u = 0; u < U; ++u)
        tt[u] = U > 1 ? 2.0f * static_cast<float> (u) / static_cast<float> (U - 1) - 1.0f : 0.0f;
    if (!classicUnison)
    {
        const float centreW = 1.0f - 0.5f * blend, detunedW = std::max (0.25f, 1.0f - (1.0f - blend) * (1.0f - blend));
        for (int u = 0; u < U; ++u)
        {
            const bool centre = U == 1 || ((U & 1) != 0 && u == (U - 1) / 2);
            w[u] = centre ? centreW : detunedW;
            sumSq += w[u] * w[u];
        }
    }
    const float norm = !classicUnison ? 1.0f / std::sqrt (std::max (sumSq, 1.0e-9f)) : 1.0f;
    // the spectral voice's raw level depends on the rate it runs at; the factor 5.3703 is for 96 kHz, the level target is the 2x value:
    // 0.2601 RMS at 48 kHz and 0.0948 at 96 kHz fit raw ~ rate^-1.457, so the factor for the host rate is kSpectralGain * (rate / 48 kHz)^1.457
    const float spectralGain = spectralGain_;   // (made in prepare (): a power per control period and oscillator was a library call each)
    const float typeGain = type == kOscTypeGranular ? kGranularGain
                         : (type == kOscTypeSample ? (tick.law == 1 ? 1.41421356f : 1.0f)
                         : (type == kOscTypeSpectral ? spectralGain : 1.0f));
    float gNorm = yLevel;
    if (type != kOscTypeMultisample && v[lk_sNormalize] >= 0.5f && haveSample)
        gNorm *= smp->data.normalizeGain();
    // (tt depends on U only: the detune curve and the spread pan of the lanes are made again only when U or their key changes)
    if (! cache_.shape || cache_.shapeU != U || ! (cache_.shapeCurve == tick.curve))
    {
        for (int u = 0; u < U; ++u)
            cache_.shape_[u] = (tt[u] < 0.0f ? -1.0f : 1.0f) * powerShape (std::fabs (tt[u]), tick.curve);
        cache_.shapeU = U;
        cache_.shapeCurve = tick.curve;
        cache_.shape = true;
    }
    if (!classicUnison)
    {
        if (! cache_.spread || cache_.spreadU != U || ! (cache_.spreadIn == tick.spread))
        {
            for (int u = 0; u < U; ++u)
                panLaw (tt[u] * clamp01 (tick.spread), cache_.spreadL[u], cache_.spreadR[u]);
            cache_.spreadU = U;
            cache_.spreadIn = tick.spread;
            cache_.spread = true;
        }
        for (int u = 0; u < U; ++u)
        {
            Unison& un = uni[u];
            un.gPrevL = un.gL;
            un.gPrevR = un.gR;
            const float sh = cache_.shape_[u];
            un.det = sh * tick.detuneSemis;
            un.semis = semis + un.det;
            const float pl = cache_.spreadL[u], pr = cache_.spreadR[u];
            un.gL = w[u] * norm * pl * panL * tick.level * typeGain * gNorm;
            un.gR = w[u] * norm * pr * panR * tick.level * typeGain * gNorm;
            if (!anyPlaying)
            {
                un.gPrevL = un.gL;
                un.gPrevR = un.gR;
            }
        }
    }
    else
    {
        // Classic unison law matching wt_osc.h for Sample/Granular and measured MultiSample scaling.
        using namespace classicunison;
        const float own = interp (kOwn, kSpreadAt, 7, clamp01 (tick.spread));
        const float other = interp (kOther, kSpreadAt, 7, clamp01 (tick.spread));
        const float total = own + other;
        const float sa = own / total, sb = other / total;
        const float centreG = U == 2 ? 1.0f : interp (kCentre, kBlendAt, 11, blend);
        const float outerG = interp (kOuter, kBlendAt, 11, blend);
        const bool odd = (U & 1) != 0;
        const float gBase = (U <= 1) ? 1.0f : (type == kOscTypeMultisample ? 2.12f * kG[std::min (U, 16)] : kG[std::min (U, 16)]);
        for (int u = 0; u < U; ++u)
        {
            Unison& un = uni[u];
            un.gPrevL = un.gL;
            un.gPrevR = un.gR;
            un.det = cache_.shape_[u] * tick.detuneSemis;
            un.semis = semis + un.det;
            float wl = 1.0f, wr = 1.0f, amp = 1.0f;
            if (U > 1)
            {
                if (odd && u == (U - 1) / 2)
                {
                    amp = gBase * centreG;
                }
                else
                {
                    const bool inner = (!odd) && (u == U / 2 - 1 || u == U / 2);
                    amp = gBase * (inner ? centreG : outerG) * total;
                    const bool leftLane = u < (U / 2);
                    wl = leftLane ? sa : sb;
                    wr = leftLane ? sb : sa;
                }
            }
            un.gL = amp * wl * panL * tick.level * typeGain * gNorm;
            un.gR = amp * wr * panR * tick.level * typeGain * gNorm;
            if (!anyPlaying)
            {
                un.gPrevL = un.gL;
                un.gPrevR = un.gR;
            }
        }
    }
    for (int u = U; u < kMaxU; ++u)
        uni[u].gL = uni[u].gR = 0.0f;
    // ---- the region and speed shared by the sample, granular and spectral types
    const float start = clamp01 (v[lk_sStart] * 0.01f), end = clamp01 (v[lk_sEnd] * 0.01f);
    float loopLo = clamp01 (v[lk_sLoopStart] * 0.01f), loopHi = clamp01 (v[lk_sLoopEnd] * 0.01f);
    if (v[lk_sLoopRelative] >= 0.5f)
    {
        loopLo = start + loopLo * (end - start);
        loopHi = start + loopHi * (end - start);
    }
    const int lm = static_cast<int> (v[lk_sLoopMode] + 0.5f);
    sampleosc::LoopMode loopMode = sampleosc::LoopMode::none;
    switch (lm)
    {
        case 1: loopMode = sampleosc::LoopMode::forward; break;
        case 2: loopMode = sampleosc::LoopMode::reverse; break;
        case 3: loopMode = sampleosc::LoopMode::pingPong; break;
        case 4: loopMode = sampleosc::LoopMode::tailed; break;
        default: break;
    }
    // imported sliced sample: the tail after the slice end is -36 dB at 0.2 s and below -60 dB after, the slice is played as with the loop off
    if (sliced && tick.law == 1 && lm == 4)
        loopMode = sampleosc::LoopMode::none;
    const double fileSeconds = haveSample ? static_cast<double> (smp->view.numFrames) / smp->view.sampleRate : 1.0;
    sampleFrames_ = haveSample ? static_cast<double> (smp->view.numFrames) : 0.0;
    const float scanRange = static_cast<float> (1 << std::clamp (static_cast<int> (v[lk_sScanRange] + 0.5f), 0, 3));
    double speed = static_cast<double> (v[lk_sScan]) * 0.01 * scanRange;
    if (v[lk_sScanReverse] >= 0.5f)
        speed = -speed;
    if (v[lk_sScanLockTempo] >= 0.5f)
        speed *= lp.bpm / 120.0;
    if (v[lk_sScanToBpm] >= 0.5f)
    {
        const double target = static_cast<double> (std::max (v[lk_sLengthBeats], 0.01f)) * 60.0 / std::max (static_cast<double> (lp.bpm), 1.0);
        speed *= (std::fabs (end - start) * fileSeconds) / target;
    }
    rateSpeed = speed;
    const float crossFadeFrac = [&]
    {
        const double loopSec = std::fabs (loopHi - loopLo) * fileSeconds;
        return loopSec > 1.0e-6 ? clamp01 (static_cast<float> (v[lk_sLoopXfade] * 0.001 / loopSec)) : 0.0f;
    }();

    if (type == kOscTypeSample)
    {
        sparams.rootKey = 60;
        sparams.pitchTracking = true;
        sparams.loopMode = loopMode;
        if (!sliced)
        {
            sparams.startOffset = start;
            sparams.endOffset = end;
        }
        sparams.loopStart = loopLo;
        sparams.loopEnd = loopHi;
        sparams.loopCrossfade = crossFadeFrac;
        sparams.reverse = v[lk_sReverse] >= 0.5f;
        static const float kFadeMs[9] = { 0.0f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f, 32.0f, 64.0f, 128.0f };
        sparams.edgeFadeMs = kFadeMs[std::clamp (static_cast<int> (v[lk_sFadeEdges] + 0.5f), 0, 8)];
        sparams.quality = static_cast<sampleosc::QualityTier> (std::clamp (lp.quality, 0, 2));
        sparams.classicPingPongXfade = tick.law == 1;
        sparams.level = sliceSilent ? 0.0f : 1.0f;
        sparams.pan = 0.0f;
    }
    else if (type == kOscTypeGranular)
    {
        granular::GrainParams& g = gparams;
        g.regionLo = start;
        g.regionHi = end;
        g.loopMode = loopMode;
        g.loopLo = loopLo;
        g.loopHi = loopHi;
        g.loopGrains = v[lk_gLoopGrains] >= 0.5f;
        g.loopCrossfade = crossFadeFrac;
        g.manual = v[lk_gManual] >= 0.5f;
        g.position = clamp01 (v[lk_gPosition] * 0.01f);
 float scanKt = 1.0f;
 if (v[lk_gScanKeytrack] >= 0.5f)
 {
 if (! cache_.scanKey || ! (cache_.scanKeySemis == lp.noteSemis))
 {
 cache_.scanKeyRatio = semitonesToRatio (lp.noteSemis - 60.0f);
 cache_.scanKeySemis = lp.noteSemis;
 cache_.scanKey = true;
 }
 scanKt = cache_.scanKeyRatio;
 }
 g.scanSpeed = static_cast<float> (speed) * scanKt;
        const int dm = static_cast<int> (v[lk_gDensityMode] + 0.5f), lmod = static_cast<int> (v[lk_gLengthMode] + 0.5f);
        float lengthSec = std::max (v[lk_gLength], 1.0f) * 0.001f;
        if (lmod == 1)
            lengthSec = divisionBeats (static_cast<int> (v[lk_gLengthSync] + 0.5f)) * 60.0f / std::max (lp.bpm, 1.0f);
        float density = std::clamp (v[lk_gDensity], 0.1f, 1000.0f);
        if (dm == 1)
            density = lp.bpm / 60.0f / divisionBeats (static_cast<int> (v[lk_gDensitySync] + 0.5f));
        else if (dm == 2)
            density = std::max (1.0f, v[lk_gDensityGrains]) / std::max (lengthSec, 1.0e-3f);
        density = std::clamp (density, 0.1f, 1000.0f);
        if (lmod == 2)
            lengthSec = std::max (v[lk_gLengthPercent], 5.0f) * 0.01f / density;
        g.densityHz = density;
        g.lengthSec = std::clamp (lengthSec, 0.001f, 8.0f);
        g.maxGrains = std::clamp (static_cast<int> (v[lk_gMaxGrains]) / U, 1, granular::kMaxGrains);
        g.shape = static_cast<granular::WindowShape> (std::clamp (static_cast<int> (v[lk_gWindowShape] + 0.5f), 0, granular::kNumWindowShapes - 1));
        g.windowAmount = clamp01 (v[lk_gWindowAmount] * 0.01f);
        g.windowSkew = std::clamp (v[lk_gWindowSkew] * 0.01f, -1.0f, 1.0f);
        g.randOffset = clamp01 (v[lk_gRandOffset] * 0.01f);
        g.randDir = clamp01 (v[lk_gRandDir] * 0.01f);
        g.reverseGrains = v[lk_gReverseGrains] >= 0.5f;
        g.classicOverlapNorm = tick.law == 1;
        g.randPitch = v[lk_gRandPitch];
        g.randLength = clamp01 (v[lk_gRandLength] * 0.01f);
        g.randPan = clamp01 (v[lk_gRandPan] * 0.01f);
        g.randGain = clamp01 (v[lk_gRandLevel] * 0.01f);
        g.randWindow = clamp01 (v[lk_gRandWindow] * 0.01f);
        g.randSkew = clamp01 (v[lk_gRandSkew] * 0.01f);
        g.randWarp[0] = clamp01 (v[lk_gRandWarp] * 0.01f);
        g.randWarp[1] = clamp01 (v[lk_gRandWarp2] * 0.01f);
        g.shapeFn = &shapeFn;
        for (int s = 0; s < 2; ++s)
        {
            g.shapeType[s] = isPointwiseWarp (tick.warp[s]) ? tick.warp[s] : -1;
            g.shapeAmount[s] = tick.warpAmount[s];
        }
        g.gain = 1.0f;
    }
    else if (type == kOscTypeSpectral)
    {
        spectral::SpectralParams& s = specParams;
        s.scratch = lp.scratch;
        s.hostRate = sr;
        s.regionLo = start;
        s.regionHi = end;
        s.loopMode = loopMode;
        s.loopLo = loopLo;
        s.loopHi = loopHi;
        s.manual = v[lk_pManual] >= 0.5f;
        s.position = clamp01 (v[lk_pPosition] * 0.01f);
 float scanKt = 1.0f;
 if (v[lk_pScanKeytrack] >= 0.5f)
 {
 if (! cache_.scanKey || ! (cache_.scanKeySemis == lp.noteSemis))
 {
 cache_.scanKeyRatio = semitonesToRatio (lp.noteSemis - 60.0f);
 cache_.scanKeySemis = lp.noteSemis;
 cache_.scanKey = true;
 }
 scanKt = cache_.scanKeyRatio;
 }
 s.scanSpeed = static_cast<float> (speed) * scanKt;
        s.freqLoHz = std::clamp (v[lk_pFreqLo], 20.0f, 20000.0f);
        s.freqHiHz = std::clamp (v[lk_pFreqHi], 20.0f, 20000.0f);
        s.bandSmooth = v[lk_pLohiSmooth] >= 0.5f;
        s.bandPostWarp = v[lk_pLohiPost] >= 0.5f;
        s.phaseLock = v[lk_pPhaseLock] >= 0.5f;
        s.transients = v[lk_pTransients] >= 0.5f;
        s.freqShiftHz = v[lk_pFreqShift];
        for (int k = 0; k < 2; ++k)
        {
            const int wt = tick.warp[k];
            s.warpType[k] = wt >= kFirstSpectralWarp && wt <= kLastSpectralWarp ? wt - kFirstSpectralWarp : -1;
            s.warpAmount[k] = tick.warpAmount[k];
            s.warpVar[k] = clamp01 (tick.warpPhase[k]);
        }
        for (int e = 0; e < 3; ++e)
            s.external[e] = nullptr;
        for (int k = 0; k < 2; ++k)
            if (s.warpType[k] >= 0 && spectral::isExternalWarp (s.warpType[k]) && ! extMag.empty() && ! ring.empty())
            {
                const int e = spectral::externalSource (s.warpType[k]);
                if (e < 0 || e >= 3)
                    continue;
                s.external[e] = extMag.data() + e * spectral::kBins;
                if (!extValid[e] || extSamples[e] >= spectral::kStartStep)
                {
                    // the refresh point of this source. Its spectrum is computed when a frame reads it (startPendingSpectral (), renderType ()): a voice makes a
                    // frame every kHop samples, so with fewer than kStartSteps unison voices most refresh points are read by nobody.
                    extValid[e] = true;
                    extSamples[e] = 0;
                    extStale[e] = true;
                    if ((synthyboy::measure::off() & synthyboy::measure::kExtSpectra) != 0) // measurements only: the form before the lazy spectra
                        computeExternalSpectrum (e);
                }
            }
        s.gain = 1.0f;
        // the spectral filter: a wavetable frame (flt_use) or the drawn mask
        const float cut = std::clamp (v[lk_pCut] * 0.01f, -1.0f, 1.0f), mix = clamp01 (v[lk_pMix] * 0.01f);
        const Wavetable* fwt = nullptr;
        int fltTableChoice = -1;
        if (v[lk_fltUse] >= 0.5f && haveSample)
        {
            fltTableChoice = std::clamp (static_cast<int> (v[lk_fltTable] + 0.5f), 0, kNumWavetableChoices - 1);
            fwt = fltTableChoice == kWavetablePresetTable ? (content != nullptr && oscIndex >= 0 && oscIndex < 4 ? content->userTable[oscIndex].get() : nullptr) : builtinWavetableIfReady (fltTableChoice);   // audio thread
            if (fltTableChoice != kWavetablePresetTable)
            {
                if (fwt != nullptr)
                    heldFlt_ = fwt;   // a table not built yet: the one this oscillator's filter had (never a substitute)
                else
                    fwt = heldFlt_;
            }
        }
        if (fwt != nullptr && ! filterGain.empty())
        {
            const float pos = std::round (clamp01 (v[lk_fltFrame] * 0.01f) * static_cast<float> (std::max (fwt->numFrames() - 1, 0)) * 256.0f) / 256.0f;
            if (pos != lastFltPos || fltTableChoice != lastFltTable || cut != lastCut || mix != lastMix || lastFilterOsc != -2 - oscIndex)
            {
                const Wavetable::KeyPair kp = fwt->locate (pos);
                const float sc = fwt->scale();
                const int16_t* a = fwt->cycle (kp.a, 0);
                const int16_t* b = (fwt->numKeys() > 1 && kp.w > 0.0f) ? fwt->cycle (kp.a + 1, 0) : nullptr;
                const float invScale = 0.125f * sc;
                float fltX[257], fltY[257];
                for (int j = 0; j < 257; ++j)
                {
                    float sum = 0.0f;
                    const int baseIdx = j * 8;
                    for (int k = -4; k < 4; ++k)
                    {
                        const int idx = (baseIdx + k) & (Wavetable::kCycle - 1);
                        const float va = static_cast<float> (a[idx]);
                        sum += b != nullptr ? lerp (va, static_cast<float> (b[idx]), kp.w) : va;
                    }
                    fltX[j] = static_cast<float> (j) * (1.0f / 256.0f);
                    fltY[j] = clamp01 ((sum * invScale + 1.0f) * 0.5f);
                }
                spectral::buildFilterGains (filterGain.data(), fltX, fltY, 257, cut, mix, smp->analysis.fileRate() / spectral::kFftSize);
                lastFltPos = pos;
                lastFltTable = fltTableChoice;
                lastCut = cut;
                lastMix = mix;
                lastFilterOsc = -2 - oscIndex;
            }
            s.filterGain = filterGain.data();
        }
        else if (content != nullptr && oscIndex >= 0 && oscIndex < 4 && !content->specFilterX[oscIndex].empty() && haveSample && ! filterGain.empty())
        {
            const std::vector<float>& fx = content->specFilterX[oscIndex];
            if (cut != lastCut || mix != lastMix || lastFilterOsc != oscIndex)
            {
                spectral::buildFilterGains (filterGain.data(), fx.data(), content->specFilterY[oscIndex].data(), static_cast<int> (fx.size()), cut, mix,
                                            smp->analysis.fileRate() / spectral::kFftSize);
                lastCut = cut;
                lastMix = mix;
                lastFilterOsc = oscIndex;
                lastFltTable = -1;
            }
            s.filterGain = filterGain.data();
        }
        else
            s.filterGain = nullptr;
    }

    // ---- the note starts (first period of the note, or a type change)
    if (!noteStarted[type])
    {
        noteStarted[type] = true;
        rng.seed (lp.serial * 977u + static_cast<uint32_t> (oscIndex) * 31u + static_cast<uint32_t> (type));
        randomPerNote = rng.uni();
        {
            SB_SECTION (sections::libNoteStart);
            beginType (type);
        }
    }
    else if (type == kOscTypeSpectral && specPending_ != 0)
    {
        SB_SECTION (sections::libNoteStart);
        startPendingSpectral();   // the voices of the note that did not fit the start budget ask again, once per control period
    }
    if (type == kOscTypeSample && ! sampleVoices.empty())
    {
        auto sp = sparams;
        if (loopExited_)
            sp.loopMode = sampleosc::LoopMode::none;
        const int lim = std::min (U, static_cast<int> (sampleVoices.size()));
        for (int u = 0; u < lim; ++u)
        {
            sampleosc::SampleVoice& sv = sampleVoices[static_cast<size_t> (u)];
            sv.setParams (sp);
            sv.setSemitoneOffset (uni[u].semis);
            sv.setSpeedMultiplier (rateSpeed);
        }
    }
    if (type == kOscTypeMultisample && lp.chokeLatest != nullptr)
        for (auto& l : layers)
            if (l.voice.isActive() && l.voice.offBy() > 0 && l.voice.offBy() < multisample::kMaxGroups && lp.chokeLatest[l.voice.offBy()] > l.voice.startSequence())
                l.voice.noteOff (l.voice.offFast());
    anyPlaying = true;
}

bool LibOsc::hasClassicLayerTail() const noexcept
{
    return cur == kOscTypeMultisample && tick.law == 1
        && std::any_of (layers.begin(), layers.end(), [] (const Layer& layer) { return layer.voice.isActive(); });
}

float LibOsc::readPosition() const noexcept
{
    const int t = cur;
    if (t == kOscTypeSample && ! sampleVoices.empty())
        return sampleVoices[0].playheadFraction();
    if (t == kOscTypeGranular && ! grainVoices.empty())
        return grainVoices[0].isActive() ? static_cast<float> (std::min (1.0, std::max (0.0, grainVoices[0].playhead()))) : -1.0f;
    if (t == kOscTypeMultisample)
    {
        for (const Layer& l : layers)
            if (l.voice.isActive())
                return l.voice.headFraction();
    }
    return -1.0f;
}

int LibOsc::readGrains (float* pos, float* life, int maxN) const noexcept
{
    const int t = cur;
    if (t != kOscTypeGranular || grainVoices.empty() || ! grainVoices[0].isActive())
        return 0;
    return grainVoices[0].snapshot (pos, life, maxN);
}

void LibOsc::beginType (int type) noexcept
{
    headFrac_ = -1.0f;
    const ContentSet* cs = boundSet;
    const float* v = lp.v;
    const int oi = oscIdx;
    const ContentSet::Sample* smp = cs != nullptr ? &cs->sample[oi] : nullptr;
    const bool haveSample = smp != nullptr && smp->valid;
    const float phase = lp.v[lk_phase] * (1.0f / 360.0f), rp = clamp01 (v[lk_randomPhase] * 0.01f);
    const float r0 = randomPerNote;
    auto startFraction = [&] (int u) noexcept
    {
        const float tu = U > 1 ? static_cast<float> (u) / static_cast<float> (U - 1) : 0.0f;
        const float ru = rng.uni();
        float f = phase + rp * r0 + clamp01 (v[lk_sUniStart] * 0.01f) * ru + clamp01 (v[lk_sUniSpan] * 0.01f) * tu;
        return f - std::floor (f);
    };
    if (type == kOscTypeSample && haveSample && ! sampleVoices.empty())
    {
        (void) smp;
        const int lim = std::min (U, static_cast<int> (sampleVoices.size()));
        for (int u = 0; u < lim; ++u)
        {
            sampleosc::SampleVoice& sv = sampleVoices[static_cast<size_t> (u)];
            sv.reset();
            sv.noteOn (60, 1.0f, &smp->view, sparams);
            sv.seekFraction (startFraction (u));
        }
    }
    else if (type == kOscTypeGranular && haveSample && ! grainVoices.empty())
    {
        const int pattern = static_cast<int>(v[lk_gSpawnPattern] + 0.5f);
        const int lim = std::min (U, static_cast<int> (grainVoices.size()));
        for (int u = 0; u < lim; ++u)
        {
            const float f = static_cast<float> (u) / static_cast<float> (lim);
            float spawn = 0.0f;
            if (pattern == 1)
                spawn = f;
            else if (pattern == 2)
                spawn = std::exp2 (f) - 1.0f;
            else if (pattern == 3)
                spawn = rng.uni();
            grainVoices[static_cast<size_t> (u)].reset();
            gparams.pitchRatio = ratioOf (uni[u]);
            grainVoices[static_cast<size_t> (u)].noteOn (&smp->view, gparams, lp.serial * 131u + static_cast<uint32_t> (u) * 17u + static_cast<uint32_t> (oi), spawn,
                                                         v[lk_gJumpStart] >= 0.5f, startFraction (u));
        }
    }
    else if (type == kOscTypeSpectral && haveSample && smp->analysis.valid() && lp.scratch != nullptr && ! specVoices.empty())
    {
        // the start positions are drawn now, in unison order, whenever a voice may start: the draws do not depend on how long a voice waits for the start ledger
        const int n = std::min (U, static_cast<int> (specVoices.size()));
        for (int u = 0; u < n; ++u)
        {
            specVoices[static_cast<size_t> (u)].reset();
            specStartFrac_[u] = startFraction (u);
        }
        specPending_ = static_cast<uint8_t> ((1u << n) - 1u);
        specReleasePending_ = false;
        startPendingSpectral();
    }
    else if (type == kOscTypeMultisample && cs != nullptr && cs->instrument[oi] != nullptr && ! layers.empty())
    {
        const multisample::Instrument& inst = *cs->instrument[oi];
        for (auto& l : layers)
            l.voice.reset();
        noteVelocity127 = std::clamp (static_cast<int> (lp.velocity * 127.0f + 0.5f), 1, 127);
        noteVelocity01 = tick.law == 1 ? lp.velocity : -1.0f;
        // the source picks the zone by the played key plus static transposition (without continuous fine/LFO pitch modulation)
        zoneKey_ = tick.law == 1 ? std::clamp (lp.key + static_cast<int> (std::lround (lp.zoneTranspose)), 0, 127) : lp.key;
        const int key = tick.law == 1
            ? std::clamp (zoneKey_ - static_cast<int> (std::lround (v[lk_mTimbre] * 0.01f)), 0, 127)
            : multisample::Instrument::timbreKey (zoneKey_, std::clamp (v[lk_mTimbre] * 0.01f, -1.0f, 1.0f));
        int zones[multisample::kMaxLayers];
        numHeld = inst.selectZones (key, noteVelocity127, rng.uni(), lp.serial, lp.switchKey >= 0 ? lp.switchKey : inst.switchDefault(), zones, multisample::kMaxLayers);
        multisample::EnvelopeSettings env;
        const bool over = v[lk_mOverride] >= 0.5f;
        env.delay = v[lk_mDelay] * 0.001f;
        env.attack = v[lk_mAttack] * 0.001f;
        env.hold = v[lk_mHold] * 0.001f;
        env.decay = v[lk_mDecay] * 0.001f;
        env.sustain = clamp01 (v[lk_mSustain] * 0.01f);
        env.release = v[lk_mRelease] * 0.001f;
        const float fallbackRel = tick.law == 1 && !over ? 0.5f : -1.0f;
        const bool classicVel = tick.law == 1;
        const float velTrack = v[lk_mVelOverride] >= 0.5f ? v[lk_mVelTrack] : -1.0f;
        if (numHeld > 0)
        {
            lastZone_ = zones[0];
            lastKey_ = lp.key;
        }
        // choke groups (07 7a.4): the slot has one counter of started notes and one table of the latest note that started a zone of each group
        uint32_t seq = lp.serial;
        if (lp.chokeLatest != nullptr && lp.chokeCounter != nullptr)
        {
            for (int h = 0; h < numHeld; ++h)
            {
                const int grp = inst.zone (zones[h]).region.group;
                if (grp > 0 && grp < multisample::kMaxGroups)
                    lp.chokeLatest[grp] = *lp.chokeCounter + 1;
            }
            seq = ++*lp.chokeCounter;
        }
        const int lim = std::min (U, maxUnison_);
        for (int h = 0; h < numHeld; ++h)
        {
            heldZones[h] = zones[h];
            layerCount[h] = lim;
            for (int u = 0; u < lim; ++u)
                layers[static_cast<size_t> (h * maxUnison_ + u)].voice.noteOn (inst, zones[h], zoneKey_, noteVelocity127, over ? &env : nullptr, velTrack, seq,
                                                                               static_cast<sampleosc::QualityTier> (std::clamp (lp.quality, 0, 2)), fallbackRel, classicVel, noteVelocity01, classicVel);
        }
    }
}

void LibOsc::startPendingSpectral() noexcept
{
    const ContentSet* cs = boundSet;
    const ContentSet::Sample* smp = cs != nullptr && oscIdx >= 0 && oscIdx < 4 ? &cs->sample[oscIdx] : nullptr;
    if (smp == nullptr || !smp->valid || !smp->analysis.valid() || lp.scratch == nullptr || specVoices.empty())
    {
        specPending_ = 0;
        specReleasePending_ = false;
        return;
    }
    const int n = std::min (U, static_cast<int> (specVoices.size()));
    specPending_ = static_cast<uint8_t> (specPending_ & ((1u << n) - 1u));   // (the unison voices that are no longer rendered do not start)
    bool smears = false;
    for (int w = 0; w < 2; ++w)
        smears = smears || (specParams.warpType[w] == static_cast<int> (spectral::Warp::smear) && specParams.warpAmount[w] > 0.0f);
    const int channels = smp->analysis.channels() > 1 ? 2 : 1;
    for (int u = 0; u < n; ++u)
    {
        if ((specPending_ & (1u << u)) == 0)
            continue;
        // the frames of a voice come every kHop samples: the voices of a chord and of the unison start at different offsets inside their hop (a quarter of a hop apart), so that in the steady
        // state every block carries about a quarter of their frames and not all of them every fourth block. The note serial counts the notes of the engine (the same for a render and its
        // repetition), the unison voice and the oscillator move the start on, so notes struck together and their voices fall on different quarters.
        const uint32_t quarter = (lp.serial * static_cast<uint32_t> (U) + static_cast<uint32_t> (u) + 2u * static_cast<uint32_t> (oscIdx)) % static_cast<uint32_t> (spectral::kStartSteps);
        const int offset = static_cast<int> (quarter) * spectral::kStartStep;
        // the start ledger (tier low): the voice starts when the start work of this and the next blocks fits the budget, in the order of the note serial; disabled it always says yes
        if (!lp.scratch->start.request (spectral::startKey (lp.serial, oscIdx, u), spectral::SpectralVoice::startPattern (offset, smears, channels)))
            continue;   // the later unison voices ask too: they register now and wait behind this one in key order (their wait counts from the note start)
        spectral::SpectralVoice& sv = specVoices[static_cast<size_t> (u)];
        sv.setReferenceKernels (lp.referenceKernels);
        specParams.pitchRatio = ratioOf (uni[u]);
        ensureExternalSpectra();   // the frames of the note start read them
        sv.noteOn (&smp->analysis, specParams, specStartFrac_[u], offset);
        specPending_ = static_cast<uint8_t> (specPending_ & ~(1u << u));
        if (specReleasePending_)
            sv.releaseLoop();
    }
    if (specPending_ == 0)
        specReleasePending_ = false;
}

void LibOsc::noteOff (bool loopExit) noexcept
{
    if (loopExit || sparams.loopMode == sampleosc::LoopMode::tailed)
        loopExited_ = true;
    for (auto& v : sampleVoices)
        if (v.isActive() && (loopExit || sparams.loopMode == sampleosc::LoopMode::tailed))
            v.releaseLoop();
    for (auto& v : grainVoices)
        if (loopExit || gparams.loopMode == sampleosc::LoopMode::tailed)
            v.releaseLoop();
    for (auto& v : specVoices)
        if (loopExit || specParams.loopMode == sampleosc::LoopMode::tailed)
            v.releaseLoop();
    if (specPending_ != 0 && (loopExit || specParams.loopMode == sampleosc::LoopMode::tailed))
        specReleasePending_ = true;   // a voice that has not started has nothing to release yet: it is released when it starts
    if (cur == kOscTypeMultisample && ! layers.empty() && boundSet != nullptr && oscIdx >= 0 && oscIdx < 4 && boundSet->instrument[oscIdx] != nullptr)
    {
        const multisample::Instrument& inst = *boundSet->instrument[oscIdx];
        for (auto& l : layers)
            if (l.voice.isActive())
                l.voice.noteOff (false);
        int zones[multisample::kMaxLayers];
        const int n = inst.selectReleaseZones (zoneKey_, noteVelocity127, rng.uni(), lp.serial, lp.switchKey >= 0 ? lp.switchKey : inst.switchDefault(), zones,
                                               multisample::kMaxLayers);
        const int lim = std::min (U, maxUnison_);
        for (int h = 0; h < n; ++h)
            for (int u = 0; u < lim; ++u)
                layers[static_cast<size_t> ((multisample::kMaxLayers + h) * maxUnison_ + u)].voice.noteOn (inst, zones[h], zoneKey_, noteVelocity127, nullptr, -1.0f, lp.chokeCounter != nullptr ? ++*lp.chokeCounter : lp.serial,
                                                                                                         static_cast<sampleosc::QualityTier> (std::clamp (lp.quality, 0, 2)), -1.0f,
                                                                                                         tick.law == 1, noteVelocity01, tick.law == 1);
    }
}

float LibOsc::modulator (int /*warpType*/, int slot, const float* const* cross, int k, float& m) const noexcept
{
    const int cs = tick.warpSrc[slot];
    m = cs >= 0 && cross != nullptr && cross[cs] != nullptr ? cross[cs][k] : 0.0f;
    return m;
}

void LibOsc::renderType (int type, int t0, int n, float* L, float* R, const float* const* cross, float invP) noexcept
{
    const bool pointwiseOnVoice = type == kOscTypeSample || type == kOscTypeMultisample;
    // frequency modulation of the read speed (sample and granular types) and the sample domain warps
    bool fm = false;
    float modA[2] = { 0, 0 };
    int fmKind[2] = { 0, 0 };
    for (int s = 0; s < 2; ++s)
    {
        const int w = tick.warp[s];
        switch (w)
        {
            case kWarpFmA: case kWarpFmB: case kWarpFmLinA: case kWarpFmLinB: case kWarpFmTzA: case kWarpFmTzB: fmKind[s] = 1; fm = true; break;
            case kWarpFmExpA: case kWarpFmExpB: fmKind[s] = 2; fm = true; break;
            default: break;
        }
        modA[s] = tick.warpAmount[s];
    }
 float rateBuf[kControlPeriod];
    float* rm = nullptr;
    if (fm && (type == kOscTypeSample || type == kOscTypeGranular))
    {
        for (int k = 0; k < n; ++k)
        {
            float rate = 1.0f;
            for (int s = 0; s < 2; ++s)
                if (fmKind[s] != 0)
                {
                    float m;
                    modulator (tick.warp[s], s, cross, k, m);
                    const float a2 = 4.0f * modA[s] * modA[s] * m;
                    rate *= fmKind[s] == 1 ? std::max(1.0f + a2, 0.0f) : std::exp2 (a2);
                }
 rateBuf[k] = rate;
        }
 rm = rateBuf;
    }
    // precompute per-block constants for Quantize and Granular 1-pole LPF/HPF warps.
    float quantizeLevels[2] = { 0.0f, 0.0f };
    float granFilterG[2] = { 0.0f, 0.0f };
    for (int s = 0; s < 2; ++s)
    {
        const int w = tick.warp[s];
        const float a = tick.warpAmount[s];
        if (w == kWarpQuantize)
            quantizeLevels[s] = std::exp2 (1.0f + 14.0f * (1.0f - a) * (1.0f - a) * (1.0f - a));
        else if (type == kOscTypeGranular && (w == kWarpFilterLpf || w == kWarpFilterHpf))
        {
            // Measured Granular kFilterLPF / kFilterHPF: fixed-Hz 1-pole filter (~45.6 / 42.0 * 2^(10*a)).
            const float fc = (w == kWarpFilterLpf ? 45.6f : 42.0f) * std::exp2 (10.0f * clamp01 (a));
            const float x = std::min (6.2831853f * fc / static_cast<float> (std::max (8000.0, sr)), 8.0f);
            granFilterG[s] = x / (1.0f + x);
        }
    }
    const bool libWarpAa = tick.law != 1 && (aa::off () & aa::kLibWarp) == 0;
    auto postWarp = [&] (float y, int k, int u, int ch, bool applyPointwise) noexcept
    {
        for (int s = 0; s < 2; ++s)
        {
            const int w = tick.warp[s];
            if (w == kWarpNone)
                continue;
            const float a = tick.warpAmount[s];
            if (w == kWarpRmA || w == kWarpRmB || w == kWarpAmA || w == kWarpAmB)
            {
                float m;
                modulator (w, s, cross, k, m);
                if (tick.law == 1)
                    y = classicAmRmSample (w, s, tick.warpSrc[s], y, a, m);
                else if (w == kWarpRmA || w == kWarpRmB)
                    y *= 1.0f + a * (m - 1.0f);
                else
                    y *= (1.0f - a) + a * (0.5f + 0.5f * m);
            }
            else if (type == kOscTypeGranular && (w == kWarpFilterLpf || w == kWarpFilterHpf))
            {
                float& z = postAa[u][ch][s].y;
                z += granFilterG[s] * (y - z);
                y = (w == kWarpFilterLpf) ? z : (y - z);
            }
            else if (applyPointwise && w == kWarpQuantize)
            {
                const float levels = quantizeLevels[s];
                if (libWarpAa)
                    y = warpadaa::stepQuantize (postAa[u][ch][s], y, levels);
                else
                    y = std::round (y * levels) / levels;
            }
            else if (applyPointwise && w >= kWarpDistTube && w <= kWarpDistSoftSat)
            {
                const int effW = tick.law == 1 ? classicWavetableWarp (w) : w;
                if (libWarpAa)
                    y = warpadaa::step (effW, postAa[u][ch][s], y, a, false);
                else
                    y = warpSample (effW, y, a, 0.0f);
            }
        }
        return y;
    };
    const bool anyPost = tick.warp[0] != 0 || tick.warp[1] != 0;
    float a[kControlPeriod], b[kControlPeriod];
    // Sample: +64 * a frames (measured on pd_025_k48); MultiSample: -64 * a^2 frames (measured on the brass osc1 self PD sweep)
    auto computeSelfPdFrames = [&] (bool multiSample) noexcept -> double
    {
        if (tick.law != 1)
            return 0.0;
        double frames = 0.0;
        for (int s = 0; s < 2; ++s)
            if (tick.warp[s] == kWarpPdSelf)
            {
                const double a = static_cast<double> (tick.warpAmount[s]);
                frames += multiSample ? -64.0 * a * a : 64.0 * a;
            }
        return frames;
    };
    auto computeExtPd = [&] (double srate, int rootKey, double* extPd) noexcept -> const double*
    {
        if (tick.law != 1)
            return nullptr;
        bool anyPd = false;
        std::fill_n (extPd, n, 0.0);
        const double baseHz = 440.0 * std::exp2 ((static_cast<double> (rootKey) - 69.0) / 12.0);
        const double cycleFrames = (srate > 0.0 && baseHz > 0.0) ? (srate / baseHz) : 183.46;
        for (int s = 0; s < 2; ++s)
        {
            const int w = tick.warp[s];
            if (w == kWarpPdA || w == kWarpPdB || w == kWarpPdAClassic || w == kWarpPdBClassic || (w >= kWarpPdNoiseClassic && w <= kWarpPdF2Classic))
            {
                const float wa = tick.warpAmount[s];
                const double a2 = static_cast<double> (wa) * static_cast<double> (wa);
                const double kSrc = (tick.warpSrc[s] == 3) ? (2.0 / 3.0) : 0.70710678;
                const double amp = 10.55 * kSrc * (a2 * a2) * cycleFrames;
                if (amp != 0.0)
                {
                    anyPd = true;
                    for (int k = 0; k < n; ++k)
                    {
                        float m = 0.0f;
                        modulator (w, s, cross, k, m);
                        extPd[k] -= amp * static_cast<double> (m);
                    }
                }
            }
        }
        return anyPd ? extPd : nullptr;
    };
    if (type == kOscTypeSample && ! sampleVoices.empty())
    {
        const double selfPdFrames = computeSelfPdFrames (false);
        double extPd[kControlPeriod] = {};
        const double* extPdPtr = (boundSet != nullptr && oscIdx >= 0 && oscIdx < 4 && boundSet->sample[oscIdx].valid)
            ? computeExtPd (boundSet->sample[oscIdx].data.sampleRate(), lp.pitchTrack ? sparams.rootKey : 60, extPd)
            : nullptr;
        const int lim = std::min (U, static_cast<int> (sampleVoices.size()));
        for (int u = 0; u < lim; ++u)
        {
            sampleosc::SampleVoice& sv = sampleVoices[static_cast<size_t> (u)];
            if (!sv.isActive())
            {
                if (u == 0)
                    headFrac_ = -1.0f;
                continue;
            }
            sv.setReferenceKernels (lp.referenceKernels);
            sv.setSelfPdFrames (selfPdFrames);
            sv.processModulated (a, b, n, rm, extPdPtr);
            if (u == 0)
                headFrac_ = sampleFrames_ > 1.0 ? static_cast<float> (std::min (1.0, std::max (0.0, sv.getPlayheadPosition() / sampleFrames_))) : -1.0f;
            if (! (anyPost && pointwiseOnVoice))
            {
                mixLane (L, a, uni[u].gPrevL, uni[u].gL, t0, n, invP);
                mixLane (R, b, uni[u].gPrevR, uni[u].gR, t0, n, invP);
                continue;
            }
            const float preScale = tick.law == 1 ? 1.41421356f : 1.0f;
            const float postScale = tick.law == 1 ? 0.70710678f : 1.0f;
            for (int k = 0; k < n; ++k)
            {
                const float t = static_cast<float> (t0 + k + 1) * invP;
                const float sl = postWarp (a[k] * preScale, k, u, 0, true) * postScale;
                const float sr2 = postWarp (b[k] * preScale, k, u, 1, true) * postScale;
                L[k] += sl * lerp (uni[u].gPrevL, uni[u].gL, t);
                R[k] += sr2 * lerp (uni[u].gPrevR, uni[u].gR, t);
            }
        }
    }
    else if (type == kOscTypeGranular && ! grainVoices.empty())
    {
        const int lim = std::min (U, static_cast<int> (grainVoices.size()));
        for (int u = 0; u < lim; ++u)
        {
            granular::GranularVoice& gv = grainVoices[static_cast<size_t> (u)];
            if (!gv.isActive())
                continue;
            granular::GrainParams gp = gparams;
            gp.pitchRatio = ratioOf (uni[u]);
            gv.setReferenceKernels (lp.referenceKernels);
            gv.process (gp, a, b, n, rm);
            const bool postWarped = tick.warp[0] == kWarpRmA || tick.warp[0] == kWarpRmB || tick.warp[0] == kWarpAmA || tick.warp[0] == kWarpAmB
                                    || tick.warp[0] == kWarpFilterLpf || tick.warp[0] == kWarpFilterHpf
                                    || tick.warp[1] == kWarpRmA || tick.warp[1] == kWarpRmB || tick.warp[1] == kWarpAmA || tick.warp[1] == kWarpAmB
                                    || tick.warp[1] == kWarpFilterLpf || tick.warp[1] == kWarpFilterHpf;
            if (! postWarped)
            {
                mixLane (L, a, uni[u].gPrevL, uni[u].gL, t0, n, invP);
                mixLane (R, b, uni[u].gPrevR, uni[u].gR, t0, n, invP);
                continue;
            }
            for (int k = 0; k < n; ++k)
            {
                const float t = static_cast<float> (t0 + k + 1) * invP;
                const float sl = postWarp (a[k], k, u, 0, false), sr2 = postWarp (b[k], k, u, 1, false);
                L[k] += sl * lerp (uni[u].gPrevL, uni[u].gL, t);
                R[k] += sr2 * lerp (uni[u].gPrevR, uni[u].gR, t);
            }
        }
    }
    else if (type == kOscTypeSpectral && ! specVoices.empty())
    {
        const int lim = std::min (U, static_cast<int> (specVoices.size()));
        for (int u = 0; u < lim; ++u)
        {
            spectral::SpectralVoice& sv = specVoices[static_cast<size_t> (u)];
            if (!sv.isActive() || specParams.scratch == nullptr)
                continue;
            spectral::SpectralParams sp = specParams;
            sp.pitchRatio = ratioOf (uni[u]);
            sv.setReferenceKernels (lp.referenceKernels);
            if (sv.frameDueWithin (n))
                ensureExternalSpectra();
            sv.process (sp, a, b, n);
            mixLane (L, a, uni[u].gPrevL, uni[u].gL, t0, n, invP);
            mixLane (R, b, uni[u].gPrevR, uni[u].gR, t0, n, invP);
        }
    }
    else if (type == kOscTypeMultisample && ! layers.empty() && boundSet != nullptr && oscIdx >= 0 && oscIdx < 4 && boundSet->instrument[oscIdx] != nullptr)
    {
        const multisample::Instrument& inst = *boundSet->instrument[oscIdx];
        const double selfPdFrames = computeSelfPdFrames (true);
        const int lim = std::min (U, maxUnison_);
        for (int u = 0; u < lim; ++u)
        {
            float vL[kControlPeriod] = {}, vR[kControlPeriod] = {};
            bool any = false;
            const bool classicPreGainWarp = tick.law == 1 && anyPost && pointwiseOnVoice;
            for (int slot = 0; slot < kSlots; ++slot)
            {
                Layer& l = layers[static_cast<size_t> (slot * maxUnison_ + u)];
                if (!l.voice.isActive())
                    continue;
                const int zi = l.voice.zoneIndex();
                float st = lp.transposeTune;
                const float center = static_cast<float> (inst.zone (zi).region.center);
                if (lp.pitchTrack)
                    st += lp.noteSemis - center;
                else
                    st += (lp.bendTrack ? lp.noteSemis - lp.noteRaw : 0.0f);
                st += uni[u].det;
                l.voice.setReferenceKernels (lp.referenceKernels);
                l.voice.setSelfPdFrames (selfPdFrames);
                double extPd[kControlPeriod] = {};
                const auto* zdata = inst.data (zi);
                const double* extPdPtr = computeExtPd (zdata != nullptr ? zdata->sampleRate() : sr, lp.pitchTrack ? inst.zone (zi).region.center : 60, extPd);
                if (classicPreGainWarp)
                {
                    // In classic mode, Sample/MultiSample waveshapers run on the raw SFZ sample amplitude (undoing SampleVoice's 1/sqrt(2) center pan) before region volume, velocity and ampeg.
                    l.voice.processDry (a, b, n, st, nullptr, extPdPtr);
                    for (int k = 0; k < n; ++k)
                    {
                        a[k] = postWarp (a[k] * 1.41421356f, k, u, 0, true) * 0.70710678f;
                        b[k] = postWarp (b[k] * 1.41421356f, k, u, 1, true) * 0.70710678f;
                    }
                    l.voice.finishAdd (vL, vR, a, b, n, 1.0f, 1.0f);
                }
                else
                {
                    l.voice.processAdd (vL, vR, a, b, n, st, nullptr, 1.0f, 1.0f, extPdPtr);
                }
                any = true;
            }
            if (any)
            {
                if (! (anyPost && pointwiseOnVoice) || classicPreGainWarp)
                {
                    mixLane (L, vL, uni[u].gPrevL, uni[u].gL, t0, n, invP);
                    mixLane (R, vR, uni[u].gPrevR, uni[u].gR, t0, n, invP);
                }
                else
                {
                    for (int k = 0; k < n; ++k)
                    {
                        const float t = static_cast<float> (t0 + k + 1) * invP;
                        const float sl = postWarp (vL[k], k, u, 0, true);
                        const float sr2 = postWarp (vR[k], k, u, 1, true);
                        L[k] += sl * lerp (uni[u].gPrevL, uni[u].gL, t);
                        R[k] += sr2 * lerp (uni[u].gPrevR, uni[u].gR, t);
                    }
                }
            }
        }
    }
}

void LibOsc::render (int t0, int n, float* L, float* R, const float* const* cross, float invP) noexcept
{
    if (cur == kOscTypeSpectral || from == kOscTypeSpectral)
    {
        bool needExt = false;
        for (int w = 0; w < 2; ++w)
        {
            const int wt = tick.warp[w];
            if (wt >= kFirstSpectralWarp && wt <= kLastSpectralWarp && spectral::isExternalWarp (wt - kFirstSpectralWarp))
                needExt = true;
        }
        if (needExt && ! ring.empty())
        {
            const int first = std::min (n, 2048 - ringPos);
            const int second = n - first;
            for (int e = 0; e < 3; ++e)
            {
                float* dst = ring.data() + static_cast<size_t> (e) * 2048u;
                if (extStale[e])
                {
                    // the samples this write replaces belong to the window of the spectrum that is not computed yet: they are kept; without room for them (a refresh point
                    // more than kExtKeep samples back: update () was not called in between) the spectrum is computed now
                    if (extSamples[e] + n > kExtKeep)
                    {
                        computeExternalSpectrum (e);
                    }
                    else
                    {
                        float* keep = ring.data() + 3 * 2048 + e * kExtKeep + extSamples[e];
                        std::memcpy (keep, dst + ringPos, static_cast<size_t> (first) * sizeof (float));
                        if (second > 0)
                            std::memcpy (keep + first, dst, static_cast<size_t> (second) * sizeof (float));
                    }
                }
                if (cross != nullptr && cross[e] != nullptr)
                {
                    std::memcpy (dst + ringPos, cross[e], static_cast<size_t> (first) * sizeof (float));
                    if (second > 0)
                        std::memcpy (dst, cross[e] + first, static_cast<size_t> (second) * sizeof (float));
                }
                else
                {
                    std::fill (dst + ringPos, dst + ringPos + first, 0.0f);
                    if (second > 0)
                        std::fill (dst, dst + second, 0.0f);
                }
                extSamples[e] += n;
            }
            ringPos = (ringPos + n) & 2047;
        }
    }
    std::fill (L, L + n, 0.0f);
    std::fill (R, R + n, 0.0f);
    if (cur == 0 && from <= 0)
        return;
    if (from < 0)
    {
        renderType (cur, t0, n, L, R, cross, invP);
        return;
    }
    const float r0 = clamp01 (static_cast<float> (fadePos) / static_cast<float> (fadeTotal));
    const float r1 = clamp01 (static_cast<float> (fadePos + n) / static_cast<float> (fadeTotal));
 float ml[kControlPeriod], mr[kControlPeriod];
    auto mixIn = [&] (int type, float g0, float g1)
    {
        if (type == 0)
            return;
        std::fill (ml, ml + n, 0.0f);
        std::fill (mr, mr + n, 0.0f);
        renderType (type, t0, n, ml, mr, cross, invP);
        for (int k = 0; k < n; ++k)
        {
            const float g = lerp (g0, g1, static_cast<float> (k + 1) / static_cast<float> (n));
            L[k] += ml[k] * g;
            R[k] += mr[k] * g;
        }
    };
    mixIn (cur, r0, r1);
    mixIn (from, 1.0f - r0, 1.0f - r1);
    fadePos += n;
    if (fadePos >= fadeTotal)
        from = -1;
}
} // namespace synth
} // namespace synthyboy

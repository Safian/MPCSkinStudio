// SynthyBoy - core/granular: the granular oscillator DSP.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/granular/granular.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#if defined(__ARM_NEON) && ! defined(SB_NO_NEON)
 #include <arm_neon.h>
 #include "../../engine/dsp/neon_cmp.h"
 #define SB_GRAIN_NEON 1
#else
 #define SB_GRAIN_NEON 0
#endif

// The scalar kernel and the vector kernel must compute the same bits: no fused multiply-add in either, on any compiler / CPU.
#if defined(__clang__)
 #pragma clang fp contract(off)
#elif defined(__GNUC__)
 #pragma GCC optimize ("fp-contract=off")
#endif

namespace synthyboy
{
namespace granular
{
namespace
{
constexpr int kTableSize = 1024;
constexpr double kPi = 3.14159265358979323846;

double baseWindow (WindowShape shape, double x) noexcept
{
    switch (shape)
    {
        case WindowShape::hann:           return 0.5 - 0.5 * std::cos (2.0 * kPi * x);
        case WindowShape::welch:          return 1.0 - (2.0 * x - 1.0) * (2.0 * x - 1.0);
        case WindowShape::gaussian:       return std::exp (-0.5 * ((x - 0.5) / 0.16) * ((x - 0.5) / 0.16));
        case WindowShape::blackmanHarris: return 0.35875 - 0.48829 * std::cos (2.0 * kPi * x) + 0.14128 * std::cos (4.0 * kPi * x) - 0.01168 * std::cos (6.0 * kPi * x);
        case WindowShape::sinc:
        {
            const double u = 10.0 * (x - 0.5);
            return std::fabs (u) < 1.0e-9 ? 1.0 : std::sin (kPi * u) / (kPi * u);
        }
        case WindowShape::tukey:
        {
            const double alpha = 0.5, edge = std::min (x, 1.0 - x);
            return edge >= alpha * 0.5 ? 1.0 : 0.5 - 0.5 * std::cos (2.0 * kPi * edge / alpha);
        }
        case WindowShape::triangle:       return 1.0 - std::fabs (2.0 * x - 1.0);
        case WindowShape::trapezoid:      return std::min(1.0, std::min (x, 1.0 - x) / 0.25);
        case WindowShape::expDec:         return std::exp (-6.0 * x);
        case WindowShape::expDecRev:      return std::exp (-6.0 * (1.0 - x));
    }
    return 0.0;
}

struct Windows
{
    float table[kNumWindowShapes][kTableSize + 2];
    Windows()
    {
        for (int s = 0; s < kNumWindowShapes; ++s)
            for (int i = 0; i < kTableSize + 2; ++i)
                table[s][i] = static_cast<float> (baseWindow (static_cast<WindowShape> (s), std::min (1.0, static_cast<double> (i) / kTableSize)));
    }
};

const Windows& windows() noexcept
{
    static const Windows w;
    return w;
}

float clamp01 (float v) noexcept { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : (v == v ? v : 0.0f)); }

/** 4 point cubic Hermite read of one channel of a mip level; zero outside the data. */
float hermite (const float* d, int64_t n, double pos) noexcept
{
    const int64_t i = static_cast<int64_t> (std::floor (pos));
    const float t = static_cast<float> (pos - static_cast<double> (i));
    const auto at = [&] (int64_t k) { return k >= 0 && k < n ? d[k] : 0.0f; };
    const float y0 = at (i - 1), y1 = at (i), y2 = at (i + 1), y3 = at (i + 2);
    const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}

void readSample (const SampleView& s, double pos, double rate, float& l, float& r) noexcept
{
    int m = 0;
    if (rate > 1.0 && s.numMipLevels > 1)
        m = std::min (s.numMipLevels - 1, static_cast<int> (std::ceil (std::log2 (rate))));
    if (m > 0 && s.mipLevels != nullptr)
    {
        const auto& lvl = s.mipLevels[m];
        const double p = pos / static_cast<double> (1 << m);
        l = hermite (lvl.channels[0], lvl.numFrames, p);
        r = s.numChannels > 1 ? hermite (lvl.channels[1], lvl.numFrames, p) : l;
        return;
    }
    l = hermite (s.channelData[0], s.numFrames, pos);
    r = s.numChannels > 1 ? hermite (s.channelData[1], s.numFrames, pos) : l;
}
// ---- the grain kernel --------------------------------------------------------------------------------------------------------------
// What does not change while a grain plays inside one block is computed once per grain and block (the window's peak and amount, the mip level of the read, the table of the shape);
// the per sample arithmetic is the reference loop's, expression by expression.

/** hermite () with the four taps read directly where they all lie inside the data (the same bits). */
inline float hermiteFast (const float* d, int n, double pos) noexcept
{
    // All four taps lie outside [0, n) when pos < -2 or pos >= n + 1 (also guards static_cast<int> against NaN/overflow UB).
    if (! (pos >= -2.0 && pos < static_cast<double> (n + 1)))
        return 0.0f;
    int i = static_cast<int> (pos); // 32 bit integers: a 64 bit conversion of a double is a library call on 32 bit ARM
    if (static_cast<double> (i) > pos)
        --i; // floor () of a negative position
    const float t = static_cast<float> (pos - static_cast<double> (i));
    float y0, y1, y2, y3;
    if (i >= 1 && i + 2 < n)
    {
        y0 = d[i - 1]; y1 = d[i]; y2 = d[i + 1]; y3 = d[i + 2];
    }
    else
    {
        const auto at = [&] (int k) { return k >= 0 && k < n ? d[k] : 0.0f; };
        y0 = at (i - 1); y1 = at (i); y2 = at (i + 1); y3 = at (i + 2);
    }
    const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + y1;
}

/** Where a grain reads for one mip level (readSample () of the reference picks the level from the rate, for every sample). */
struct GrainRead
{
    const float* ch[2] = { nullptr, nullptr };
    int n = 0;
    double invScale = 1.0;
    bool stereo = false;
    bool scaled = false;
    void set (const SampleView& s, int m) noexcept
    {
        stereo = s.numChannels > 1;
        if (m > 0 && s.mipLevels != nullptr)
        {
            const auto& lvl = s.mipLevels[m];
            ch[0] = lvl.channels[0];
            ch[1] = stereo ? lvl.channels[1] : nullptr;
            n = static_cast<int> (lvl.numFrames);
            invScale = 1.0 / static_cast<double> (1 << m); // a power of two: pos * invScale is pos / scale
            scaled = true;
        }
        else
        {
            ch[0] = s.channelData[0];
            ch[1] = stereo ? s.channelData[1] : nullptr;
            n = static_cast<int> (s.numFrames);
            invScale = 1.0;
            scaled = false;
        }
    }
    inline void read (double pos, float& l, float& r) const noexcept
    {
        const double p = scaled ? pos * invScale : pos;
        l = hermiteFast (ch[0], n, p);
        r = stereo ? hermiteFast (ch[1], n, p) : l;
    }
};

/** The mip level the reference picks for a read at `rate` (frames per output sample, > 0). */
inline int mipFor (const SampleView& s, double rate) noexcept
{
    if (rate > 1.0 && s.numMipLevels > 1)
        return std::min (s.numMipLevels - 1, static_cast<int> (std::ceil (std::log2 (rate))));
    return 0;
}

enum class LoopXFade { none, beforeWrap, afterWrap };
} // namespace

float windowValue (WindowShape shape, float x, float amount, float skew) noexcept
{
    x = clamp01 (x);
    amount = clamp01 (amount);
    skew = std::max (-1.0f, std::min (1.0f, skew == skew ? skew : 0.0f));
    const float peak = 0.5f + 0.45f * skew;
    const float u = x < peak ? 0.5f * x / peak : 0.5f + 0.5f * (x - peak) / (1.0f - peak);
    const float f = u * kTableSize;
    const int i = std::min (kTableSize - 1, static_cast<int> (f));
    const float* t = windows().table[static_cast<int> (shape) < kNumWindowShapes ? static_cast<int> (shape) : 0];
    const float w0 = t[i] + (t[i + 1] - t[i]) * (f - static_cast<float> (i));
    const float w = 1.0f + (w0 - 1.0f) * amount;
    const float ramp = std::min (1.0f, std::min (64.0f * x, 64.0f * (1.0f - x)));
    return w * ramp;
}

void GranularVoice::prepare (double hostSampleRate) noexcept
{
    windows(); // the tables are built here, not on the audio thread
    sampleRate_ = hostSampleRate > 1000.0 ? hostSampleRate : 44100.0;
}

void GranularVoice::reset() noexcept
{
    active_ = false;
    sample_ = nullptr;
    if (! grainsLive_)
        return;   // no grain was spawned since the last reset: every `active` is false already
    for (Grain& g : grains_)
        g.active = false;
    grainsLive_ = false;
}

int GranularVoice::activeGrains() const noexcept
{
    int n = 0;
    for (const Grain& g : grains_)
        n += g.active ? 1 : 0;
    return n;
}

int GranularVoice::snapshot (float* pos, float* life, int maxN) const noexcept
{
    int n = 0;
    if (sample_ == nullptr || sample_->numFrames < 2)
        return 0;
    const double frames = static_cast<double> (sample_->numFrames);
    for (const Grain& g : grains_)
    {
        if (n >= maxN)
            break;
        if (! g.active || g.delay > 0)
            continue;
        const double p = g.pos / frames;
        pos[n] = static_cast<float> (p < 0.0 ? 0.0 : (p > 1.0 ? 1.0 : p));
        life[n] = static_cast<float> (g.age) / static_cast<float> (g.length > 0 ? g.length : 1);
        ++n;
    }
    return n;
}

float GranularVoice::random01() noexcept
{
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float> (rng_ >> 8) * (1.0f / 16777216.0f);
}

void GranularVoice::noteOn (const SampleView* sample, const GrainParams& p, uint32_t seed, float spawnFraction, bool jumpStart, float startFraction) noexcept
{
    reset();
    if (sample == nullptr || ! sample->isValid())
        return;
    sample_ = sample;
    active_ = true;
    released_ = false;
    headDone_ = false;
    headDirection_ = 1;
    rng_ = seed != 0 ? seed : 0x2545F491u;

    const float lo = std::min (p.regionLo, p.regionHi), hi = std::max (p.regionLo, p.regionHi);
    const bool backwards = p.scanSpeed < 0.0f || p.loopMode == LoopMode::reverse;
    head_ = backwards ? hi : lo;
    if (p.loopMode == LoopMode::reverse)
        head_ = std::max (lo, std::min (hi, std::max (p.loopLo, p.loopHi)));
    head_ += static_cast<double> (clamp01 (startFraction)) * (hi - lo) * (backwards ? -1.0 : 1.0);
    head_ = std::max (static_cast<double> (lo), std::min (static_cast<double> (hi), head_));
    if (p.manual)
        head_ = lo + (hi - lo) * clamp01 (p.position);

    const double period = std::max (1.0, sampleRate_ / std::max (0.01, static_cast<double> (p.densityHz)));
    spawnFraction = clamp01 (spawnFraction);
    if (jumpStart)
    {
        const int want = std::max (1, std::min (std::min (std::max (1, p.maxGrains), kMaxGrains),
                                                 static_cast<int> (std::ceil (static_cast<double> (p.lengthSec) * sampleRate_ / period))));
        for (int j = 0; j < want; ++j)
            spawn (p, 0, static_cast<int> (static_cast<double> (j) * period), head_);
        spawnTimer_ = period * (1.0 + static_cast<double> (spawnFraction));
    }
    else
        spawnTimer_ = period * static_cast<double> (spawnFraction);
}

void GranularVoice::spawn (const GrainParams& p, int delay, int age, double headFraction) noexcept
{
    const int limit = std::max (1, std::min (p.maxGrains, kMaxGrains));
    Grain* slot = nullptr;
    int running = 0;
    for (Grain& g : grains_)
    {
        if (g.active)
            ++running;
        else if (slot == nullptr)
            slot = &g;
    }
    if (slot == nullptr || running >= limit)
        return; // the pool is full: the spawn is skipped and waits for a grain to end (manual p.101)

    const double span = std::fabs (static_cast<double> (p.regionHi) - static_cast<double> (p.regionLo));
    const double lengthSec = static_cast<double> (p.lengthSec) * (1.0 - static_cast<double> (p.randLength) * static_cast<double> (random01()));
    Grain& g = *slot;
    const double lenSamples = lengthSec * sampleRate_;
    g.length = (lenSamples >= 16.0 && lenSamples < 1.0e8) ? static_cast<int> (lenSamples) : (lenSamples >= 1.0e8 ? 100000000 : 16);
    g.age = std::max (0, std::min (age, g.length - 1));
    g.delay = delay;
    const double offset = (static_cast<double> (random01()) * 2.0 - 1.0) * static_cast<double> (p.randOffset) * 0.5 * span;
    double fraction = headFraction + offset;
    if (! p.loopGrains)
        fraction = std::max (0.0, std::min (1.0, fraction));
    const bool backwards = (random01() < p.randDir) != p.reverseGrains;
    const double pitchRand = static_cast<double> (random01());
    const double rate = (p.randPitch == 0.0f)
        ? static_cast<double> (p.pitchRatio)
        : static_cast<double> (p.pitchRatio) * std::exp2 ((pitchRand * 2.0 - 1.0) * static_cast<double> (p.randPitch) / 12.0);
    const double fileRate = sample_ != nullptr ? sample_->sampleRate : sampleRate_;
    g.inc = std::max (1.0e-4, std::min (64.0, rate)) * fileRate / sampleRate_ * (backwards ? -1.0 : 1.0);
    g.pos = fraction * static_cast<double> (sample_->numFrames) + g.inc * g.age;
    const float panRand = random01();
    const float level = p.gain * (1.0f - p.randGain * random01());
    const double overlap = std::max (1.0, lengthSec * static_cast<double> (p.densityHz));
    float norm = 1.0f;
    if (p.classicOverlapNorm)
    {
        if (overlap > 1.0 && overlap < 2.0)
            norm = 1.0f + (0.59566214f - 1.0f) * static_cast<float> (overlap - 1.0);
        else if (overlap >= 2.0)
            norm = std::max (0.50118723f, 0.59566214f * static_cast<float> (std::exp2 (-0.125 * std::log2 (overlap * 0.5))));
    }
    else
    {
        norm = (overlap == 1.0) ? 1.0f : static_cast<float> (1.0 / std::sqrt (overlap));
    }
    lastNorm_ = norm;
    static const float kCenterCos = std::cos (0.78539816f) * 1.41421356f;
    static const float kCenterSin = std::sin (0.78539816f) * 1.41421356f;
    float panCos, panSin;
    if (p.randPan == 0.0f)
    {
        panCos = kCenterCos;
        panSin = kCenterSin;
    }
    else
    {
        const float angle = ((panRand * 2.0f - 1.0f) * p.randPan + 1.0f) * 0.78539816f;
        panCos = std::cos (angle) * 1.41421356f;
        panSin = std::sin (angle) * 1.41421356f;
    }
    g.gl = panCos * level * norm;
    g.gr = panSin * level * norm;
    g.windowAmount = clamp01 (p.windowAmount + (random01() * 2.0f - 1.0f) * p.randWindow);
    g.windowSkew = std::max (-1.0f, std::min (1.0f, p.windowSkew + (random01() * 2.0f - 1.0f) * p.randSkew));
    for (int s = 0; s < 2; ++s)
        g.warpAmount[s] = clamp01 (p.shapeAmount[s] + (random01() * 2.0f - 1.0f) * p.randWarp[s]);
    // the constants of the kernel (see renderGrains)
    g.winAmount = clamp01 (g.windowAmount);
    const float skew = std::max (-1.0f, std::min (1.0f, g.windowSkew == g.windowSkew ? g.windowSkew : 0.0f));
    g.winPeak = 0.5f + 0.45f * skew;
    g.winK1 = 0.5f / g.winPeak;
    g.winK2 = 0.5f / (1.0f - g.winPeak);
    g.invLength = 1.0f / static_cast<float> (g.length);
    g.mip = mipFor (*sample_, std::fabs (g.inc));
    g.active = true;
    grainsLive_ = true;
}

GranularVoice::HeadStep GranularVoice::headStep (const GrainParams& p) const noexcept
{
    HeadStep h;
    const double fileSeconds = static_cast<double> (sample_->numFrames) / sample_->sampleRate;
    h.step = static_cast<double> (p.scanSpeed) / (fileSeconds * sampleRate_);
    h.lo = std::min (p.regionLo, p.regionHi);
    h.hi = std::max (p.regionLo, p.regionHi);
    h.looping = p.loopMode != LoopMode::none && ! (p.loopMode == LoopMode::tailed && released_);
    if (h.looping)
    {
        if (p.loopHi < p.loopLo)
            h.step = -h.step;
        if (p.loopMode == LoopMode::reverse)
            h.step = -h.step;
        h.pingPong = p.loopMode == LoopMode::pingPong;
        h.l0 = std::max (h.lo, std::min (static_cast<double> (p.loopLo), static_cast<double> (p.loopHi)));
        h.l1 = std::min (h.hi, std::max (static_cast<double> (p.loopLo), static_cast<double> (p.loopHi)));
    }
    return h;
}

/** advanceHead with the constants of the call made once: the same operations on the same values in the same order. */
void GranularVoice::advanceHead (const GrainParams&, const HeadStep& h) noexcept
{
    if (headDone_)
        return;
    double step = h.step;
    if (! h.looping)
    {
        head_ += step;
        if (head_ >= h.hi && step > 0.0) { head_ = h.hi; headDone_ = true; }
        else if (head_ <= h.lo && step < 0.0) { head_ = h.lo; headDone_ = true; }
        return;
    }
    if (h.pingPong)
        step *= static_cast<double> (headDirection_);
    const double l0 = h.l0, l1 = h.l1;
    head_ += step;
    if (l1 - l0 < 1.0e-6)
    {
        head_ = l0;
        return;
    }
    if (h.pingPong)
    {
        // Only bounce off the wall toward which the playhead is moving, so a head starting before l0 scans forward until it enters [l0, l1].
        if (step > 0.0 && head_ >= l1)
        {
            head_ = std::max (l0, l1 - (head_ - l1));
            headDirection_ = -headDirection_;
        }
        else if (step < 0.0 && head_ <= l0)
        {
            head_ = std::min (l1, l0 + (l0 - head_));
            headDirection_ = -headDirection_;
        }
        return;
    }
    if (step > 0.0 && head_ >= l1)
        head_ = l0 + std::fmod (head_ - l1, l1 - l0);
    else if (step < 0.0 && head_ <= l0)
        head_ = l1 - std::fmod (l0 - head_, l1 - l0);
}

bool GranularVoice::renderGrainsReference (const GrainParams& p, float* left, float* right, int numFrames, const float* rateMod) noexcept
{
    // loop markers for the grains (Loop Grains)
    const double fileFrames = static_cast<double> (sample_->numFrames);
    const double lg0 = std::min (p.loopLo, p.loopHi) * fileFrames, lg1 = std::max (p.loopLo, p.loopHi) * fileFrames;
    const double loopLen = lg1 - lg0;
    const bool wrap = p.loopGrains && loopLen > 8.0;
    const double xfade = wrap ? std::min (0.5, static_cast<double> (clamp01 (p.loopCrossfade))) * loopLen : 0.0;

    LoopXFade fwdMode = LoopXFade::none;
    double fwdXf = 0.0;
    LoopXFade revMode = LoopXFade::none;
    double revXf = 0.0;
    if (wrap && xfade > 1.0)
    {
        // Forward (step > 0): F1 pre-roll available, F2 post-roll available, F3 fallback
        if (lg0 - xfade >= 0.0)
        {
            fwdMode = LoopXFade::beforeWrap;
            fwdXf = xfade;
        }
        else if (lg1 + xfade <= fileFrames - 1.0)
        {
            fwdMode = LoopXFade::afterWrap;
            fwdXf = xfade;
        }
        else if (lg0 >= 1.0)
        {
            fwdMode = LoopXFade::beforeWrap;
            fwdXf = std::min (xfade, lg0);
        }
        else if (fileFrames - 1.0 - lg1 >= 1.0)
        {
            fwdMode = LoopXFade::afterWrap;
            fwdXf = std::min (xfade, fileFrames - 1.0 - lg1);
        }

        // Reverse (step < 0): R1 post-roll available, R2 pre-roll available, R3 fallback
        if (lg1 + xfade <= fileFrames - 1.0)
        {
            revMode = LoopXFade::beforeWrap;
            revXf = xfade;
        }
        else if (lg0 - xfade >= 0.0)
        {
            revMode = LoopXFade::afterWrap;
            revXf = xfade;
        }
        else if (fileFrames - 1.0 - lg1 >= 1.0)
        {
            revMode = LoopXFade::beforeWrap;
            revXf = std::min (xfade, fileFrames - 1.0 - lg1);
        }
        else if (lg0 >= 1.0)
        {
            revMode = LoopXFade::afterWrap;
            revXf = std::min (xfade, lg0);
        }
    }

    bool any = false;
    for (Grain& g : grains_)
    {
        if (! g.active)
            continue;
        any = true;
        const int start = std::max(0, g.delay);
        g.delay = 0;
        const int sw = p.shapeFn != nullptr ? 1 : 0;
        for (int i = start; i < numFrames; ++i)
        {
            if (g.age >= g.length)
            {
                g.active = false;
                break;
            }
            const float x = static_cast<float> (g.age) / static_cast<float> (g.length);
            float w = windowValue (p.shape, x, g.windowAmount, g.windowSkew);
            double rate = std::fabs (g.inc);
            double step = g.inc;
            if (rateMod != nullptr)
            {
                const double m = std::max (-4.0, std::min (4.0, static_cast<double> (rateMod[i])));
                step *= m;
                rate *= std::fabs (m);
            }
            if (wrap)
            {
                while (g.pos >= lg1) g.pos -= loopLen;
                while (g.pos < lg0) g.pos += loopLen;
            }
            float sl, sr;
            readSample (*sample_, g.pos, rate, sl, sr);
            if (step > 0.0)
            {
                if (fwdMode == LoopXFade::beforeWrap)
                {
                    const double toEnd = lg1 - g.pos;
                    if (toEnd < fwdXf)
                    {
                        const float t = static_cast<float> (1.0 - toEnd / fwdXf);
                        float al, ar;
                        readSample (*sample_, g.pos - loopLen, rate, al, ar);
                        const float a = std::cos (t * 1.5707963f), b = std::sin (t * 1.5707963f);
                        sl = sl * a + al * b;
                        sr = sr * a + ar * b;
                    }
                }
                else if (fwdMode == LoopXFade::afterWrap)
                {
                    const double fromStart = g.pos - lg0;
                    if (fromStart < fwdXf)
                    {
                        const float u = static_cast<float> (fromStart / fwdXf);
                        float al, ar;
                        readSample (*sample_, g.pos + loopLen, rate, al, ar);
                        const float a = std::cos (u * 1.5707963f), b = std::sin (u * 1.5707963f);
                        sl = al * a + sl * b;
                        sr = ar * a + sr * b;
                    }
                }
            }
            else if (step < 0.0)
            {
                if (revMode == LoopXFade::beforeWrap)
                {
                    const double toStart = g.pos - lg0;
                    if (toStart < revXf)
                    {
                        const float t = static_cast<float> (1.0 - toStart / revXf);
                        float al, ar;
                        readSample (*sample_, g.pos + loopLen, rate, al, ar);
                        const float a = std::cos (t * 1.5707963f), b = std::sin (t * 1.5707963f);
                        sl = sl * a + al * b;
                        sr = sr * a + ar * b;
                    }
                }
                else if (revMode == LoopXFade::afterWrap)
                {
                    const double toEnd = lg1 - g.pos;
                    if (toEnd < revXf)
                    {
                        const float u = static_cast<float> (toEnd / revXf);
                        float al, ar;
                        readSample (*sample_, g.pos - loopLen, rate, al, ar);
                        const float a = std::cos (u * 1.5707963f), b = std::sin (u * 1.5707963f);
                        sl = al * a + sl * b;
                        sr = ar * a + sr * b;
                    }
                }
            }
            if (sw != 0)
                for (int s = 0; s < 2; ++s)
                    if (p.shapeType[s] >= 0 && p.shapeAmount[s] > 0.0f)
                    {
                        sl = p.shapeFn (p.shapeType[s], sl, g.warpAmount[s]);
                        sr = p.shapeFn (p.shapeType[s], sr, g.warpAmount[s]);
                    }
            left[i] += sl * w * g.gl;
            right[i] += sr * w * g.gr;
            g.pos += step;
            ++g.age;
        }
        if (g.age >= g.length)
            g.active = false;
    }
    return any;
}

namespace
{
// The window of a grain in the form the kernels use: no division per sample (the grain's x is age * (1 / length), the two slopes of the skewed window are constants of the grain), so the
// values differ from windowValue () by a rounding (about 1e-7); the scalar and the vector forms below do the same operations and give the same bits.
struct GrainWindow
{
    const float* table = nullptr;
    float peak = 0.5f, k1 = 1.0f, k2 = 1.0f, amount = 0.5f, invLength = 1.0f;
};

inline float windowKernel (const GrainWindow& g, float x) noexcept
{
    const float u = x < g.peak ? x * g.k1 : 0.5f + (x - g.peak) * g.k2;
    const float f = u * static_cast<float> (kTableSize);
    const int i = std::min (kTableSize - 1, static_cast<int> (f));
    const float w0 = g.table[i] + (g.table[i + 1] - g.table[i]) * (f - static_cast<float> (i));
    const float wa = 1.0f + (w0 - 1.0f) * g.amount;
    const float ramp = std::min (1.0f, std::min (64.0f * x, 64.0f * (1.0f - x)));
    return wa * ramp;
}

#if SB_GRAIN_NEON
/** windowKernel () of the ages age .. age + 4 U - 1, as U groups of four: the operations of the groups interleaved (every step for all groups before the next: the vector unit of the Key 61's
    core issues in order, and one group's chain of dependent operations leaves it idle). */
template <int U>
inline void windowKernelN (const GrainWindow& g, int age, float32x4_t* out) noexcept
{
    static constexpr int32_t kIota[4] = { 0, 1, 2, 3 };
    const int32x4_t iota = vld1q_s32 (kIota);
    const int32x4_t maxIdx = vdupq_n_s32 (kTableSize - 1);
    const float32x4_t peak = vdupq_n_f32 (g.peak), one = vdupq_n_f32 (1.0f), sixtyFour = vdupq_n_f32 (64.0f);
    const float32x4_t invLen = vdupq_n_f32 (g.invLength), vk1 = vdupq_n_f32 (g.k1), vk2 = vdupq_n_f32 (g.k2);
    const float32x4_t half = vdupq_n_f32 (0.5f), tabSize = vdupq_n_f32 (static_cast<float> (kTableSize)), vAmt = vdupq_n_f32 (g.amount);
    const float32x4_t zero = vdupq_n_f32 (0.0f);
    float32x4_t x[U], f[U], a[U], b[U], fr[U], w0[U];
    int32x4_t iv[U];
    for (int u = 0; u < U; ++u) x[u] = vmulq_f32 (vcvtq_f32_s32 (vaddq_s32 (vdupq_n_s32 (age + 4 * u), iota)), invLen);
    for (int u = 0; u < U; ++u)
    {
        const uint32x4_t first = neoncmp::lt (x[u], peak);   // the IEEE compare on the bit patterns (neon_cmp.h; the float compare is scalar code on 32 bit ARM)
        const float32x4_t u1 = vmulq_f32 (x[u], vk1);
        const float32x4_t u2 = vaddq_f32 (half, vmulq_f32 (vsubq_f32 (x[u], peak), vk2));
        f[u] = vmulq_f32 (vbslq_f32 (first, u1, u2), tabSize);
    }
    for (int u = 0; u < U; ++u) iv[u] = vminq_s32 (vcvtq_s32_f32 (f[u]), maxIdx);
    // the table cells straight into the lanes (no store of the lanes one by one and load of the vector, which waits for the stores)
    for (int u = 0; u < U; ++u)
    {
        const int i0 = vgetq_lane_s32 (iv[u], 0), i1 = vgetq_lane_s32 (iv[u], 1), i2 = vgetq_lane_s32 (iv[u], 2), i3 = vgetq_lane_s32 (iv[u], 3);
        a[u] = vld1q_lane_f32 (g.table + i0, zero, 0);
        a[u] = vld1q_lane_f32 (g.table + i1, a[u], 1);
        a[u] = vld1q_lane_f32 (g.table + i2, a[u], 2);
        a[u] = vld1q_lane_f32 (g.table + i3, a[u], 3);
        b[u] = vld1q_lane_f32 (g.table + i0 + 1, zero, 0);
        b[u] = vld1q_lane_f32 (g.table + i1 + 1, b[u], 1);
        b[u] = vld1q_lane_f32 (g.table + i2 + 1, b[u], 2);
        b[u] = vld1q_lane_f32 (g.table + i3 + 1, b[u], 3);
    }
    for (int u = 0; u < U; ++u) fr[u] = vsubq_f32 (f[u], vcvtq_f32_s32 (iv[u]));
    for (int u = 0; u < U; ++u) w0[u] = vaddq_f32 (a[u], vmulq_f32 (vsubq_f32 (b[u], a[u]), fr[u]));
    for (int u = 0; u < U; ++u)
    {
        const float32x4_t wa = vaddq_f32 (one, vmulq_f32 (vsubq_f32 (w0[u], one), vAmt));
        const float32x4_t ramp = vminq_f32 (one, vminq_f32 (vmulq_f32 (sixtyFour, x[u]), vmulq_f32 (sixtyFour, vsubq_f32 (one, x[u]))));
        out[u] = vmulq_f32 (wa, ramp);
    }
}

/** hermiteFast () at 4 U positions (i[k], t[u][k]) of one channel, U groups interleaved; every tap lies inside the data (the caller checked). */
template <int U>
inline void hermiteN (const float* d, const int32_t* i, const float32x4_t* t, float32x4_t* out) noexcept
{
    float32x4_t r[U][4], y0[U], y1[U], y2[U], y3[U], c1[U], c2[U], c3[U];
    float32x4x2_t t01[U], t23[U];
    const float32x4_t half = vdupq_n_f32 (0.5f);
    for (int u = 0; u < U; ++u)
        for (int k = 0; k < 4; ++k)
            r[u][k] = vld1q_f32 (d + i[4 * u + k] - 1);
    for (int u = 0; u < U; ++u) { t01[u] = vtrnq_f32 (r[u][0], r[u][1]); t23[u] = vtrnq_f32 (r[u][2], r[u][3]); }
    for (int u = 0; u < U; ++u)
    {
        y0[u] = vcombine_f32 (vget_low_f32 (t01[u].val[0]), vget_low_f32 (t23[u].val[0]));
        y1[u] = vcombine_f32 (vget_low_f32 (t01[u].val[1]), vget_low_f32 (t23[u].val[1]));
        y2[u] = vcombine_f32 (vget_high_f32 (t01[u].val[0]), vget_high_f32 (t23[u].val[0]));
        y3[u] = vcombine_f32 (vget_high_f32 (t01[u].val[1]), vget_high_f32 (t23[u].val[1]));
    }
    for (int u = 0; u < U; ++u) c1[u] = vmulq_f32 (half, vsubq_f32 (y2[u], y0[u]));
    for (int u = 0; u < U; ++u) c2[u] = vsubq_f32 (y0[u], vmulq_f32 (vdupq_n_f32 (2.5f), y1[u]));
    for (int u = 0; u < U; ++u) c2[u] = vaddq_f32 (c2[u], vmulq_f32 (vdupq_n_f32 (2.0f), y2[u]));
    for (int u = 0; u < U; ++u) c2[u] = vsubq_f32 (c2[u], vmulq_f32 (half, y3[u]));
    for (int u = 0; u < U; ++u) c3[u] = vaddq_f32 (vmulq_f32 (half, vsubq_f32 (y3[u], y0[u])), vmulq_f32 (vdupq_n_f32 (1.5f), vsubq_f32 (y1[u], y2[u])));
    for (int u = 0; u < U; ++u) out[u] = vaddq_f32 (vmulq_f32 (c3[u], t[u]), c2[u]);
    for (int u = 0; u < U; ++u) out[u] = vaddq_f32 (vmulq_f32 (out[u], t[u]), c1[u]);
    for (int u = 0; u < U; ++u) out[u] = vaddq_f32 (vmulq_f32 (out[u], t[u]), y1[u]);
}
#endif
} // namespace

bool GranularVoice::renderGrains (const GrainParams& p, float* left, float* right, int numFrames, const float* rateMod) noexcept
{
    // loop markers for the grains (Loop Grains)
    const double fileFrames = static_cast<double> (sample_->numFrames);
    const double lg0 = std::min (p.loopLo, p.loopHi) * fileFrames, lg1 = std::max (p.loopLo, p.loopHi) * fileFrames;
    const double loopLen = lg1 - lg0;
    const bool wrap = p.loopGrains && loopLen > 8.0;
    const double xfade = wrap ? std::min (0.5, static_cast<double> (clamp01 (p.loopCrossfade))) * loopLen : 0.0;

    LoopXFade fwdMode = LoopXFade::none;
    double fwdXf = 0.0;
    LoopXFade revMode = LoopXFade::none;
    double revXf = 0.0;
    if (wrap && xfade > 1.0)
    {
        // Forward (step > 0): F1 pre-roll available, F2 post-roll available, F3 fallback
        if (lg0 - xfade >= 0.0)
        {
            fwdMode = LoopXFade::beforeWrap;
            fwdXf = xfade;
        }
        else if (lg1 + xfade <= fileFrames - 1.0)
        {
            fwdMode = LoopXFade::afterWrap;
            fwdXf = xfade;
        }
        else if (lg0 >= 1.0)
        {
            fwdMode = LoopXFade::beforeWrap;
            fwdXf = std::min (xfade, lg0);
        }
        else if (fileFrames - 1.0 - lg1 >= 1.0)
        {
            fwdMode = LoopXFade::afterWrap;
            fwdXf = std::min (xfade, fileFrames - 1.0 - lg1);
        }

        // Reverse (step < 0): R1 post-roll available, R2 pre-roll available, R3 fallback
        if (lg1 + xfade <= fileFrames - 1.0)
        {
            revMode = LoopXFade::beforeWrap;
            revXf = xfade;
        }
        else if (lg0 - xfade >= 0.0)
        {
            revMode = LoopXFade::afterWrap;
            revXf = xfade;
        }
        else if (fileFrames - 1.0 - lg1 >= 1.0)
        {
            revMode = LoopXFade::beforeWrap;
            revXf = std::min (xfade, fileFrames - 1.0 - lg1);
        }
        else if (lg0 >= 1.0)
        {
            revMode = LoopXFade::afterWrap;
            revXf = std::min (xfade, lg0);
        }
    }
    const SampleView& smp = *sample_;
    const float* const table = windows().table[static_cast<int> (p.shape) < kNumWindowShapes ? static_cast<int> (p.shape) : 0];
    // a pointwise warp plays only where a slot has a type and an amount (the engine hands the function over always)
    const bool shaped = p.shapeFn != nullptr && ((p.shapeType[0] >= 0 && p.shapeAmount[0] > 0.0f) || (p.shapeType[1] >= 0 && p.shapeAmount[1] > 0.0f));
#if SB_GRAIN_NEON
    // four samples of a grain at a time where nothing but the plain read plays: no rate modulation, no loop wrap, no pointwise warp
    const bool vectorOk = vectors_ && rateMod == nullptr && ! wrap && ! shaped;
#endif

    const bool xfadeActive = fwdMode != LoopXFade::none || revMode != LoopXFade::none;
    bool any = false;
    for (Grain& g : grains_)
    {
        if (! g.active)
            continue;
        any = true;
        int i = std::max (0, g.delay);
        g.delay = 0;

        const int avail = g.length - g.age;
        if (avail <= 0)
        {
            g.active = false;
            continue;
        }
        const int end = std::min (numFrames, i + avail);
        if (i >= end)
            continue;

        // the window of this grain
        GrainWindow win;
        win.table = table;
        win.amount = g.winAmount;
        win.peak = g.winPeak;
        win.k1 = g.winK1;
        win.k2 = g.winK2;
        win.invLength = g.invLength;

        // the read: one mip level for the whole block unless the rate modulation changes the rate per sample
        const double step0 = g.inc;
        const double rate0 = std::fabs (step0);
        GrainRead read;
        int curMip = -1;
        if (rateMod == nullptr)
        {
            curMip = g.mip;
            read.set (smp, curMip);
        }
        const int nRead = read.n;
        double gPos = g.pos;
        int gAge = g.age;
        const float gl = g.gl, gr = g.gr;

        // Fast-skip grains that have already played completely past the sample boundaries (output is guaranteed 0.0f).
        if (! wrap && rateMod == nullptr && ! shaped)
        {
            const double startSc = read.scaled ? gPos * read.invScale : gPos;
            if ((step0 >= 0.0 && startSc >= static_cast<double> (nRead + 1)) || (step0 <= 0.0 && startSc < -2.0))
            {
                const int skip = end - i;
                gPos += step0 * static_cast<double> (skip);
                gAge += skip;
                g.pos = gPos;
                g.age = gAge;
                if (gAge >= g.length)
                    g.active = false;
                continue;
            }
        }

#if SB_GRAIN_NEON
        const float32x4_t vgl = vdupq_n_f32 (gl), vgr = vdupq_n_f32 (gr);
        bool blockInside = false;
        if (vectorOk && i + 4 <= end)
        {
            const double endPos = gPos + static_cast<double> (end - i - 1) * step0;
            const double scA = read.scaled ? gPos * read.invScale : gPos;
            const double scB = read.scaled ? endPos * read.invScale : endPos;
            const double lo = std::min (scA, scB), hi = std::max (scA, scB);
            blockInside = (lo >= 1.0 + 1.0e-6 && hi + 3.0 + 1.0e-6 < static_cast<double> (nRead));
        }
#endif

        while (i < end)
        {
#if SB_GRAIN_NEON
            if (vectorOk && i + 4 <= end)
            {
                // eight samples (two groups of four, interleaved) where they fit, else four: the positions the sample loop would visit (the same additions in the same order), and whether every
                // tap of them lies inside the data
                const int groups = (i + 8 <= end) ? 2 : 1;
                double pos[8];
                pos[0] = gPos;
                for (int k = 1; k < 4 * groups; ++k)
                    pos[k] = pos[k - 1] + step0;
                const double last = pos[4 * groups - 1];
                bool groupInside = blockInside;
                if (! groupInside)
                {
                    const double scFirst = read.scaled ? pos[0] * read.invScale : pos[0];
                    const double scLast = read.scaled ? last * read.invScale : last;
                    groupInside = (std::min (scFirst, scLast) >= 1.0 && std::max (scFirst, scLast) + 3.0 < static_cast<double> (nRead));
                }
                if (groupInside)
                {
                    int32_t idx[8];
                    float32x4_t t[2], w[2], sl[2], sr[2];
                    for (int u = 0; u < groups; ++u)
                    {
                        t[u] = vdupq_n_f32 (0.0f);
                        double sc[4];
                        for (int k = 0; k < 4; ++k)
                            sc[k] = read.scaled ? pos[4 * u + k] * read.invScale : pos[4 * u + k];
                        idx[4 * u + 0] = static_cast<int> (sc[0]);
                        idx[4 * u + 1] = static_cast<int> (sc[1]);
                        idx[4 * u + 2] = static_cast<int> (sc[2]);
                        idx[4 * u + 3] = static_cast<int> (sc[3]);
                        t[u] = vsetq_lane_f32 (static_cast<float> (sc[0] - static_cast<double> (idx[4 * u + 0])), t[u], 0);
                        t[u] = vsetq_lane_f32 (static_cast<float> (sc[1] - static_cast<double> (idx[4 * u + 1])), t[u], 1);
                        t[u] = vsetq_lane_f32 (static_cast<float> (sc[2] - static_cast<double> (idx[4 * u + 2])), t[u], 2);
                        t[u] = vsetq_lane_f32 (static_cast<float> (sc[3] - static_cast<double> (idx[4 * u + 3])), t[u], 3);
                    }
                    if (groups == 2)
                    {
                        windowKernelN<2> (win, gAge, w);
                        hermiteN<2> (read.ch[0], idx, t, sl);
                        if (read.stereo)
                            hermiteN<2> (read.ch[1], idx, t, sr);
                        else
                            sr[0] = sl[0], sr[1] = sl[1];
                    }
                    else
                    {
                        windowKernelN<1> (win, gAge, w);
                        hermiteN<1> (read.ch[0], idx, t, sl);
                        if (read.stereo)
                            hermiteN<1> (read.ch[1], idx, t, sr);
                        else
                            sr[0] = sl[0];
                    }
                    for (int u = 0; u < groups; ++u)
                    {
                        vst1q_f32 (left + i + 4 * u, vaddq_f32 (vld1q_f32 (left + i + 4 * u), vmulq_f32 (vmulq_f32 (sl[u], w[u]), vgl)));
                        vst1q_f32 (right + i + 4 * u, vaddq_f32 (vld1q_f32 (right + i + 4 * u), vmulq_f32 (vmulq_f32 (sr[u], w[u]), vgr)));
                    }
                    gPos = last + step0;
                    gAge += 4 * groups;
                    i += 4 * groups;
                    continue;
                }
            }
#endif
            const float x = static_cast<float> (gAge) * win.invLength;
            const float w = windowKernel (win, x);
            double step = step0;
            double rate = rate0;
            if (rateMod != nullptr)
            {
                const double m = std::max (-4.0, std::min (4.0, static_cast<double> (rateMod[i])));
                step *= m;
                rate *= std::fabs (m);
                const int newMip = mipFor (smp, rate);
                if (newMip != curMip)
                {
                    curMip = newMip;
                    read.set (smp, curMip);
                }
            }
            if (wrap)
            {
                // Single-subtract fast path (bit-identical for normal steps) + O(1) fmod fallback (prevents audio-thread hang on tiny loopLen).
                if (gPos >= lg1)
                {
                    gPos -= loopLen;
                    if (gPos >= lg1)
                        gPos = lg0 + std::fmod (gPos - lg0, loopLen);
                }
                else if (gPos < lg0)
                {
                    gPos += loopLen;
                    if (gPos < lg0)
                    {
                        gPos = lg1 - std::fmod (lg0 - gPos, loopLen);
                        if (gPos >= lg1)
                            gPos = lg0;
                    }
                }
            }
            float sl, sr;
            read.read (gPos, sl, sr);
            if (xfadeActive)
            {
                if (step > 0.0)
                {
                    if (fwdMode == LoopXFade::beforeWrap)
                    {
                        const double toEnd = lg1 - gPos;
                        if (toEnd < fwdXf)
                        {
                            const float t = static_cast<float> (1.0 - toEnd / fwdXf);
                            float al, ar;
                            read.read (gPos - loopLen, al, ar);
                            const float a = std::cos (t * 1.5707963f), b = std::sin (t * 1.5707963f);
                            sl = sl * a + al * b;
                            sr = sr * a + ar * b;
                        }
                    }
                    else if (fwdMode == LoopXFade::afterWrap)
                    {
                        const double fromStart = gPos - lg0;
                        if (fromStart < fwdXf)
                        {
                            const float u = static_cast<float> (fromStart / fwdXf);
                            float al, ar;
                            read.read (gPos + loopLen, al, ar);
                            const float a = std::cos (u * 1.5707963f), b = std::sin (u * 1.5707963f);
                            sl = al * a + sl * b;
                            sr = ar * a + sr * b;
                        }
                    }
                }
                else if (step < 0.0)
                {
                    if (revMode == LoopXFade::beforeWrap)
                    {
                        const double toStart = gPos - lg0;
                        if (toStart < revXf)
                        {
                            const float t = static_cast<float> (1.0 - toStart / revXf);
                            float al, ar;
                            read.read (gPos + loopLen, al, ar);
                            const float a = std::cos (t * 1.5707963f), b = std::sin (t * 1.5707963f);
                            sl = sl * a + al * b;
                            sr = sr * a + ar * b;
                        }
                    }
                    else if (revMode == LoopXFade::afterWrap)
                    {
                        const double toEnd = lg1 - gPos;
                        if (toEnd < revXf)
                        {
                            const float u = static_cast<float> (toEnd / revXf);
                            float al, ar;
                            read.read (gPos - loopLen, al, ar);
                            const float a = std::cos (u * 1.5707963f), b = std::sin (u * 1.5707963f);
                            sl = al * a + sl * b;
                            sr = ar * a + sr * b;
                        }
                    }
                }
            }
            if (shaped)
                for (int sIdx = 0; sIdx < 2; ++sIdx)
                    if (p.shapeType[sIdx] >= 0 && p.shapeAmount[sIdx] > 0.0f)
                    {
                        sl = p.shapeFn (p.shapeType[sIdx], sl, g.warpAmount[sIdx]);
                        sr = p.shapeFn (p.shapeType[sIdx], sr, g.warpAmount[sIdx]);
                    }
            left[i] += sl * w * gl;
            right[i] += sr * w * gr;
            gPos += step;
            ++gAge;
            ++i;
        }
        g.pos = gPos;
        g.age = gAge;
        if (gAge >= g.length)
            g.active = false;
    }
    return any;
}

void clampFinite (float* a, int n, bool neon) noexcept
{
    int i = 0;
#if SB_GRAIN_NEON
    if (neon)
    {
        const float32x4_t vhi = vdupq_n_f32 (16.0f), vlo = vdupq_n_f32 (-16.0f);
        for (; i + 4 <= n; i += 4)
        {
            const float32x4_t x = vld1q_f32 (a + i);
            const uint32x4_t finite = neoncmp::absLt (x, std::numeric_limits<float>::infinity());   // false for infinity and NaN
            const float32x4_t c = vminq_f32 (vmaxq_f32 (x, vlo), vhi);
            vst1q_f32 (a + i, vreinterpretq_f32_u32 (vandq_u32 (vreinterpretq_u32_f32 (c), finite)));
        }
    }
#else
    (void) neon;
#endif
    // Bit-pattern fast path (0x41800000 == 16.0f): bit-identical for all 2^32 floats, skips VFP flag stalls and redundant stores in normal range.
    for (; i < n; ++i)
    {
        uint32_t u;
        std::memcpy (&u, a + i, 4);
        const uint32_t mag = u & 0x7fffffffu;
        if (mag <= 0x41800000u)
            continue;
        a[i] = (mag < 0x7f800000u) ? ((u >> 31) != 0u ? -16.0f : 16.0f) : 0.0f;
    }
}

void GranularVoice::process (const GrainParams& p, float* left, float* right, int numFrames, const float* rateMod) noexcept
{
    if (numFrames <= 0 || left == nullptr || right == nullptr)
        return;
    std::fill (left, left + numFrames, 0.0f);
    std::fill (right, right + numFrames, 0.0f);
    if (! active_ || sample_ == nullptr || ! sample_->isValid())
    {
        active_ = false;
        return;
    }

    const double period = std::max (1.0, sampleRate_ / std::max (0.01, static_cast<double> (p.densityHz)));
    if (p.manual && ! reference_)
    {
        // the head does not move: the spawns are found from the timer (it falls by exactly 1 per sample, so a spawn comes at the sample where it reaches 0) instead of one test per sample
        head_ = std::min (p.regionLo, p.regionHi) + std::fabs (static_cast<double> (p.regionHi) - static_cast<double> (p.regionLo)) * clamp01 (p.position);
        int i = 0;
        while (i < numFrames)
        {
            const double left = spawnTimer_ - static_cast<double> (numFrames - i);
            if (left > 0.0)
            {
                spawnTimer_ = left;
                break;
            }
            const int at = spawnTimer_ <= 1.0 ? 0 : static_cast<int> (std::ceil (spawnTimer_)) - 1;   // the sample (counted from i) at which the timer has fallen to 0 or below
            spawnTimer_ -= static_cast<double> (at + 1);
            spawn (p, i + at, 0, head_);
            spawnTimer_ += period;
            i += at + 1;
        }
    }
    else if (p.manual || ! headDone_)
    {
        HeadStep hs;   // (nothing it reads changes while the block runs)
        if (! p.manual)
            hs = headStep (p);
        for (int i = 0; i < numFrames; ++i)
        {
            if (p.manual)
                head_ = std::min (p.regionLo, p.regionHi) + std::fabs (static_cast<double> (p.regionHi) - static_cast<double> (p.regionLo)) * clamp01 (p.position);
            else
                advanceHead (p, hs);
            if (headDone_ && ! p.manual)
                break;
            spawnTimer_ -= 1.0;
            if (spawnTimer_ <= 0.0)
            {
                spawn (p, i, 0, head_);
                spawnTimer_ += period;
            }
        }
    }

    bool any;
    if (reference_ || sample_->numFrames > (int64_t { 1 } << 29))   // (the kernel counts frames with 32 bit integers)
        any = renderGrainsReference (p, left, right, numFrames, rateMod);
    else
        any = renderGrains (p, left, right, numFrames, rateMod);

    if (any)
    {
        clampFinite (left, numFrames, SB_GRAIN_NEON != 0);
        clampFinite (right, numFrames, SB_GRAIN_NEON != 0);
    }
    if (! any && headDone_ && ! p.manual)
        active_ = false;
}
} // namespace granular
} // namespace synthyboy

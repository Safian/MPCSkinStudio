// SynthyBoy - engine: building blocks of the effects (delay line, state variable filter, biquad) (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "../dsp/util.h"

namespace synthyboy
{
namespace synth
{
/** The rest level and the hold time of the imported rack clock: the sweeps and carriers of the modulated units (Chorus, Ring Mod, Hall) run while the signal they see is above this level, and for
 *  the hold time after it fell below (FxModule::rackAwakeSamples extends it with the signal of the units behind). The level is fitted without a mechanism. */
inline constexpr float kRackRestLevel = 7.4e-7f;
inline constexpr float kRackHoldSec = 0.032f;

/** Linear parameter ramp across one control period `[t0, t0 + n)` of length `period`; zero cost when steady (`prev == cur`). */
struct ControlRamp
{
    float prev = 0.0f, cur = 0.0f;
    bool primed = false;
    void reset() noexcept { primed = false; }
    void set (float v) noexcept { prev = primed ? cur : v; cur = v; primed = true; }
    bool active (int period) const noexcept { return period > 0 && prev != cur; }
    float at (int t0, int i, float invP) const noexcept
    {
        return prev + (cur - prev) * std::min (static_cast<float> (t0 + i + 1) * invP, 1.0f);
    }
};

/** Circular delay line with linear interpolation (the length is a power of two, set in prepare). */
class DelayLine
{
public:
    DelayLine() = default;
    // the reads go through `ptr`: a copy of an owning line points at its own storage, a copy of a bound line at the same external storage (a move keeps the heap block of the vector)
    DelayLine (const DelayLine& o) : buf (o.buf), ptr (o.buf.empty() ? o.ptr : nullptr), mask (o.mask), pos (o.pos) { if (! buf.empty()) ptr = buf.data(); }
    DelayLine& operator= (const DelayLine& o)
    {
        if (this != &o)
        {
            buf = o.buf;
            ptr = buf.empty() ? o.ptr : buf.data();
            mask = o.mask;
            pos = o.pos;
        }
        return *this;
    }
    DelayLine (DelayLine&&) noexcept = default;
    DelayLine& operator= (DelayLine&&) noexcept = default;

    /** The size of the storage (a power of two) that prepare () allocates for `maxSamples`. */
    static int storageSize (int maxSamples) noexcept
    {
        int n = 16;
        while (n < maxSamples + 4)
            n <<= 1;
        return n;
    }
    void prepare (int maxSamples)
    {
        const int n = storageSize (maxSamples);
        buf.assign (static_cast<size_t> (n), 0.0f);
        ptr = buf.data();
        mask = n - 1;
        pos = 0;
    }
    bool empty() const noexcept { return ptr == nullptr; }
    void adopt (std::vector<float>&& storage) noexcept
    {
        if (ptr != nullptr || storage.empty())
            return;
        buf = std::move (storage);
        ptr = buf.data();
        mask = static_cast<int> (buf.size()) - 1;
        pos = 0;
    }
    /** The line runs on `pow2Size` floats (a power of two, as storageSize () gives) of storage somebody else owns, which must be zero and outlive the line; the line owns nothing then. */
    void bind (float* externalBuf, int pow2Size) noexcept
    {
        std::vector<float>().swap (buf);
        ptr = externalBuf;
        mask = pow2Size - 1;
        pos = 0;
    }
    void reset() noexcept { if (ptr != nullptr) std::fill (ptr, ptr + (static_cast<size_t> (mask) + 1), 0.0f); pos = 0; }
    /** Forgets the write position without touching the storage (the owner has zeroed it). */
    void rewind() noexcept { pos = 0; }
    void push (float x) noexcept { pos = (pos + 1) & mask; ptr[static_cast<size_t> (pos)] = x; }
    /** Exact integer delay read (`d` samples ago, d >= 0). */
    float readInt (int d) const noexcept
    {
        return ptr[static_cast<size_t> ((pos - d) & mask)];
    }
    /** The sample written `d` samples ago (d >= 0, fractional). */
    float read (float d) const noexcept
    {
        const float dd = std::max (d, 0.0f);
        const int i = static_cast<int> (dd);
        const float f = dd - static_cast<float> (i);
        const float a = ptr[static_cast<size_t> ((pos - i) & mask)], b = ptr[static_cast<size_t> ((pos - i - 1) & mask)];
        return a + (b - a) * f;
    }
    /** The split of a delay time for the cubic read: the whole samples and the fraction (readCubic () is readCubicAt () of it; a caller whose time did not change keeps it). */
    struct CubicTap { int i = 0; float t = 0.0f; };
    static CubicTap cubicTap (float d) noexcept
    {
        const float dd = std::max (d, 1.0f);
        CubicTap k;
        k.i = static_cast<int> (dd);
        k.t = dd - static_cast<float> (k.i);
        return k;
    }
    float readCubicAt (const CubicTap& k) const noexcept
    {
        const int i = k.i;
        const float t = k.t;
        const float y0 = ptr[static_cast<size_t> ((pos - i + 1) & mask)], y1 = ptr[static_cast<size_t> ((pos - i) & mask)];
        const float y2 = ptr[static_cast<size_t> ((pos - i - 1) & mask)], y3 = ptr[static_cast<size_t> ((pos - i - 2) & mask)];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    }
    /** Catmull-Rom (cubic) interpolation, `d` samples back from the newest sample (d >= 1 for the full four points). (One body as it always was, not a call of readCubicAt (cubicTap (d)): the
        reverb's loops call this thousands of times a block and a nested call chain is no guarantee of the same inlining.) */
    float readCubic (float d) const noexcept
    {
        const float dd = std::max (d, 1.0f);
        const int i = static_cast<int> (dd);
        const float t = dd - static_cast<float> (i);
        const float y0 = ptr[static_cast<size_t> ((pos - i + 1) & mask)], y1 = ptr[static_cast<size_t> ((pos - i) & mask)];
        const float y2 = ptr[static_cast<size_t> ((pos - i - 1) & mask)], y3 = ptr[static_cast<size_t> ((pos - i - 2) & mask)];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    }
    /** 4 point (cubic) Lagrange interpolation, `d` samples back from the newest sample (d >= 1). */
    float readLagrange4 (float d) const noexcept
    {
        const float dd = std::max (d, 1.0f);
        const int i = static_cast<int> (dd);
        const float t = dd - static_cast<float> (i);
        const float y0 = ptr[static_cast<size_t> ((pos - i + 1) & mask)], y1 = ptr[static_cast<size_t> ((pos - i) & mask)];
        const float y2 = ptr[static_cast<size_t> ((pos - i - 1) & mask)], y3 = ptr[static_cast<size_t> ((pos - i - 2) & mask)];
        // nodes at -1, 0, 1, 2 around y1
        const float tm1 = t - 1.0f, tm2 = t - 2.0f, tp1 = t + 1.0f;
        const float c0 = -t * tm1 * tm2 * (1.0f / 6.0f), c1 = tp1 * tm1 * tm2 * 0.5f,
                    c2 = -tp1 * t * tm2 * 0.5f, c3 = tp1 * t * tm1 * (1.0f / 6.0f);
        return c0 * y0 + c1 * y1 + c2 * y2 + c3 * y3;
    }
    /** The split of a delay time for the 8 point Lagrange read, with its eight weights (the weights depend on the fraction only: a caller whose time did not change keeps them). */
    struct Lagrange8Tap { int i = 0; float t = 0.0f; float w[8] = {}; };
    /** The weights of the nodes -3 .. 4 around the point at t: w_k = prod over m != k of (t - m) / (k - m).
        divisionForm: seven quotients per weight in the order of the first version (56 divisions; readLagrange8 () and the reference of the tests); otherwise the products of (t - m)
        (prefix and suffix products) times the constants 1 / prod (k - m), no division (CPU review item 3: rounding level, below 1e-6 relative on every weight). */
    static void lagrange8Weights (float t, float* w, bool divisionForm) noexcept
    {
        if (divisionForm)
        {
            for (int k = -3; k <= 4; ++k)
            {
                float x = 1.0f;
                for (int m = -3; m <= 4; ++m)
                    if (m != k)
                        x *= (t - static_cast<float> (m)) / static_cast<float> (k - m);
                w[k + 3] = x;
            }
            return;
        }
        // 1 / prod (k - m) over m = -3 .. 4, m != k: k = -3 .. 4
        static constexpr float kInv[8] = { -1.0f / 5040.0f, 1.0f / 720.0f, -1.0f / 240.0f, 1.0f / 144.0f, -1.0f / 144.0f, 1.0f / 240.0f, -1.0f / 720.0f, 1.0f / 5040.0f };
        float d[8], pre[8], suf[8];
        for (int j = 0; j < 8; ++j)
            d[j] = t - static_cast<float> (j - 3);
        pre[0] = 1.0f;
        for (int j = 1; j < 8; ++j)
            pre[j] = pre[j - 1] * d[j - 1];
        suf[7] = 1.0f;
        for (int j = 6; j >= 0; --j)
            suf[j] = suf[j + 1] * d[j + 1];
        for (int j = 0; j < 8; ++j)
            w[j] = pre[j] * suf[j] * kInv[j];
    }
    static Lagrange8Tap lagrange8Tap (float d, bool divisionForm) noexcept
    {
        const float dd = std::max (d, 4.0f);
        Lagrange8Tap k;
        k.i = static_cast<int> (dd);
        k.t = dd - static_cast<float> (k.i);
        lagrange8Weights (k.t, k.w, divisionForm);
        return k;
    }
    float readLagrange8At (const Lagrange8Tap& k) const noexcept
    {
        float acc = 0.0f;
        for (int j = 0; j < 8; ++j)
            acc += k.w[j] * ptr[static_cast<size_t> ((pos - k.i - (j - 3)) & mask)];
        return acc;
    }
    /** 8 point Lagrange interpolation (the high quality mode of the delay), the weights in the division form. */
    float readLagrange8 (float d) const noexcept { return readLagrange8At (lagrange8Tap (d, true)); }
    int capacity() const noexcept { return mask; }

private:
    std::vector<float> buf;
    float* ptr = nullptr;
    int mask = 15, pos = 0;
};

/** Zero delay feedback state variable filter (Cytomic style). */
struct Svf
{
    float s1 = 0.0f, s2 = 0.0f;
    float lp = 0.0f, bp = 0.0f, hp = 0.0f;

    void reset() noexcept { s1 = s2 = lp = bp = hp = 0.0f; }
    void process (float x, float g, float k) noexcept
    {
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;
        const float v3 = x - s2;
        const float v1 = a1 * s1 + a2 * v3;
        const float v2 = s2 + a2 * s1 + a3 * v3;
        s1 = flushDenormal (2.0f * v1 - s1);
        s2 = flushDenormal (2.0f * v2 - s2);
        lp = v2;
        bp = v1;
        hp = x - k * v1 - v2;
    }
    /** The three coefficients of process () for the same g and k: `process (x, g, k)` is `step (x, c, k)` with c = coefficients (g, k), so a band that runs with the same g and k
        for many samples computes them (a division) once. */
    struct Coef { float a1, a2, a3; };
    static Coef coefficients (float g, float k) noexcept
    {
        Coef c;
        c.a1 = 1.0f / (1.0f + g * (g + k));
        c.a2 = g * c.a1;
        c.a3 = g * c.a2;
        return c;
    }
    void step (float x, const Coef& c, float k) noexcept
    {
        const float v3 = x - s2;
        const float v1 = c.a1 * s1 + c.a2 * v3;
        const float v2 = s2 + c.a2 * s1 + c.a3 * v3;
        s1 = flushDenormal (2.0f * v1 - s1);
        s2 = flushDenormal (2.0f * v2 - s2);
        lp = v2;
        bp = v1;
        hp = x - k * v1 - v2;
    }
    static float coefficient (float hz, double sr) noexcept
    {
        return std::tan (kPif * std::clamp (hz, 10.0f, static_cast<float> (sr) * 0.45f) / static_cast<float> (sr));
    }
};

/** Coefficient g = tan (pi f / sr) of a phaser stage whose cutoff is `hz` (the all-pass stages of the phaser effect and of filter model 7: the pole sits at the cutoff the key names; the notches
    of the 4 stage chain are at 0.4142 and 2.4142 times it). */
inline float phaserStageG (float hz, double sr) noexcept
{
    const float f = std::min (hz, static_cast<float> (sr) * 0.45f);
    return std::tan (kPif * f / static_cast<float> (sr));
}

/** Trapezoidal (zero delay) one pole low pass. */
struct TrapLp
{
    float s = 0.0f;
    void reset() noexcept { s = 0.0f; }
    static float coefficient (float hz, double sr) noexcept
    {
        const float g = std::tan (kPif * std::clamp (hz, 5.0f, static_cast<float> (sr) * 0.45f) / static_cast<float> (sr));
        return g / (1.0f + g);
    }
    float process (float x, float a) noexcept
    {
        const float v = (x - s) * a;
        const float lp = v + s;
        s = flushDenormal (lp + v);
        return lp;
    }
};

/** One pole low pass. */
struct OnePole
{
    float y = 0.0f;
    void reset() noexcept { y = 0.0f; }
    float process (float x, float a) noexcept { y += a * (x - y); y = flushDenormal (y); return y; }
    static float coefficient (float hz, double sr) noexcept { const float srf = static_cast<float> (sr); return 1.0f - std::exp (-kTwoPif * std::min (hz, srf * 0.45f) / srf); }
};

/** RBJ biquad (direct form 2 transposed). */
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

    void reset() noexcept { z1 = z2 = 0.0f; }
    void copyCoefficients (const Biquad& o) noexcept { b0 = o.b0; b1 = o.b1; b2 = o.b2; a1 = o.a1; a2 = o.a2; }
    float process (float x) noexcept
    {
        const float y = b0 * x + z1;
        z1 = flushDenormal (b1 * x - a1 * y + z2);
        z2 = flushDenormal (b2 * x - a2 * y);
        return y;
    }
    void set (float nb0, float nb1, float nb2, float na0, float na1, float na2) noexcept
    {
        b0 = nb0 / na0; b1 = nb1 / na0; b2 = nb2 / na0; a1 = na1 / na0; a2 = na2 / na0;
    }
    enum Type { lowpass, highpass, peak, notch, lowShelf, highShelf, allpass };
    void design (Type type, float hz, float q, float gainDb, double sr, float maxFrac = 0.45f) noexcept
    {
        const float w0 = kTwoPif * std::clamp (hz, 10.0f, static_cast<float> (sr) * maxFrac) / static_cast<float> (sr);
        const float cs = std::cos (w0), sn = std::sin (w0);
        const float alpha = sn / (2.0f * std::max (q, 0.05f));
        // the amplitude of the gain types only (the power of ten of a low pass, high pass, notch or all pass was computed and not used)
        const float A = ((type == peak || type == lowShelf || type == highShelf) && gainDb != 0.0f) ? std::pow (10.0f, gainDb / 40.0f) : 1.0f;
        switch (type)
        {
            case lowpass: set ((1 - cs) / 2, 1 - cs, (1 - cs) / 2, 1 + alpha, -2 * cs, 1 - alpha); break;
            case highpass: set ((1 + cs) / 2, -(1 + cs), (1 + cs) / 2, 1 + alpha, -2 * cs, 1 - alpha); break;
            case peak: set (1 + alpha * A, -2 * cs, 1 - alpha * A, 1 + alpha / A, -2 * cs, 1 - alpha / A); break;
            case notch: set (1, -2 * cs, 1, 1 + alpha, -2 * cs, 1 - alpha); break;
            case allpass: set (1 - alpha, -2 * cs, 1 + alpha, 1 + alpha, -2 * cs, 1 - alpha); break;
            case lowShelf:
            {
                const float sq = 2.0f * std::sqrt (A) * alpha;
                set (A * ((A + 1) - (A - 1) * cs + sq), 2 * A * ((A - 1) - (A + 1) * cs), A * ((A + 1) - (A - 1) * cs - sq),
                     (A + 1) + (A - 1) * cs + sq, -2 * ((A - 1) + (A + 1) * cs), (A + 1) + (A - 1) * cs - sq);
                break;
            }
            case highShelf:
            {
                const float sq = 2.0f * std::sqrt (A) * alpha;
                set (A * ((A + 1) + (A - 1) * cs + sq), -2 * A * ((A - 1) + (A + 1) * cs), A * ((A + 1) + (A - 1) * cs - sq),
                     (A + 1) - (A - 1) * cs + sq, 2 * ((A - 1) - (A + 1) * cs), (A + 1) - (A - 1) * cs - sq);
                break;
            }
        }
    }
};

/** Slews a value to its target over one control period (the effects change their parameters once per period). */
struct Ramp
{
    float cur = 0.0f, step = 0.0f;
    int left = 0;
    void snap (float v) noexcept { cur = v; step = 0.0f; left = 0; }
    void target (float v, int n) noexcept
    {
        if (n <= 0) { snap (v); return; }
        step = (v - cur) / static_cast<float> (n);
        left = n;
    }
    float next() noexcept
    {
        if (left > 0) { cur += step; --left; }
        return cur;
    }
};
} // namespace synth
} // namespace synthyboy

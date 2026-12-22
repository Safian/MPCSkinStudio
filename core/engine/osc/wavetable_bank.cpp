// SynthyBoy - engine: the built-in band-limited wavetables.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <vector>
#include "wavetable_bank.h"

#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <chrono>
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "../dsp/helper_thread.h"
#include "../dsp/util.h"
#include "synthyboy/params.h"

namespace synthyboy
{
namespace synth
{
namespace
{
constexpr int kHarm = Wavetable::kCycle / 2; // 1024 harmonics

/** The bit reversal and the twiddle factors of an FFT of one size and direction. The factors of a stage are the sequence w = 1, w *= wl, ... that the
    butterfly loop used to compute for every block of the stage again: here it is computed once with the same recurrence, so every value (and the output)
    is bit for bit the one of the plain loop. */
struct FftPlan
{
    std::vector<uint32_t> swapA, swapB;                 // the pairs (i, j) with i < j of the bit reversal
    std::vector<std::complex<double>> twiddle;          // stage by stage: len / 2 factors of len = 2, 4, ..., n
};

FftPlan makePlan (size_t n, int sign)
{
    FftPlan plan;
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
        {
            plan.swapA.push_back (static_cast<uint32_t> (i));
            plan.swapB.push_back (static_cast<uint32_t> (j));
        }
    }
    plan.twiddle.reserve (n);
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = sign * kTwoPi / static_cast<double> (len);
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        std::complex<double> w (1.0, 0.0);
        for (size_t k = 0; k < len / 2; ++k)
        {
            plan.twiddle.push_back (w);
            w *= wl;
        }
    }
    return plan;
}

/** In place radix 2 FFT (forward when sign = -1, inverse unscaled when +1). Only used while a table is built; n is a power of two <= 2^15. */
void fft (std::vector<std::complex<double>>& a, int sign)
{
    const size_t n = a.size();
    thread_local std::unique_ptr<FftPlan> plans[2][16];
    int lg = 0;
    while ((static_cast<size_t> (1) << lg) < n)
        ++lg;
    std::unique_ptr<FftPlan>& slot = plans[sign < 0 ? 0 : 1][lg];
    if (!slot)
        slot = std::make_unique<FftPlan> (makePlan (n, sign));
    const FftPlan& plan = *slot;
    for (size_t p = 0; p < plan.swapA.size(); ++p)
        std::swap (a[plan.swapA[p]], a[plan.swapB[p]]);
    const std::complex<double>* tw = plan.twiddle.data();
    for (size_t len = 2; len <= n; len <<= 1)
    {
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k)
            {
                // Avoid std::complex::operator* (__muldc3 runtime call on ARM) for finite FFT data.
                const double ur = a[i + k].real(), ui = a[i + k].imag();
                const double br = a[i + k + len / 2].real(), bi = a[i + k + len / 2].imag();
                const double wr = tw[k].real(), wi = tw[k].imag();
                const double vr = br * wr - bi * wi;
                const double vi = br * wi + bi * wr;
                a[i + k] = { ur + vr, ui + vi };
                a[i + k + len / 2] = { ur - vr, ui - vi };
            }
        tw += len / 2;
    }
}

using Spectrum = std::vector<float>; // index h = 0 .. kHarm (0 unused)

struct FramePair
{
    Spectrum c, s;
    FramePair() : c (kHarm + 1, 0.0f), s (kHarm + 1, 0.0f) {}
};

/** Spectrum of a time domain cycle (2048 points). */
FramePair spectrumOf (const std::vector<double>& x, bool retainNyquist = false)
{
    std::vector<std::complex<double>> a (x.size());
    for (size_t i = 0; i < x.size(); ++i)
        a[i] = x[i];
    fft (a, -1);
    FramePair f;
    if (retainNyquist)
        f.s[0] = static_cast<float> (a[kHarm].real() / Wavetable::kCycle);
    for (int h = 1; h < kHarm; ++h)
    {
        f.c[static_cast<size_t> (h)] = static_cast<float> (2.0 * a[static_cast<size_t> (h)].real() / Wavetable::kCycle);
        f.s[static_cast<size_t> (h)] = static_cast<float> (-2.0 * a[static_cast<size_t> (h)].imag() / Wavetable::kCycle);
    }
    return f;
}

constexpr double kPi = 3.14159265358979323846;

void addPulse (FramePair& f, double duty)
{
    // +1 for the first `duty` of the cycle, -1 for the rest, without the DC offset
    for (int h = 1; h < kHarm; ++h)
    {
        const double a = 2.0 * kPi * h * duty;
        f.c[static_cast<size_t> (h)] += static_cast<float> (2.0 / (kPi * h) * std::sin (a));
        f.s[static_cast<size_t> (h)] += static_cast<float> (2.0 / (kPi * h) * (1.0 - std::cos (a)));
    }
}

std::vector<FramePair> makeFrames (int choice)
{
    // the recipes: 64 frames, t = f / 63, harmonics 1 .. 1023
    std::vector<FramePair> out;
    constexpr int kMorph = 64;
    auto sineB = [] (FramePair& f, int k, double v) { f.s[static_cast<size_t> (k)] += static_cast<float> (v); };
    switch (choice)
    {
        case 0: { FramePair f; sineB (f, 1, 1.0); out.push_back (f); break; }
        case 1: { FramePair f; for (int k = 1; k < kHarm; ++k) sineB (f, k, -2.0 / (kPi * k)); out.push_back (f); break; }
        case 2: { FramePair f; for (int k = 1; k < kHarm; k += 2) sineB (f, k, 4.0 / (kPi * k)); out.push_back (f); break; }
        case 3: { FramePair f; for (int k = 1; k < kHarm; k += 2) sineB (f, k, 8.0 / (kPi * kPi * k * k) * (((k - 1) / 2) % 2 == 0 ? 1.0 : -1.0)); out.push_back (f); break; }
        case 4: { FramePair f; addPulse (f, 0.25); out.push_back (f); break; }
        case kWavetableSawDown: { FramePair f; for (int k = 1; k < kHarm; ++k) sineB (f, k, 2.0 * ((k & 1) ? -1.0 : 1.0) / (kPi * k)); out.push_back (f); break; }
        case kWavetableSub:
            // 6 frames in the order of the Sub table: Sine (0), Rounded Rect (16), Triangle (3), Saw (1), Square (2), Pulse (4)
            for (const int subChoice : { kWavetableSine, kRoundedRectTable, 3, kWavetableSaw, 2, 4 })
                out.push_back (makeFrames (subChoice).front());
            break;
        case kRoundedRectTable: // internal: Rounded Rect (the sub oscillator), a square with softened edges
        {
            std::vector<double> x (Wavetable::kCycle);
            for (int i = 0; i < Wavetable::kCycle; ++i)
                x[static_cast<size_t> (i)] = std::tanh (3.0 * std::sin (kTwoPi * i / Wavetable::kCycle));
            out.push_back (spectrumOf (x));
            break;
        }
        case 5: case 6: case 7: case 8: case 9: case 10: case 11: case 12:
            for (int fr = 0; fr < kMorph; ++fr)
            {
                const double t = static_cast<double> (fr) / (kMorph - 1);
                FramePair f;
                switch (choice)
                {
                    case 5: for (int k = 1; k < kHarm; ++k) sineB (f, k, 2.0 / (kPi * k) * ((k & 1) ? 1.0 + t : 1.0 - t)); break;
                    case 6: for (int k = 1; k < kHarm; ++k) sineB (f, k, k == 1 ? (1.0 - t) + t * 2.0 / kPi : t * 2.0 / (kPi * k)); break;
                    case 7: case 8:
                    {
                        const double count = 1.0 + 63.0 * t;
                        for (int k = 1; k <= 64; ++k)
                            if (choice == 7 || (k & 1))
                                sineB (f, k, std::clamp (count - k + 1.0, 0.0, 1.0) / k);
                        break;
                    }
                    case 9:
                    {
                        const double c1 = 2.0 + 10.0 * t, c2 = 6.0 + 26.0 * t;
                        for (int k = 1; k < kHarm; ++k)
                        {
                            const double g1 = std::exp (-std::pow ((k - c1) / (1.0 + 0.4 * c1), 2.0)), g2 = 0.6 * std::exp (-std::pow ((k - c2) / (1.0 + 0.4 * c2), 2.0));
                            sineB (f, k, (g1 + g2) / std::sqrt (static_cast<double> (k)) + (k == 1 ? 0.15 : 0.0));
                        }
                        break;
                    }
                    case 10:
                    {
                        std::vector<double> x (Wavetable::kCycle);
                        for (int i = 0; i < Wavetable::kCycle; ++i)
                        {
                            const double ph = 2.0 * kPi * i / Wavetable::kCycle;
                            x[static_cast<size_t> (i)] = std::sin (ph + 6.0 * t * std::sin (2.0 * ph));
                        }
                        f = spectrumOf (x);
                        break;
                    }
                    case 11: addPulse (f, 0.05 + 0.45 * t); break;
                    default:
                    {
                        static const int kPartials[] = { 1, 2, 3, 4, 6, 8, 11, 15, 19, 26, 34 };
                        for (const int k : kPartials)
                        {
                            const double w = std::exp (-k / (4.0 + 40.0 * t)) + 0.3 * std::exp (-std::pow ((k - 3.0 - 20.0 * t) / 4.0, 2.0));
                            f.s[static_cast<size_t> (k)] += static_cast<float> (w * (k % 3 == 0 ? 0.8 : 1.0));
                            f.c[static_cast<size_t> (k)] += static_cast<float> (0.4 * w * ((k & 1) ? -1.0 : 1.0));
                        }
                        break;
                    }
                }
                out.push_back (f);
            }
            break;
        default:
            break;
    }
    return out;
}
} // namespace

namespace
{
struct LevelTable
{
    int harmonics[Wavetable::kNumLevels], size[Wavetable::kNumLevels];
    LevelTable()
    {
        for (int m = 0; m < Wavetable::kNumLevels; ++m)
        {
            static const int kHarmonics[Wavetable::kNumLevels] = { 1024, 512, 256, 181, 128, 91, 64, 45, 32, 23, 16, 11, 8, 6, 4, 3, 2, 1 };
            harmonics[m] = kHarmonics[m];
            int n = 256; // never fewer than 256 samples: at the high pitches the interpolation images of a tiny table are what is left to hear
            while (n < 8 * harmonics[m] && n < Wavetable::kCycle)
                n <<= 1;
            size[m] = m == 0 ? Wavetable::kCycle : n;
        }
    }
};
const LevelTable& levels()
{
    static const LevelTable t;
    return t;
}
} // namespace

int Wavetable::maxHarmonics (int level) noexcept
{
    return levels().harmonics[std::clamp (level, 0, kNumLevels - 1)];
}

int Wavetable::size (int level) noexcept
{
    return levels().size[std::clamp (level, 0, kNumLevels - 1)];
}

namespace
{
constexpr float kHarmFloat[Wavetable::kNumLevels] = {
    1024.0f, 512.0f, 256.0f, 181.0f, 128.0f, 91.0f, 64.0f, 45.0f, 32.0f,
    23.0f, 16.0f, 11.0f, 8.0f, 6.0f, 4.0f, 3.0f, 2.0f, 1.0f
};
} // namespace

float Wavetable::levelBlend (int level, float nyquistOverFundamental) noexcept
{
    if (level < 0 || level + 1 >= kNumLevels)
        return 1.0f; // the coarsest level has nothing below it
    const float lo = kHarmFloat[level], hi = level > 0 ? kHarmFloat[level - 1] : 2.0f * kHarmFloat[0];
    return std::clamp ((nyquistOverFundamental - lo) / (kLevelBlendZone * (hi - lo)), 0.0f, 1.0f);
}

int Wavetable::levelFor (float nyquistOverFundamental) noexcept
{
    if (nyquistOverFundamental >= static_cast<float> (kHarm))
        return 0;
    for (int m = 1; m < kNumLevels; ++m)
        if (kHarmFloat[m] <= nyquistOverFundamental)
            return m;
    return kNumLevels - 1;
}

namespace
{
struct TaperTable
{
    double w[Wavetable::kNumLevels][kHarm];
    TaperTable()
    {
        for (int m = 0; m < Wavetable::kNumLevels; ++m)
        {
            const int top = Wavetable::maxHarmonics (m);
            const int start = top * 4 / 5;
            for (int h = 0; h < kHarm; ++h)
                w[m][h] = (m > 0 && top > 4 && h > start && h <= top)
                    ? (0.5 + 0.5 * std::cos (kPi * static_cast<double> (h - start) / static_cast<double> (top - start + 1)))
                    : 1.0;
        }
    }
};
const TaperTable& tapers() { static const TaperTable t; return t; }
} // namespace

void Wavetable::build (const std::vector<std::vector<float>>& cosCoeff, const std::vector<std::vector<float>>& sinCoeff, bool normalizePeak)
{
    buildCancellable (cosCoeff, sinCoeff, normalizePeak, nullptr);
}

bool Wavetable::buildCancellable (const std::vector<std::vector<float>>& cosCoeff, const std::vector<std::vector<float>>& sinCoeff, bool normalizePeak, const std::atomic<bool>* cancel, bool sourceNyquist)
{
    frames = static_cast<int> (cosCoeff.size());
    keys = 0;
    dataScale = 0.0f;
    data.clear();
    keyFrames.clear();
    segOf.clear();
    segInvSpan.clear();
    spec.clear();
    specState.store (0, std::memory_order_relaxed);
    if (frames <= 0 || cosCoeff.size() != sinCoeff.size())
    {
        frames = 0;
        return true;
    }

    size_t off = 0;
    for (int m = 0; m < kNumLevels; ++m)
    {
        levelOffset[m] = off;
        off += static_cast<size_t> (size (m)) + 4;
    }
    frameStride = off;

    std::vector<std::complex<double>> a;
    std::vector<double> frameScale (static_cast<size_t> (frames), 1.0);
    std::vector<float> cachedLvl0;
    if (normalizePeak && frames > 1)
    {
        cachedLvl0.resize (static_cast<size_t> (frames) * static_cast<size_t> (kCycle));
        // Built-in multi-frame tables normalise each virtual frame at level 0 before keyframe reduction so blend errors match the normalised frames.
        for (int f = 0; f < frames; ++f)
        {
            if (cancel != nullptr && cancel->load (std::memory_order_relaxed))
                return false;
            a.assign (static_cast<size_t> (kCycle), std::complex<double> (0.0, 0.0));
            a[0] = cosCoeff[static_cast<size_t> (f)][0];
            for (int h = 1; h < kHarm; ++h)
            {
                const std::complex<double> v (0.5 * cosCoeff[static_cast<size_t> (f)][static_cast<size_t> (h)],
                                              -0.5 * sinCoeff[static_cast<size_t> (f)][static_cast<size_t> (h)]);
                a[static_cast<size_t> (h)] = v;
                a[static_cast<size_t> (kCycle - h)] = std::conj (v);
            }
            fft (a, +1);
            double peak = 1.0e-9;
            for (int i = 0; i < kCycle; ++i)
                peak = std::max (peak, std::fabs (a[static_cast<size_t> (i)].real()));
            const double sc = 1.0 / peak;
            frameScale[static_cast<size_t> (f)] = sc;
            float* l0 = cachedLvl0.data() + static_cast<size_t> (f) * static_cast<size_t> (kCycle);
            for (int i = 0; i < kCycle; ++i)
                l0[i] = static_cast<float> (a[static_cast<size_t> (i)].real() * sc);
        }
    }

    if (frames == 1)
    {
        keyFrames.push_back (0);
        segOf.push_back (0);
    }
    else
    {
        // Adaptive keyframe selection on the coefficient vectors (by Parseval's theorem, RMS error of a linear blend in time equals coefficient-space RMS error).
        std::vector<double> rmsSq (static_cast<size_t> (frames), 0.0);
        std::vector<double> rms (static_cast<size_t> (frames), 0.0);
        double maxRms = 0.0;
        // Pre-scale coefficients once so segmentOk avoids 6x redundant frameScale multiplies per harmonic across bisections.
        std::vector<double> scaledC (static_cast<size_t> (frames) * static_cast<size_t> (kHarm), 0.0);
        std::vector<double> scaledS (static_cast<size_t> (frames) * static_cast<size_t> (kHarm), 0.0);
        for (int f = 0; f < frames; ++f)
        {
            const double sc = frameScale[static_cast<size_t> (f)];
            const auto& cf = cosCoeff[static_cast<size_t> (f)];
            const auto& sf = sinCoeff[static_cast<size_t> (f)];
            double* scC = scaledC.data() + static_cast<size_t> (f) * static_cast<size_t> (kHarm);
            double* scS = scaledS.data() + static_cast<size_t> (f) * static_cast<size_t> (kHarm);
            const double c0 = static_cast<double> (cf[0]) * sc;
            scC[0] = c0;
            scS[0] = sourceNyquist ? static_cast<double> (sf[0]) * sc : 0.0;
            double harmSq = 0.0;
            for (int h = 1; h < kHarm; ++h)
            {
                const double ch = static_cast<double> (cf[static_cast<size_t> (h)]) * sc;
                const double sh = static_cast<double> (sf[static_cast<size_t> (h)]) * sc;
                scC[h] = ch;
                scS[h] = sh;
                harmSq += ch * ch + sh * sh;
            }
            const double r2 = c0 * c0 + scS[0] * scS[0] + 0.5 * harmSq;
            rmsSq[static_cast<size_t> (f)] = r2;
            const double r = std::sqrt (r2);
            rms[static_cast<size_t> (f)] = r;
            maxRms = std::max (maxRms, r);
        }

        const double silenceFloor = 1.0e-6 * maxRms;
        const double silenceFloorSq = silenceFloor * silenceFloor;
        const double thrLinSq = std::pow (10.0, kKeyframeErrorDb / 10.0);

        auto segmentOk = [&] (int segA, int segB) noexcept -> bool
        {
            if (segB - segA < 2)
                return true;
            const double* cA = scaledC.data() + static_cast<size_t> (segA) * static_cast<size_t> (kHarm);
            const double* sA = scaledS.data() + static_cast<size_t> (segA) * static_cast<size_t> (kHarm);
            const double* cB = scaledC.data() + static_cast<size_t> (segB) * static_cast<size_t> (kHarm);
            const double* sB = scaledS.data() + static_cast<size_t> (segB) * static_cast<size_t> (kHarm);
            const double invSpan = 1.0 / static_cast<double> (segB - segA);
            for (int f = segA + 1; f < segB; ++f)
            {
                const double t = static_cast<double> (f - segA) * invSpan;
                const double omT = 1.0 - t;
                const double* cF = scaledC.data() + static_cast<size_t> (f) * static_cast<size_t> (kHarm);
                const double* sF = scaledS.data() + static_cast<size_t> (f) * static_cast<size_t> (kHarm);
                const double d0 = omT * cA[0] + t * cB[0] - cF[0];
                const double nyquistError = omT * sA[0] + t * sB[0] - sF[0];
                double harmErrSq = 0.0;
                for (int h = 1; h < kHarm; ++h)
                {
                    const double dc = omT * cA[h] + t * cB[h] - cF[h];
                    const double ds = omT * sA[h] + t * sB[h] - sF[h];
                    harmErrSq += dc * dc + ds * ds;
                }
                const double errSq = d0 * d0 + nyquistError * nyquistError + 0.5 * harmErrSq;
                if (rms[static_cast<size_t> (f)] <= silenceFloor)
                {
                    if (errSq > silenceFloorSq)
                        return false;
                }
                else
                {
                    if (errSq > thrLinSq * rmsSq[static_cast<size_t> (f)])
                        return false;
                }
            }
            return true;
        };

        std::vector<uint8_t> kept (static_cast<size_t> (frames), 0);
        kept[0] = 1;
        kept[static_cast<size_t> (frames - 1)] = 1;
        std::vector<std::pair<int, int>> stack;
        stack.emplace_back (0, frames - 1);
        while (! stack.empty())
        {
            if (cancel != nullptr && cancel->load (std::memory_order_relaxed))
                return false;
            const auto seg = stack.back();
            stack.pop_back();
            if (! segmentOk (seg.first, seg.second))
            {
                const int mid = (seg.first + seg.second) / 2;
                kept[static_cast<size_t> (mid)] = 1;
                stack.emplace_back (seg.first, mid);
                stack.emplace_back (mid, seg.second);
            }
        }
        for (int f = 0; f < frames; ++f)
            if (kept[static_cast<size_t> (f)] != 0)
                keyFrames.push_back (f);
    }

    keys = static_cast<int> (keyFrames.size());
    if (keys >= 2)
    {
        segInvSpan.resize (static_cast<size_t> (keys - 1));
        segOf.resize (static_cast<size_t> (frames));
        for (int k = 0; k < keys - 1; ++k)
        {
            const int ka = keyFrames[static_cast<size_t> (k)];
            const int kb = keyFrames[static_cast<size_t> (k + 1)];
            segInvSpan[static_cast<size_t> (k)] = 1.0f / static_cast<float> (kb - ka);
            for (int v = ka; v < kb; ++v)
                segOf[static_cast<size_t> (v)] = static_cast<uint16_t> (k);
        }
        segOf[static_cast<size_t> (frames - 1)] = static_cast<uint16_t> (keys - 2);
    }

    // Synthesize mip levels only for the kept keyframes into a temporary float buffer to determine the table-wide peak for int16 scaling.
    std::vector<float> tmpData (static_cast<size_t> (keys) * frameStride, 0.0f);
    double maxAbs = 0.0;
    const TaperTable& tap = tapers();
    for (int k = 0; k < keys; ++k)
    {
        if (cancel != nullptr && cancel->load (std::memory_order_relaxed))
            return false; // between two keys: the caller drops the half built table
        const int f = keyFrames[static_cast<size_t> (k)];
        double sc = frameScale[static_cast<size_t> (f)];
        for (int m = 0; m < kNumLevels; ++m)
        {
            float* dst = tmpData.data() + static_cast<size_t> (k) * frameStride + levelOffset[m] + 1;
            if (m == 0 && !cachedLvl0.empty())
            {
                const float* l0 = cachedLvl0.data() + static_cast<size_t> (f) * static_cast<size_t> (kCycle);
                for (int i = 0; i < kCycle; ++i)
                {
                    dst[i] = l0[i];
                    maxAbs = std::max (maxAbs, std::fabs (static_cast<double> (l0[i])));
                }
                continue;
            }
            const int n = size (m);
            const int top = maxHarmonics (m);
            a.assign (static_cast<size_t> (n), std::complex<double> (0.0, 0.0));
            a[0] = cosCoeff[static_cast<size_t> (f)][0];
            const double* twRow = tap.w[m];
            for (int h = 1; h <= top && h < kHarm && h < n / 2; ++h)
            {
                const double taper = twRow[h];
                const std::complex<double> v (0.5 * taper * cosCoeff[static_cast<size_t> (f)][static_cast<size_t> (h)],
                                              -0.5 * taper * sinCoeff[static_cast<size_t> (f)][static_cast<size_t> (h)]);
                a[static_cast<size_t> (h)] = v;
                a[static_cast<size_t> (n - h)] = std::conj (v);
            }
            fft (a, +1);
            if (m == 0 && normalizePeak && frames == 1)
            {
                double peak = 1.0e-9;
                for (int i = 0; i < n; ++i)
                    peak = std::max (peak, std::fabs (a[static_cast<size_t> (i)].real()));
                sc = 1.0 / peak;
            }
            for (int i = 0; i < n; ++i)
            {
                const float val = static_cast<float> (a[static_cast<size_t> (i)].real() * sc);
                dst[i] = val;
                maxAbs = std::max (maxAbs, std::fabs (static_cast<double> (val)));
            }
        }
    }

    data.assign (tmpData.size(), int16_t { 0 });
    if (maxAbs > 0.0)
    {
        dataScale = static_cast<float> (maxAbs / 32767.0);
        const double invScale = 32767.0 / maxAbs;
        for (int k = 0; k < keys; ++k)
        {
            for (int m = 0; m < kNumLevels; ++m)
            {
                const int n = size (m);
                const float* src = tmpData.data() + static_cast<size_t> (k) * frameStride + levelOffset[m] + 1;
                int16_t* dst = data.data() + static_cast<size_t> (k) * frameStride + levelOffset[m] + 1;
                for (int i = 0; i < n; ++i)
                {
                    const long q = std::lround (static_cast<double> (src[i]) * invScale);
                    dst[i] = static_cast<int16_t> (std::clamp (q, -32767L, 32767L));
                }
                dst[-1] = dst[n - 1];
                dst[n] = dst[0];
                dst[n + 1] = dst[1];
                dst[n + 2] = dst[2];
            }
        }
    }
    measureClassicLevels();
    return true;
}

void Wavetable::measureClassicLevels()
{
    // Use the same stored PCM on a fresh build and a disk-cache hit. Only the loader runs these FFTs.
    classicTop.fill (1);
    std::vector<std::complex<double>> bins (kCycle);
    std::array<double, kHarmonics> power;
    for (int k = 0; k < keys; ++k)
    {
        const int16_t* samples = cycle (k, 0);
        for (int i = 0; i < kCycle; ++i)
            bins[i] = samples[i];
        fft (bins, -1);
        double total = 0.0;
        for (int h = 1; h < kHarmonics; ++h)
        {
            power[h] = std::norm (bins[h]);
            total += power[h];
        }
        for (int m = 0; m + 1 < kNumLevels; ++m)
        {
            // At most one extra mip, with combined above-limit energy below -100 dB of this key's AC power.
            const int floor = std::max<int> (classicTop[m], maxHarmonics (m + 1));
            int h = std::min (maxHarmonics (m), kHarmonics - 1);
            double tail = 0.0;
            while (h > floor && (tail += power[h]) <= total * 1.0e-10)
                --h;
            classicTop[m] = static_cast<uint16_t> (std::max (floor, h));
        }
    }
    // Distinct thresholds preserve the ordering of the crossfades even if an entire mip band is silent.
    for (int m = kNumLevels - 2; m >= 0; --m)
        classicTop[m] = std::max<uint16_t> (classicTop[m], classicTop[m + 1] + 1);
}

float Wavetable::classicLevelBlend (int level, float ratio) const noexcept
{
    if (level + 1 >= kNumLevels)
        return 1.0f;
    const int top = classicTop[level];
    const int finer = level > 0 ? classicTop[level - 1] : 2 * top;
    const int nominalSpan = level > 0 ? maxHarmonics (level - 1) - maxHarmonics (level) : maxHarmonics (0);
    return std::clamp ((ratio - top) / (kLevelBlendZone * std::min (finer - top, nominalSpan)), 0.0f, 1.0f);
}

void Wavetable::buildSpectrum() const
{
    if (spectrumReady() || keys <= 0 || data.empty())
        return;
    int expected = 0;
    if (specState.compare_exchange_strong (expected, 1, std::memory_order_acq_rel))
    {
        try
        {
            std::vector<float> tmp (static_cast<size_t> (keys) * 2 * kHarmonics, 0.0f);
            if (dataScale != 0.0f)
            {
                std::vector<std::complex<double>> a (static_cast<size_t> (kCycle));
                const double sc = static_cast<double> (dataScale);
                for (int k = 0; k < keys; ++k)
                {
                    const int16_t* cyc = cycle (k, 0);
                    for (int i = 0; i < kCycle; ++i)
                        a[static_cast<size_t> (i)] = std::complex<double> (static_cast<double> (cyc[i]) * sc, 0.0);
                    fft (a, -1);
                    float* sp = tmp.data() + static_cast<size_t> (k) * 2 * kHarmonics;
                    sp[0] = static_cast<float> (a[0].real() / kCycle);
                    for (int h = 1; h < kHarmonics; ++h)
                    {
                        sp[h] = static_cast<float> (2.0 * a[static_cast<size_t> (h)].real() / kCycle);
                        sp[kHarmonics + h] = static_cast<float> (-2.0 * a[static_cast<size_t> (h)].imag() / kCycle);
                    }
                }
            }
            spec = std::move (tmp);
            specState.store (2, std::memory_order_release);
        }
        catch (...)
        {
            spec.clear();
            specState.store (0, std::memory_order_release);
        }
        return;
    }
    while (specState.load (std::memory_order_acquire) == 1)
        std::this_thread::sleep_for (std::chrono::microseconds (200));
}

std::unique_ptr<Wavetable> makeWavetableFromSamples (const float* samples, int numFrames, bool retainSourceSpectrum)
{
    if (samples == nullptr || numFrames < 1)
        return nullptr;
    std::vector<std::vector<float>> cc, ss;
    cc.reserve (static_cast<size_t> (numFrames));
    ss.reserve (static_cast<size_t> (numFrames));
    std::vector<double> x (static_cast<size_t> (Wavetable::kCycle));
    for (int f = 0; f < numFrames; ++f)
    {
        double mean = 0.0;
        for (int i = 0; i < Wavetable::kCycle; ++i)
            mean += samples[static_cast<size_t> (f) * Wavetable::kCycle + static_cast<size_t> (i)];
        mean /= Wavetable::kCycle;
        for (int i = 0; i < Wavetable::kCycle; ++i)
            x[static_cast<size_t> (i)] = samples[static_cast<size_t> (f) * Wavetable::kCycle + static_cast<size_t> (i)] - mean;
        FramePair fp = spectrumOf (x, retainSourceSpectrum);
        fp.c[0] = static_cast<float> (mean); // a user table keeps its DC (the mean of the frame)
        cc.push_back (std::move (fp.c));
        ss.push_back (std::move (fp.s));
    }
    auto t = std::make_unique<Wavetable>();
    t->buildCancellable (cc, ss, false, nullptr, retainSourceSpectrum);
    if (retainSourceSpectrum)
    {
        t->spec.resize (static_cast<size_t> (t->numKeys()) * Wavetable::kCycle);
        for (int k = 0; k < t->numKeys(); ++k)
        {
            const size_t frame = static_cast<size_t> (t->keyFrame (k));
            float* dst = t->spec.data() + static_cast<size_t> (k) * Wavetable::kCycle;
            std::copy_n (cc[frame].data(), kHarm, dst);
            std::copy_n (ss[frame].data(), kHarm, dst + kHarm);
        }
        t->specState.store (Wavetable::kSourceSpectrum, std::memory_order_release);
    }
    return t;
}

namespace
{
constexpr int kBankSlots = kNumWavetableChoices + 1;
constexpr int kFirstMorph = 5, kLastMorph = 12;   // the eight 64 frame tables (makeFrames); every other table is one cycle or Sub (6 frames)
constexpr int kRequestSlots = 8;                  // osc 1 .. 4 wavetable, osc 1 .. 4 spectral filter table
constexpr int kMaxUserSpecSlots = 64;             // user wavetable spectrum request slots (up to 21 simultaneous engine instances)

/** The bank: one slot per table. A table is built once, by whoever claims it first (state 0 -> 1 -> 2); `ready` is published with release after the table is complete, so the audio thread's
    read (builtinWavetableIfReady) is one acquire load and the hand over is an atomic pointer swap of a finished, immutable table. The tables are independent of each other and every one is computed by
    the same code on its own data: the result does not depend on who builds it, on how many threads there are or on the order. */
struct Bank
{
    std::atomic<const Wavetable*> ready[kBankSlots];
    std::atomic<int> state[kBankSlots];   // 0 not built, 1 being built, 2 built, 3 failed (allocation): the audio thread's requests leave it, the next ensureBuiltinWavetables () tries again
    std::unique_ptr<Wavetable> owned[kBankSlots];
    std::atomic<uint32_t> wantedMask { 0u };     // bit c: table c was requested and is not built yet (any number of engines: requests are OR-ed, never overwritten)
    std::atomic<uint32_t> wantedSpecMask { 0u }; // bit c: table c needs its spectral-morph spectrum built
    std::mutex userMutex;
    bool userSlotUsed[kMaxUserSpecSlots] = {};
    std::shared_ptr<const Wavetable> userSlotWt[kMaxUserSpecSlots];
    std::atomic<uint64_t> userSpecWantMask { 0ull };
    WakeSignal wake;                           // the background thread sleeps on it (no timeout): a request, an unpause and stop wake it
    std::atomic<long long> buildUs { 0 };
    std::mutex workerMutex;
    std::thread worker;
    int users = 0;                         // engines that run lazily (under workerMutex)
    std::atomic<bool> stop { false };
    std::atomic<bool> paused { false };    // tests: the background thread does not build while true
    std::atomic<int> failBuilds { 0 };     // tests: this many next builds fail as an allocation would

    Bank()
    {
        for (int c = 0; c < kBankSlots; ++c)
        {
            ready[c].store (nullptr, std::memory_order_relaxed);
            state[c].store (0, std::memory_order_relaxed);
        }
    }
    ~Bank()
    {
        stop.store (true, std::memory_order_release);
        wake.notify();
        if (worker.joinable())
            worker.join();   // at most one frame of the table it is making
    }

    static bool buildable (int c) noexcept { return c >= 0 && c < kBankSlots && c != kWavetablePresetTable; }

    /** false when `cancel` stopped the build (nothing is stored). */
    static bool buildOne (Bank& bank, int c, const std::atomic<bool>* cancel)
    {
        if (bank.failBuilds.load (std::memory_order_relaxed) > 0 && bank.failBuilds.fetch_sub (1, std::memory_order_relaxed) > 0)
            throw std::bad_alloc();
        auto frames = makeFrames (c);
        std::vector<std::vector<float>> cc, ss;
        cc.reserve (frames.size());
        ss.reserve (frames.size());
        for (auto& fr : frames)
        {
            cc.push_back (std::move (fr.c));
            ss.push_back (std::move (fr.s));
        }
        auto table = std::make_unique<Wavetable>();
        if (! table->buildCancellable (cc, ss, true, cancel))
            return false;
        bank.owned[static_cast<size_t> (c)] = std::move (table);
        return true;
    }

    /** Makes sure table c is built: builds it here, or waits for the thread that is making it. With `cancel` (the background thread) a build can be dropped: the slot goes back to "not built". */
    void ensure (int c, const std::atomic<bool>* cancel = nullptr) noexcept
    {
        if (! buildable (c))
            return;
        int expected = 0;
        if (state[c].compare_exchange_strong (expected, 1, std::memory_order_acq_rel))
        {
            const auto t0 = std::chrono::steady_clock::now();
            int next = 2;
            try
            {
                if (buildOne (*this, c, cancel))
                    ready[c].store (owned[static_cast<size_t> (c)].get(), std::memory_order_release);
                else
                    next = 0;   // cancelled: nothing was stored
            }
            catch (...)
            {
                next = 3;
            }
            state[c].store (next, std::memory_order_release);
            buildUs.fetch_add (std::chrono::duration_cast<std::chrono::microseconds> (std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
            return;
        }
        while (state[c].load (std::memory_order_acquire) == 1)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }

    /** Every table on this thread and up to three helper threads (joined before it returns). If a thread cannot be created the calling thread does the rest. */
    void ensureAll() noexcept
    {
        std::atomic<int> next { 0 };
        auto work = [this, &next]
        {
            for (int c = next.fetch_add (1); c < kBankSlots; c = next.fetch_add (1))
                ensure (c);
        };
        const int helpers = static_cast<int> (std::min (3u, std::max (1u, std::thread::hardware_concurrency()) - 1u));
        std::vector<std::thread> threads;
        try
        {
            for (int i = 0; i < helpers; ++i)
                threads.emplace_back (work);
        }
        catch (...)
        {
        }
        work();
        for (auto& t : threads)
            t.join();
    }

    /** The background thread: builds the tables that were requested and are not built yet, then sleeps on the wake signal (no timeout, no polling). Low priority: it must not take the cores from the audio threads. */
    void run() noexcept
    {
        runHelperThreadStartHook ("sb-wt-build");   // first: the shell's policy (scheduling class, cores) before anything else
#if defined(__linux__)
        ::setpriority (PRIO_PROCESS, static_cast<id_t> (::syscall (SYS_gettid)), 10);
#endif
        while (! stop.load (std::memory_order_acquire))
        {
            if (paused.load (std::memory_order_acquire))
            {
                wake.wait();   // the unpause (or stop) wakes it; the requests stay in wantedMask
                continue;
            }
            uint32_t mask = wantedMask.exchange (0u, std::memory_order_acq_rel);
            for (int c = 0; c < kBankSlots && mask != 0u; ++c)
            {
                if ((mask & (1u << c)) == 0u)
                    continue;
                if (stop.load (std::memory_order_acquire))
                    break;
                if (paused.load (std::memory_order_acquire))
                {
                    wantedMask.fetch_or (mask, std::memory_order_release);   // the bits not built yet stay requested
                    break;
                }
                mask &= ~(1u << c);
                if (buildable (c) && state[c].load (std::memory_order_acquire) == 0)
                    ensure (c, &stop);
            }
            uint32_t specMask = wantedSpecMask.exchange (0u, std::memory_order_acq_rel);
            for (int c = 0; c < kBankSlots && specMask != 0u; ++c)
            {
                if ((specMask & (1u << c)) == 0u)
                    continue;
                if (stop.load (std::memory_order_acquire))
                    break;
                if (paused.load (std::memory_order_acquire))
                {
                    wantedSpecMask.fetch_or (specMask, std::memory_order_release);
                    break;
                }
                specMask &= ~(1u << c);
                if (buildable (c))
                {
                    if (state[c].load (std::memory_order_acquire) == 0)
                        ensure (c, &stop);
                    if (const Wavetable* t = ready[c].load (std::memory_order_acquire))
                        t->buildSpectrum();
                }
            }
            uint64_t umask = userSpecWantMask.exchange (0ull, std::memory_order_acq_rel);
            for (int s = 0; s < kMaxUserSpecSlots && umask != 0ull; ++s)
            {
                if ((umask & (1ull << s)) == 0ull)
                    continue;
                if (stop.load (std::memory_order_acquire))
                    break;
                if (paused.load (std::memory_order_acquire))
                {
                    userSpecWantMask.fetch_or (umask, std::memory_order_release);
                    break;
                }
                umask &= ~(1ull << s);
                std::shared_ptr<const Wavetable> wt;
                {
                    std::lock_guard<std::mutex> g (userMutex);
                    wt = userSlotWt[s];
                }
                if (wt)
                    wt->buildSpectrum();
            }
            if (wantedMask.load (std::memory_order_acquire) == 0u
                && wantedSpecMask.load (std::memory_order_acquire) == 0u
                && userSpecWantMask.load (std::memory_order_acquire) == 0ull
                && ! stop.load (std::memory_order_acquire))
                wake.wait();
        }
    }

    void startBackground() noexcept
    {
        std::lock_guard<std::mutex> g (workerMutex);
        ++users;
        if (worker.joinable())
            return;
        stop.store (false, std::memory_order_relaxed);
        try
        {
            worker = std::thread ([this] { run(); });
        }
        catch (...)
        {
        }
    }

    void stopBackground() noexcept
    {
        std::thread t;
        {
            std::lock_guard<std::mutex> g (workerMutex);
            if (users > 0)
                --users;
            if (users > 0 || ! worker.joinable())
                return;
            stop.store (true, std::memory_order_release);
            wake.notify();
            t = std::move (worker);
        }
        t.join();   // one frame of a table at most
        stop.store (false, std::memory_order_relaxed);
    }
};

Bank g_bank;   // zero cost until a table is built; lives for the library's life (its destructor ends the background thread)
} // namespace

size_t builtinBankBytes() noexcept
{
    size_t total = 0;
    for (int c = 0; c <= kNumWavetableChoices; ++c)
        if (const Wavetable* t = builtinWavetable (c))
            total += t->tableBytes();   // without the on-demand spectra: the number does not depend on what was played before
    return total;
}

const Wavetable* builtinWavetable (int choice) noexcept
{
    if (choice < 0 || choice > kNumWavetableChoices)
        return nullptr;
    g_bank.ensure (choice);
    return g_bank.ready[choice].load (std::memory_order_acquire);
}

const Wavetable* builtinWavetableIfReady (int choice) noexcept
{
    if (choice < 0 || choice > kNumWavetableChoices)
        return nullptr;
    return g_bank.ready[choice].load (std::memory_order_acquire);
}

bool builtinWavetableSettled (int choice) noexcept
{
    if (choice < 0 || choice > kNumWavetableChoices || choice == kWavetablePresetTable)
        return true;
    return g_bank.ready[choice].load (std::memory_order_acquire) != nullptr || g_bank.state[choice].load (std::memory_order_acquire) == 3;
}

void requestBuiltinWavetable (int slot, int choice) noexcept
{
    if (slot >= 0 && slot < kRequestSlots && Bank::buildable (choice) && g_bank.state[choice].load (std::memory_order_acquire) == 0)
    {
        g_bank.wantedMask.fetch_or (1u << choice, std::memory_order_release);   // lock free; the slot only validates, the table is what is wanted
        g_bank.wake.notify();
    }
}

void ensureBuiltinWavetables (unsigned mask) noexcept
{
    for (int c = 0; c < kBankSlots; ++c)
        if (((mask >> c) & 1u) != 0)
        {
            int failed = 3;   // a build that failed is tried again here (a host thread asks once per prepare or content change, never per block)
            g_bank.state[c].compare_exchange_strong (failed, 0, std::memory_order_acq_rel);
            g_bank.ensure (c);
        }
}

void requestBuiltinWavetableSpectrum (int choice) noexcept
{
    if (! Bank::buildable (choice))
        return;
    const Wavetable* t = g_bank.ready[choice].load (std::memory_order_acquire);
    if (t == nullptr || ! t->spectrumReady())
    {
        g_bank.wantedSpecMask.fetch_or (1u << choice, std::memory_order_release);
        g_bank.wake.notify();
    }
}

void ensureBuiltinWavetableSpectra (unsigned mask) noexcept
{
    for (int c = 0; c < kBankSlots; ++c)
        if (((mask >> c) & 1u) != 0 && Bank::buildable (c))
        {
            g_bank.ensure (c);
            if (const Wavetable* t = g_bank.ready[c].load (std::memory_order_acquire))
                t->buildSpectrum();
        }
}

int registerUserWavetableSlot() noexcept
{
    std::lock_guard<std::mutex> g (g_bank.userMutex);
    for (int s = 0; s < kMaxUserSpecSlots; ++s)
        if (! g_bank.userSlotUsed[s])
        {
            g_bank.userSlotUsed[s] = true;
            g_bank.userSlotWt[s].reset();
            return s;
        }
    return -1;
}

void setUserWavetableSlot (int slotId, std::shared_ptr<const Wavetable> wt) noexcept
{
    if (slotId < 0 || slotId >= kMaxUserSpecSlots)
        return;
    std::lock_guard<std::mutex> g (g_bank.userMutex);
    g_bank.userSlotWt[slotId] = std::move (wt);
}

void releaseUserWavetableSlot (int slotId) noexcept
{
    if (slotId < 0 || slotId >= kMaxUserSpecSlots)
        return;
    std::lock_guard<std::mutex> g (g_bank.userMutex);
    g_bank.userSlotWt[slotId].reset();
    g_bank.userSlotUsed[slotId] = false;
}

void requestUserWavetableSpectrum (int slotId) noexcept
{
    if (slotId < 0 || slotId >= kMaxUserSpecSlots)
        return;
    g_bank.userSpecWantMask.fetch_or (1ull << slotId, std::memory_order_release);
    g_bank.wake.notify();
}

void ensureBuiltinSingleCycleTables() noexcept
{
    for (int c = 0; c < kBankSlots; ++c)
        if (c < kFirstMorph || c > kLastMorph)
            g_bank.ensure (c);
}

void ensureAllBuiltinWavetables() noexcept
{
    g_bank.ensureAll();
}

void startBuiltinBankBackground() noexcept
{
    g_bank.startBackground();
}

void stopBuiltinBankBackground() noexcept
{
    g_bank.stopBackground();
}

void setBuiltinBuilderPausedForTests (bool paused) noexcept
{
    g_bank.paused.store (paused, std::memory_order_release);
    if (! paused)
        g_bank.wake.notify();
}

void failBuiltinBuildsForTests (int count) noexcept
{
    g_bank.failBuilds.store (count, std::memory_order_relaxed);
}

void resetBuiltinBankForTests() noexcept
{
    for (int c = 0; c < kBankSlots; ++c)
    {
        g_bank.ready[c].store (nullptr, std::memory_order_relaxed);
        g_bank.state[c].store (0, std::memory_order_relaxed);
        g_bank.owned[static_cast<size_t> (c)].reset();
    }
    g_bank.wantedMask.store (0u, std::memory_order_relaxed);
    g_bank.wantedSpecMask.store (0u, std::memory_order_relaxed);
}

double builtinBankBuildMs() noexcept
{
    return static_cast<double> (g_bank.buildUs.load (std::memory_order_relaxed)) / 1000.0;
}
} // namespace synth
} // namespace synthyboy

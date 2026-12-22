// SynthyBoy - engine: half-band 2x oversampler for distortion antialiasing.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace synthyboy
{
namespace synth
{

namespace detail
{
/** Kaiser windowed sinc low pass of N taps, `cutoff` in cycles per sample of the oversampled signal, normalised to unity gain at DC.
    Kept in detail:: so including both wt_osc.h and fx_oversampler.h in one translation unit never causes an ODR redefinition. */
template <int N>
struct HalfBandDecimatorTaps
{
    float c[N];
    HalfBandDecimatorTaps (double cutoff, double beta)
    {
        auto bessel0 = [] (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 30; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        double total = 0.0;
        double tmp[N];
        for (int i = 0; i < N; ++i)
        {
            const double x = i - 0.5 * (N - 1);
            const double sinc = std::fabs (x) < 1.0e-9 ? 2.0 * cutoff : std::sin (2.0 * 3.14159265358979323846 * cutoff * x) / (3.14159265358979323846 * x);
            const double r = 2.0 * i / (N - 1) - 1.0;
            tmp[i] = sinc * bessel0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / bessel0 (beta);
            total += tmp[i];
        }
        for (int i = 0; i < N; ++i)
            c[i] = static_cast<float> (tmp[i] / total);
    }
};
} // namespace detail

/** A linear-phase half-band FIR oversampler and decimator for 2x rate conversion (task E7).
    N = 31 taps, cutoff = 0.25 cycles/sample of the 2x stream, Kaiser window beta = 7.5 (stopband > 76 dB).
    All odd taps except tap 15 are zero. Polyphase decomposition uses 16 non-zero even taps and the center tap.
    Base latency of an up + down pair is 15 base (1x) samples (2 * 15 / 2).
    State per channel: histories of 15 floats (std::array, no dynamic memory allocation). */
class HalfBand2x
{
public:
    static constexpr int kTaps = 31;
    static constexpr int kPolyTaps = 16;
    static constexpr int kLatency = 15; // base samples of an up + down pair: 2 * 15 / 2

    struct Coeffs
    {
        std::array<float, kPolyTaps> poly {}; // even taps c[0], c[2], ..., c[30]
        float center = 0.5f;                  // center tap c[15]

        Coeffs()
        {
            const detail::HalfBandDecimatorTaps<kTaps> raw { 0.25, 7.5 };
            for (int i = 0; i < kPolyTaps; ++i)
                poly[static_cast<size_t> (i)] = raw.c[2 * i];
            center = raw.c[15];
        }
    };

    static inline const Coeffs kCoeffs {};

    HalfBand2x()
    {
        for (int i = 0; i < kPolyTaps; ++i)
            taps_[static_cast<size_t> (i)] = kCoeffs.poly[static_cast<size_t> (i)];
        center_ = kCoeffs.center;
        twoCenter_ = 2.0f * center_;
        reset();
    }

    void reset() noexcept
    {
        histUp_.fill (0.0f);
        histDownA_.fill (0.0f);
        histDownB_.fill (0.0f);
        posUp_ = posDownA_ = posDownB_ = 0;
    }

    /** 2x upsampler: takes 1 sample at 1x, outputs 2 samples at 2x. */
    std::array<float, 2> up (float x) noexcept
    {
        // Doubled period-16 ring buffer (32 floats, branchless & 15 wrap): after push(x), h[0..15] holds [x[n], x[n-1], ..., x[n-15]].
        // Exploits linear-phase symmetry taps_[i] == taps_[15 - i]: 8 multiplies instead of 16.
        push (histUp_, posUp_, x);
        const float* const h = histUp_.data() + posUp_;
        float acc = 0.0f;
        for (int i = 0; i < 8; ++i)
            acc += taps_[static_cast<size_t> (i)] * (h[i] + h[15 - i]);
        const float y0 = 2.0f * acc;

        // Odd polyphase branch: pure delay of 7 samples (h[7] == x[n - 7]) scaled by 2 * center tap.
        const float y1 = twoCenter_ * h[7];

        return { y0, y1 };
    }

    void up (float x, float* out) noexcept
    {
        const auto res = up (x);
        out[0] = res[0];
        out[1] = res[1];
    }

    /** 2x decimator: takes 2 samples at 2x (a = even, b = odd), outputs 1 sample at 1x. */
    float down (float a, float b) noexcept
    {
        push (histDownA_, posDownA_, a);
        push (histDownB_, posDownB_, b);
        const float* const ha = histDownA_.data() + posDownA_;
        const float* const hb = histDownB_.data() + posDownB_;
        // Symmetric 16-tap even polyphase FIR: 8 multiplies instead of 16.
        float acc = 0.0f;
        for (int i = 0; i < 8; ++i)
            acc += taps_[static_cast<size_t> (i)] * (ha[i] + ha[15 - i]);

        // Odd branch: center tap with b delayed by 8 samples (hb[8] == b[n - 8]).
        return acc + center_ * hb[8];
    }

    const float* polyTaps() const noexcept { return taps_.data(); }
    float centerTap() const noexcept { return center_; }

private:
    std::array<float, kPolyTaps> taps_ {};
    float center_ = 0.5f, twoCenter_ = 1.0f;

    /** Doubled period-16 ring buffer (32 floats): branchless power-of-2 wrap, contiguous 16-sample read window starting at `pos`. */
    static void push (std::array<float, 32>& h, int& pos, float x) noexcept
    {
        pos = (pos - 1) & 15;
        h[static_cast<size_t> (pos)] = x;
        h[static_cast<size_t> (pos) + 16] = x;
    }

    std::array<float, 32> histUp_ {};
    std::array<float, 32> histDownA_ {};
    std::array<float, 32> histDownB_ {};
    int posUp_ = 0, posDownA_ = 0, posDownB_ = 0;
};

} // namespace synth
} // namespace synthyboy

// SynthyBoy - core/fx-extra-b tests: Bode frequency shifter tests.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "bode.h"

#include <cmath>
#include <limits>
#include <vector>

#include "test_dsp.h"
#include "test_runner.h"

using namespace synthyboy::fx;

namespace
{
constexpr double kPi = 3.14159265358979323846;

std::vector<float> makeSine (int totalFrames, double freqHz, double sr)
{
    std::vector<float> sig (static_cast<size_t> (totalFrames));
    for (int i = 0; i < totalFrames; ++i)
        sig[static_cast<size_t> (i)] = static_cast<float> (std::sin (2.0 * kPi * freqHz * i / sr));
    return sig;
}
} // namespace

TEST (bode_shift_sine_up_hits_fft_peak)
{
    const double sr = 48000.0;
    const int totalFrames = 16384;
    const double inFreq = 1000.0;
    const double shiftAmount = 200.0;
    const double expectedFreq = inFreq + shiftAmount; // 1200 Hz

    Bode bode;
    bode.prepare (sr, 512);
    bode.params.shift = 0.2f;
    bode.params.range = 1000.0f; // 0.2 * 1000 = +200 Hz
    bode.params.dir = 1.0f;      // Both up
    bode.params.width = 1.0f;
    bode.params.mix = 1.0f;
    bode.params.level = 0.0f;

    auto inSigL = makeSine (totalFrames, inFreq, sr);
    auto inSigR = inSigL;

    // Process in blocks of 256
    const int blockSize = 256;
    for (int start = 0; start < totalFrames; start += blockSize)
        bode.process (inSigL.data() + start, inSigR.data() + start, blockSize);

    // Analyze steady state spectrum using Hann window
    const size_t fftSize = 8192;
    const size_t analyzeFrom = 4096;
    const auto powerL = sbtest::powerSpectrum (inSigL, analyzeFrom, 4096, fftSize, sbtest::Window::hann);
    const double detectedPeakL = sbtest::peakFrequency (powerL, fftSize, sr, expectedFreq);

    CHECK_NEAR (detectedPeakL, expectedFreq, 2.0); // Within 2 Hz of 1200 Hz
}

TEST (bode_shift_sine_down_hits_fft_peak)
{
    const double sr = 48000.0;
    const int totalFrames = 16384;
    const double inFreq = 1000.0;
    const double shiftAmount = 300.0;
    const double expectedFreq = inFreq - shiftAmount; // 700 Hz

    Bode bode;
    bode.prepare (sr, 512);
    bode.params.shift = 0.3f;
    bode.params.range = 1000.0f;
    bode.params.dir = -1.0f; // Both down
    bode.params.width = 1.0f;
    bode.params.mix = 1.0f;
    bode.params.level = 0.0f;

    auto inSigL = makeSine (totalFrames, inFreq, sr);
    auto inSigR = inSigL;

    const int blockSize = 256;
    for (int start = 0; start < totalFrames; start += blockSize)
        bode.process (inSigL.data() + start, inSigR.data() + start, blockSize);

    const size_t fftSize = 8192;
    const size_t analyzeFrom = 4096;
    const auto powerL = sbtest::powerSpectrum (inSigL, analyzeFrom, 4096, fftSize, sbtest::Window::hann);
    const double detectedPeakL = sbtest::peakFrequency (powerL, fftSize, sr, expectedFreq);

    CHECK_NEAR (detectedPeakL, expectedFreq, 2.0); // Within 2 Hz of 700 Hz
}

TEST (bode_stereo_dir_center_opposite_shifts)
{
    const double sr = 48000.0;
    const int totalFrames = 16384;
    const double inFreq = 1000.0;
    const double shiftAmount = 200.0;

    Bode bode;
    bode.prepare (sr, 512);
    bode.params.shift = 0.2f;
    bode.params.range = 1000.0f; // 200 Hz
    bode.params.dir = 0.0f;      // Center: opposite directions for L and R
    bode.params.width = 1.0f;    // Full stereo width
    bode.params.mix = 1.0f;

    auto inSigL = makeSine (totalFrames, inFreq, sr);
    auto inSigR = inSigL;

    for (int start = 0; start < totalFrames; start += 256)
        bode.process (inSigL.data() + start, inSigR.data() + start, 256);

    const size_t fftSize = 8192;
    const size_t analyzeFrom = 4096;

    // Left channel shifted UP to 1200 Hz
    const auto powerL = sbtest::powerSpectrum (inSigL, analyzeFrom, 4096, fftSize, sbtest::Window::hann);
    const double peakL = sbtest::peakFrequency (powerL, fftSize, sr, inFreq + shiftAmount);
    CHECK_NEAR (peakL, inFreq + shiftAmount, 2.0);

    // Right channel shifted DOWN to 800 Hz
    const auto powerR = sbtest::powerSpectrum (inSigR, analyzeFrom, 4096, fftSize, sbtest::Window::hann);
    const double peakR = sbtest::peakFrequency (powerR, fftSize, sr, inFreq - shiftAmount);
    CHECK_NEAR (peakR, inFreq - shiftAmount, 2.0);
}

TEST (bode_mono_input)
{
    Bode bode;
    bode.prepare (48000.0, 512);
    bode.params.monoInput = true;
    bode.params.mix = 1.0f;

    float l[64];
    float r[64];
    for (int i = 0; i < 64; ++i)
    {
        l[i] = 1.0f;
        r[i] = 0.0f;
    }

    bode.process (l, r, 64);

    for (int i = 0; i < 64; ++i)
        CHECK_NEAR (l[i], r[i], 1e-6);
}

TEST (bode_block_size_independence)
{
    const double sr = 48000.0;
    const int totalFrames = 2048;

    auto makeEngine = [&] () {
        Bode b;
        b.prepare (sr, 512);
        b.params.shift = 0.15f;
        b.params.range = 800.0f;
        b.params.dir = 0.5f;
        b.params.width = 0.8f;
        b.params.feedback = 0.2f;
        b.params.delay = 0.05f;
        b.params.mix = 0.7f;
        return b;
    };

    const auto sourceL = makeSine (totalFrames, 440.0, sr);
    const auto sourceR = makeSine (totalFrames, 660.0, sr);

    // Block size 1
    auto b1 = makeEngine();
    auto out1L = sourceL;
    auto out1R = sourceR;
    for (int i = 0; i < totalFrames; ++i)
        b1.process (out1L.data() + i, out1R.data() + i, 1);

    // Block size 64
    auto b64 = makeEngine();
    auto out64L = sourceL;
    auto out64R = sourceR;
    for (int i = 0; i < totalFrames; i += 64)
        b64.process (out64L.data() + i, out64R.data() + i, 64);

    // Block size 512
    auto b512 = makeEngine();
    auto out512L = sourceL;
    auto out512R = sourceR;
    for (int i = 0; i < totalFrames; i += 512)
        b512.process (out512L.data() + i, out512R.data() + i, 512);

    for (int i = 0; i < totalFrames; ++i)
    {
        CHECK_NEAR (out1L[static_cast<size_t> (i)], out64L[static_cast<size_t> (i)], 1e-6);
        CHECK_NEAR (out1R[static_cast<size_t> (i)], out64R[static_cast<size_t> (i)], 1e-6);
        CHECK_NEAR (out1L[static_cast<size_t> (i)], out512L[static_cast<size_t> (i)], 1e-6);
        CHECK_NEAR (out1R[static_cast<size_t> (i)], out512R[static_cast<size_t> (i)], 1e-6);
    }
}

TEST (bode_nan_inf_safety)
{
    Bode bode;
    bode.prepare (48000.0, 512);
    bode.params.feedback = 0.5f;
    bode.params.delay = 0.01f;

    float l[16] = { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), 0.0f };
    float r[16] = { std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 0.0f, -std::numeric_limits<float>::infinity() };

    bode.process (l, r, 16);

    for (int i = 0; i < 16; ++i)
    {
        CHECK (std::isfinite (l[i]));
        CHECK (std::isfinite (r[i]));
        CHECK (! std::isnan (l[i]));
        CHECK (! std::isnan (r[i]));
    }
}

// Existing test in this file setting up Bode: bode_shift_sine_up_hits_fft_peak (line 29)
TEST (bode_feedback_loop_limit_and_clean_headroom_linearity)
{
    // Part 1: Sine at 1.5 peak amplitude (within engine headroom of +-1.8) at 1 kHz,
    // shift +100 Hz, feedback 0, mix 100%. Desired SSB output is a single sine at 1100 Hz.
    // In unfixed code, softLimit (x - 4/27 x^3 clipping at +-1.0) compresses the 1.5 amplitude fundamental
    // to 1.125 and generates a 3rd harmonic of amplitude 0.125 at 3000 Hz, shifted to 3100 Hz.
    // In fixed code using loopLimit (+-8.0), the 1.5 amplitude signal passes unclipped (mag1100 ~= 1.5),
    // and every component other than 1100 Hz (3100 Hz, 3300 Hz, and 900 Hz image) is at least 40 dB below 1100 Hz.
    {
        const double sr = 48000.0;
        const int totalFrames = 4800; // 100 ms: exact integer cycles for 900, 1000, 1100, 3100, 3300 Hz
        const double inFreq = 1000.0;

        Bode bode;
        bode.prepare (sr, 512);
        bode.params.shift = 0.1f;
        bode.params.range = 1000.0f; // 0.1 * 1000 = +100 Hz shift
        bode.params.dir = 1.0f;      // Both channels up
        bode.params.width = 1.0f;
        bode.params.feedback = 0.0f;
        bode.params.mix = 1.0f;
        bode.params.level = 0.0f;

        std::vector<float> inSigL (static_cast<size_t> (totalFrames));
        std::vector<float> inSigR (static_cast<size_t> (totalFrames));
        for (int i = 0; i < totalFrames; ++i)
        {
            const float s = 1.5f * static_cast<float> (std::sin (2.0 * kPi * inFreq * static_cast<double> (i) / sr));
            inSigL[static_cast<size_t> (i)] = s;
            inSigR[static_cast<size_t> (i)] = s;
        }

        const int blockSize = 240; // 4800 divides evenly into 20 blocks
        for (int start = 0; start < totalFrames; start += blockSize)
            bode.process (inSigL.data() + start, inSigR.data() + start, blockSize);

        // Direct DFT over the last 2400 samples (50 ms, 55 cycles of 1100 Hz, 45 of 900 Hz, 155 of 3100 Hz, 165 of 3300 Hz).
        // Zero spectral leakage due to exact integer periods.
        auto dftMag = [&] (const std::vector<float>& x, double freq) -> double
        {
            double re = 0.0;
            double im = 0.0;
            const size_t from = 2400;
            const size_t len = 2400;
            for (size_t i = 0; i < len; ++i)
            {
                const double ph = 2.0 * kPi * freq * static_cast<double> (i) / sr;
                re += static_cast<double> (x[from + i]) * std::cos (ph);
                im -= static_cast<double> (x[from + i]) * std::sin (ph);
            }
            return 2.0 * std::sqrt (re * re + im * im) / static_cast<double> (len);
        };

        const double mag1100 = dftMag (inSigL, 1100.0);
        const double mag900  = dftMag (inSigL, 900.0);
        const double mag3100 = dftMag (inSigL, 3100.0);
        const double mag3300 = dftMag (inSigL, 3300.0);

        // Required: 1100 Hz fundamental unclipped at 1.5 (fails on unfixed code: ~1.125)
        CHECK_NEAR (mag1100, 1.5, 0.05);

        // Required: all other components at least 40 dB below 1100 Hz (ratio < 0.01).
        // Fails on unfixed code at 3100 Hz (shifted 3rd harmonic of input): ratio is ~0.111 (-19.1 dB).
        CHECK (mag3100 / mag1100 < 0.01);
        CHECK (mag3300 / mag1100 < 0.01);

        // Hilbert opposite-sideband image at 900 Hz: verification notes ~69 dB image rejection at 1 kHz,
        // which easily meets the -40 dB (< 0.01) threshold.
        CHECK (mag900 / mag1100 < 0.01);
    }

    // Part 2: Feedback at maximum (0.95) with full-scale (1.0) input for 2 seconds.
    // The loop limiter bounds the feedback loop so every output sample remains finite and below 8.5 in magnitude.
    {
        const double sr = 48000.0;
        const int nTotal = static_cast<int> (2.0 * sr); // 96000 frames

        Bode bodeFb;
        bodeFb.prepare (sr, 512);
        bodeFb.params.shift = 0.1f;
        bodeFb.params.range = 1000.0f;
        bodeFb.params.dir = 1.0f;
        bodeFb.params.width = 1.0f;
        bodeFb.params.feedback = 0.95f; // Maximum feedback
        bodeFb.params.delay = 0.05f;    // 50 ms delay
        bodeFb.params.mix = 1.0f;
        bodeFb.params.level = 0.0f;

        auto sigL = makeSine (nTotal, 1000.0, sr);
        auto sigR = sigL;

        const int blockSize = 240; // 96000 divides evenly into 400 blocks
        for (int start = 0; start < nTotal; start += blockSize)
            bodeFb.process (sigL.data() + start, sigR.data() + start, blockSize);

        bool allFiniteAndBounded = true;
        for (int i = 0; i < nTotal; ++i)
        {
            const float l = sigL[static_cast<size_t> (i)];
            const float r = sigR[static_cast<size_t> (i)];
            if (! std::isfinite (l) || std::fabs (l) >= 8.5f ||
                ! std::isfinite (r) || std::fabs (r) >= 8.5f)
            {
                allFiniteAndBounded = false;
                break;
            }
        }
        CHECK (allFiniteAndBounded);
    }
}

TEST (bode_hilbert_low_frequency_response)
{
    const double sr = 48000.0;
    const double shiftHz = 100.0;
    const double freqs[] = { 50.0, 100.0, 150.0, 200.0, 300.0, 400.0, 500.0, 600.0, 800.0, 1000.0, 2000.0, 5000.0, 10000.0 };
    for (double f : freqs)
    {
        Bode bode;
        bode.prepare (sr, 512);
        bode.params.shift = 0.1f;
        bode.params.range = 1000.0f; // +100 Hz
        bode.params.dir = 1.0f;
        bode.params.width = 1.0f;
        bode.params.mix = 1.0f;
        bode.params.level = 0.0f;

        const int totalFrames = 14400; // 300 ms
        auto sigL = makeSine (totalFrames, f, sr);
        auto sigR = sigL;
        for (int start = 0; start < totalFrames; start += 240)
            bode.process (sigL.data() + start, sigR.data() + start, 240);

        // Coherent DFT over last 9600 samples (200 ms: exact integer cycles for all frequencies above, step 5 Hz)
        auto dftMag = [&] (double targetHz) -> double
        {
            if (targetHz <= 0.0 || targetHz >= 0.5 * sr)
                return 0.0;
            double re = 0.0, im = 0.0;
            const size_t from = 4800, len = 9600;
            for (size_t i = 0; i < len; ++i)
            {
                const double ph = 2.0 * kPi * targetHz * static_cast<double> (from + i) / sr;
                re += static_cast<double> (sigL[from + i]) * std::cos (ph);
                im -= static_cast<double> (sigL[from + i]) * std::sin (ph);
            }
            return 2.0 * std::sqrt (re * re + im * im) / static_cast<double> (len);
        };

        const double magWant = dftMag (f + shiftHz);
        const double magImg = dftMag (std::fabs (f - shiftHz));
        const double gainDb = 20.0 * std::log10 (std::max (magWant, 1e-12));
        const double imgRejDb = 20.0 * std::log10 (std::max (magImg, 1e-12) / std::max (magWant, 1e-12));
        std::printf ("BODE-HILBERT f=%5.0f Hz: shifted gain=%.2f dB, image=%.2f dBc (magWant=%.5f, magImg=%.5f)\n",
                     f, gainDb, imgRejDb, magWant, magImg);
        CHECK (std::isfinite (gainDb) && std::isfinite (imgRejDb));
        if (f >= 600.0)
        {
            CHECK (std::fabs (gainDb) < 0.15);
            CHECK (imgRejDb < -45.0);
        }
        else if (f == 500.0)
        {
            CHECK (gainDb > -0.25);
            CHECK (imgRejDb < -35.0);
        }
        else if (f == 400.0)
        {
            CHECK (gainDb > -0.6);
            CHECK (imgRejDb < -24.0);
        }
    }
}


TEST (bode_classic_allpass_pair_reference)
{
    // reference (docs/measurements/measurements.csv, the classic Bode on the h-bass rack, identical input): the dry path is delayed 11 samples, the shifted path has unit gain
    // and the image of the shift is below -70 dB of the wanted sideband from 30 Hz to 18 kHz
    const double sr = 48000.0;
    {
        Bode bode;
        bode.prepare (sr, 512);
        bode.params.classic = true;
        bode.params.mix = 0.0f;
        bode.params.range = 1000.0f;
        std::vector<float> l (256, 0.0f), r (256, 0.0f);
        l[0] = r[0] = 1.0f;
        bode.process (l.data(), r.data(), 256);
        int peak = 0;
        for (int i = 0; i < 256; ++i)
            if (std::fabs (l[static_cast<size_t> (i)]) > std::fabs (l[static_cast<size_t> (peak)]))
                peak = i;
        CHECK (peak == 11);
        CHECK (bode.latency() == 11);
    }
    // image rejection of the allpass pair over 30 Hz .. 18 kHz (the shift is 20 Hz below 200 Hz so that the image stays above 0 Hz, measured after 4 s of settling)
    const double freqs[] = { 30.0, 60.0, 100.0, 300.0, 1000.0, 4000.0, 12000.0, 16000.0, 18000.0 };
    for (double f : freqs)
    {
        const double shiftHz = f < 200.0 ? 20.0 : 100.0;
        Bode bode;
        bode.prepare (sr, 512);
        bode.params.classic = true;
        bode.params.shift = static_cast<float> (shiftHz / 1000.0);
        bode.params.range = 1000.0f;
        bode.params.dir = 1.0f;
        bode.params.width = 1.0f;
        bode.params.mix = 1.0f;
        const int totalFrames = 240000;   // the lowest corners (0.17 Hz of the quadrature cascade) need seconds to settle
        auto sigL = makeSine (totalFrames, f, sr);
        auto sigR = sigL;
        for (int start = 0; start < totalFrames; start += 240)
            bode.process (sigL.data() + start, sigR.data() + start, 240);
        auto dftMag = [&] (const std::vector<float>& s, double targetHz) -> double
        {
            double re = 0.0, im = 0.0;
            const size_t from = 192000, len = 48000;
            for (size_t i = 0; i < len; ++i)
            {
                const double ph = 2.0 * kPi * targetHz * static_cast<double> (from + i) / sr;
                re += static_cast<double> (s[from + i]) * std::cos (ph);
                im -= static_cast<double> (s[from + i]) * std::sin (ph);
            }
            return 2.0 * std::sqrt (re * re + im * im) / static_cast<double> (len);
        };
        // width 1: the left channel carries the lower sideband for a positive shift and the right channel the upper one (the source law)
        const double magUp = dftMag (sigR, f + shiftHz), magDown = dftMag (sigL, f - shiftHz);
        const double magImgR = dftMag (sigR, f - shiftHz), magImgL = dftMag (sigL, f + shiftHz);
        std::printf ("BODE-CLASSIC f=%6.0f: up %.4f down %.4f image R %.1f dB image L %.1f dB\n", f, magUp, magDown,
                     20.0 * std::log10 (std::max (magImgR, 1e-12) / magUp), 20.0 * std::log10 (std::max (magImgL, 1e-12) / magDown));
        CHECK (std::fabs (20.0 * std::log10 (magUp)) < 0.05);
        CHECK (20.0 * std::log10 (std::max (magImgR, 1e-12) / magUp) < -70.0);
        if (f > shiftHz)
        {
            CHECK (std::fabs (20.0 * std::log10 (magDown)) < 0.05);
            CHECK (20.0 * std::log10 (std::max (magImgL, 1e-12) / magDown) < -70.0);
        }
    }
}

TEST (bode_classic_output_mix_weights_the_sidebands_like_the_source)
{
    // reference: a 220 Hz sine through the source shifter at 100 Hz, Wet 100, Output Mix m and Width w; the line levels of the lower (120 Hz) and the upper (320 Hz) sideband
    // as linear weights of the full level, left and right: { m, w, L lower, L upper, R lower, R upper }
    const double cases[][6] = { { 0.5, 0.5, 0.375, 0.625, 0.125, 0.875 }, { -0.5, 0.5, 0.875, 0.125, 0.625, 0.375 }, { 0.25, 1.0, 0.75, 0.25, 0.0, 1.0 }, { 0.0, 0.0, 0.5, 0.5, 0.5, 0.5 } };
    const double sr = 48000.0;
    for (const auto& c : cases)
    {
        Bode bode;
        bode.prepare (sr, 512);
        bode.params.classic = true;
        bode.params.shift = 0.1f;
        bode.params.range = 1000.0f;
        bode.params.dir = 1.0f;
        bode.params.width = static_cast<float> (c[1]);
        bode.params.outMix = static_cast<float> (c[0]);
        bode.params.mix = 1.0f;
        const int totalFrames = 240000;
        auto sigL = makeSine (totalFrames, 220.0, sr);
        auto sigR = sigL;
        for (int start = 0; start < totalFrames; start += 240)
            bode.process (sigL.data() + start, sigR.data() + start, 240);
        auto dftMag = [&] (const std::vector<float>& s, double targetHz) -> double
        {
            double re = 0.0, im = 0.0;
            const size_t from = 192000, len = 48000;
            for (size_t i = 0; i < len; ++i)
            {
                const double ph = 2.0 * kPi * targetHz * static_cast<double> (from + i) / sr;
                re += static_cast<double> (s[from + i]) * std::cos (ph);
                im -= static_cast<double> (s[from + i]) * std::sin (ph);
            }
            return 2.0 * std::sqrt (re * re + im * im) / static_cast<double> (len);
        };
        CHECK (std::fabs (dftMag (sigL, 120.0) - c[2]) < 0.01);
        CHECK (std::fabs (dftMag (sigL, 320.0) - c[3]) < 0.01);
        CHECK (std::fabs (dftMag (sigR, 120.0) - c[4]) < 0.01);
        CHECK (std::fabs (dftMag (sigR, 320.0) - c[5]) < 0.01);
    }
}

TEST (bode_classic_inphase_phase_reference)
{
    // reference (docs/measurements/measurements.csv, the classic Bode at shift 0, noise through the source, 116 s transfer function): the phase of the output against the input in degrees
    struct Ref { double hz, deg; };
    const Ref refs[] = { { 99.976, 139.151 }, { 399.902, 42.640 }, { 1000.122, 88.922 }, { 4000.122, -82.234 }, { 10000.122, 147.358 }, { 16999.878, 16.158 } };
    const double sr = 48000.0;
    for (const Ref& ref : refs)
    {
        Bode bode;
        bode.prepare (sr, 512);
        bode.params.classic = true;
        bode.params.shift = 0.0f;
        bode.params.range = 22.36f;
        bode.params.width = 1.0f;
        bode.params.mix = 1.0f;
        const int totalFrames = 96000;
        const auto in = makeSine (totalFrames, ref.hz, sr);
        auto outL = in, outR = in;
        for (int start = 0; start < totalFrames; start += 240)
            bode.process (outL.data() + start, outR.data() + start, 240);
        double inRe = 0.0, inIm = 0.0, outRe = 0.0, outIm = 0.0;
        for (size_t i = 48000; i < 96000; ++i)
        {
            const double ph = 2.0 * kPi * ref.hz * static_cast<double> (i) / sr;
            inRe += static_cast<double> (in[i]) * std::cos (ph);
            inIm -= static_cast<double> (in[i]) * std::sin (ph);
            outRe += static_cast<double> (outL[i]) * std::cos (ph);
            outIm -= static_cast<double> (outL[i]) * std::sin (ph);
        }
        double deg = (std::atan2 (outIm, outRe) - std::atan2 (inIm, inRe)) * 180.0 / kPi - ref.deg;
        while (deg > 180.0) deg -= 360.0;
        while (deg < -180.0) deg += 360.0;
        std::printf ("BODE-CLASSIC-PHASE f=%8.1f error %.2f deg\n", ref.hz, deg);
        CHECK (std::fabs (deg) < 2.0);
    }
}

TEST (bode_classic_low_frequency_phase_reference)
{
    // reference (docs/measurements/measurements.csv, the classic Bode at shift 0, 116 s noise transfer function of the source): the phase of the output against the input in degrees below 30 Hz,
    // where the slowest corners of the in-phase cascade sit (the lowest 1.2 Hz: a corner lower rings for seconds, the source tail decays at 77 dB per second)
    struct Ref { double hz, deg; };
    const Ref refs[] = { { 5.127, -62.737 }, { 8.057, -179.406 }, { 11.719, 78.348 }, { 16.113, -11.390 }, { 21.973, -101.824 }, { 29.297, 165.934 } };
    const double sr = 48000.0;
    for (const Ref& ref : refs)
    {
        Bode bode;
        bode.prepare (sr, 512);
        bode.params.classic = true;
        bode.params.shift = 0.0f;
        bode.params.range = 22.36f;
        bode.params.width = 1.0f;
        bode.params.mix = 1.0f;
        const int settleFrames = 4 * 48000;
        const int cycles = static_cast<int> (ref.hz * 3.0);
        const int windowFrames = static_cast<int> (std::lround (cycles * sr / ref.hz));
        const int totalFrames = settleFrames + windowFrames;
        const auto in = makeSine (totalFrames, ref.hz, sr);
        auto outL = in, outR = in;
        for (int start = 0; start < totalFrames; start += 240)
            bode.process (outL.data() + start, outR.data() + start, std::min (240, totalFrames - start));
        double inRe = 0.0, inIm = 0.0, outRe = 0.0, outIm = 0.0;
        for (int i = settleFrames; i < totalFrames; ++i)
        {
            const double ph = 2.0 * kPi * ref.hz * static_cast<double> (i) / sr;
            inRe += static_cast<double> (in[static_cast<size_t> (i)]) * std::cos (ph);
            inIm -= static_cast<double> (in[static_cast<size_t> (i)]) * std::sin (ph);
            outRe += static_cast<double> (outL[static_cast<size_t> (i)]) * std::cos (ph);
            outIm -= static_cast<double> (outL[static_cast<size_t> (i)]) * std::sin (ph);
        }
        double deg = (std::atan2 (outIm, outRe) - std::atan2 (inIm, inRe)) * 180.0 / kPi - ref.deg;
        while (deg > 180.0) deg -= 360.0;
        while (deg < -180.0) deg += 360.0;
        std::printf ("BODE-CLASSIC-LOWPHASE f=%7.3f error %.2f deg\n", ref.hz, deg);
        CHECK (std::fabs (deg) < 6.5);
    }
}

TEST (bode_classic_tail_decays_with_the_source_rate)
{
    // The source output after the input ended: the h-bass stage capture decays by 31.5 dB from 3.2 to 3.6 s after a quiet window (77 dB per second, `-90.1` to `-121.2` dB).
    // The imported cascade has no corner below 1.2 Hz; its tail after a 2 s burst of 40 Hz must fall at least 60 dB per second between 1.0 s and 1.4 s after the end.
    const double sr = 48000.0;
    Bode bode;
    bode.prepare (sr, 512);
    bode.params.classic = true;
    bode.params.shift = 0.0f;
    bode.params.range = 22.36f;
    bode.params.width = 1.0f;
    bode.params.mix = 1.0f;
    const int burst = 2 * 48000, total = 4 * 48000;
    auto in = makeSine (total, 40.0, sr);
    for (int i = burst; i < total; ++i)
        in[static_cast<size_t> (i)] = 0.0f;
    auto outL = in, outR = in;
    for (int start = 0; start < total; start += 240)
        bode.process (outL.data() + start, outR.data() + start, 240);
    auto rmsDb = [&] (int from, int to) {
        double s = 0.0;
        for (int i = from; i < to; ++i)
            s += static_cast<double> (outL[static_cast<size_t> (i)]) * outL[static_cast<size_t> (i)];
        return 10.0 * std::log10 (std::max (s / (to - from), 1e-30));
    };
    const double early = rmsDb (burst + 48000, burst + 48000 + 4800);
    const double late = rmsDb (burst + 48000 + 19200, burst + 48000 + 19200 + 4800);
    std::printf ("BODE-CLASSIC-TAIL early %.2f dB late %.2f dB, %.1f dB per second\n", early, late, (early - late) / 0.4);
    CHECK ((early - late) / 0.4 > 60.0);
}

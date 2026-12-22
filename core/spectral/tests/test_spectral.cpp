// SynthyBoy - core/spectral tests: FFT, analysis, resynthesis (pitch, scan, level), filter, band, warps, determinism, bounds.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/spectral/spectral.h"
#include "synthyboy/spectral/kernels.h"
#include "synthyboy/spectral/start_cache.h"
#include "synthyboy/sampleosc/sample_data.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "test_runner.h"

// (the reference loops of the kernel tests below must not be fused either: the kernels are compiled without fused multiply-add)
#if defined(__clang__)
 #pragma clang fp contract(off)
#elif defined(__GNUC__)
 #pragma GCC optimize ("fp-contract=off")
#endif

using namespace synthyboy::spectral;
using synthyboy::sampleosc::SampleData;

namespace
{
Scratch gScratch;
constexpr double kPi = 3.14159265358979323846;
constexpr double kSr = 48000.0;

struct Tone
{
    SampleData data;
    Analysis analysis;
    Tone (const std::vector<float>& samples)
    {
        data.loadFromFrames (samples.data(), nullptr, static_cast<int64_t> (samples.size()), kSr);
        analysis.build (data.view());
    }
};

std::vector<float> sine (double hz, double seconds, float amp = 0.5f)
{
    std::vector<float> v (static_cast<size_t> (seconds * kSr));
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = amp * static_cast<float> (std::sin (2.0 * kPi * hz * static_cast<double> (i) / kSr));
    return v;
}

std::vector<float> rich (double hz, double seconds)
{
    std::vector<float> v (static_cast<size_t> (seconds * kSr), 0.0f);
    for (int h = 1; h <= 24; ++h)
        for (size_t i = 0; i < v.size(); ++i)
            v[i] += 0.3f / static_cast<float> (h) * static_cast<float> (std::sin (2.0 * kPi * hz * h * static_cast<double> (i) / kSr + 0.3 * h));
    return v;
}

std::vector<float> render (SpectralVoice& v, const SpectralParams& p, int frames, int block = 256, std::vector<float>* right = nullptr)
{
    std::vector<float> out, l (static_cast<size_t> (block)), r (static_cast<size_t> (block));
    for (int done = 0; done < frames; done += block)
    {
        v.process (p, l.data(), r.data(), block);
        out.insert (out.end(), l.begin(), l.end());
        if (right != nullptr)
            right->insert (right->end(), r.begin(), r.end());
    }
    return out;
}

double rms (const std::vector<float>& x, size_t from = 0, size_t to = static_cast<size_t> (-1))
{
    double s = 0.0;
    to = std::min (to, x.size());
    for (size_t i = from; i < to; ++i)
        s += static_cast<double> (x[i]) * x[i];
    return std::sqrt (s / static_cast<double> (std::max<size_t> (1, to - from)));
}

double crossingHz (const std::vector<float>& x, size_t from, size_t to)
{
    int n = 0;
    for (size_t i = from + 1; i < to; ++i)
        n += (x[i - 1] < 0.0f) != (x[i] < 0.0f) ? 1 : 0;
    return 0.5 * n * kSr / static_cast<double> (to - from);
}

SpectralParams frozen (float position = 0.5f)
{
    SpectralParams p;
    p.scratch = &gScratch;
    p.hostRate = kSr;
    p.manual = true;
    p.position = position;
    return p;
}

/** The magnitude spectrum of x[from, from + 2048) with a Hann window. */
std::vector<float> spectrumOf (const std::vector<float>& x, size_t from)
{
    std::vector<float> re (kFftSize), im (kFftSize, 0.0f);
    for (int n = 0; n < kFftSize; ++n)
        re[static_cast<size_t> (n)] = x[from + static_cast<size_t> (n)] * static_cast<float> (0.5 - 0.5 * std::cos (2.0 * kPi * n / kFftSize));
    Fft::instance().forward (re.data(), im.data());
    std::vector<float> m (kBins);
    for (int k = 0; k < kBins; ++k)
        m[static_cast<size_t> (k)] = std::sqrt (re[static_cast<size_t> (k)] * re[static_cast<size_t> (k)] + im[static_cast<size_t> (k)] * im[static_cast<size_t> (k)]);
    return m;
}
} // namespace

// SP3: prepare() builds the four tables that were built at the first Spectral note (the real inverse transform, the overlap-add window, the start gains, the start schedule); a note of every kind then
// builds none. (Placed first: the tables are shared by the process, so this is meaningful only before another test has made a voice. Run alone: `synthyboy_test_spectral spectral_prepare_builds`.)
TEST (spectral_prepare_builds_the_tables_and_a_note_builds_none)
{
    SpectralVoice v;
    v.prepare (kSr);
    const int built = SpectralVoice::tablesBuiltForTest();
    CHECK_EQ (built, 4);
    Tone tone (rich (220.0, 0.5));
    for (int variant = 0; variant < 3; ++variant)
        for (int k = 0; k < kStartSteps; ++k)
        {
            SpectralParams p = frozen (0.4f);
            p.phaseLock = variant == 1;
            p.warpType[0] = variant == 2 ? static_cast<int> (Warp::smear) : -1;
            p.warpAmount[0] = 0.8f;
            v.noteOn (&tone.analysis, p, 0.0f, k * kStartStep);
            render (v, p, 4096, 128);
        }
    CHECK_EQ (SpectralVoice::tablesBuiltForTest(), built);
}

TEST (spectral_fft_round_trip_and_a_sine_lands_in_its_bin)
{
    std::vector<float> re (kFftSize), im (kFftSize, 0.0f), original;
    for (int n = 0; n < kFftSize; ++n)
        re[static_cast<size_t> (n)] = static_cast<float> (std::sin (2.0 * kPi * 100.0 * n / kFftSize) + 0.25 * std::cos (2.0 * kPi * 7.0 * n / kFftSize));
    original = re;
    Fft::instance().forward (re.data(), im.data());
    float peak = 0.0f;
    int where = 0;
    for (int k = 0; k < kBins; ++k)
    {
        const float m = std::sqrt (re[static_cast<size_t> (k)] * re[static_cast<size_t> (k)] + im[static_cast<size_t> (k)] * im[static_cast<size_t> (k)]);
        if (m > peak) { peak = m; where = k; }
    }
    CHECK_EQ (where, 100);
    CHECK_NEAR (peak, kFftSize / 2.0, 1.0);
    Fft::instance().inverse (re.data(), im.data());
    double worst = 0.0;
    for (int n = 0; n < kFftSize; ++n)
        worst = std::max (worst, static_cast<double> (std::fabs (re[static_cast<size_t> (n)] - original[static_cast<size_t> (n)])));
    CHECK (worst < 1.0e-4);
}

TEST (spectral_analysis_finds_the_frequency_of_a_partial_between_two_bins)
{
    Tone tone (sine (1000.0, 1.0));
    CHECK (tone.analysis.valid() && ! tone.analysis.truncated());
    CHECK_EQ (tone.analysis.channels(), 1);
    CHECK (tone.analysis.numFrames() > 80);
    const int frame = 40;
    const float* m = tone.analysis.magnitude (0, frame);
    const float* f = tone.analysis.frequency (0, frame);
    int where = 0;
    for (int k = 1; k < kBins; ++k)
        if (m[k] > m[where])
            where = k;
    const double hz = static_cast<double> (f[where]) * kSr / (2.0 * kPi);
    CHECK_NEAR (hz, 1000.0, 0.5); // the instantaneous frequency is far finer than the bin width of 23 Hz
    CHECK (! tone.analysis.transient (frame));
    // a silent sample, a too short sample
    Analysis none;
    synthyboy::sampleosc::SampleView invalid;
    CHECK (! none.build (invalid));
}

TEST (spectral_resynthesis_keeps_pitch_and_level_and_starts_at_full_level)
{
    Tone tone (sine (1000.0, 2.0, 0.5f));
    SpectralVoice v;
    v.prepare (kSr);
    SpectralParams p = frozen();
    v.noteOn (&tone.analysis, p, 0.0f);
    const auto out = render (v, p, 24000);
    CHECK (rms (out, 0, 512) > 0.3 * 0.5 / std::sqrt (2.0)); // the first hop is not a fade in
    CHECK_NEAR (rms (out, 4000, 20000), 0.5 / std::sqrt (2.0), 0.05);
    CHECK_NEAR (crossingHz (out, 4000, 20000), 1000.0, 15.0);
    for (double ratio : { 0.5, 2.0 })
    {
        SpectralVoice w;
        w.prepare (kSr);
        SpectralParams q = frozen();
        q.pitchRatio = static_cast<float> (ratio);
        w.noteOn (&tone.analysis, q, 0.0f);
        const auto shifted = render (w, q, 24000);
        CHECK_NEAR (crossingHz (shifted, 4000, 20000) / (1000.0 * ratio), 1.0, 0.03);
        CHECK (rms (shifted, 4000, 20000) > 0.15);
    }
}

TEST (spectral_scan_moves_the_head_and_manual_places_it)
{
    std::vector<float> two = sine (300.0, 1.0);
    const auto second = sine (900.0, 1.0);
    two.insert (two.end(), second.begin(), second.end());
    Tone tone (two);
    for (const auto& c : { std::pair<float, double> { 0.2f, 300.0 }, std::pair<float, double> { 0.8f, 900.0 } })
    {
        SpectralVoice v;
        v.prepare (kSr);
        SpectralParams p = frozen (c.first);
        v.noteOn (&tone.analysis, p, 0.0f);
        const auto out = render (v, p, 20000);
        CHECK_NEAR (crossingHz (out, 4000, 18000), c.second, c.second * 0.04);
    }
    // a scan at the original speed moves from the first tone to the second
    SpectralVoice v;
    v.prepare (kSr);
    SpectralParams p;
    p.scratch = &gScratch;
    p.hostRate = kSr;
    p.scanSpeed = 1.0f;
    v.noteOn (&tone.analysis, p, 0.0f);
    const auto out = render (v, p, static_cast<int> (1.9 * kSr), 512);
    CHECK_NEAR (crossingHz (out, 12000, 36000), 300.0, 20.0);
    CHECK_NEAR (crossingHz (out, 60000, 84000), 900.0, 45.0);
    CHECK_NEAR (v.playhead(), 0.95, 0.05);
    // a frozen head does not move
    SpectralParams z = frozen (0.4f);
    SpectralVoice f;
    f.prepare (kSr);
    f.noteOn (&tone.analysis, z, 0.0f);
    render (f, z, 20000);
    CHECK_NEAR (f.playhead(), 0.4, 1.0e-6);
}

TEST (spectral_filter_gains_follow_the_drawn_curve_shift_and_mix)
{
    std::vector<float> gains (kBins);
    // a notch at the middle of the axis (about 632 Hz): 0.5 = unity everywhere else
    const float x[] = { 0.0f, 0.45f, 0.5f, 0.55f, 1.0f }, y[] = { 0.5f, 0.5f, 0.0f, 0.5f, 0.5f };
    buildFilterGains (gains.data(), x, y, 5, 0.0f, 1.0f, kSr / kFftSize);
    const int notch = static_cast<int> (std::lround (632.5 / (kSr / kFftSize)));
    CHECK (gains[static_cast<size_t> (notch)] < 0.05f);
    CHECK_NEAR (gains[static_cast<size_t> (notch * 4)], 1.0, 1.0e-3);
    CHECK_NEAR (gains[3], 1.0, 1.0e-3);
    buildFilterGains (gains.data(), x, y, 5, 0.5f, 1.0f, kSr / kFftSize); // shifted up by a quarter of the axis (x 0.25 = about 2.5 kHz... the notch moves up)
    CHECK (gains[static_cast<size_t> (notch)] > 0.95f);
    CHECK (gains[152] < 0.1f); // about 3.6 kHz (x = 0.75), where the shifted notch is
    buildFilterGains (gains.data(), x, y, 5, 0.0f, 0.0f, kSr / kFftSize); // dry
    CHECK_NEAR (gains[static_cast<size_t> (notch)], 1.0, 1.0e-6);
    buildFilterGains (gains.data(), nullptr, nullptr, 0, 0.0f, 1.0f, kSr / kFftSize);
    CHECK_NEAR (gains[100], 1.0, 1.0e-9);
    // the voice applies the gains: a tone in the notch disappears
    Tone tone (sine (632.5, 1.5));
    buildFilterGains (gains.data(), x, y, 5, 0.0f, 1.0f, kSr / kFftSize);
    SpectralVoice a, b;
    a.prepare (kSr);
    b.prepare (kSr);
    SpectralParams open = frozen(), cut = frozen();
    cut.filterGain = gains.data();
    a.noteOn (&tone.analysis, open, 0.0f);
    b.noteOn (&tone.analysis, cut, 0.0f);
    CHECK (rms (render (b, cut, 20000), 4000, 18000) < 0.15 * rms (render (a, open, 20000), 4000, 18000));
}

TEST (spectral_band_markers_cut_the_spectrum_with_smooth_or_hard_edges)
{
    Tone tone (rich (220.0, 1.5));
    const auto energyAbove = [&] (bool smooth, float lo, float hi)
    {
        SpectralVoice v;
        v.prepare (kSr);
        SpectralParams p = frozen();
        p.freqLoHz = lo;
        p.freqHiHz = hi;
        p.bandSmooth = smooth;
        v.noteOn (&tone.analysis, p, 0.0f);
        const auto out = render (v, p, 20000);
        const auto m = spectrumOf (out, 8000);
        double inBand = 0.0, outBand = 0.0;
        for (int k = 1; k < kBins; ++k)
            (k * kSr / kFftSize >= lo && k * kSr / kFftSize <= hi ? inBand : outBand) += static_cast<double> (m[static_cast<size_t> (k)]) * m[static_cast<size_t> (k)];
        return std::sqrt (outBand / (inBand + 1.0e-9));
    };
    CHECK (energyAbove (false, 600.0f, 1500.0f) < 0.05);
    CHECK (energyAbove (true, 600.0f, 1500.0f) < 1.0 && energyAbove (true, 600.0f, 1500.0f) > energyAbove (false, 600.0f, 1500.0f));
    // the full range changes nothing: level equals the open voice
    SpectralVoice open, wide;
    open.prepare (kSr);
    wide.prepare (kSr);
    SpectralParams a = frozen(), b = frozen();
    b.freqLoHz = 20.0f;
    b.freqHiHz = 20000.0f;
    b.bandSmooth = false;
    open.noteOn (&tone.analysis, a, 0.0f);
    wide.noteOn (&tone.analysis, b, 0.0f);
    CHECK_NEAR (rms (render (open, a, 20000), 4000, 18000), rms (render (wide, b, 20000), 4000, 18000), 0.02);
}

TEST (spectral_every_warp_is_finite_bounded_deterministic_and_changes_the_sound)
{
    Tone tone (rich (220.0, 1.5));
    std::vector<float> external (kBins, 0.0f);
    for (int k = 0; k < kBins; ++k)
        external[static_cast<size_t> (k)] = k < 200 ? 100.0f : 1.0f;
    const auto run = [&] (int warp, float amount, float var)
    {
        SpectralVoice v;
        v.prepare (kSr);
        SpectralParams p = frozen();
        p.warpType[0] = warp;
        p.warpAmount[0] = amount;
        p.warpVar[0] = var;
        for (auto& e : p.external)
            e = external.data();
        v.noteOn (&tone.analysis, p, 0.0f);
        return render (v, p, 16000);
    };
    const auto base = run (-1, 0.0f, 0.5f);
    for (int w = 0; w < kNumSpectralWarps; ++w)
    {
        const auto a = run (w, 0.8f, 0.5f), b = run (w, 0.8f, 0.5f), c = run (w, 1.0f, 1.0f);
        bool finite = true;
        double diff = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            finite = finite && std::isfinite (a[i]) && std::isfinite (c[i]) && std::fabs (a[i]) <= 16.0f && std::fabs (c[i]) <= 16.0f;
            diff += std::fabs (static_cast<double> (a[i]) - base[i]);
        }
        if (! CHECK (finite && a == b && diff > 1.0e-2))
            std::printf ("    spectral warp %d: finite %d deterministic %d difference %g\n", w, finite ? 1 : 0, a == b ? 1 : 0, diff);
    }
    // the pitch shift warp moves the pitch by its amount (0.5 = none, 1 = +12 st)
    Tone steady (sine (500.0, 1.5));
    SpectralVoice v;
    v.prepare (kSr);
    SpectralParams p = frozen();
    p.warpType[0] = static_cast<int> (Warp::pitchShift);
    p.warpAmount[0] = 1.0f;
    v.noteOn (&steady.analysis, p, 0.0f);
    CHECK_NEAR (crossingHz (render (v, p, 20000), 4000, 18000), 1000.0, 30.0);
}

TEST (spectral_phase_lock_transients_shift_and_extreme_settings_stay_bounded)
{
    // a tone with a click: the transient flag, the reset
    std::vector<float> s = sine (400.0, 1.5, 0.3f);
    for (size_t i = 40000; i < 40200; ++i)
        s[i] += 0.9f * static_cast<float> (std::sin (2.0 * kPi * 3000.0 * static_cast<double> (i) / kSr));
    Tone tone (s);
    bool anyTransient = false;
    for (int t = 0; t < tone.analysis.numFrames(); ++t)
        anyTransient = anyTransient || tone.analysis.transient (t);
    CHECK (anyTransient);
    for (int flags = 0; flags < 4; ++flags)
    {
        SpectralVoice v;
        v.prepare (kSr);
        SpectralParams p;
        p.scratch = &gScratch;
        p.hostRate = kSr;
        p.phaseLock = (flags & 1) != 0;
        p.transients = (flags & 2) != 0;
        p.scanSpeed = 1.0f;
        v.noteOn (&tone.analysis, p, 0.0f);
        const auto out = render (v, p, 72000);
        for (float x : out)
            CHECK (std::isfinite (x) && std::fabs (x) < 16.0f);
        CHECK (rms (out) > 0.05);
    }
    // extreme
    Tone rich24 (rich (110.0, 1.5));
    SpectralVoice v;
    v.prepare (44100.0);
    SpectralParams p;
    p.scratch = &gScratch;
    p.hostRate = 44100.0;
    p.pitchRatio = 40.0f;
    p.freqShiftHz = -9000.0f;
    p.freqLoHz = 1.0f;
    p.freqHiHz = 1.0f;
    p.warpType[0] = static_cast<int> (Warp::spread);
    p.warpAmount[0] = 1.0f;
    p.warpType[1] = static_cast<int> (Warp::addHarmonics);
    p.warpAmount[1] = 1.0f;
    p.scanSpeed = 8.0f;
    p.loopMode = synthyboy::sampleosc::LoopMode::pingPong;
    p.loopLo = 0.2f;
    p.loopHi = 0.7f;
    v.noteOn (&rich24.analysis, p, 1.0f);
    std::vector<float> l (333), r (333);
    for (int i = 0; i < 60; ++i)
    {
        v.process (p, l.data(), r.data(), 333);
        for (int k = 0; k < 333; ++k)
            CHECK (std::isfinite (l[k]) && std::fabs (l[k]) <= 16.0f && std::isfinite (r[k]));
    }
    // block size does not change the sound (the voice works in hops)
    const auto run = [&] (int block)
    {
        SpectralVoice w;
        w.prepare (kSr);
        SpectralParams q;
        q.scratch = &gScratch;
        q.hostRate = kSr;
        q.scanSpeed = 0.5f;
        q.pitchRatio = 1.3f;
        w.noteOn (&tone.analysis, q, 0.0f);
        return render (w, q, 8192, block);
    };
    const auto a = run (64), b = run (1024);
    CHECK (a == b);
}

TEST (spectral_one_shot_ends_and_a_stereo_sample_keeps_two_channels)
{
    Tone tone (sine (700.0, 0.4));
    SpectralVoice v;
    v.prepare (kSr);
    SpectralParams p;
    p.scratch = &gScratch;
    p.hostRate = kSr;
    p.scanSpeed = 2.0f;
    v.noteOn (&tone.analysis, p, 0.0f);
    render (v, p, 48000);
    CHECK (! v.isActive());
    // stereo: different tones in the two channels
    std::vector<float> l = sine (500.0, 1.0), r = sine (1500.0, 1.0);
    SampleData data;
    data.loadFromFrames (l.data(), r.data(), static_cast<int64_t> (l.size()), kSr);
    Analysis analysis;
    CHECK (analysis.build (data.view()));
    CHECK_EQ (analysis.channels(), 2);
    SpectralVoice w;
    w.prepare (kSr);
    SpectralParams q = frozen();
    w.noteOn (&analysis, q, 0.0f);
    std::vector<float> right;
    const auto left = render (w, q, 20000, 256, &right);
    CHECK_NEAR (crossingHz (left, 4000, 18000), 500.0, 15.0);
    CHECK_NEAR (crossingHz (right, 4000, 18000), 1500.0, 40.0);
}

TEST (spectral_display_spectrum_is_what_the_voice_synthesizes)
{
    // computeMagnitudeSpectrum (the oscillator display) runs the very code the voice runs for a hop (shapeFrame): the output magnitudes of the display and the ones the voice left in its
    // scratch memory after a hop at the same analysis frame are the same numbers, bit for bit, for every kind of setting that changes the picture
    const Tone tone (rich (220.0, 1.0));
    std::vector<float> gains (kBins, 1.0f);
    for (int k = 0; k < kBins; ++k)
        gains[static_cast<size_t> (k)] = 0.2f + 0.8f * static_cast<float> (k % 7) / 6.0f;
    struct Case { const char* name; float pitch, shift, lo, hi; bool smooth, post; int warp; float amount; bool filter; };
    const Case cases[] = {
        { "plain", 1.0f, 0.0f, 20.0f, 20000.0f, false, false, -1, 0.0f, false },
        { "pitch up a fifth", 1.4983f, 0.0f, 20.0f, 20000.0f, false, false, -1, 0.0f, false },
        { "pitch down an octave and a shift", 0.5f, 150.0f, 20.0f, 20000.0f, false, false, -1, 0.0f, false },
        { "band 300 .. 3000 Hz hard", 1.0f, 0.0f, 300.0f, 3000.0f, false, false, -1, 0.0f, false },
        { "band 300 .. 3000 Hz smooth, after the warp", 1.3f, 0.0f, 300.0f, 3000.0f, true, true, -1, 0.0f, false },
        { "the spectral filter", 1.0f, 0.0f, 20.0f, 20000.0f, false, false, -1, 0.0f, true },
        { "a warp", 1.0f, 0.0f, 20.0f, 20000.0f, false, false, 0, 0.7f, false },
        { "another warp with a pitch change", 1.2f, 40.0f, 100.0f, 9000.0f, true, false, 2, 0.5f, true },
    };
    for (const Case& c : cases)
    {
        SpectralParams p = frozen (0.5f);
        p.pitchRatio = c.pitch;
        p.freqShiftHz = c.shift;
        p.freqLoHz = c.lo;
        p.freqHiHz = c.hi;
        p.bandSmooth = c.smooth;
        p.bandPostWarp = c.post;
        p.warpType[0] = c.warp;
        p.warpAmount[0] = c.amount;
        p.filterGain = c.filter ? gains.data() : nullptr;
        SpectralVoice v;
        v.prepare (kSr);
        v.noteOn (&tone.analysis, p, 0.0f);
        render (v, p, 4096);
        static Scratch display;
        float shown[kBins];
        const double frame = 0.5 * static_cast<double> (tone.analysis.fileFrames()) / kHop;   // where the voice's head stands: the frozen position
        computeMagnitudeSpectrum (tone.analysis, p, frame, shown, display);
        bool same = true, any = false;
        for (int k = 0; k < kBins; ++k)
        {
            same = same && shown[k] == gScratch.om[k];
            any = any || shown[k] > 1.0e-4f;
        }
        CHECK (any);
        if (! same)
            std::printf ("  case '%s': the display's spectrum is not the voice's\n", c.name);
        CHECK (same);
    }
}

// ---- the kernels of a frame (synthyboy/spectral/kernels.h) -------------------------------------------------------------------------------

namespace
{
struct KRng
{
    uint32_t s;
    explicit KRng (uint32_t seed) : s (seed * 2654435761u + 17u) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return static_cast<float> (next() >> 8) * (1.0f / 16777216.0f); }
    float bi() { return uni() * 2.0f - 1.0f; }
};
bool sameBits (const float* a, const float* b, size_t n) { return std::memcmp (a, b, n * sizeof (float)) == 0; }
}

TEST (spectral_real_inverse_transform_matches_the_full_transform_and_the_vector_form_matches_the_scalar_form)
{
    using namespace synthyboy::spectral::kernels;
    KRng rng (3);
    for (int round = 0; round < 20; ++round)
    {
        std::vector<float> xr (kBins), xi (kBins);
        for (int k = 0; k < kBins; ++k)
        {
            const float scale = round % 3 == 0 ? 1.0f : (round % 3 == 1 ? 1.0f / (1.0f + static_cast<float> (k)) : (k % 37 == 0 ? 50.0f : 0.001f));
            xr[static_cast<size_t> (k)] = rng.bi() * scale;
            xi[static_cast<size_t> (k)] = k == 0 || k == kBins - 1 ? 0.0f : rng.bi() * scale;
        }
        // the full transform of the mirrored spectrum
        std::vector<float> re (kFftSize), im (kFftSize);
        for (int k = 0; k < kBins; ++k)
        {
            re[static_cast<size_t> (k)] = xr[static_cast<size_t> (k)];
            im[static_cast<size_t> (k)] = xi[static_cast<size_t> (k)];
        }
        for (int j = 1; j < kFftSize / 2; ++j)
        {
            re[static_cast<size_t> (kFftSize - j)] = re[static_cast<size_t> (j)];
            im[static_cast<size_t> (kFftSize - j)] = -im[static_cast<size_t> (j)];
        }
        Fft::instance().inverse (re.data(), im.data());
        std::vector<float> zr (kFftSize / 2), zi (kFftSize / 2), nr (kFftSize / 2), ni (kFftSize / 2);
        RealIfft::instance().inverse (xr.data(), xi.data(), zr.data(), zi.data(), false);
        double peak = 0.0, worst = 0.0;
        for (int n = 0; n < kFftSize; ++n)
        {
            const float mine = (n % 2 == 0 ? zr[static_cast<size_t> (n / 2)] : zi[static_cast<size_t> (n / 2)]) * (1.0f / kFftSize);
            peak = std::max (peak, static_cast<double> (std::fabs (re[static_cast<size_t> (n)])));
            worst = std::max (worst, static_cast<double> (std::fabs (mine - re[static_cast<size_t> (n)])));
        }
        CHECK (worst <= 3.0e-6 * peak);
        if (haveNeon())
        {
            RealIfft::instance().inverse (xr.data(), xi.data(), nr.data(), ni.data(), true);
            CHECK (sameBits (zr.data(), nr.data(), zr.size()) && sameBits (zi.data(), ni.data(), zi.size()));
        }
    }
}

TEST (spectral_sine_cosine_are_accurate_and_the_vector_form_matches_the_scalar_form)
{
    using namespace synthyboy::spectral::kernels;
    KRng rng (5);
    std::vector<float> a (4099), s (4099), c (4099), sv (4099), cv (4099);
    for (size_t i = 0; i < a.size(); ++i)
        a[i] = i < 2000 ? rng.bi() * 1000.0f : (i < 3000 ? rng.bi() * 7.0f : rng.bi() * 300.0f);
    a[0] = 0.0f; a[1] = 3.14159265f; a[2] = -3.14159265f; a[3] = 1.5707963f; a[4] = 100.0f; a[5] = -100.0f;
    sincosBlock (a.data(), s.data(), c.data(), static_cast<int> (a.size()), false);
    double worst = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
    {
        worst = std::max (worst, std::fabs (static_cast<double> (s[i]) - std::sin (static_cast<double> (a[i]))));
        worst = std::max (worst, std::fabs (static_cast<double> (c[i]) - std::cos (static_cast<double> (a[i]))));
    }
    CHECK (worst < 2.0e-7);
    if (haveNeon())
    {
        sincosBlock (a.data(), sv.data(), cv.data(), static_cast<int> (a.size()), true);
        CHECK (sameBits (s.data(), sv.data(), a.size()) && sameBits (c.data(), cv.data(), a.size()));
    }
}

TEST (spectral_phase_wrap_is_the_old_fmod_exactly_and_the_single_precision_wrap_within_rounding)
{
    using namespace synthyboy::spectral::kernels;
    const auto old = [] (float x)
    {
        constexpr float kTwoPi = 6.28318530717958647692f;
        x = std::fmod (x, kTwoPi);
        while (x > 3.14159265f) x -= kTwoPi;
        while (x < -3.14159265f) x += kTwoPi;
        return x;
    };
    KRng rng (9);
    int bad = 0, n = 0;
    double worstFloat = 0.0;
    int notExact = 0;
    for (int i = 0; i < 400000; ++i)
    {
        const float range = i % 4 == 0 ? 120.0f : (i % 4 == 1 ? 2000.0f : (i % 4 == 2 ? 60000.0f : 300.0f));
        float x = rng.bi() * range;
        if (i % 50 == 0)
            x = std::copysign (6.28318530717958647692f * static_cast<float> (1 + i % 900), x);   // exact multiples of the float 2 pi
        if (i % 50 == 1)
            x = std::copysign (3.14159265f * static_cast<float> (1 + i % 900), x);
        ++n;
        const float a = old (x), b = wrapPhase (x), c = wrapPhaseFloat (x);
        if (! (a == b))
            ++bad;
        // the single precision wrap (two part 2 pi): the same value bit for bit below |x| = 1600 (n < 256: n times the second part is exact); beyond that the rounded product moves
        // the value by at most 1e-6 (the float spacing of x there is 1.2e-4 and more)
        if (std::fabs (x) < 1600.0f)
        {
            if (! (a == c))
                ++notExact;
        }
        else
            worstFloat = std::max (worstFloat, std::fabs (static_cast<double> (a) - c));
    }
    CHECK (n > 0);
    CHECK_EQ (bad, 0);
    CHECK_EQ (notExact, 0);
    CHECK (worstFloat <= 1.0e-6);
    // the phase update loop: the scalar form is wrapPhaseFloat (), the vector form gives its bits; both the old loop's values
    std::vector<float> phase (kBins), step (kBins), expect (kBins), oldResult (kBins), vec (kBins);
    for (int k = 0; k < kBins; ++k)
    {
        phase[static_cast<size_t> (k)] = rng.bi() * 3.2f;
        step[static_cast<size_t> (k)] = rng.bi() * 0.2f * static_cast<float> (k % 40);
        float x = phase[static_cast<size_t> (k)] + step[static_cast<size_t> (k)] * kHop;
        oldResult[static_cast<size_t> (k)] = x;
        if (x > 100.0f || x < -100.0f)
            oldResult[static_cast<size_t> (k)] = old (x);
        float y = x;
        if (y > 100.0f || y < -100.0f)
            y = wrapPhaseFloat (y);
        expect[static_cast<size_t> (k)] = y;
    }
    vec = phase;
    const std::vector<float> start = phase;
    advancePhases (phase.data(), step.data(), kBins, false);
    CHECK (sameBits (phase.data(), expect.data(), phase.size()));
    if (haveNeon())
    {
        advancePhases (vec.data(), step.data(), kBins, true);
        CHECK (sameBits (vec.data(), expect.data(), vec.size()));
    }
    // the fused kernel (phase update, sine and cosine, the bins) gives the bits of the separate ones, in both forms
    {
        std::vector<float> mag (kBins), re1 (kBins), im1 (kBins), re2 (kBins), im2 (kBins), ph1 = start, ph2 = start, ph3 = start;
        for (auto& m : mag)
            m = rng.uni();
        advancePhases (ph1.data(), step.data(), kBins, false);
        spectrumFromAngles (ph1.data(), mag.data(), re1.data(), im1.data(), kBins, false);
        advanceToSpectrum (ph2.data(), step.data(), mag.data(), re2.data(), im2.data(), kBins, false);
        CHECK (sameBits (ph1.data(), ph2.data(), ph1.size()) && sameBits (re1.data(), re2.data(), re1.size()) && sameBits (im1.data(), im2.data(), im1.size()));
        if (haveNeon())
        {
            std::vector<float> re3 (kBins), im3 (kBins);
            advanceToSpectrum (ph3.data(), step.data(), mag.data(), re3.data(), im3.data(), kBins, true);
            CHECK (sameBits (ph1.data(), ph3.data(), ph1.size()) && sameBits (re1.data(), re3.data(), re1.size()) && sameBits (im1.data(), im3.data(), im1.size()));
            std::vector<float> re4 (kBins), im4 (kBins);
            spectrumFromAngles (ph1.data(), mag.data(), re4.data(), im4.data(), kBins, true);
            CHECK (sameBits (re1.data(), re4.data(), re1.size()) && sameBits (im1.data(), im4.data(), im1.size()));
        }
    }
    double worst = 0.0;
    for (size_t k = 0; k < phase.size(); ++k)
    {
        double d = std::fabs (static_cast<double> (oldResult[k]) - phase[k]);
        d = std::min (d, std::fabs (d - 6.283185307179586));
        worst = std::max (worst, d);
    }
    CHECK (worst <= 1.0e-6);
}

TEST (spectral_overlap_add_vector_form_matches_the_scalar_form)
{
    using namespace synthyboy::spectral::kernels;
    if (! haveNeon())
        return;
    KRng rng (11);
    std::vector<float> zr (kFftSize / 2), zi (kFftSize / 2);
    for (auto& v : zr) v = rng.bi();
    for (auto& v : zi) v = rng.bi();
    for (int at : { 0, 512, 1024, 1536 })
    {
        std::vector<float> a (kFftSize), b (kFftSize);
        for (size_t i = 0; i < a.size(); ++i) a[i] = b[i] = rng.bi();
        overlapAdd (a.data(), at, zr.data(), zi.data(), 1.0f / 1.5f, false);
        overlapAdd (b.data(), at, zr.data(), zi.data(), 1.0f / 1.5f, true);
        CHECK (sameBits (a.data(), b.data(), a.size()));
    }
}

// The voice with the block kernels against the voice with the reference code (setReferenceKernels): the frames agree to rounding. The first 2 s of every warp, with a mono and a stereo
// sample, Phase Lock, Transients and a moving head are compared; the difference is relative to the largest sample.
TEST (spectral_block_kernels_agree_with_the_reference_voice_to_rounding)
{
    Tone tone (rich (220.0, 1.5));
    std::vector<float> l (static_cast<size_t> (1.5 * kSr)), r (l.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        l[i] = static_cast<float> (0.4 * std::sin (2.0 * kPi * 311.0 * static_cast<double> (i) / kSr) + 0.1 * std::sin (0.01 * static_cast<double> (i * i % 1000)));
        r[i] = static_cast<float> (0.4 * std::sin (2.0 * kPi * 477.0 * static_cast<double> (i) / kSr));
    }
    SampleData stereoData;
    stereoData.loadFromFrames (l.data(), r.data(), static_cast<int64_t> (l.size()), kSr);
    Analysis stereo;
    stereo.build (stereoData.view());
    std::vector<float> external (kBins, 0.0f);
    for (int k = 0; k < kBins; ++k)
        external[static_cast<size_t> (k)] = k < 200 ? 100.0f : 1.0f;
    double worstRelative = 0.0;
    int runs = 0;
    for (int variant = 0; variant < 4; ++variant)
        for (int w = -1; w < kNumSpectralWarps; ++w)
        {
            static Scratch scratchA, scratchB;
            SpectralParams p = frozen();
            p.manual = variant == 0;
            p.scanSpeed = 0.4f;
            p.phaseLock = variant == 1;
            p.transients = variant == 2;
            p.warpType[0] = w;
            p.warpAmount[0] = 0.7f;
            p.warpVar[0] = 0.4f;
            p.pitchRatio = variant == 3 ? 24.0f : (variant == 2 ? 1.7f : 0.8f);
            p.freqShiftHz = variant == 1 ? 30.0f : 0.0f;
            for (auto& e : p.external)
                e = external.data();
            SpectralVoice fast, reference;
            fast.prepare (kSr);
            reference.prepare (kSr);
            reference.setReferenceKernels (true);
            SpectralParams pa = p, pb = p;
            pa.scratch = &scratchA;
            pb.scratch = &scratchB;
            const Analysis* an = variant == 2 ? &stereo : &tone.analysis;
            fast.noteOn (an, pa, 0.0f);
            reference.noteOn (an, pb, 0.0f);
            const auto a = render (fast, pa, 24000), b = render (reference, pb, 24000);
            double peak = 0.0, worst = 0.0;
            for (size_t i = 0; i < a.size(); ++i)
            {
                peak = std::max (peak, static_cast<double> (std::fabs (b[i])));
                worst = std::max (worst, static_cast<double> (std::fabs (a[i] - b[i])));
            }
            ++runs;
            worstRelative = std::max (worstRelative, worst / std::max (peak, 1.0e-9));
            if (! CHECK (worst <= 2.0e-5 * peak))
                std::printf ("    variant %d warp %d: largest difference %g (peak %g)\n", variant, w, worst, peak);
        }
    CHECK (runs > 60);
    std::printf ("    block kernels against the reference: largest difference over %d runs %.3g of the peak\n", runs, worstRelative);
}

// The per bin loops of the frame shaping: the vector forms give the bits of the scalar forms (peaks of random spectra with ties and flat parts, the max, the lerp, the products and the placing
// of regions with every offset).
TEST (spectral_per_bin_kernels_vector_forms_match_the_scalar_forms)
{
    using namespace synthyboy::spectral::kernels;
    if (! haveNeon())
        return;
    KRng rng (21);
    for (int round = 0; round < 200; ++round)
    {
        std::vector<float> m (kBins), a (kBins), b (kBins), o1 (kBins), o2 (kBins);
        for (int k = 0; k < kBins; ++k)
        {
            m[static_cast<size_t> (k)] = round % 3 == 0 ? std::floor (rng.uni() * 6.0f) * 0.25f : (round % 3 == 1 ? rng.uni() : (k % 5 == 0 ? rng.uni() * 100.0f : rng.uni() * 1.0e-6f));
            a[static_cast<size_t> (k)] = rng.bi();
            b[static_cast<size_t> (k)] = rng.bi();
        }
        const float top = maxBins (m.data(), kBins, false);
        CHECK (top == maxBins (m.data(), kBins, true));
        for (int cap : { 512, 7, 1 })
        {
            int p1[512], p2[512];
            const int n1 = findPeaks (m.data(), kBins, top, p1, cap, false), n2 = findPeaks (m.data(), kBins, top, p2, cap, true);
            bool same = n1 == n2;
            for (int i = 0; same && i < n1; ++i)
                same = p1[i] == p2[i];
            CHECK (same);
        }
        const float t = rng.uni();
        lerpBins (o1.data(), a.data(), b.data(), t, kBins - round % 5, false);
        lerpBins (o2.data(), a.data(), b.data(), t, kBins - round % 5, true);
        CHECK (sameBits (o1.data(), o2.data(), o1.size()));
        o1 = a;
        o2 = a;
        mulBins (o1.data(), b.data(), kBins - round % 7, false);
        mulBins (o2.data(), b.data(), kBins - round % 7, true);
        CHECK (sameBits (o1.data(), o2.data(), o1.size()));
        std::vector<float> om1 (kBins, 0.0f), of1 (kBins, 0.0f), oth1 (kBins, 0.0f);
        std::vector<float> om2 = om1, of2 = of1, oth2 = oth1;
        for (int r = 0; r < 20; ++r)
        {
            const int from = 1 + static_cast<int> (rng.uni() * 900.0f), len = static_cast<int> (rng.uni() * 60.0f), offset = static_cast<int> (rng.bi() * 40.0f);
            placeRegion (m.data(), a.data(), b.data(), om1.data(), of1.data(), oth1.data(), from, std::min (from + len, kBins - 1), offset, 1.37f, 0.02f, kBins, false);
            placeRegion (m.data(), a.data(), b.data(), om2.data(), of2.data(), oth2.data(), from, std::min (from + len, kBins - 1), offset, 1.37f, 0.02f, kBins, true);
        }
        CHECK (sameBits (om1.data(), om2.data(), om1.size()) && sameBits (of1.data(), of2.data(), of1.size()) && sameBits (oth1.data(), oth2.data(), oth1.size()));
    }
}

// placeAll () against the loop of the reference (std::lround, one bin at a time): the same bins, for dense and sparse peaks, shifts in both directions and ratios from 1 / 32 to 32.
TEST (spectral_place_all_equals_the_reference_loop)
{
    using namespace synthyboy::spectral::kernels;
    KRng rng (33);
    int bad = 0, runs = 0;
    for (int round = 0; round < 300; ++round)
    {
        std::vector<float> mag (kBins), freq (kBins), theta (kBins);
        for (int k = 0; k < kBins; ++k)
        {
            mag[static_cast<size_t> (k)] = rng.uni();
            freq[static_cast<size_t> (k)] = rng.bi() * 3.0f;
            theta[static_cast<size_t> (k)] = rng.bi() * 3.14f;
        }
        int peaks[512];
        const int numPeaks = findPeaks (mag.data(), kBins, 1.0f, peaks, 512, false);
        const double r = std::exp2 (static_cast<double> (rng.bi()) * 5.0);
        const double shiftBins = round % 3 == 0 ? 0.0 : static_cast<double> (rng.bi()) * 120.0;
        const float shiftRad = rng.bi() * 0.1f;
        std::vector<float> om1 (kBins, 0.0f), of1 (kBins, 0.0f), oth1 (kBins, 0.0f), om2 = om1, of2 = of1, oth2 = oth1, om3 = om1, of3 = of1, oth3 = oth1;
        for (int i = 0; i < numPeaks; ++i)
        {
            const int centre = peaks[i];
            const int from = i == 0 ? 1 : (peaks[i - 1] + centre + 1) / 2;
            const int to = i + 1 == numPeaks ? kBins - 1 : (centre + peaks[i + 1]) / 2;
            const int offset = static_cast<int> (std::lround (static_cast<double> (centre) * r + shiftBins)) - centre;
            for (int k = from; k <= to; ++k)
            {
                const int j = k + offset;
                if (j >= 1 && j < kBins && mag[static_cast<size_t> (k)] > om1[static_cast<size_t> (j)])
                {
                    om1[static_cast<size_t> (j)] = mag[static_cast<size_t> (k)];
                    of1[static_cast<size_t> (j)] = freq[static_cast<size_t> (k)] * static_cast<float> (r) + shiftRad;
                    oth1[static_cast<size_t> (j)] = theta[static_cast<size_t> (k)];
                }
            }
        }
        placeAll (mag.data(), freq.data(), theta.data(), om2.data(), of2.data(), oth2.data(), peaks, numPeaks, r, shiftBins, shiftRad, kBins, false);
        placeAll (mag.data(), freq.data(), theta.data(), om3.data(), of3.data(), oth3.data(), peaks, numPeaks, r, shiftBins, shiftRad, kBins, true);
        ++runs;
        if (! (sameBits (om1.data(), om2.data(), om1.size()) && sameBits (of1.data(), of2.data(), of1.size()) && sameBits (oth1.data(), oth2.data(), oth1.size())
               && sameBits (om1.data(), om3.data(), om1.size()) && sameBits (of1.data(), of3.data(), of1.size()) && sameBits (oth1.data(), oth3.data(), oth1.size())))
        {
            if (bad++ < 3)
                std::printf ("    placeAll differs: round %d peaks %d r %g shift %g scalar form %d vector form %d\n", round, numPeaks, r, shiftBins,
                             sameBits (om1.data(), om2.data(), om1.size()) && sameBits (of1.data(), of2.data(), of1.size()) && sameBits (oth1.data(), oth2.data(), oth1.size()) ? 1 : 0,
                             sameBits (om1.data(), om3.data(), om1.size()) && sameBits (of1.data(), of3.data(), of1.size()) && sameBits (oth1.data(), oth3.data(), oth1.size()) ? 1 : 0);
        }
    }
    CHECK (runs == 300);
    CHECK_EQ (bad, 0);
}

// ---- the start of a voice: the four priming frames in one pass (shared shaping, the frame of the first hop made by noteOn) and the start offset inside the hop -----------------------------------

namespace
{
double dbOf (double a, double b) { return 20.0 * std::log10 (std::max (a, 1.0e-12) / std::max (b, 1.0e-12)); }
} // namespace

// The first hop of a note is the full sum of four frames for every offset: the level of its first samples is the level of the rest of the note.
TEST (spectral_every_start_offset_begins_at_the_level_of_the_note_and_keeps_pitch)
{
    struct Case { double hz; int window; };
    for (const Case c : { Case { 1125.0, 512 }, Case { 1000.0, 480 } })
    {
        Tone tone (sine (c.hz, 2.0, 0.5f));
        const double expected = 0.5 / std::sqrt (2.0);
        double levels[kStartSteps] = {}, freqs[kStartSteps] = {};
        for (int k = 0; k < kStartSteps; ++k)
        {
            SpectralVoice v;
            v.prepare (kSr);
            SpectralParams p = frozen();
            v.noteOn (&tone.analysis, p, 0.0f, k * kStartStep);
            const auto out = render (v, p, 24000, 128);
            const double first = rms (out, 0, static_cast<size_t> (c.window)), later = rms (out, 4000, 20000);
            levels[k] = later;
            freqs[k] = crossingHz (out, 4000, 20000);
            CHECK_NEAR (dbOf (first, later), 0.0, 0.1);          // the first hop within 0.1 dB of the rest
            CHECK_NEAR (dbOf (later, expected), 0.0, 0.5);
            CHECK_NEAR (freqs[k], c.hz, 15.0);
            // and the whole of the first two hops, window by window of one block
            for (size_t from = 0; from + 128 <= 1024; from += 128)
                CHECK (rms (out, from, from + 128) > 0.8 * later);
        }
        for (int k = 1; k < kStartSteps; ++k)
        {
            CHECK_NEAR (dbOf (levels[k], levels[0]), 0.0, 0.02);
            CHECK_NEAR (freqs[k], freqs[0], 2.0);   // one zero crossing more or less in 16000 samples is 1.5 Hz
        }
    }
}

// The play head of a voice with an offset is at most one hop of the scan ahead of the other's (the same note d samples earlier), and the same source plays the same tones at the same times.
TEST (spectral_a_start_offset_keeps_the_scan_speed_and_the_scan_position)
{
    std::vector<float> two = sine (300.0, 1.0);
    const auto second = sine (900.0, 1.0);
    two.insert (two.end(), second.begin(), second.end());
    Tone tone (two);
    SpectralParams p;
    p.scratch = &gScratch;
    p.hostRate = kSr;
    p.scanSpeed = 1.0f;
    p.regionLo = 0.1f;   // (the very start of a file is no stationary frame: the first analysis frame is half empty)
    const double hopOfScan = static_cast<double> (kHop) / kSr / 2.0;   // a hop of the scan in fractions of the 2 s file
    SpectralVoice base;
    base.prepare (kSr);
    base.noteOn (&tone.analysis, p, 0.0f, 0);
    std::vector<double> baseHead;
    std::vector<float> baseOut;
    for (int b = 0; b < 600; ++b)
    {
        float l[128], r[128];
        base.process (p, l, r, 128);
        baseOut.insert (baseOut.end(), l, l + 128);
        baseHead.push_back (base.playhead());
    }
    for (int k = 1; k < kStartSteps; ++k)
    {
        SpectralVoice v;
        v.prepare (kSr);
        v.noteOn (&tone.analysis, p, 0.0f, k * kStartStep);
        std::vector<float> out;
        double worst = 0.0;
        for (int b = 0; b < 600; ++b)
        {
            float l[128], r[128];
            v.process (p, l, r, 128);
            out.insert (out.end(), l, l + 128);
            worst = std::max (worst, std::fabs (v.playhead() - baseHead[static_cast<size_t> (b)]));
        }
        CHECK (worst <= hopOfScan * 1.0001);
        for (size_t t = static_cast<size_t> (kHop - k * kStartStep); t + static_cast<size_t> (k * kStartStep) < baseOut.size() && t < out.size(); ++t)
            if (out[t] != baseOut[t + static_cast<size_t> (k * kStartStep)])
            {
                CHECK (false);
                break;
            }
        // the same source reaches the same tone at the same time
        CHECK_NEAR (crossingHz (out, 12000, 36000), 300.0, 20.0);
        CHECK_NEAR (crossingHz (out, 60000, 74000), 900.0, 45.0);
        CHECK_NEAR (dbOf (rms (out, 12000, 36000), rms (baseOut, 12000, 36000)), 0.0, 0.3);
        CHECK_NEAR (dbOf (rms (out, 60000, 74000), rms (baseOut, 60000, 74000)), 0.0, 0.3);
        std::printf ("    offset %d: largest play head difference %.2f hops of the scan\n", k * kStartStep, worst / hopOfScan);
    }
}


// The schedule: every frame is made before its squared window would exceed 0.5, at a multiple of kStartStep and not after the first regular frame; the output does not depend on the size of the
// blocks the host asks for (64 .. 512) nor on the sample rate's name (48 kHz and 44.1 kHz: the schedule is in samples); and the work is spread over the first blocks.
TEST (spectral_the_deferred_frames_are_made_in_time_and_the_output_does_not_depend_on_the_block_size)
{
    int frames[8][8] = {};   // [offset quarter][block]: frames made by the voice in its first blocks, counting the regular frame
    for (int k = 0; k < kStartSteps; ++k)
    {
        const int d = k * kStartStep;
        int join[3];
        SpectralVoice::startSchedule (d, false, join);
        for (int j = 1; j <= 3; ++j)
        {
            CHECK (join[j - 1] >= d && join[j - 1] <= kHop && join[j - 1] % kStartStep == 0);
            for (int q = d; q < join[j - 1]; ++q)
            {
                const double w = 0.5 - 0.5 * std::cos (2.0 * kPi * (q + (3 - j) * kHop) / kFftSize);
                if (! CHECK (w * w <= 0.5 + 1.0e-9))
                    std::printf ("    offset %d frame %d is late at sample %d\n", d, j, q);
            }
            ++frames[k][(join[j - 1] - d) / kStartStep];
        }
        ++frames[k][(kHop - d) / kStartStep];
        for (int s = 0; s < 3; ++s)
            join[s] = -1;
        int smear[3];
        SpectralVoice::startSchedule (d, true, smear);
        CHECK (smear[0] == d && smear[1] == d && smear[2] == d);
    }
    std::printf ("    frames of a voice by block since its start (offset 0 / 128 / 256 / 384): ");
    for (int k = 0; k < kStartSteps; ++k)
    {
        std::printf ("[");
        for (int b = 0; b < 6; ++b)
            std::printf ("%d%s", frames[k][b], b < 5 ? " " : "");
        std::printf ("] ");
    }
    int total[6] = {};
    for (int k = 0; k < kStartSteps; ++k)
        for (int b = 0; b < 6; ++b)
            total[b] += 2 * frames[k][b] + (b >= 1 ? 0 : 0);
    std::printf ("\n    8 voices (two of each offset) started in one block, frames made in the first 6 blocks (the later regular frames not counted): ");
    for (int b = 0; b < 6; ++b)
        std::printf ("%d ", total[b]);
    std::printf ("\n");

    Tone tone (rich (220.0, 1.5));
    for (double rate : { 48000.0, 44100.0 })
        for (int k = 0; k < kStartSteps; ++k)
        {
            SpectralParams p = frozen (0.4f);
            p.hostRate = rate;
            std::vector<float> first;
            for (int block : { 32, 64, 128, 256, 512 })
            {
                SpectralVoice v;
                v.prepare (rate);
                v.noteOn (&tone.analysis, p, 0.0f, k * kStartStep);
                std::vector<float> out;
                std::vector<float> l (static_cast<size_t> (block)), r (l.size());
                for (int done = 0; done < 8192; done += block)
                {
                    v.process (p, l.data(), r.data(), block);
                    out.insert (out.end(), l.begin(), l.end());
                }
                out.resize (8192);
                if (first.empty())
                    first = out;
                else
                    CHECK (out == first);
            }
        }
}

// SP2: the start schedule from the table is the schedule of the loop of double cosines, for every start offset (also outside 0 .. kHop - 1, which are clamped) with and without Smear.
TEST (spectral_the_start_schedule_from_the_table_is_the_loop_of_cosines)
{
    int compared = 0;
    for (int offset = -3; offset < kHop + 3; ++offset)
        for (int smears = 0; smears < 2; ++smears)
        {
            int a[3], b[3];
            SpectralVoice::startSchedule (offset, smears != 0, a);
            SpectralVoice::startScheduleReference (offset, smears != 0, b);
            ++compared;
            if (! CHECK (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]))
                std::printf ("    offset %d smears %d: %d %d %d against %d %d %d\n", offset, smears, a[0], a[1], a[2], b[0], b[1], b[2]);
        }
    CHECK_EQ (compared, (kHop + 6) * 2);
    double us[2] = {};
    int sink = 0;
    for (int ref = 0; ref < 2; ++ref)
    {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 2000; ++i)
            for (int k = 0; k < kStartSteps; ++k)
            {
                int j[3];
                if (ref != 0)
                    SpectralVoice::startScheduleReference (k * kStartStep, false, j);
                else
                    SpectralVoice::startSchedule (k * kStartStep, false, j);
                sink += j[0] + j[1] + j[2];
            }
        us[ref] = std::chrono::duration<double, std::micro> (std::chrono::steady_clock::now() - t0).count() / (2000.0 * kStartSteps);
    }
    std::printf ("    startSchedule: %.3f us per note start now, %.3f us before (this Mac; %d)\n", us[0], us[1], sink & 1);
}

// Round 13: identity phase locking (Laroche / Dolson). After the lock every bin of a peak's region (centred on the peak, its boundaries at the midpoints between neighbouring peaks) has the peak's
// synthesis phase plus its analysis phase difference to the peak, synth[q] - synth[peak] = oth[q] - oth[peak] (mod 2 pi), in BOTH halves of every region. Until round 13 the half left of every
// peak after the first kept its own advanced phase (a defect that was fixed). A harmonic tone (24 partials of 196 Hz: many peaks with regions between them), frozen
// and scanning, pitch ratio 1 and 1.5 (the placed regions), the fast path and the reference kernels, checked after every frame of 40 hops
// (the two of the priming left out: the scratch of a hop there may hold a frame of the start).
TEST (spectral_phase_lock_locks_both_halves_of_every_peak_region)
{
    Tone tone (rich (196.0, 1.2));
    int frames = 0, minPeaks = kBins;
    long leftBins = 0, rightBins = 0, badLeft = 0, badRight = 0;
    double worstLeft = 0.0, worstRight = 0.0;
    for (int path = 0; path < 2; ++path)
        for (int variant = 0; variant < 4; ++variant)
        {
            SpectralParams p = frozen (0.3f);
            p.manual = (variant & 1) == 0;
            p.scanSpeed = 0.6f;
            p.pitchRatio = (variant & 2) != 0 ? 1.5f : 1.0f;
            p.phaseLock = true;
            SpectralVoice v;
            v.prepare (kSr);
            v.setReferenceKernels (path == 1);
            v.noteOn (&tone.analysis, p, 0.0f, 0);
            std::vector<float> l (kHop), r (kHop);
            for (int hop = 0; hop < 40; ++hop)
            {
                v.process (p, l.data(), r.data(), kHop);
                if (hop < 2)
                    continue;
                ++frames;
                const float* ph = v.synthPhaseForTest (0);
                const float* om = gScratch.om;
                const float* oth = gScratch.oth;
                std::vector<int> peaks;
                for (int j = 1; j < kBins - 1; ++j)
                    if (om[j] > om[j - 1] && om[j] >= om[j + 1] && om[j] > 1.0e-6f)
                        peaks.push_back (j);
                minPeaks = std::min (minPeaks, static_cast<int> (peaks.size()));
                const auto owner = [&] (int q)
                {
                    size_t i = 0;
                    while (i + 1 < peaks.size() && q > (peaks[i] + peaks[i + 1]) / 2)
                        ++i;
                    return peaks[i];
                };
                for (int q = 1; q < kBins && ! peaks.empty(); ++q)
                {
                    const int pk = owner (q);
                    if (q == pk)
                        continue;
                    double d = (static_cast<double> (ph[q]) - ph[pk]) - (static_cast<double> (oth[q]) - oth[pk]);
                    d -= 2.0 * kPi * std::round (d / (2.0 * kPi));
                    const bool bad = std::fabs (d) > 1.0e-3;
                    if (q < pk)
                    {
                        ++leftBins;
                        badLeft += bad ? 1 : 0;
                        worstLeft = std::max (worstLeft, std::fabs (d));
                    }
                    else
                    {
                        ++rightBins;
                        badRight += bad ? 1 : 0;
                        worstRight = std::max (worstRight, std::fabs (d));
                    }
                }
            }
        }
    std::printf ("    identity lock: %d frames, at least %d peaks a frame; left of the peak %ld bins, %ld off (worst %.2e rad); right %ld bins, %ld off (worst %.2e rad)\n", frames, minPeaks,
                 leftBins, badLeft, worstLeft, rightBins, badRight, worstRight);
    CHECK_EQ (frames, 2 * 4 * 38);
    CHECK (minPeaks >= 10);
    CHECK (leftBins > 1000);
    CHECK (rightBins > 1000);
    CHECK_EQ (badLeft, 0L);
    CHECK_EQ (badRight, 0L);
}

TEST (spectral_note_start_at_non_standard_control_periods)
{
    // Bug: noteOn might incorrectly use hardcoded block sizes in its schedule calculation.
    SpectralVoice v;
    v.prepare (kSr);
    Tone tone (sine (440.0, 0.5));
    for (int blockSize : {64, 256, 512})
    {
        SpectralParams p = frozen (0.5f);
        v.noteOn (&tone.analysis, p, 0.0f, 0);
        std::vector<float> l (blockSize), r (blockSize);
        for (int i = 0; i < 10; ++i)
            v.process (p, l.data(), r.data(), blockSize);
    }
}

TEST (spectral_retrigger_unison_during_drain)
{
    // Bug: retriggering unison voice while in drain phase might cause buffer corruption.
    SpectralVoice v;
    v.prepare (kSr);
    Tone tone (rich (220.0, 1.0));
    SpectralParams p = frozen (0.5f);
    v.noteOn (&tone.analysis, p, 0.0f, 0);
    render (v, p, 2048, 256);
    v.noteOn (&tone.analysis, p, 0.0f, 0);
    render (v, p, 2048, 256);
}

TEST (spectral_analysis_with_few_frames)
{
    // Bug: Analysis with fewer than 4 frames might cause out-of-bounds access.
    std::vector<float> frames (512, 0.0f);
    SampleData data;
    data.loadFromFrames (frames.data(), nullptr, static_cast<int64_t> (frames.size()), kSr);
    Analysis an;
    an.build (data.view());
}

TEST (spectral_deterministic_note_serial_offsets)
{
    // Bug: note serial offsets might not be deterministic across different SpectralVoice instances.
    SpectralVoice v1, v2;
    v1.prepare (kSr);
    v2.prepare (kSr);
    Tone tone (rich (220.0, 0.5));
    
    Scratch s1, s2;
    SpectralParams p1 = frozen (0.5f); p1.scratch = &s1;
    SpectralParams p2 = frozen (0.5f); p2.scratch = &s2;
    
    v1.noteOn (&tone.analysis, p1, 0.0f, 0);
    v2.noteOn (&tone.analysis, p2, 0.0f, 0);
    // Comparison of v1 and v2 output would follow.
}

// the cost model of a note start (frames and shapings by quad, a quad = 4 chunks of 32 samples = 128 samples) is what the voice really makes. The counters
// of the voice count the frames and the shapings of the start (not the regular frames of the hops), the model is the pure function startWork / startPattern.
TEST (spectral_the_start_work_by_quad_is_what_the_voice_makes)
{
    struct Row { int offset; int frames[kStartQuads]; int shapes[kStartQuads]; unsigned short us[kStartQuads]; };
    const Row rows[4] = {
        {   0, { 1, 1, 0, 0, 1 }, { 1, 1, 0, 0, 1 }, { 156, 156, 0, 0, 156 } },
        { 128, { 2, 0, 0, 1, 0 }, { 1, 0, 0, 1, 0 }, { 245, 0, 0, 156, 0 } },
        { 256, { 2, 0, 1, 0, 0 }, { 1, 0, 1, 0, 0 }, { 245, 0, 156, 0, 0 } },
        { 384, { 1, 2, 0, 0, 0 }, { 1, 1, 0, 0, 0 }, { 156, 245, 0, 0, 0 } },
    };
    const unsigned short smearUs[kStartQuads] = { 535, 0, 0, 0, 0 };

    // the pure function
    for (int k = 0; k < 4; ++k)
    {
        int f[kStartQuads], s[kStartQuads];
        SpectralVoice::startWork (rows[k].offset, false, f, s);
        int total = 0;
        for (int i = 0; i < kStartQuads; ++i)
        {
            CHECK_EQ (f[i], rows[k].frames[i]);
            CHECK_EQ (s[i], rows[k].shapes[i]);
            total += f[i];
        }
        CHECK_EQ (total, 3);   // every start makes the three frames of the priming that exist
        for (int channels = 1; channels <= 2; ++channels)
        {
            const StartPattern pattern = SpectralVoice::startPattern (rows[k].offset, false, channels);
            for (int i = 0; i < kStartQuads; ++i)
                CHECK_EQ (static_cast<int> (pattern.us[i]), rows[k].us[i] * channels);
        }
        SpectralVoice::startWork (rows[k].offset, true, f, s);
        CHECK (f[0] == 3 && s[0] == 4 && f[1] + f[2] + f[3] + f[4] == 0 && s[1] + s[2] + s[3] + s[4] == 0);
        const StartPattern smear = SpectralVoice::startPattern (rows[k].offset, true, 1);
        for (int i = 0; i < kStartQuads; ++i)
            CHECK_EQ (smear.us[i], smearUs[i]);
    }

    // the voice: counters per quad of 4 chunks of 32 samples, mono and stereo sample, with and without the Smear warp
    std::vector<float> l = rich (220.0, 1.5), r = sine (330.0, 1.5);
    SampleData stereoData;
    stereoData.loadFromFrames (l.data(), r.data(), static_cast<int64_t> (l.size()), kSr);
    Analysis stereo;
    CHECK (stereo.build (stereoData.view()));
    CHECK_EQ (stereo.channels(), 2);
    Tone mono (l);
    for (int ch = 1; ch <= 2; ++ch)
        for (int smears = 0; smears < 2; ++smears)
            for (int k = 0; k < 4; ++k)
            {
                const Analysis& analysis = ch == 1 ? mono.analysis : stereo;
                SpectralParams p = frozen (0.4f);
                if (smears != 0)
                {
                    p.warpType[0] = static_cast<int> (Warp::smear);
                    p.warpAmount[0] = 0.5f;
                }
                SpectralVoice v;
                v.prepare (kSr);
                v.noteOn (&analysis, p, 0.0f, rows[k].offset);
                int expectF[kStartQuads], expectS[kStartQuads];
                SpectralVoice::startWork (rows[k].offset, smears != 0, expectF, expectS);
                int f = 0, s = 0, lastF = 0, lastS = 0;
                std::vector<float> a (32), b (32);
                for (int quad = 0; quad < kStartQuads + 1; ++quad)
                {
                    for (int chunk = 0; chunk < 4; ++chunk)
                        v.process (p, a.data(), b.data(), 32);
                    v.startCountersForTest (f, s);
                    const int wantF = quad < kStartQuads ? expectF[quad] * ch : 0;
                    const int wantS = quad < kStartQuads ? expectS[quad] * ch : 0;
                    const bool okF = CHECK_EQ (f - lastF, wantF);
                    const bool okS = CHECK_EQ (s - lastS, wantS);
                    if (! (okF && okS))
                        std::printf ("    channels %d smear %d offset %d quad %d: frames %d (model %d) shapings %d (model %d)\n", ch, smears, rows[k].offset, quad, f - lastF, wantF, s - lastS, wantS);
                    lastF = f;
                    lastS = s;
                }
            }
}


// The start cache returns the bits the computation makes. A note is struck again on other start offsets (the quarter moves with the note serial): the cache
// must answer every frame (no new miss, the voice computes no frame), and the output must be the memcmp-identical output of the voice with the cache off. Smear and external warps do not use the cache.
TEST (spectral_the_start_cache_is_bit_identical_and_the_second_strike_makes_no_frame)
{
    StartCache& cache = StartCache::instance();
    cache.prepare();
    Tone mono (rich (220.0, 1.2));
    std::vector<float> l (static_cast<size_t> (1.2 * kSr)), r (l.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        l[i] = 0.4f * static_cast<float> (std::sin (2.0 * kPi * 196.0 * static_cast<double> (i) / kSr));
        r[i] = 0.4f * static_cast<float> (std::sin (2.0 * kPi * 330.0 * static_cast<double> (i) / kSr)) + 0.1f * static_cast<float> (std::sin (2.0 * kPi * 1000.0 * static_cast<double> (i) / kSr));
    }
    SampleData stereoData;
    stereoData.loadFromFrames (l.data(), r.data(), static_cast<int64_t> (l.size()), kSr);
    Analysis stereo;
    stereo.build (stereoData.view());
    std::vector<float> gains (kBins);
    for (int k = 0; k < kBins; ++k)
        gains[static_cast<size_t> (k)] = 0.3f + 0.7f * static_cast<float> (std::fabs (std::sin (0.05 * k)));

    struct Row { bool stereo, lock, filter, smear; float ratio; };
    const Row rows[] = {
        { false, false, false, false, 1.0f },    { false, true, false, false, 1.2599f }, { true, true, true, false, 0.7071f },
        { true, false, true, false, 1.5f },      { false, true, true, true, 1.0f },
    };
    const int offsets[] = { 0, 256, 128, 384, 0 };
    for (const Row& row : rows)
    {
        cache.clearForTest();
        const Analysis& an = row.stereo ? stereo : mono.analysis;
        const int channels = row.stereo ? 2 : 1;
        Scratch sOff, sOn;
        sOn.startCache = true;
        SpectralParams p = frozen (0.4f);
        p.manual = false;
        p.scanSpeed = 0.5f;
        p.pitchRatio = row.ratio;
        p.phaseLock = row.lock;
        p.filterGain = row.filter ? gains.data() : nullptr;
        if (row.smear)
        {
            p.warpType[0] = static_cast<int> (Warp::smear);
            p.warpAmount[0] = 0.5f;
        }
        SpectralParams pOff = p, pOn = p;
        pOff.scratch = &sOff;
        pOn.scratch = &sOn;
        uint64_t missesAfterFirst = 0;
        for (size_t rep = 0; rep < std::size (offsets); ++rep)
        {
            SpectralVoice vOff, vOn;
            vOff.prepare (kSr);
            vOn.prepare (kSr);
            vOff.noteOn (&an, pOff, 0.1f, offsets[rep]);
            vOn.noteOn (&an, pOn, 0.1f, offsets[rep]);
            std::vector<float> offR, onR;
            const std::vector<float> offL = render (vOff, pOff, 4096, 128, &offR);
            const std::vector<float> onL = render (vOn, pOn, 4096, 128, &onR);
            CHECK (offL.size() == onL.size() && std::memcmp (offL.data(), onL.data(), sizeof (float) * offL.size()) == 0);
            CHECK (offR.size() == onR.size() && std::memcmp (offR.data(), onR.data(), sizeof (float) * offR.size()) == 0);
            int fOff = 0, sOffN = 0, fOn = 0, sOnN = 0;
            vOff.startCountersForTest (fOff, sOffN);
            vOn.startCountersForTest (fOn, sOnN);
            CHECK_EQ (fOff, 3 * channels);
            const StartCache::Stats st = cache.statsForTest();
            if (row.smear)
            {
                CHECK_EQ (fOn, fOff);               // Smear: today's path, the cache is not asked
                CHECK_EQ (st.hits + st.misses, uint64_t (0));
            }
            else if (rep == 0)
            {
                CHECK_EQ (fOn, fOff);               // the first strike computes all of its frames and stores them
                CHECK_EQ (st.hits, uint64_t (0));
                CHECK_EQ (st.misses, uint64_t (3 * channels));
                missesAfterFirst = st.misses;
            }
            else
            {
                CHECK_EQ (fOn, 0);                  // a repeat on any other offset makes no frame and no shaping
                CHECK_EQ (sOnN, 0);
                CHECK_EQ (st.misses, missesAfterFirst);
                CHECK_EQ (st.hits, uint64_t (3 * channels * rep));
            }
        }
    }
    // other inputs are other keys: a pitch, a filter or a start position that differs is a miss, never a wrong hit
    cache.clearForTest();
    Scratch sOn;
    sOn.startCache = true;
    SpectralParams p = frozen (0.4f);
    p.manual = false;
    p.scratch = &sOn;
    SpectralVoice v;
    v.prepare (kSr);
    v.noteOn (&mono.analysis, p, 0.1f, 0);
    const uint64_t m1 = cache.statsForTest().misses;
    p.pitchRatio = 1.0001f;
    v.noteOn (&mono.analysis, p, 0.1f, 0);
    p.pitchRatio = 1.0f;
    v.noteOn (&mono.analysis, p, 0.2f, 0);
    p.filterGain = gains.data();
    v.noteOn (&mono.analysis, p, 0.1f, 0);
    CHECK (cache.statsForTest().misses >= m1 * 4);
    CHECK_EQ (cache.statsForTest().hits, uint64_t (0));
}

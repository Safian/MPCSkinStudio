// SynthyBoy - measured output filter for imported wavetable oscillators.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

#include "../dsp/classic_sample_read.h"
#include "../dsp/util.h"

namespace synthyboy::synth::classicwt
{

// The host-rate noise taps use the isolated step fit. The 2x and 4x taps preserve
// its passband phase and additionally reject frequencies that fold when decimated.
// See docs/dsp-knowledge/antialiasing.md.
inline constexpr float kTaps1[] = {
    0.000000000f, -0.001013129f, 0.003992385f, -0.008516380f, 0.013702606f, -0.018059634f,
    0.019684909f, -0.016153949f, 0.005221233f, 0.015062539f, -0.044862657f, 0.082006557f,
    -0.122277542f, 0.159259458f, -0.175551515f, 0.138158830f, 0.004275684f, -0.283393059f,
    0.489441563f, 0.575865128f, 0.153712353f, 0.009444621f, 0.000000000f, 0.000000000f,
};
// The host-rate wavetable taps also fit the measured harmonic magnitudes while
// constraining the onset, upper-band response and DC gain to the step fit.
inline constexpr float kWavetableTaps1[] = {
    0.002155374f, -0.001980637f, 0.002065956f, -0.006135836f, 0.015394469f, -0.021293482f,
    0.019189300f, -0.011788947f, 0.004570727f, 0.010297238f, -0.042090249f, 0.087302081f,
    -0.127269101f, 0.153980146f, -0.166910458f, 0.145025033f, -0.007656195f, -0.293358695f,
    0.495933808f, 0.587690939f, 0.152593222f, 0.000006724f, -0.002384494f, 0.004354979f,
};

// The host-rate wavetable taps of a table read to the exact harmonic count (OscTick::exactBand): the phase of kWavetableTaps1 (the measured onset), the magnitude 1 at every
// frequency (the reference holds 0.00 dB up to 24 kHz; kWavetableTaps1 falls to -10 dB at 24 kHz).
inline constexpr float kWavetableTapsBand[] = {
    0.001774395f, -0.002044885f, 0.002194202f, -0.002562191f, 0.002747553f, -0.000370923f,
    -0.006581722f, 0.019163180f, -0.038219442f, 0.066800598f, -0.107381177f, 0.158085544f,
    -0.210247595f, 0.250752027f, -0.260295220f, 0.206392125f, -0.022100051f, -0.310031480f,
    0.507400698f, 0.607518446f, 0.127775821f, 0.012993555f, 0.002075089f, -0.005660356f,
};

inline constexpr float kTaps2[] = {
    0.000548476f, 0.000391435f, -0.001317490f, -0.001362645f, 0.002292056f, 0.003354806f,
    -0.002930245f, -0.006379132f, 0.002760789f, 0.010284515f, -0.001344533f, -0.014770234f,
    -0.001679351f, 0.019481091f, 0.006755259f, -0.023790699f, -0.014233291f, 0.026851801f,
    0.024467591f, -0.027196581f, -0.037212965f, 0.023041694f, 0.051430029f, -0.012589456f,
    -0.065389060f, -0.006246196f, 0.076334439f, 0.037192701f, -0.076054672f, -0.081182549f,
    0.049081146f, 0.128611364f, 0.027112363f, -0.139330712f, -0.159857078f, 0.013096924f,
    0.232225803f, 0.336815209f, 0.295273517f, 0.183436574f, 0.084777711f, 0.030233610f,
    0.008010135f, -0.000282299f, -0.002386708f, -0.000663948f, 0.001271671f, 0.001067135f,
};
inline constexpr float kTaps4[] = {
    0.000033449f, 0.000146927f, 0.000207570f, 0.000090135f, -0.000228380f, -0.000603959f,
    -0.000749883f, -0.000419337f, 0.000387260f, 0.001319671f, 0.001789813f, 0.001305098f,
    -0.000155195f, -0.001981362f, -0.003139380f, -0.002730757f, -0.000594375f, 0.002389097f,
    0.004627741f, 0.004625471f, 0.001921901f, -0.002395051f, -0.006091350f, -0.006893906f,
    -0.003836684f, 0.001903391f, 0.007422949f, 0.009491672f, 0.006410889f, -0.000757394f,
    -0.008458032f, -0.012352646f, -0.009734283f, -0.001262646f, 0.008968672f, 0.015390115f,
    0.013981270f, 0.004578089f, -0.008428738f, -0.018218492f, -0.019120823f, -0.009599895f,
    0.006121664f, 0.020122720f, 0.024802047f, 0.016572534f, -0.001252254f, -0.020120573f,
    -0.030370964f, -0.025638435f, -0.007209445f, 0.016694638f, 0.034635357f, 0.036865582f,
    0.021146091f, -0.006385247f, -0.033667038f, -0.047666755f, -0.041029437f, -0.015157195f,
    0.020001127f, 0.050053746f, 0.062093416f, 0.049990135f, 0.017050098f, -0.026192919f,
    -0.064676997f, -0.085027001f, -0.080051430f, -0.048966719f, 0.000713282f, 0.057671184f,
    0.110051710f, 0.148104362f, 0.166871210f, 0.166091181f, 0.149753620f, 0.123307270f,
    0.093521209f, 0.065771577f, 0.043279149f, 0.027298645f, 0.016968719f, 0.010565031f,
    0.006251926f, 0.002970212f, 0.000269581f, -0.001663804f, -0.002495620f, -0.002158843f,
    -0.000978088f, 0.000431563f, 0.001451732f, 0.001774688f, 0.001437408f, 0.000765738f,
};

using classicread::kReadKernel;
using classicread::kHalfbandState;
using classicread::halfbandSample;

// Reference A4 measured from the phase slope of held notes at two sample rates.
inline constexpr double kReferenceA4 = 440.003102476;
inline double cyclesPerSample (double hz, double sampleRate) noexcept
{
    // The sample interval has float precision, while pitch and phase have more.
    return hz * static_cast<float> (1.0 / sampleRate);
}

// The octave table occupies evenly spaced samples of the shared full-size FFT cycle.
inline float readOctaveTable (const float* cycle, unsigned fullSize, unsigned size, uint32_t turn) noexcept
{
    const uint64_t position = static_cast<uint64_t> (turn) * size;
    const unsigned cell = static_cast<unsigned> (position >> 32);
    const uint32_t frac = static_cast<uint32_t> (position);
    const auto& weights = kReadKernel.phase[frac >> 27];
    const float u = static_cast<float> (frac & 0x7ffffffu) * (1.0f / 134217728.0f);
    const unsigned stride = fullSize / size;
    unsigned index = (cell - 7u) * stride;
    float sum = 0.0f;
    for (const auto& w : weights)
    {
        sum += cycle[index & (fullSize - 1)] * (((w.c3 * u + w.c2) * u + w.c1) * u + w.c0);
        index += stride;
    }
    return sum;
}

template <unsigned N>
inline float filter (const float* input, const float (&taps)[N]) noexcept
{
    float sum = 0.0f;
    for (unsigned i = 0; i < N; ++i)
        sum += input[i] * taps[i];
    return sum;
}

inline constexpr int kPlainHistory = sizeof (kTaps1) / sizeof (float) - 1;

inline void filterPlain (float* samples, int length, float* history, const float (&taps)[kPlainHistory + 1] = kTaps1) noexcept
{
    float window[kPlainHistory + kControlPeriod];
    std::copy_n (history, kPlainHistory, window);
    std::copy_n (samples, length, window + kPlainHistory);
    for (int i = 0; i < length; ++i)
        samples[i] = filter (window + i, taps);
    std::copy_n (window + length, kPlainHistory, history);
}

} // namespace synthyboy::synth::classicwt

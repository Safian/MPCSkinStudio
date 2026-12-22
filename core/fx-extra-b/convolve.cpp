// SynthyBoy - core/fx-extra-b: classic wavetable synth FX 'Convolve' implementation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "convolve.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__ARM_NEON) && !defined(SB_NO_NEON)
 #include <arm_neon.h>
 #define SB_CONVOLVE_NEON 1
#else
 #define SB_CONVOLVE_NEON 0
#endif

namespace synthyboy::fx
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

inline float sanitize (float v) noexcept
{
    constexpr float kTiny = 1.0e-15f;
    uint32_t u, tiny;
    std::memcpy (&u, &v, 4);
    std::memcpy (&tiny, &kTiny, 4);
    return ((u & 0x7fffffffu) - tiny < 0x7f800000u - tiny) ? v : 0.0f;
}

inline void accumulateComplexSoA (const float* xRe, const float* xIm,
                                  const float* hRe, const float* hIm,
                                  float* sumRe, float* sumIm, int stride) noexcept
{
#if SB_CONVOLVE_NEON
    for (int k = 0; k < stride; k += 4)
    {
        const float32x4_t xr = vld1q_f32 (xRe + k);
        const float32x4_t xi = vld1q_f32 (xIm + k);
        const float32x4_t hr = vld1q_f32 (hRe + k);
        const float32x4_t hi = vld1q_f32 (hIm + k);
        float32x4_t sr = vld1q_f32 (sumRe + k);
        float32x4_t si = vld1q_f32 (sumIm + k);
        sr = vmlaq_f32 (sr, xr, hr);
        sr = vmlsq_f32 (sr, xi, hi);
        si = vmlaq_f32 (si, xr, hi);
        si = vmlaq_f32 (si, xi, hr);
        vst1q_f32 (sumRe + k, sr);
        vst1q_f32 (sumIm + k, si);
    }
#else
    for (int k = 0; k < stride; ++k)
    {
        const float xr = xRe[k], xi = xIm[k], hr = hRe[k], hi = hIm[k];
        sumRe[k] += xr * hr - xi * hi;
        sumIm[k] += xr * hi + xi * hr;
    }
#endif
}

inline float dotProduct (const float* a, const float* b, int count) noexcept
{
    int k = 0;
    float acc = 0.0f;
#if SB_CONVOLVE_NEON
    float32x4_t vsum = vdupq_n_f32 (0.0f);
    for (; k + 4 <= count; k += 4)
        vsum = vmlaq_f32 (vsum, vld1q_f32 (a + k), vld1q_f32 (b + k));
    const float32x2_t pair = vadd_f32 (vget_low_f32 (vsum), vget_high_f32 (vsum));
    acc = vget_lane_f32 (vpadd_f32 (pair, pair), 0);
#endif
    for (; k < count; ++k)
        acc += a[k] * b[k];
    return acc;
}

/** Linear interpolation resampler of the source law (measured: the impulse extracted from the source convolution equals this resampling of the library file, not a windowed sinc one, to 0.05 dB over 25
    files and every Size): output sample i takes the input at (i - delay) * ratio, `delay` shifts the result later by that many output samples, outside the input the impulse is zero. */
void resampleLinear (const float* in, int inFrames, float* out, int outFrames, double ratio, double delay)
{
    if (in == nullptr || out == nullptr || inFrames <= 0 || outFrames <= 0)
        return;
    const auto at = [&] (int k) { return (k >= 0 && k < inFrames) ? static_cast<double> (in[k]) : 0.0; };
    for (int i = 0; i < outFrames; ++i)
    {
        const double p = (static_cast<double> (i) - delay) * ratio;
        const int k = static_cast<int> (std::floor (p));
        const double f = p - static_cast<double> (k);
        out[i] = static_cast<float> (at (k) * (1.0 - f) + at (k + 1) * f);
    }
}

/** 8-tap windowed-sinc resampler for high quality IR rate conversion and time stretching. */
void resampleSignal (const float* in, int inFrames, float* out, int outFrames, double ratio)
{
    if (in == nullptr || out == nullptr || inFrames <= 0 || outFrames <= 0)
        return;

    if (std::abs (ratio - 1.0) < 1.0e-9 && inFrames == outFrames)
    {
        std::copy (in, in + inFrames, out);
        return;
    }

    constexpr int taps = 8;
    const double cutoff = std::min (1.0, 1.0 / std::max (ratio, 0.01)) * 0.45;

    for (int i = 0; i < outFrames; ++i)
    {
        const double srcPos = static_cast<double> (i) * ratio;
        const int center = static_cast<int> (std::floor (srcPos));
        double val = 0.0;
        double weightSum = 0.0;

        for (int k = center - taps; k <= center + taps; ++k)
        {
            if (k >= 0 && k < inFrames)
            {
                const double delta = srcPos - static_cast<double> (k);
                double w = 1.0;
                if (std::abs (delta) > 1e-7)
                {
                    const double x = kPi * delta;
                    const double sinc = std::sin (x * 2.0 * cutoff) / x;
                    const double win = 0.5 + 0.5 * std::cos (kPi * delta / static_cast<double> (taps + 1));
                    w = sinc * win;
                }
                val += static_cast<double> (in[k]) * w;
                weightSum += w;
            }
        }
        out[i] = static_cast<float> (weightSum > 1e-7 ? val : 0.0);
    }
}
} // namespace

void Convolve::StageState::clear()
{
    blockSize = 0;
    fftSize = 0;
    binStride = 0;
    numPartitions = 0;
    fdlHead = 0;
    specReL.clear();
    specImL.clear();
    specReR.clear();
    specImR.clear();
    fdlReL.clear();
    fdlImL.clear();
    fdlReR.clear();
    fdlImR.clear();
    overlapL.clear();
    overlapR.clear();
    for (int i = 0; i < 2; ++i)
    {
        inBufL[i].clear();
        inBufR[i].clear();
        outBufL[i].clear();
        outBufR[i].clear();
    }
    accumReL.clear();
    accumImL.clear();
    accumReR.clear();
    accumImR.clear();
}

void Convolve::StageState::resetState() noexcept
{
    std::fill (fdlReL.begin(), fdlReL.end(), 0.0f);
    std::fill (fdlImL.begin(), fdlImL.end(), 0.0f);
    std::fill (fdlReR.begin(), fdlReR.end(), 0.0f);
    std::fill (fdlImR.begin(), fdlImR.end(), 0.0f);
    std::fill (overlapL.begin(), overlapL.end(), 0.0f);
    std::fill (overlapR.begin(), overlapR.end(), 0.0f);
    for (int i = 0; i < 2; ++i)
    {
        std::fill (inBufL[i].begin(), inBufL[i].end(), 0.0f);
        std::fill (inBufR[i].begin(), inBufR[i].end(), 0.0f);
        std::fill (outBufL[i].begin(), outBufL[i].end(), 0.0f);
        std::fill (outBufR[i].begin(), outBufR[i].end(), 0.0f);
    }
    std::fill (accumReL.begin(), accumReL.end(), 0.0f);
    std::fill (accumImL.begin(), accumImL.end(), 0.0f);
    std::fill (accumReR.begin(), accumReR.end(), 0.0f);
    std::fill (accumImR.begin(), accumImR.end(), 0.0f);
    fdlHead = 0;
}

size_t Convolve::StageState::bytes() const noexcept
{
    const size_t floats = specReL.size() + specImL.size() + specReR.size() + specImR.size()
                        + fdlReL.size() + fdlImL.size() + fdlReR.size() + fdlImR.size()
                        + overlapL.size() + overlapR.size()
                        + inBufL[0].size() + inBufL[1].size() + inBufR[0].size() + inBufR[1].size()
                        + outBufL[0].size() + outBufL[1].size() + outBufR[0].size() + outBufR[1].size()
                        + accumReL.size() + accumImL.size() + accumReR.size() + accumImR.size();
    return floats * sizeof (float);
}

Convolve::Convolve()
{
    // Default to a unit impulse so processing without loadIr() acts as identity
    m_rawIr = { 1.0f };
    m_rawFrames = 1;
    m_rawChannels = 1;
    m_rawIrRate = 48000.0;

    prepare (48000.0, 512);
}

void Convolve::prepare (double sampleRate, int maxBlock)
{
    m_sampleRate = std::clamp (sampleRate, 22050.0, 192000.0);
    m_maxBlock = std::clamp (maxBlock, 1, 4096);

    m_realFft[0].init (kFftSize);
    m_scratchTime.assign (static_cast<size_t> (kFftSize), 0.0f);

    // Pre-allocate all real-time state buffers once so reset() never allocates
    m_headHistoryL.assign (static_cast<size_t> (kPartitionSize * 2), 0.0f);
    m_headHistoryR.assign (static_cast<size_t> (kPartitionSize * 2), 0.0f);
    m_blockInL.assign (static_cast<size_t> (kPartitionSize), 0.0f);
    m_blockInR.assign (static_cast<size_t> (kPartitionSize), 0.0f);
    m_currentTailBlockL.assign (static_cast<size_t> (kPartitionSize), 0.0f);
    m_currentTailBlockR.assign (static_cast<size_t> (kPartitionSize), 0.0f);

    // Pre-delay buffer (up to 2.5 seconds)
    m_preDelayCapacity = static_cast<int> (std::ceil (2.5 * m_sampleRate));
    m_preDelayBufL.assign (static_cast<size_t> (m_preDelayCapacity), 0.0f);
    m_preDelayBufR.assign (static_cast<size_t> (m_preDelayCapacity), 0.0f);
    m_preDelayWritePos = 0;

    m_tiltAlpha = static_cast<float> (1.0 - std::exp (-kTwoPi * 1000.0 / m_sampleRate));
    m_toneCacheValid = false;

    rebuildPartitions();
    reset();
}

void Convolve::reset() noexcept
{
    std::fill (m_headHistoryL.begin(), m_headHistoryL.end(), 0.0f);
    std::fill (m_headHistoryR.begin(), m_headHistoryR.end(), 0.0f);
    m_headHistPos = 0;

    std::fill (m_blockInL.begin(), m_blockInL.end(), 0.0f);
    std::fill (m_blockInR.begin(), m_blockInR.end(), 0.0f);
    m_blockPos = 0;
    m_tick = 0;

    std::fill (m_currentTailBlockL.begin(), m_currentTailBlockL.end(), 0.0f);
    std::fill (m_currentTailBlockR.begin(), m_currentTailBlockR.end(), 0.0f);

    for (auto& st : m_stages)
        st.resetState();

    std::fill (m_preDelayBufL.begin(), m_preDelayBufL.end(), 0.0f);
    std::fill (m_preDelayBufR.begin(), m_preDelayBufR.end(), 0.0f);
    m_preDelayWritePos = 0;

    m_toneStateL = 0.0f;
    m_toneStateR = 0.0f;

    m_hasProcessed = false;
    m_lastWetL = 0.0f;
    m_lastWetR = 0.0f;
    m_xfadeFromL = 0.0f;
    m_xfadeFromR = 0.0f;
    m_xfadeRemaining = 0;
}

size_t Convolve::memoryBytes() const noexcept
{
    size_t total = (m_rawIr.size() + m_headRevL.size() + m_headRevR.size()
                    + m_headHistoryL.size() + m_headHistoryR.size()
                    + m_blockInL.size() + m_blockInR.size()
                    + m_currentTailBlockL.size() + m_currentTailBlockR.size()
                    + m_scratchTime.size() + m_preDelayBufL.size() + m_preDelayBufR.size()) * sizeof (float);
    for (const auto& st : m_stages)
        total += st.bytes();
    return total;
}

bool Convolve::loadIr (const float* data, int frames, int channels, double irRate)
{
    if (data == nullptr || frames <= 0 || (channels != 1 && channels != 2) || irRate <= 0.0)
        return false;

    const int clampedFrames = std::min (frames, kMaxIrFrames);
    const size_t totalSamples = static_cast<size_t> (clampedFrames * channels);

    m_rawIr.assign (data, data + totalSamples);
    m_rawFrames = clampedFrames;
    m_rawChannels = channels;
    m_rawIrRate = irRate;

    const bool shouldCrossfade = m_hasProcessed;
    const float prevWetL = m_lastWetL;
    const float prevWetR = m_lastWetR;

    rebuildPartitions();
    reset();

    if (shouldCrossfade)
    {
        m_xfadeFromL = prevWetL;
        m_xfadeFromR = prevWetR;
        m_xfadeRemaining = kIrCrossfadeSamples;
    }
    return true;
}

int Convolve::shapedIr (const float* data, int frames, int channels, double irRate, std::vector<float>& irL, std::vector<float>& irR)
{
    if (data == nullptr || frames <= 0 || (channels != 1 && channels != 2) || irRate <= 0.0)
        return 0;
    const int clampedFrames = std::min (frames, kMaxIrFrames);
    m_rawIr.assign (data, data + static_cast<size_t> (clampedFrames * channels));
    m_rawFrames = clampedFrames;
    m_rawChannels = channels;
    m_rawIrRate = irRate;
    return shapeIr (irL, irR);
}

void Convolve::convertToMinimumPhase (std::vector<float>& ir, const Radix2FFT& fft)
{
    const int N = fft.size();
    if (N <= 0 || ir.empty())
        return;

    std::vector<Complex> buf (static_cast<size_t> (N));
    fft.forwardReal (ir.data(), static_cast<int> (ir.size()), buf.data());

    // Cepstrum: ln(|H(k)|)
    for (int k = 0; k < N; ++k)
    {
        const float mag = std::max (buf[static_cast<size_t> (k)].abs(), 1.0e-12f);
        buf[static_cast<size_t> (k)] = Complex (std::log (mag), 0.0f);
    }

    fft.ifft (buf.data());

    // Minimum phase cepstrum windowing
    // c_min[0] = c[0], c_min[k] = 2*c[k] for 1 <= k < N/2, c_min[N/2] = c[N/2], rest 0
    buf[0].i = 0.0f;
    for (int k = 1; k < N / 2; ++k)
    {
        buf[static_cast<size_t> (k)].r *= 2.0f;
        buf[static_cast<size_t> (k)].i = 0.0f;
    }
    buf[static_cast<size_t> (N / 2)].i = 0.0f;
    for (int k = N / 2 + 1; k < N; ++k)
        buf[static_cast<size_t> (k)] = Complex (0.0f, 0.0f);

    fft.fft (buf.data());

    // Complex exponential: exp(C_min(k))
    for (int k = 0; k < N; ++k)
    {
        const float mag = std::exp (buf[static_cast<size_t> (k)].r);
        const float phase = buf[static_cast<size_t> (k)].i;
        buf[static_cast<size_t> (k)] = Complex (mag * std::cos (phase), mag * std::sin (phase));
    }

    fft.ifft (buf.data());

    for (size_t i = 0; i < ir.size() && i < static_cast<size_t> (N); ++i)
        ir[i] = buf[i].r;
}

namespace
{
/** The damping of classic wavetable synth (measured with an impulse of exponentially decaying noise: the wet signal at times 0.4 .. 4 s for the knob 0 .. 100 %, bands 300 Hz .. 17 kHz, fitted with three equal
    one pole low passes): the corner (log10 Hz) by knob and time. Below 50 % the corner stays above 20 kHz for the first seconds (the effect starts around 30 %). */
double dampLogCorner (double knob, double t) noexcept
{
    static const double kD[] = { 0.0, 30.0, 50.0, 60.0, 70.0, 80.0, 90.0, 100.0 };
    static const double kT[] = { 0.4, 1.0, 2.0, 3.0, 4.0 };
    static const double kL[8][5] = {
        { 9.0, 9.0, 9.0, 9.0, 9.0 },                       // 0 %: no damping
        { 6.5, 5.96, 5.38, 5.05, 4.81 },
        { 6.16, 5.41, 4.865, 4.60, 4.417 },
        { 5.94, 5.19, 4.68, 4.44, 4.277 },
        { 5.72, 4.98, 4.52, 4.30, 4.148 },
        { 5.49, 4.78, 4.365, 4.16, 4.01 },
        { 5.21, 4.56, 4.19, 3.99, 3.83 },
        { 4.69, 4.18, 3.82, 3.55, 3.31 } };
    const double d = std::max (0.0, std::min (100.0, knob));
    int di = 0;
    while (di < 6 && d > kD[di + 1])
        ++di;
    const double fd = (d - kD[di]) / (kD[di + 1] - kD[di]);
    const auto at = [&] (int row)
    {
        if (t <= kT[0])
            return kL[row][0];
        int ti = 0;
        while (ti < 3 && t > kT[ti + 1])
            ++ti;
        const double ft = (t - kT[ti]) / (kT[ti + 1] - kT[ti]);   // beyond 4 s the last slope goes on
        return kL[row][ti] + (kL[row][ti + 1] - kL[row][ti]) * ft;
    };
    return at (di) + (at (di + 1) - at (di)) * fd;
}

/** The level offset that goes with the damping of classic wavetable synth (dB). */
double dampGainDb (double knob) noexcept
{
    static const double kD[] = { 0.0, 25.0, 50.0, 75.0, 90.0, 100.0 };
    static const double kG[] = { 0.0, -0.1, -0.7, -1.1, -1.4, -1.7 };
    const double d = std::max (0.0, std::min (100.0, knob));
    int i = 0;
    while (i < 4 && d > kD[i + 1])
        ++i;
    return kG[i] + (kG[i + 1] - kG[i]) * (d - kD[i]) / (kD[i + 1] - kD[i]);
}
} // namespace

/** Steps 0 .. 6 of the impulse: the stretched, shaped, gain scaled impulse (what the partitions are cut from). */
int Convolve::shapeIr (std::vector<float>& irL, std::vector<float>& irR) const
{
    // 0. The classic wavetable synth law: the impulse is normalised to the peak 1 over both channels of the impulse as it is played (after the Size stretch, on the grid of the host rate; measured:
    //    the peak of the impulse extracted from the source is IR GAIN for 25 library files and every Size, so the level of the wet signal is that of the convolution with the peak normalised
    //    impulse times IR GAIN, whatever the file; the default IR GAIN of classic wavetable synth is -18 dB). The engine runs the effects oversampled: an impulse resampled to twice the rate has twice the
    //    samples, so it is scaled by hostRate / sampleRate to keep the gain. The normalisation itself follows the resampling below.
    float normalise = 1.0f;

    // 1. Resample raw IR to engine sample rate and stretch/contract by params.size
    // the classic wavetable synth law: the impulse of the source starts one sample (of the host) later than the resampled file (measured on the noise response of the source convolution)
    const double irDelay = params.classicLaw ? (params.hostRate > 0.0 ? m_sampleRate / params.hostRate : 1.0) : 0.0;   // one sample of the host
    const float sizeParam = params.classicLaw ? std::clamp (params.size, 0.1f, 10.0f) : std::clamp (params.size, 0.25f, 4.0f);
    const double resampleRatio = (m_rawIrRate / m_sampleRate) / static_cast<double> (sizeParam);
    const int targetFrames = convolveTargetFrames (m_rawFrames, m_rawIrRate, m_sampleRate, params.size, params.classicLaw);

    irL.assign (static_cast<size_t> (targetFrames), 0.0f);
    irR.assign (static_cast<size_t> (targetFrames), 0.0f);

    if (m_rawChannels == 1)
    {
        if (params.classicLaw)
            resampleLinear (m_rawIr.data(), m_rawFrames, irL.data(), targetFrames, resampleRatio, irDelay);
        else
            resampleSignal (m_rawIr.data(), m_rawFrames, irL.data(), targetFrames, resampleRatio);
        irR = irL;
    }
    else
    {
        // De-interleave
        std::vector<float> srcL (static_cast<size_t> (m_rawFrames));
        std::vector<float> srcR (static_cast<size_t> (m_rawFrames));
        for (int i = 0; i < m_rawFrames; ++i)
        {
            srcL[static_cast<size_t> (i)] = m_rawIr[static_cast<size_t> (i * 2)];
            srcR[static_cast<size_t> (i)] = m_rawIr[static_cast<size_t> (i * 2 + 1)];
        }
        if (params.classicLaw)
        {
            resampleLinear (srcL.data(), m_rawFrames, irL.data(), targetFrames, resampleRatio, irDelay);
            resampleLinear (srcR.data(), m_rawFrames, irR.data(), targetFrames, resampleRatio, irDelay);
        }
        else
        {
            resampleSignal (srcL.data(), m_rawFrames, irL.data(), targetFrames, resampleRatio);
            resampleSignal (srcR.data(), m_rawFrames, irR.data(), targetFrames, resampleRatio);
        }
    }

    if (params.classicLaw)
    {
        const int stride = params.hostRate > 0.0 ? std::max (1, static_cast<int> (std::lround (m_sampleRate / params.hostRate))) : 1;
        float peak = 0.0f;
        for (int i = 0; i < targetFrames; i += stride)
            peak = std::max ({ peak, std::fabs (irL[static_cast<size_t> (i)]), std::fabs (irR[static_cast<size_t> (i)]) });
        if (peak > 1.0e-9f)
            normalise = 1.0f / peak;
        if (params.hostRate > 0.0)
            normalise *= static_cast<float> (params.hostRate / m_sampleRate);
    }

    // 2. Attack fade-in (the classic wavetable synth law: an amplitude ramp (t / attack) ^ 0.6, measured)
    if (params.attack > 0.0f && params.classicLaw)
    {
        const int attFrames = std::min (targetFrames, static_cast<int> (std::round (params.attack * m_sampleRate)));
        for (int i = 0; i < attFrames; ++i)
        {
            const float ramp = std::pow (static_cast<float> (i) / static_cast<float> (attFrames), 0.6f);
            irL[static_cast<size_t> (i)] *= ramp;
            irR[static_cast<size_t> (i)] *= ramp;
        }
    }
    else if (params.attack > 0.0f)
    {
        const int attFrames = std::min (targetFrames, static_cast<int> (std::round (params.attack * m_sampleRate)));
        for (int i = 0; i < attFrames; ++i)
        {
            const float ramp = 0.5f * (1.0f - std::cos (static_cast<float> (kPi * i / attFrames)));
            irL[static_cast<size_t> (i)] *= ramp;
            irR[static_cast<size_t> (i)] *= ramp;
        }
    }

    // 3. Decay shortening (the classic wavetable synth law: exp (-6.9078 t / T60) with the T60 = decay, measured on classic wavetable synth; ours: -26 dB after `decay` seconds)
    if (params.decay > 0.0f)
    {
        const double decaySec = std::max (params.classicLaw ? 0.0005 : 0.001, static_cast<double> (params.decay));
        const double decayFactor = (params.classicLaw ? 6.907755278982137 : 3.0) / (decaySec * m_sampleRate);
        const double step = std::exp (-decayFactor);
        double envD = 1.0;
        for (int i = 0; i < targetFrames; ++i)
        {
            if ((i & 4095) == 0)
                envD = std::exp (-decayFactor * static_cast<double> (i));
            const float env = static_cast<float> (envD);
            irL[static_cast<size_t> (i)] *= env;
            irR[static_cast<size_t> (i)] *= env;
            envD *= step;
        }
    }

    // 4. Damp (high frequency damping across time; the classic wavetable synth law: three one pole low passes whose corner falls with the time of the impulse, measured)
    if (params.damp > 0.0f && params.classicLaw)
    {
        const double knob = static_cast<double> (std::clamp (params.damp, 0.0f, 1.0f)) * 100.0;
        const float gain = static_cast<float> (std::pow (10.0, dampGainDb (knob) / 20.0));
        float sL[3] = { 0.0f, 0.0f, 0.0f }, sR[3] = { 0.0f, 0.0f, 0.0f };
        float alpha = 1.0f;
        for (int i = 0; i < targetFrames; ++i)
        {
            if ((i & 255) == 0)
            {
                const double fc = std::min (std::pow (10.0, dampLogCorner (knob, static_cast<double> (i) / m_sampleRate)), 0.45 * m_sampleRate);
                alpha = static_cast<float> (1.0 - std::exp (-kTwoPi * fc / m_sampleRate));
            }
            float xL = irL[static_cast<size_t> (i)], xR = irR[static_cast<size_t> (i)];
            for (int k = 0; k < 3; ++k)
            {
                sL[k] += alpha * (xL - sL[k]);
                sR[k] += alpha * (xR - sR[k]);
                xL = sL[k];
                xR = sR[k];
            }
            irL[static_cast<size_t> (i)] = xL * gain;
            irR[static_cast<size_t> (i)] = xR * gain;
        }
    }
    else if (params.damp > 0.0f)
    {
        const float dampAmount = std::clamp (params.damp, 0.0f, 1.0f);
        float stateL = 0.0f;
        float stateR = 0.0f;
        for (int i = 0; i < targetFrames; ++i)
        {
            const float progress = static_cast<float> (i) / static_cast<float> (targetFrames);
            const float alpha = std::clamp (1.0f - dampAmount * progress * 0.95f, 0.05f, 1.0f);
            stateL += alpha * (irL[static_cast<size_t> (i)] - stateL);
            stateR += alpha * (irR[static_cast<size_t> (i)] - stateR);
            irL[static_cast<size_t> (i)] = stateL;
            irR[static_cast<size_t> (i)] = stateR;
        }
    }

    // 5. Minimum Phase conversion (phi MIN)
    if (params.minimumPhase)
    {
        // Find next power of 2 >= targetFrames
        int minFftSize = 256;
        if (params.classicLaw)
        {
            while (minFftSize < 2 * targetFrames && minFftSize < (1 << 21))   // the whole impulse and room for the cepstrum (no time aliasing)
                minFftSize <<= 1;
        }
        else
            while (minFftSize < targetFrames && minFftSize < 65536)
                minFftSize <<= 1;
        Radix2FFT minFft (minFftSize);
        convertToMinimumPhase (irL, minFft);
        convertToMinimumPhase (irR, minFft);
        if (params.classicLaw)
        {
            // classic wavetable synth normalises the impulse after the minimum phase conversion (measured: the level of the wet signal falls by the ratio of the peaks, 0 .. 17 dB)
            float peak = 0.0f;
            for (int i = 0; i < targetFrames; ++i)
                peak = std::max ({ peak, std::fabs (irL[static_cast<size_t> (i)]), std::fabs (irR[static_cast<size_t> (i)]) });
            if (peak > 1.0e-9f)
                normalise = (params.hostRate > 0.0 ? static_cast<float> (params.hostRate / m_sampleRate) : 1.0f) / peak;
        }
    }

    // 6. IR Gain
    const float irGainFactor = std::pow (10.0f, std::clamp (params.irGain, -40.0f, 24.0f) / 20.0f) * normalise;
    for (int i = 0; i < targetFrames; ++i)
    {
        irL[static_cast<size_t> (i)] *= irGainFactor;
        irR[static_cast<size_t> (i)] *= irGainFactor;
    }

    return targetFrames;
}

void Convolve::rebuildPartitions()
{
    m_headRevL.assign (static_cast<size_t> (kPartitionSize), 0.0f);
    m_headRevR.assign (static_cast<size_t> (kPartitionSize), 0.0f);

    if (m_rawIr.empty() || m_rawFrames <= 0)
    {
        m_headRevL[static_cast<size_t> (kPartitionSize - 1)] = 1.0f;
        m_headRevR[static_cast<size_t> (kPartitionSize - 1)] = 1.0f;
        m_headStart = (kPartitionSize - 1) & ~3;
        m_plan = {};
        m_hasTail = false;
        for (auto& st : m_stages)
            st.clear();
        return;
    }

    std::vector<float> irL, irR;
    const int targetFrames = shapeIr (irL, irR);

    // 7. Partition into Head (first kPartitionSize samples, stored time-reversed) and non-uniform Tail stages
    const int headCopy = std::min (targetFrames, kPartitionSize);
    int headLen = 0;
    for (int k = 0; k < headCopy; ++k)
    {
        const float vL = irL[static_cast<size_t> (k)];
        const float vR = irR[static_cast<size_t> (k)];
        m_headRevL[static_cast<size_t> (kPartitionSize - 1 - k)] = vL;
        m_headRevR[static_cast<size_t> (kPartitionSize - 1 - k)] = vR;
        if (vL != 0.0f || vR != 0.0f)
            headLen = k + 1;
    }
    m_headStart = headLen > 0 ? ((kPartitionSize - headLen) & ~3) : kPartitionSize;

    m_plan = planFor (targetFrames);
    m_hasTail = (m_plan.n[0] > 0 || m_plan.n[1] > 0 || m_plan.n[2] > 0);
    int maxFftSize = kFftSize;

    for (int s = 0; s < 3; ++s)
    {
        StageState& st = m_stages[s];
        const int numP = m_plan.n[s];
        if (numP <= 0)
        {
            st.clear();
            continue;
        }

        const ConvStageSpec& spec = kConvStages[s];
        const int fftSize = spec.block * 2;
        const int bins = spec.block + 1;
        const int stride = (bins + 3) & ~3;
        maxFftSize = std::max (maxFftSize, fftSize);

        if (m_realFft[s].size() != fftSize)
            m_realFft[s].init (fftSize);

        st.blockSize = spec.block;
        st.fftSize = fftSize;
        st.binStride = stride;
        st.numPartitions = numP;
        st.fdlHead = 0;

        const size_t totalBins = static_cast<size_t> (numP) * static_cast<size_t> (stride);
        st.specReL.assign (totalBins, 0.0f);
        st.specImL.assign (totalBins, 0.0f);
        st.specReR.assign (totalBins, 0.0f);
        st.specImR.assign (totalBins, 0.0f);

        for (int p = 0; p < numP; ++p)
        {
            const int startFrame = spec.offset + p * spec.block;
            const int count = std::min (spec.block, targetFrames - startFrame);
            const size_t off = static_cast<size_t> (p) * static_cast<size_t> (stride);
            m_realFft[s].forward (irL.data() + startFrame, count, st.specReL.data() + off, st.specImL.data() + off);
            m_realFft[s].forward (irR.data() + startFrame, count, st.specReR.data() + off, st.specImR.data() + off);
        }

        st.fdlReL.assign (totalBins, 0.0f);
        st.fdlImL.assign (totalBins, 0.0f);
        st.fdlReR.assign (totalBins, 0.0f);
        st.fdlImR.assign (totalBins, 0.0f);
        st.overlapL.assign (static_cast<size_t> (spec.block), 0.0f);
        st.overlapR.assign (static_cast<size_t> (spec.block), 0.0f);
        st.accumReL.assign (static_cast<size_t> (stride), 0.0f);
        st.accumImL.assign (static_cast<size_t> (stride), 0.0f);
        st.accumReR.assign (static_cast<size_t> (stride), 0.0f);
        st.accumImR.assign (static_cast<size_t> (stride), 0.0f);

        for (int b = 0; b < 2; ++b)
        {
            if (s > 0)
            {
                st.inBufL[b].assign (static_cast<size_t> (spec.block), 0.0f);
                st.inBufR[b].assign (static_cast<size_t> (spec.block), 0.0f);
                st.outBufL[b].assign (static_cast<size_t> (spec.block), 0.0f);
                st.outBufR[b].assign (static_cast<size_t> (spec.block), 0.0f);
            }
            else
            {
                st.inBufL[b].clear();
                st.inBufR[b].clear();
                st.outBufL[b].clear();
                st.outBufR[b].clear();
            }
        }
    }

    m_scratchTime.assign (static_cast<size_t> (maxFftSize), 0.0f);
}

void Convolve::accumulateStageRange (int stageIdx, int channel, int pStart, int pEnd) noexcept
{
    StageState& st = m_stages[stageIdx];
    const int numP = st.numPartitions;
    const int stride = st.binStride;
    const float* const fdlRe = (channel == 0 ? st.fdlReL : st.fdlReR).data();
    const float* const fdlIm = (channel == 0 ? st.fdlImL : st.fdlImR).data();
    const float* const specRe = (channel == 0 ? st.specReL : st.specReR).data();
    const float* const specIm = (channel == 0 ? st.specImL : st.specImR).data();
    float* const sumRe = (channel == 0 ? st.accumReL : st.accumReR).data();
    float* const sumIm = (channel == 0 ? st.accumImL : st.accumImR).data();

    int histIdx = st.fdlHead - pStart;
    if (histIdx < 0)
        histIdx += numP;

    for (int p = pStart; p < pEnd; ++p)
    {
        const size_t xOff = static_cast<size_t> (histIdx) * static_cast<size_t> (stride);
        const size_t hOff = static_cast<size_t> (p) * static_cast<size_t> (stride);
        accumulateComplexSoA (fdlRe + xOff, fdlIm + xOff, specRe + hOff, specIm + hOff, sumRe, sumIm, stride);
        if (--histIdx < 0)
            histIdx = numP - 1;
    }
}

void Convolve::finishStageChannel (int stageIdx, int channel, float* outBlock) noexcept
{
    StageState& st = m_stages[stageIdx];
    const int B = st.blockSize;
    const float* const sumRe = (channel == 0 ? st.accumReL : st.accumReR).data();
    const float* const sumIm = (channel == 0 ? st.accumImL : st.accumImR).data();
    float* const overlap = (channel == 0 ? st.overlapL : st.overlapR).data();
    float* const timeOut = m_scratchTime.data();

    m_realFft[stageIdx].inverse (sumRe, sumIm, timeOut);
    int k = 0;
#if SB_CONVOLVE_NEON
    for (; k + 4 <= B; k += 4)
        vst1q_f32 (outBlock + k, vaddq_f32 (vld1q_f32 (timeOut + k), vld1q_f32 (overlap + k)));
#endif
    for (; k < B; ++k)
        outBlock[k] = timeOut[k] + overlap[k];
    std::memcpy (overlap, timeOut + B, static_cast<size_t> (B) * sizeof (float));
}

void Convolve::advanceTailTick() noexcept
{
    if (! m_hasTail)
        return;

    const uint64_t t = m_tick;

    // Copy completed 128-sample tick input into active higher-stage collection buffers
    for (int s = 1; s < 3; ++s)
    {
        StageState& st = m_stages[s];
        if (st.numPartitions <= 0)
            continue;
        const int ticks = kConvStages[s].ticks;
        const int shift = (s == 1) ? 3 : 6;
        const int slot = static_cast<int> ((t >> shift) & 1u);
        const size_t off = static_cast<size_t> (t & static_cast<uint64_t> (ticks - 1)) * static_cast<size_t> (kPartitionSize);
        std::memcpy (st.inBufL[slot].data() + off, m_blockInL.data(), static_cast<size_t> (kPartitionSize) * sizeof (float));
        std::memcpy (st.inBufR[slot].data() + off, m_blockInR.data(), static_cast<size_t> (kPartitionSize) * sizeof (float));
    }

    // Stage 0 (B=128, ticks=1, offset=128): synchronous per-tick convolution
    {
        StageState& st0 = m_stages[0];
        if (st0.numPartitions > 0)
        {
            const size_t headOff = static_cast<size_t> (st0.fdlHead) * static_cast<size_t> (st0.binStride);
            m_realFft[0].forward (m_blockInL.data(), kPartitionSize, st0.fdlReL.data() + headOff, st0.fdlImL.data() + headOff);
            std::fill (st0.accumReL.begin(), st0.accumReL.end(), 0.0f);
            std::fill (st0.accumImL.begin(), st0.accumImL.end(), 0.0f);
            accumulateStageRange (0, 0, 0, st0.numPartitions);
            finishStageChannel (0, 0, m_currentTailBlockL.data());

            m_realFft[0].forward (m_blockInR.data(), kPartitionSize, st0.fdlReR.data() + headOff, st0.fdlImR.data() + headOff);
            std::fill (st0.accumReR.begin(), st0.accumReR.end(), 0.0f);
            std::fill (st0.accumImR.begin(), st0.accumImR.end(), 0.0f);
            accumulateStageRange (0, 1, 0, st0.numPartitions);
            finishStageChannel (0, 1, m_currentTailBlockR.data());

            if (++st0.fdlHead == st0.numPartitions)
                st0.fdlHead = 0;
        }
        else
        {
            std::fill (m_currentTailBlockL.begin(), m_currentTailBlockL.end(), 0.0f);
            std::fill (m_currentTailBlockR.begin(), m_currentTailBlockR.end(), 0.0f);
        }
    }

    // Stage 1 (B=1024, ticks=8, stagger=4, offset=3072): FFT on r=0, MACs spread across r=1..6, IFFT on r=7
    {
        StageState& st1 = m_stages[1];
        if (st1.numPartitions > 0 && t >= 12u)
        {
            const uint64_t shifted = t - 4u;
            const int r = static_cast<int> (shifted & 7u);
            const int inSlot = static_cast<int> (((shifted >> 3) - 1u) & 1u);
            const int outSlot = inSlot ^ 1;
            const int numP = st1.numPartitions;
            if (r == 0)
            {
                const size_t headOff = static_cast<size_t> (st1.fdlHead) * static_cast<size_t> (st1.binStride);
                m_realFft[1].forward (st1.inBufL[inSlot].data(), st1.blockSize, st1.fdlReL.data() + headOff, st1.fdlImL.data() + headOff);
                m_realFft[1].forward (st1.inBufR[inSlot].data(), st1.blockSize, st1.fdlReR.data() + headOff, st1.fdlImR.data() + headOff);
            }
            else if (r <= 6)
            {
                if (r == 1)
                {
                    std::fill (st1.accumReL.begin(), st1.accumReL.end(), 0.0f);
                    std::fill (st1.accumImL.begin(), st1.accumImL.end(), 0.0f);
                    std::fill (st1.accumReR.begin(), st1.accumReR.end(), 0.0f);
                    std::fill (st1.accumImR.begin(), st1.accumImR.end(), 0.0f);
                }
                const int idx = r - 1;
                const int pStart = (idx * numP) / 6;
                const int pEnd = ((idx + 1) * numP) / 6;
                if (pStart < pEnd)
                {
                    accumulateStageRange (1, 0, pStart, pEnd);
                    accumulateStageRange (1, 1, pStart, pEnd);
                }
            }
            else
            {
                finishStageChannel (1, 0, st1.outBufL[outSlot].data());
                finishStageChannel (1, 1, st1.outBufR[outSlot].data());
                if (++st1.fdlHead == numP)
                    st1.fdlHead = 0;
            }
        }
    }

    // Stage 2 (B=8192, ticks=64, stagger=1, offset=24576): split L/R transforms onto separate ticks so at most one 16384-pt FFT runs per tick
    {
        StageState& st2 = m_stages[2];
        if (st2.numPartitions > 0 && t >= 65u)
        {
            const uint64_t shifted = t - 1u;
            const int r = static_cast<int> (shifted & 63u);
            const int inSlot = static_cast<int> (((shifted >> 6) - 1u) & 1u);
            const int outSlot = inSlot ^ 1;
            const int numP = st2.numPartitions;
            if (r == 0)
            {
                const size_t headOff = static_cast<size_t> (st2.fdlHead) * static_cast<size_t> (st2.binStride);
                m_realFft[2].forward (st2.inBufL[inSlot].data(), st2.blockSize, st2.fdlReL.data() + headOff, st2.fdlImL.data() + headOff);
            }
            else if (r == 1)
            {
                const size_t headOff = static_cast<size_t> (st2.fdlHead) * static_cast<size_t> (st2.binStride);
                m_realFft[2].forward (st2.inBufR[inSlot].data(), st2.blockSize, st2.fdlReR.data() + headOff, st2.fdlImR.data() + headOff);
            }
            else if (r <= 61)
            {
                if (r == 2)
                {
                    std::fill (st2.accumReL.begin(), st2.accumReL.end(), 0.0f);
                    std::fill (st2.accumImL.begin(), st2.accumImL.end(), 0.0f);
                    std::fill (st2.accumReR.begin(), st2.accumReR.end(), 0.0f);
                    std::fill (st2.accumImR.begin(), st2.accumImR.end(), 0.0f);
                }
                const int idx = r - 2;
                const int pStart = (idx * numP) / 60;
                const int pEnd = ((idx + 1) * numP) / 60;
                if (pStart < pEnd)
                {
                    accumulateStageRange (2, 0, pStart, pEnd);
                    accumulateStageRange (2, 1, pStart, pEnd);
                }
            }
            else if (r == 62)
                finishStageChannel (2, 0, st2.outBufL[outSlot].data());
            else
            {
                finishStageChannel (2, 1, st2.outBufR[outSlot].data());
                if (++st2.fdlHead == numP)
                    st2.fdlHead = 0;
            }
        }
    }

    // Fold Stage 1 & Stage 2 128-sample slices for the upcoming tick into m_currentTailBlockL/R
    const uint64_t tNext = ++m_tick;
    float* const dstL = m_currentTailBlockL.data();
    float* const dstR = m_currentTailBlockR.data();
    for (int s = 1; s < 3; ++s)
    {
        const StageState& st = m_stages[s];
        if (st.numPartitions <= 0)
            continue;
        const int ticks = kConvStages[s].ticks;
        const int shift = (s == 1) ? 3 : 6;
        const int slot = static_cast<int> ((tNext >> shift) & 1u);
        const size_t off = static_cast<size_t> (tNext & static_cast<uint64_t> (ticks - 1)) * static_cast<size_t> (kPartitionSize);
        const float* const srcL = st.outBufL[slot].data() + off;
        const float* const srcR = st.outBufR[slot].data() + off;
        int k = 0;
#if SB_CONVOLVE_NEON
        for (; k + 4 <= kPartitionSize; k += 4)
        {
            vst1q_f32 (dstL + k, vaddq_f32 (vld1q_f32 (dstL + k), vld1q_f32 (srcL + k)));
            vst1q_f32 (dstR + k, vaddq_f32 (vld1q_f32 (dstR + k), vld1q_f32 (srcR + k)));
        }
#endif
        for (; k < kPartitionSize; ++k)
        {
            dstL[k] += srcL[k];
            dstR[k] += srcR[k];
        }
    }
}

namespace
{
/** The corner of the TONE filter of classic wavetable synth (measured with an impulse of exponentially decaying noise: first order filters, fitted to the transfer function of the wet signal): TONE < 0 a low pass,
    TONE > 0 a high pass, log10 (Hz) piecewise linear over the knob (-100 .. 100); 0 is off. */
double toneCorner (double toneKnob) noexcept
{
    static const double kKnob[] = { -100.0, -80.0, -70.0, -60.0, -40.0, -20.0, -10.0, 0.0, 20.0, 40.0, 60.0, 80.0, 90.0, 95.0, 100.0 };
    static const double kLog[]  = {   1.497,  2.374,  2.70, 3.019, 3.613, 4.178, 4.471, 5.0, 1.50, 2.305, 2.797, 3.508, 3.846, 4.123, 4.561 };
    const double t = std::max (-100.0, std::min (100.0, toneKnob));
    if (t > 0.0)
    {
        // the high pass starts at 5 Hz (log10 0.7) at the middle of the knob
        if (t < 20.0)
            return std::pow (10.0, 0.7 + (kLog[8] - 0.7) * t / 20.0);
        for (int i = 8; i < 14; ++i)
            if (t <= kKnob[i + 1])
                return std::pow (10.0, kLog[i] + (kLog[i + 1] - kLog[i]) * (t - kKnob[i]) / (kKnob[i + 1] - kKnob[i]));
        return std::pow (10.0, kLog[14]);
    }
    for (int i = 0; i < 7; ++i)
        if (t <= kKnob[i + 1])
            return std::pow (10.0, kLog[i] + (kLog[i + 1] - kLog[i]) * (t - kKnob[i]) / (kKnob[i + 1] - kKnob[i]));
    return std::pow (10.0, kLog[7]);
}
} // namespace

double Convolve::toneCornerHz (double toneKnob) noexcept { return toneCorner (toneKnob); }

void Convolve::process (float* l, float* r, int n) noexcept
{
    if (l == nullptr || r == nullptr || n <= 0)
        return;

    const float mix = std::clamp (params.mix, 0.0f, 1.0f);
    const float omMix = 1.0f - mix;
    const float clampedLevel = std::clamp (params.level, -60.0f, 24.0f);
    const float outGain = (clampedLevel == 0.0f) ? 1.0f : std::pow (10.0f, clampedLevel * 0.05f);
    const bool fullWetUnity = (mix == 1.0f && outGain == 1.0f);

    // Tone tilt / classic wavetable synth LP-HP filter parameters (cached across calls to avoid per-block pow/exp)
    const float tone = std::clamp (params.tone, -1.0f, 1.0f);
    const bool classicLaw = params.classicLaw;
    if (tone != 0.0f && (! m_toneCacheValid || m_cachedTone != tone || m_cachedClassicLaw != classicLaw))
    {
        if (classicLaw)
            m_cachedClassicAlpha = static_cast<float> (1.0 - std::exp (-kTwoPi * std::min (toneCorner (static_cast<double> (tone) * 100.0), 0.45 * m_sampleRate) / m_sampleRate));
        else
        {
            m_cachedLowGain = std::pow (10.0f, -tone * 0.3f);
            m_cachedHighGain = 1.0f / m_cachedLowGain;
        }
        m_cachedTone = tone;
        m_cachedClassicLaw = classicLaw;
        m_toneCacheValid = true;
    }
    const float lowGain = m_cachedLowGain;
    const float highGain = m_cachedHighGain;
    const float tiltAlpha = m_tiltAlpha;
    const float dampAlpha = m_cachedClassicAlpha;

    // Pre-delay in samples
    double preDelaySec = 0.0;
    if (params.bpm && params.tempoBpm > 10.0)
        preDelaySec = params.preDelayBeats * (60.0 / params.tempoBpm);
    else
        preDelaySec = static_cast<double> (params.preDelay);
    preDelaySec = std::clamp (preDelaySec, 0.0, 2.0);
    const int preDelaySamples = static_cast<int> (std::round (preDelaySec * m_sampleRate));
    const int preDelayCap = m_preDelayCapacity;
    const bool hasPreDelay = preDelaySamples > 0 && preDelayCap > 0;

    const int headStart = m_headStart;
    const int headCount = kPartitionSize - headStart;
    const float* const hRevL = m_headRevL.data() + headStart;
    const float* const hRevR = m_headRevR.data() + headStart;
    float* const histL = m_headHistoryL.data();
    float* const histR = m_headHistoryR.data();
    float* const blockInL = m_blockInL.data();
    float* const blockInR = m_blockInR.data();
    const float* const tailL = m_currentTailBlockL.data();
    const float* const tailR = m_currentTailBlockR.data();
    float* const preBufL = hasPreDelay ? m_preDelayBufL.data() : nullptr;
    float* const preBufR = hasPreDelay ? m_preDelayBufR.data() : nullptr;

    int headHistPos = m_headHistPos;
    int blockPos = m_blockPos;
    int preDelayWritePos = m_preDelayWritePos;
    float toneStateL = m_toneStateL;
    float toneStateR = m_toneStateR;
    const bool hasTail = m_hasTail;
    int xfadeRemaining = m_xfadeRemaining;
    const float xfadeFromL = m_xfadeFromL;
    const float xfadeFromR = m_xfadeFromR;
    float lastWetL = m_lastWetL;
    float lastWetR = m_lastWetR;

    for (int i = 0; i < n; ++i)
    {
        const float inL = sanitize (l[i]);
        const float inR = sanitize (r[i]);

        // Push input into duplicate ring buffer for branchless contiguous access
        histL[headHistPos] = inL;
        histL[headHistPos + kPartitionSize] = inL;
        histR[headHistPos] = inR;
        histR[headHistPos + kPartitionSize] = inR;

        // Forward sequential Head FIR convolution (SIMD dot product over non-zero tail of reversed head)
        float headOutL = 0.0f;
        float headOutR = 0.0f;
        if (headCount > 0)
        {
            const float* const pL = histL + (headHistPos + 1 + headStart);
            const float* const pR = histR + (headHistPos + 1 + headStart);
            headOutL = dotProduct (hRevL, pL, headCount);
            headOutR = dotProduct (hRevR, pR, headCount);
        }

        headHistPos = (headHistPos + 1) & (kPartitionSize - 1);

        // Add tail block output (skipped when IR fits inside head partition)
        float wetL = headOutL;
        float wetR = headOutR;
        if (hasTail)
        {
            wetL += tailL[blockPos];
            wetR += tailR[blockPos];

            blockInL[blockPos] = inL;
            blockInR[blockPos] = inR;
            ++blockPos;

            if (blockPos == kPartitionSize)
            {
                advanceTailTick();
                blockPos = 0;
            }
        }

        // Apply Tone (1-pole spectral tilt; the classic wavetable synth law: a 1-pole low / high pass)
        if (tone != 0.0f)
        {
            if (classicLaw)
            {
                toneStateL = sanitize (toneStateL + dampAlpha * (wetL - toneStateL));
                toneStateR = sanitize (toneStateR + dampAlpha * (wetR - toneStateR));
                if (tone < 0.0f)
                {
                    wetL = toneStateL;
                    wetR = toneStateR;
                }
                else
                {
                    wetL -= toneStateL;
                    wetR -= toneStateR;
                }
            }
            else
            {
                toneStateL = sanitize (toneStateL + tiltAlpha * (wetL - toneStateL));
                toneStateR = sanitize (toneStateR + tiltAlpha * (wetR - toneStateR));
                const float highL = wetL - toneStateL;
                const float highR = wetR - toneStateR;
                wetL = toneStateL * lowGain + highL * highGain;
                wetR = toneStateR * lowGain + highR * highGain;
            }
        }

        // Apply Pre-Delay (branchless wrap, no integer division)
        if (hasPreDelay)
        {
            int readPos = preDelayWritePos - preDelaySamples;
            if (readPos < 0) readPos += preDelayCap;
            const float delayedL = preBufL[readPos];
            const float delayedR = preBufR[readPos];
            preBufL[preDelayWritePos] = wetL;
            preBufR[preDelayWritePos] = wetR;
            if (++preDelayWritePos == preDelayCap)
                preDelayWritePos = 0;
            wetL = delayedL;
            wetR = delayedR;
        }

        if (xfadeRemaining > 0)
        {
            const float alpha = 1.0f - static_cast<float> (xfadeRemaining) / static_cast<float> (kIrCrossfadeSamples);
            wetL = xfadeFromL + alpha * (wetL - xfadeFromL);
            wetR = xfadeFromR + alpha * (wetR - xfadeFromR);
            --xfadeRemaining;
        }
        lastWetL = wetL;
        lastWetR = wetR;

        // Wet/Dry mix and output level
        if (fullWetUnity)
        {
            l[i] = sanitize (wetL);
            r[i] = sanitize (wetR);
        }
        else
        {
            l[i] = sanitize ((omMix * inL + mix * wetL) * outGain);
            r[i] = sanitize ((omMix * inR + mix * wetR) * outGain);
        }
    }

    m_headHistPos = headHistPos;
    m_blockPos = blockPos;
    m_preDelayWritePos = preDelayWritePos;
    m_toneStateL = toneStateL;
    m_toneStateR = toneStateR;
    m_xfadeRemaining = xfadeRemaining;
    m_lastWetL = lastWetL;
    m_lastWetR = lastWetR;
    m_hasProcessed = true;
}
} // namespace synthyboy::fx

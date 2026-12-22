// SynthyBoy - core/sample-osc: polyphony-ready, real-time safe sample oscillator voice.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/sampleosc/sample_voice.h"

#include <algorithm>
#include <cmath>

#include "../../engine/dsp/classic_sample_read.h"

#if defined(__ARM_NEON) && ! defined(SB_NO_NEON)
 #include <arm_neon.h>
 #include "../../engine/dsp/neon_cmp.h"
 #define SB_SAMPLE_NEON 1
#else
 #define SB_SAMPLE_NEON 0
#endif

// The block kernel below and the per sample reference (renderFrame) must compute the same bits: no fused multiply-add in either, on any compiler / CPU (AArch64 always has it
// and GCC / clang contract a * b + c by default).
#if defined(__clang__)
 #pragma clang fp contract(off)
#elif defined(__GNUC__)
 #pragma GCC optimize ("fp-contract=off")
#endif

namespace synthyboy
{
namespace sampleosc
{
namespace
{
constexpr double kPi = 3.14159265358979323846;

inline bool pingPongXfadeParams (double dir, double readHead, double lStart, double lEnd, double xLen, double boundLo, double boundHi, double& wrapPos, double& t) noexcept
{
    if (xLen <= 1.0)
        return false;
    if (dir >= 0.0 && readHead >= lEnd - xLen && readHead < lEnd)
    {
        t = (readHead - (lEnd - xLen)) / xLen;
        wrapPos = std::min (boundHi, lEnd + (lEnd - readHead));
        return true;
    }
    if (dir < 0.0 && readHead > lStart && readHead <= lStart + xLen)
    {
        t = (lStart + xLen - readHead) / xLen;
        wrapPos = std::max (boundLo, lStart - (readHead - lStart));
        return true;
    }
    return false;
}

inline float interpolateChannel (const float* buf, int64_t numFrames, double pos, QualityTier tier,
                                const SincTables& tables) noexcept
{
    if (buf == nullptr || numFrames <= 0)
        return 0.0f;

    pos = std::max (0.0, std::min (static_cast<double> (numFrames - 1), pos));
    const auto i = static_cast<int64_t> (std::floor (pos));
    const double frac = pos - static_cast<double> (i);
    const int p = std::max (0, std::min (SincTables::kPhases - 1, static_cast<int> (frac * SincTables::kPhases)));

    if (tier == QualityTier::low)
    {
        const float* c = tables.low + p * SincTables::kLowTaps;
        if (i >= 1 && i + 2 < numFrames)
        {
            return c[0] * buf[i - 1] + c[1] * buf[i] + c[2] * buf[i + 1] + c[3] * buf[i + 2];
        }
        else
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                const int64_t idx = std::max<int64_t> (0, std::min<int64_t> (numFrames - 1, i - 1 + k));
                sum += c[k] * buf[idx];
            }
            return sum;
        }
    }
    else if (tier == QualityTier::medium)
    {
        const float* c = tables.med + p * SincTables::kMedTaps;
        if (i >= 3 && i + 4 < numFrames)
        {
            float sum = 0.0f;
            for (int k = 0; k < 8; ++k)
                sum += c[k] * buf[i - 3 + k];
            return sum;
        }
        else
        {
            float sum = 0.0f;
            for (int k = 0; k < 8; ++k)
            {
                const int64_t idx = std::max<int64_t> (0, std::min<int64_t> (numFrames - 1, i - 3 + k));
                sum += c[k] * buf[idx];
            }
            return sum;
        }
    }
    else // QualityTier::high
    {
        const float* c = tables.high + p * SincTables::kHighTaps;
        if (i >= 7 && i + 8 < numFrames)
        {
            float sum = 0.0f;
            for (int k = 0; k < 16; ++k)
                sum += c[k] * buf[i - 7 + k];
            return sum;
        }
        else
        {
            float sum = 0.0f;
            for (int k = 0; k < 16; ++k)
            {
                const int64_t idx = std::max<int64_t> (0, std::min<int64_t> (numFrames - 1, i - 7 + k));
                sum += c[k] * buf[idx];
            }
            return sum;
        }
    }
}

inline void readSampleStereo (const SampleView& sample, double pos, double stepRatio, QualityTier tier,
                              const SincTables& tables, float& outL, float& outR) noexcept
{
    if (sample.numMipLevels <= 1 || stepRatio <= 1.0)
    {
        outL = interpolateChannel (sample.channelData[0], sample.numFrames, pos, tier, tables);
        outR = (sample.numChannels == 2)
            ? interpolateChannel (sample.channelData[1], sample.numFrames, pos, tier, tables)
            : outL;
        return;
    }

    const double rho = std::log2 (stepRatio);

    if (tier == QualityTier::high)
    {
        const int m0 = std::max (0, std::min (sample.numMipLevels - 1, static_cast<int> (rho)));
        const int m1 = std::min (m0 + 1, sample.numMipLevels - 1);
        const double alpha = std::max (0.0, std::min (1.0, rho - static_cast<double> (m0)));

        const double scale0 = static_cast<double> (1 << m0);
        const double pos0 = pos / scale0;
        const auto& lvl0 = sample.mipLevels[m0];
        const float l0 = interpolateChannel (lvl0.channels[0], lvl0.numFrames, pos0, tier, tables);
        const float r0 = (sample.numChannels == 2)
            ? interpolateChannel (lvl0.channels[1], lvl0.numFrames, pos0, tier, tables)
            : l0;

        if (m1 > m0 && alpha > 0.0)
        {
            const double scale1 = static_cast<double> (1 << m1);
            const double pos1 = pos / scale1;
            const auto& lvl1 = sample.mipLevels[m1];
            const float l1 = interpolateChannel (lvl1.channels[0], lvl1.numFrames, pos1, tier, tables);
            const float r1 = (sample.numChannels == 2)
                ? interpolateChannel (lvl1.channels[1], lvl1.numFrames, pos1, tier, tables)
                : l1;

            outL = static_cast<float> ((1.0 - alpha) * l0 + alpha * l1);
            outR = static_cast<float> ((1.0 - alpha) * r0 + alpha * r1);
        }
        else
        {
            outL = l0;
            outR = r0;
        }
    }
    else
    {
        const int m = std::max (0, std::min (sample.numMipLevels - 1, static_cast<int> (std::ceil (rho))));
        const double scale = static_cast<double> (1 << m);
        const double posM = pos / scale;
        const auto& lvl = sample.mipLevels[m];
        outL = interpolateChannel (lvl.channels[0], lvl.numFrames, posM, tier, tables);
        outR = (sample.numChannels == 2)
            ? interpolateChannel (lvl.channels[1], lvl.numFrames, posM, tier, tables)
            : outL;
    }
}

// Input coordinates are in the original file. Each octave above the internal Nyquist
// selects the next prefiltered sample level, then both tiers use the same fractional read.
inline void readClassicStereo (const SampleView& sample, double pos, double step, float& left, float& right) noexcept
{
    const float* l = sample.channelData[0];
    const float* r = sample.numChannels == 2 ? sample.channelData[1] : l;
    int64_t length = sample.numFrames;
    for (int level = 1; step >= 1.0 && level < sample.numMipLevels; ++level)
    {
        const auto& mip = sample.mipLevels[level];
        l = mip.channels[0];
        r = sample.numChannels == 2 ? mip.channels[1] : l;
        length = mip.numFrames;
        pos *= 0.5;
        step *= 0.5;
    }
    if (!l || !r || length <= 0) { left = right = 0.0f; return; }
    const auto cell = static_cast<int64_t> (std::floor (pos));
    const double phase = (pos - static_cast<double> (cell)) * 32.0;
    const int bin = std::min (31, static_cast<int> (phase));
    const float u = static_cast<float> (phase - bin);
    const auto& weights = classicread::kReadKernel.phase[bin];
    left = right = 0.0f;
    const int first = static_cast<int> (std::clamp<int64_t> (7 - cell, 0, 16));
    const int end = static_cast<int> (std::clamp<int64_t> (length + 7 - cell, 0, 16));
    for (int k = first; k < end; ++k)
    {
        const auto& w = weights[k];
        const float coef = ((w.c3 * u + w.c2) * u + w.c1) * u + w.c0;
        left += coef * l[cell - 7 + k];
        right += coef * r[cell - 7 + k];
    }
}

// ---- the block kernel --------------------------------------------------------------------------------------------------------------
// Everything that does not change inside one call (the region and loop bounds, the pan gains, the mip level and its blend, the table of the tier) is computed once per call
// instead of once per sample; the per sample arithmetic is the reference's (renderFrame), expression by expression, so the output is the same bits.


template <QualityTier Tier>
inline float interpBlock (const float* buf, int numFrames, double pos, const float* table) noexcept
{
    if (buf == nullptr || numFrames <= 0)
        return 0.0f;
    pos = std::max (0.0, std::min (static_cast<double> (numFrames - 1), pos));
    const int i = static_cast<int> (pos); // pos >= 0: the truncation is the floor
    const double frac = pos - static_cast<double> (i);
    const int p = std::max (0, std::min (SincTables::kPhases - 1, static_cast<int> (frac * SincTables::kPhases)));
    if (Tier == QualityTier::low)
    {
        const float* c = table + p * SincTables::kLowTaps;
        if (i >= 1 && i + 2 < numFrames)
            return c[0] * buf[i - 1] + c[1] * buf[i] + c[2] * buf[i + 1] + c[3] * buf[i + 2];
        float sum = 0.0f;
        for (int k = 0; k < 4; ++k)
            sum += c[k] * buf[std::max (0, std::min (numFrames - 1, i - 1 + k))];
        return sum;
    }
    else if (Tier == QualityTier::medium)
    {
        const float* c = table + p * SincTables::kMedTaps;
        float sum = 0.0f;
        if (i >= 3 && i + 4 < numFrames)
            for (int k = 0; k < 8; ++k)
                sum += c[k] * buf[i - 3 + k];
        else
            for (int k = 0; k < 8; ++k)
                sum += c[k] * buf[std::max (0, std::min (numFrames - 1, i - 3 + k))];
        return sum;
    }
    else
    {
        const float* c = table + p * SincTables::kHighTaps;
        float sum = 0.0f;
        if (i >= 7 && i + 8 < numFrames)
            for (int k = 0; k < 16; ++k)
                sum += c[k] * buf[i - 7 + k];
        else
            for (int k = 0; k < 16; ++k)
                sum += c[k] * buf[std::max (0, std::min (numFrames - 1, i - 7 + k))];
        return sum;
    }
}

/** How a block reads the sample: chosen once from the pitch ratio (readSampleStereo of the reference decides the same, per sample). */
struct ReadPlan
{
    enum Kind { direct, oneLevel, blend } kind = direct;
    bool stereo = false;
    const float* a[2] = { nullptr, nullptr };   // level 0 (direct), the level of oneLevel, the lower level of blend
    int na = 0;
    double invScale0 = 1.0;                     // 1 / 2^level: a division by a power of two is exact, so pos * inv is pos / scale
    const float* b[2] = { nullptr, nullptr };   // the upper level of blend
    int nb = 0;
    double invScale1 = 1.0;
    bool useUpper = false;
    double alpha = 0.0, oneMinusAlpha = 1.0;
};

/** `rho` = std::log2 (stepRatio), handed in by the caller (it caches it; only read when the sample has mip levels and the ratio is above 1). */
inline ReadPlan makePlan (const SampleView& sample, double stepRatio, QualityTier tier, double rho) noexcept
{
    ReadPlan r;
    r.stereo = sample.numChannels == 2;
    if (sample.numMipLevels <= 1 || stepRatio <= 1.0)
    {
        r.kind = ReadPlan::direct;
        r.a[0] = sample.channelData[0];
        r.a[1] = r.stereo ? sample.channelData[1] : nullptr;
        r.na = static_cast<int> (sample.numFrames);
        return r;
    }
    if (tier == QualityTier::high)
    {
        const int m0 = std::max (0, std::min (sample.numMipLevels - 1, static_cast<int> (rho)));
        const int m1 = std::min (m0 + 1, sample.numMipLevels - 1);
        const double alpha = std::max (0.0, std::min (1.0, rho - static_cast<double> (m0)));
        const auto& l0 = sample.mipLevels[m0];
        r.kind = ReadPlan::blend;
        r.a[0] = l0.channels[0];
        r.a[1] = r.stereo ? l0.channels[1] : nullptr;
        r.na = static_cast<int> (l0.numFrames);
        r.invScale0 = 1.0 / static_cast<double> (1 << m0);
        r.useUpper = m1 > m0 && alpha > 0.0;
        if (r.useUpper)
        {
            const auto& l1 = sample.mipLevels[m1];
            r.b[0] = l1.channels[0];
            r.b[1] = r.stereo ? l1.channels[1] : nullptr;
            r.nb = static_cast<int> (l1.numFrames);
            r.invScale1 = 1.0 / static_cast<double> (1 << m1);
            r.alpha = alpha;
            r.oneMinusAlpha = 1.0 - alpha;
        }
        return r;
    }
    const int m = std::max (0, std::min (sample.numMipLevels - 1, static_cast<int> (std::ceil (rho))));
    const auto& lvl = sample.mipLevels[m];
    r.kind = ReadPlan::oneLevel;
    r.a[0] = lvl.channels[0];
    r.a[1] = r.stereo ? lvl.channels[1] : nullptr;
    r.na = static_cast<int> (lvl.numFrames);
    r.invScale0 = 1.0 / static_cast<double> (1 << m);
    return r;
}

template <QualityTier Tier>
inline void readPlanned (const ReadPlan& r, const float* table, double pos, float& outL, float& outR) noexcept
{
    if (r.kind == ReadPlan::direct)
    {
        outL = interpBlock<Tier> (r.a[0], r.na, pos, table);
        outR = r.stereo ? interpBlock<Tier> (r.a[1], r.na, pos, table) : outL;
    }
    else if (r.kind == ReadPlan::oneLevel)
    {
        const double posM = pos * r.invScale0;
        outL = interpBlock<Tier> (r.a[0], r.na, posM, table);
        outR = r.stereo ? interpBlock<Tier> (r.a[1], r.na, posM, table) : outL;
    }
    else
    {
        const double pos0 = pos * r.invScale0;
        const float l0 = interpBlock<Tier> (r.a[0], r.na, pos0, table);
        const float r0 = r.stereo ? interpBlock<Tier> (r.a[1], r.na, pos0, table) : l0;
        if (r.useUpper)
        {
            const double pos1 = pos * r.invScale1;
            const float l1 = interpBlock<Tier> (r.b[0], r.nb, pos1, table);
            const float r1 = r.stereo ? interpBlock<Tier> (r.b[1], r.nb, pos1, table) : l1;
            outL = static_cast<float> (r.oneMinusAlpha * l0 + r.alpha * l1);
            outR = static_cast<float> (r.oneMinusAlpha * r0 + r.alpha * r1);
        }
        else
        {
            outL = l0;
            outR = r0;
        }
    }
}
#if SB_SAMPLE_NEON
/** U groups of four consecutive samples of one channel: the interpolation of interpBlock () with the four sample positions of a group in the four lanes (the taps of every lane are summed in the
    same order as the scalar sum, so the bits are the same). `idx`: the integer positions, `ph`: the phase of the coefficient set, 4 U of each. Every tap lies inside the data (the caller checked).
    The groups' operations are interleaved (the vector unit of the Key 61's core issues in order, so one group's chain of dependent operations would leave it idle). */
template <QualityTier Tier, int U>
inline void interpN (const float* buf, const int32_t* idx, const int32_t* ph, const float* table, float32x4_t* out) noexcept
{
    constexpr int kTaps = Tier == QualityTier::low ? 4 : (Tier == QualityTier::medium ? 8 : 16);
    constexpr int kBefore = kTaps / 2 - 1;   // taps before the position: i - 1 (4), i - 3 (8), i - 7 (16)
    for (int u = 0; u < U; ++u)
        out[u] = vdupq_n_f32 (0.0f);
    for (int g = 0; g < kTaps / 4; ++g)
    {
        float32x4_t c[U][4], b[U][4], cc[U][4], bb[U][4];
        float32x4x2_t c01[U], c23[U], b01[U], b23[U];
        for (int u = 0; u < U; ++u)
            for (int k = 0; k < 4; ++k)
            {
                c[u][k] = vld1q_f32 (table + ph[4 * u + k] * kTaps + 4 * g);
                b[u][k] = vld1q_f32 (buf + idx[4 * u + k] - kBefore + 4 * g);
            }
        for (int u = 0; u < U; ++u)
        {
            c01[u] = vtrnq_f32 (c[u][0], c[u][1]); c23[u] = vtrnq_f32 (c[u][2], c[u][3]);
            b01[u] = vtrnq_f32 (b[u][0], b[u][1]); b23[u] = vtrnq_f32 (b[u][2], b[u][3]);
        }
        for (int u = 0; u < U; ++u)
        {
            cc[u][0] = vcombine_f32 (vget_low_f32 (c01[u].val[0]), vget_low_f32 (c23[u].val[0]));
            cc[u][1] = vcombine_f32 (vget_low_f32 (c01[u].val[1]), vget_low_f32 (c23[u].val[1]));
            cc[u][2] = vcombine_f32 (vget_high_f32 (c01[u].val[0]), vget_high_f32 (c23[u].val[0]));
            cc[u][3] = vcombine_f32 (vget_high_f32 (c01[u].val[1]), vget_high_f32 (c23[u].val[1]));
            bb[u][0] = vcombine_f32 (vget_low_f32 (b01[u].val[0]), vget_low_f32 (b23[u].val[0]));
            bb[u][1] = vcombine_f32 (vget_low_f32 (b01[u].val[1]), vget_low_f32 (b23[u].val[1]));
            bb[u][2] = vcombine_f32 (vget_high_f32 (b01[u].val[0]), vget_high_f32 (b23[u].val[0]));
            bb[u][3] = vcombine_f32 (vget_high_f32 (b01[u].val[1]), vget_high_f32 (b23[u].val[1]));
        }
        for (int j = 0; j < 4; ++j)
            for (int u = 0; u < U; ++u)
                out[u] = vaddq_f32 (out[u], vmulq_f32 (cc[u][j], bb[u][j]));
    }
    // (0 + c0 b0 is c0 b0 exactly: the scalar low form starts with the product, the others with 0 +)
}

template <QualityTier Tier>
inline float32x4_t interp4 (const float* buf, const int32_t* idx, const int32_t* ph, const float* table) noexcept
{
    float32x4_t out[1];
    interpN<Tier, 1> (buf, idx, ph, table, out);
    return out[0];
}

/** cos (theta) and sin (theta) for theta in [0, pi / 2] in float lanes (the weights of the loop crossfade): the minimax polynomials on [0, pi / 4] and the complement beyond. Within 1.5e-7 of the
    library functions. */
inline void equalPower4 (float32x4_t theta, float32x4_t& wOut, float32x4_t& wIn) noexcept
{
    const float32x4_t halfPi = vdupq_n_f32 (1.57079632679f);
    const uint32x4_t upper = neoncmp::gtConst (theta, 0.78539816339f);   // theta > pi / 4 on the bit patterns (the float compare is scalar code on 32 bit ARM, neon_cmp.h)
    const float32x4_t r = vbslq_f32 (upper, vsubq_f32 (halfPi, theta), theta);
    const float32x4_t z = vmulq_f32 (r, r);
    float32x4_t ps = vaddq_f32 (vmulq_f32 (vdupq_n_f32 (-1.9515295891e-4f), z), vdupq_n_f32 (8.3321608736e-3f));
    ps = vaddq_f32 (vmulq_f32 (ps, z), vdupq_n_f32 (-1.6666654611e-1f));
    const float32x4_t sn = vaddq_f32 (vmulq_f32 (vmulq_f32 (ps, z), r), r);
    float32x4_t pc = vaddq_f32 (vmulq_f32 (vdupq_n_f32 (2.443315711809948e-5f), z), vdupq_n_f32 (-1.388731625493765e-3f));
    pc = vaddq_f32 (vmulq_f32 (pc, z), vdupq_n_f32 (4.166664568298827e-2f));
    const float32x4_t cs = vaddq_f32 (vsubq_f32 (vmulq_f32 (vmulq_f32 (pc, z), z), vmulq_f32 (vdupq_n_f32 (0.5f), z)), vdupq_n_f32 (1.0f));
    wOut = vbslq_f32 (upper, sn, cs);   // cos (theta): cos (r) below pi / 4, sin (pi / 2 - theta) above
    wIn = vbslq_f32 (upper, cs, sn);
}

/** sanitizeFloat () of four lanes: a NaN, an infinity and a value below 1e-18 in magnitude (denormals, zeros) become +0. */
inline float32x4_t sanitize4 (float32x4_t v) noexcept
{
    const float32x4_t a = vabsq_f32 (v);
    const uint32x4_t keep = neoncmp::absGeConstFinite (a, 1.0e-18f);   // 1e-18 <= |v| < infinity (false for a NaN) on the bit patterns
    return vreinterpretq_f32_u32 (vandq_u32 (vreinterpretq_u32_f32 (v), keep));
}
#endif

} // namespace

void SincTables::init() noexcept
{
    // Low: 4 taps, M = 2, Hann window
    for (int p = 0; p < kPhases; ++p)
    {
        const double mu = static_cast<double> (p) / static_cast<double> (kPhases);
        double sum = 0.0;
        for (int k = 0; k < kLowTaps; ++k)
        {
            const double d = static_cast<double> (k - 1) - mu;
            const double sinc = (std::fabs (d) < 1.0e-7) ? 1.0 : std::sin (kPi * d) / (kPi * d);
            const double win = 0.5 + 0.5 * std::cos (kPi * d * 0.5);
            low[p * kLowTaps + k] = static_cast<float> (sinc * win);
            sum += low[p * kLowTaps + k];
        }
        if (sum != 0.0)
            for (int k = 0; k < kLowTaps; ++k)
                low[p * kLowTaps + k] = static_cast<float> (low[p * kLowTaps + k] / sum);
    }

    // Medium: 8 taps, M = 4, Blackman window
    for (int p = 0; p < kPhases; ++p)
    {
        const double mu = static_cast<double> (p) / static_cast<double> (kPhases);
        double sum = 0.0;
        for (int k = 0; k < kMedTaps; ++k)
        {
            const double d = static_cast<double> (k - 3) - mu;
            const double sinc = (std::fabs (d) < 1.0e-7) ? 1.0 : std::sin (kPi * d) / (kPi * d);
            const double u = kPi * d * 0.25;
            const double win = 0.42 + 0.5 * std::cos (u) + 0.08 * std::cos (2.0 * u);
            med[p * kMedTaps + k] = static_cast<float> (sinc * win);
            sum += med[p * kMedTaps + k];
        }
        if (sum != 0.0)
            for (int k = 0; k < kMedTaps; ++k)
                med[p * kMedTaps + k] = static_cast<float> (med[p * kMedTaps + k] / sum);
    }

    // High: 16 taps, M = 8, 4-term Blackman-Harris window
    for (int p = 0; p < kPhases; ++p)
    {
        const double mu = static_cast<double> (p) / static_cast<double> (kPhases);
        double sum = 0.0;
        for (int k = 0; k < kHighTaps; ++k)
        {
            const double d = static_cast<double> (k - 7) - mu;
            const double sinc = (std::fabs (d) < 1.0e-7) ? 1.0 : std::sin (kPi * d) / (kPi * d);
            const double u = kPi * d * 0.125;
            const double win = 0.35875 + 0.48829 * std::cos (u) + 0.14128 * std::cos (2.0 * u) + 0.01168 * std::cos (3.0 * u);
            high[p * kHighTaps + k] = static_cast<float> (sinc * win);
            sum += high[p * kHighTaps + k];
        }
        if (sum != 0.0)
            for (int k = 0; k < kHighTaps; ++k)
                high[p * kHighTaps + k] = static_cast<float> (high[p * kHighTaps + k] / sum);
    }
}

const SincTables& SincTables::instance() noexcept
{
    static const SincTables tables = []() {
        SincTables t;
        t.init();
        return t;
    }();
    return tables;
}

void SampleVoice::prepare (double hostSampleRate, int /*maxBlockFrames*/) noexcept
{
    hostSampleRate_ = (hostSampleRate >= 22050.0 && hostSampleRate <= 768000.0) ? hostSampleRate : 44100.0;
    SincTables::instance(); // warm up table
    reset();
}

void SampleVoice::reset() noexcept
{
    active_ = false;
    stopping_ = false;
    sample_ = nullptr;
    playhead_ = 0.0;
    direction_ = 1.0;
    antiClickGain_ = 0.0f;
    antiClickStep_ = 0.0f;
    selfPdFrames_ = 0.0;
    selfPdHp_ = 0.0f;
    selfPdHpX_ = 0.0f;
    unisonPitchRatio_ = 1.0f;
    unisonStartOffset_ = 0.0f;
    unisonPan_ = 0.0f;
    unisonLevel_ = 1.0f;
    semitoneOffset_ = std::numeric_limits<float>::quiet_NaN();
    extendedPitchRange_ = false;
    speed_ = 1.0;
}

void SampleVoice::noteOn (int midiKey, float velocity, const SampleView* sample, const SampleOscParams& params) noexcept
{
    if (sample == nullptr || ! sample->isValid())
    {
        reset();
        return;
    }

    sample_ = sample;
    params_ = params;
    static_assert (sizeof (classicHistory_[0]) == classicread::kHalfbandState * sizeof (float));
    if (params.classicRead)
        for (auto& side : classicHistory_)
            std::fill_n (side, classicread::kHalfbandState, 0.0f);
    midiKey_ = midiKey;
    velocity_ = std::max (0.0f, std::min (1.0f, velocity));
    stopping_ = false;

    updatePitchRatio();

    const auto numFrames = static_cast<double> (sample_->numFrames);
    const double fStart = std::max (0.0, std::min (1.0, static_cast<double> (params_.startOffset))) * (numFrames - 1.0);
    const double fEnd = std::max (0.0, std::min (1.0, static_cast<double> (params_.endOffset))) * (numFrames - 1.0);
    const double span = std::fabs (fEnd - fStart);

    if (params_.reverse)
    {
        direction_ = -1.0;
        playhead_ = std::max (fStart, fEnd) - static_cast<double> (unisonStartOffset_) * span;
    }
    else
    {
        direction_ = 1.0;
        playhead_ = std::min (fStart, fEnd) + static_cast<double> (unisonStartOffset_) * span;
    }
    playhead_ = std::max (0.0, std::min (numFrames - 1.0, playhead_));

    // A DC region with instantaneous attack starts at full amplitude before the imported output filter.
    const double rampFrames = std::max (16.0, 0.0015 * hostSampleRate_);
    antiClickGain_ = params_.classicRead ? 1.0f : 0.0f;
    antiClickStep_ = static_cast<float> (1.0 / rampFrames);
    selfPdHp_ = 0.0f;
    selfPdHpX_ = 0.0f;
    active_ = true;
}

void SampleVoice::noteOff() noexcept
{
    if (! active_ || stopping_)
        return;

    stopping_ = true;
    const double releaseFrames = std::max (16.0, 0.002 * hostSampleRate_);
    antiClickStep_ = -static_cast<float> (1.0 / releaseFrames);
}

void SampleVoice::stop() noexcept
{
    noteOff();
}

void SampleVoice::setParams (const SampleOscParams& params) noexcept
{
    params_ = params;
    updatePitchRatio();
}

void SampleVoice::setUnisonPitchRatio (float ratio) noexcept
{
    unisonPitchRatio_ = std::max (0.0001f, std::min (64.0f, ratio));
    updatePitchRatio();
}

void SampleVoice::setUnisonStartOffset (float normalizedOffset) noexcept
{
    unisonStartOffset_ = std::max (0.0f, std::min (1.0f, normalizedOffset));
}

void SampleVoice::setUnisonPan (float pan) noexcept
{
    unisonPan_ = std::max (-1.0f, std::min (1.0f, pan));
}

void SampleVoice::setUnisonLevel (float level) noexcept
{
    unisonLevel_ = std::max (0.0f, std::min (4.0f, level));
}

void SampleVoice::setSemitoneOffset (double semitones, bool extendedRange) noexcept
{
    extendedPitchRange_ = extendedRange;
    const double limit = extendedRange ? 360.0 : 120.0;
    semitoneOffset_ = std::isfinite (semitones) ? std::max (-limit, std::min (limit, semitones))
                                                : std::numeric_limits<float>::quiet_NaN();
    updatePitchRatio();
}

void SampleVoice::setSpeedMultiplier (double speed) noexcept
{
    speed_ = std::isfinite (speed) ? std::max (-64.0, std::min (64.0, speed)) : 1.0;
}

void SampleVoice::releaseLoop() noexcept
{
    params_.loopMode = LoopMode::none;
}

void SampleVoice::seekFraction (double fraction) noexcept
{
    if (sample_ == nullptr || ! sample_->isValid())
        return;
    const auto numFrames = static_cast<double> (sample_->numFrames);
    const double a = std::max (0.0, std::min (1.0, static_cast<double> (params_.startOffset))) * (numFrames - 1.0);
    const double b = std::max (0.0, std::min (1.0, static_cast<double> (params_.endOffset))) * (numFrames - 1.0);
    const double lo = std::min (a, b), hi = std::max (a, b);
    fraction = std::max (0.0, std::min (1.0, fraction));
    playhead_ = direction_ >= 0.0 ? lo + fraction * (hi - lo) : hi - fraction * (hi - lo);
}

SampleVoice::LoopPlayback SampleVoice::loopPlayback() const noexcept
{
    if (!active_ || stopping_ || params_.loopMode == LoopMode::none)
        return {};
    return { sample_, playhead_, direction_, antiClickGain_ };
}

bool SampleVoice::continueLoop (const LoopPlayback& playback) noexcept
{
    if (!active_ || playback.sample == nullptr || playback.sample != sample_ || params_.loopMode == LoopMode::none)
        return false;
    playhead_ = playback.position;
    if (params_.loopMode == LoopMode::pingPong)
        direction_ = playback.direction;
    antiClickGain_ = playback.gain;
    return true;
}

void SampleVoice::processModulated (float* outLeft, float* outRight, int numFrames, const float* rateMod, const double* extPdFrames, const float* classicGain2x) noexcept
{
    if (outLeft == nullptr || numFrames <= 0)
        return;
    if (useKernel())
    {
        renderBlock (outLeft, outRight, numFrames, rateMod, false, extPdFrames, classicGain2x);
        return;
    }
    for (int i = 0; i < numFrames; ++i)
    {
        float l = 0.0f, r = 0.0f;
        renderFrame (l, r, rateMod != nullptr ? static_cast<double> (rateMod[i]) : 1.0, extPdFrames != nullptr ? extPdFrames[i] : 0.0, classicGain2x ? classicGain2x + i * 2 : nullptr);
        outLeft[i] = l;
        if (outRight != nullptr)
            outRight[i] = r;
    }
}

void SampleVoice::loopBounds (double numFrames, double boundLo, double boundHi, double& start, double& end) const noexcept
{
    if (params_.fullFileLoop && params_.loopMode == LoopMode::forward)
    {
        start = 0.0;
        end = numFrames;
        return;
    }
    start = std::clamp (static_cast<double> (params_.loopStart), 0.0, 1.0) * (numFrames - 1.0);
    end = std::clamp (static_cast<double> (params_.loopEnd), 0.0, 1.0) * (numFrames - 1.0);
    if (end < start)
        std::swap (start, end);
    start = std::clamp (start, boundLo, boundHi);
    end = std::clamp (end, boundLo, boundHi);
}

void SampleVoice::updatePitchRatio() noexcept
{
    if (sample_ == nullptr || ! sample_->isValid() || hostSampleRate_ <= 0.0)
    {
        pitchRatio_ = 1.0;
        return;
    }

    double semitones;
    if (std::isnan (semitoneOffset_))
    {
        const float playedKey = params_.pitchTracking ? static_cast<float> (midiKey_)
                                                      : static_cast<float> (params_.rootKey);
        semitones = (playedKey - static_cast<float> (params_.rootKey))
                  + params_.tune
                  + ((params_.fine + sample_->fineTuneCents) / 100.0f);
    }
    else
        semitones = semitoneOffset_ + (params_.fine + sample_->fineTuneCents) / 100.0;

    if (! (semitones == cachedSemitones_)) // (a NaN never matches: the first call and any non finite value compute)
    {
        cachedSpeedFromPitch_ = std::pow (2.0, semitones / 12.0);
        cachedSemitones_ = semitones;
    }
    const double speedFromPitch = cachedSpeedFromPitch_;
    // Broadband SFZ probes at four host rates give the same fractional playback clock.
    constexpr double classicHalfStep = 0.5 * 1.00000703333;
    const double speedFromSampleRate = (sample_->sampleRate / hostSampleRate_) * (params_.classicRead ? classicHalfStep : 1.0);

    const double minimumRatio = extendedPitchRange_ ? 1.0e-12 : 1.0e-5;
    pitchRatio_ = std::max (minimumRatio, std::min (64.0, speedFromPitch * speedFromSampleRate * static_cast<double> (unisonPitchRatio_)));
}

void SampleVoice::renderFrame (float& outL, float& outR) noexcept
{
    renderFrame (outL, outR, 1.0);
}

void SampleVoice::renderFrame (float& outL, float& outR, double rateMult, double extPd, const float* classicGain2x) noexcept
{
    if (!params_.classicRead)
    {
        readFrame (outL, outR, rateMult, extPd);
        return;
    }
    float firstL, firstR, halfL, halfR;
    readFrame (firstL, firstR, rateMult, extPd);
    readFrame (halfL, halfR, rateMult, extPd);
    decimateClassic (outL, outR, firstL, firstR, halfL, halfR, classicGain2x);
}

inline void SampleVoice::decimateClassic (float& outL, float& outR, float l0, float r0, float l1, float r1, const float* gains) noexcept
{
    if (gains)
    {
        l0 *= gains[0];
        r0 *= gains[0];
        l1 *= gains[1];
        r1 *= gains[1];
    }
    outL = classicread::halfbandSample (l0, l1, classicHistory_[0]);
    outR = classicread::halfbandSample (r0, r1, classicHistory_[1]);
}

bool SampleVoice::hasClassicOutputTail() const noexcept
{
    if (params_.classicRead)
        for (const auto& channel : classicHistory_)
            for (float value : channel)
                if (std::abs (value) > 1.0e-18f)
                    return true;
    return false;
}

void SampleVoice::readFrame (float& outL, float& outR, double rateMult, double extPd) noexcept
{
    if (! active_ || sample_ == nullptr || ! sample_->isValid())
    {
        outL = 0.0f;
        outR = 0.0f;
        return;
    }

    const auto numFrames = static_cast<double> (sample_->numFrames);
    const double fStart = std::max (0.0, std::min (1.0, static_cast<double> (params_.startOffset))) * (numFrames - 1.0);
    const double fEnd = std::max (0.0, std::min (1.0, static_cast<double> (params_.endOffset))) * (numFrames - 1.0);
    const double boundLo = std::min (fStart, fEnd);
    const double boundHi = std::max (fStart, fEnd);

    if (boundHi - boundLo < 1.0)
    {
        active_ = false;
        outL = 0.0f;
        outR = 0.0f;
        return;
    }

    double lStart, lEnd;
    loopBounds (numFrames, boundLo, boundHi, lStart, lEnd);
    const double lLen = lEnd - lStart;

    const auto& tables = SincTables::instance();
    float sL = 0.0f;
    float sR = 0.0f;

    const LoopMode mode = params_.loopMode == LoopMode::tailed ? LoopMode::forward : params_.loopMode;
    const bool ppXfade = params_.classicPingPongXfade && mode == LoopMode::pingPong;
    const double xLen = ((mode == LoopMode::forward || ppXfade) && lLen > 2.0)
        ? std::max (0.0, std::min (0.49 * lLen, static_cast<double> (params_.loopCrossfade) * lLen))
        : 0.0;

    const double stepDir = pitchRatio_ * speed_ * rateMult * direction_;
    const double effRatio = std::fabs (pitchRatio_ * speed_ * rateMult);

    const auto read = [&] (double pos, float& l, float& r)
    {
        if (params_.classicRead) readClassicStereo (*sample_, pos, effRatio, l, r);
        else readSampleStereo (*sample_, pos, effRatio, params_.quality, tables, l, r);
    };
    const double readHead = selfPdReadHead (boundLo, boundHi, extPd);
    double ppWrap = 0.0, ppT = 0.0;
    if (mode == LoopMode::forward && xLen > 1.0 && readHead >= lEnd - xLen && readHead < lEnd)
    {
        const double t = (readHead - (lEnd - xLen)) / xLen;
        const double wrapPos = lStart + t * xLen;

        float outL1 = 0.0f, outR1 = 0.0f;
        float outL2 = 0.0f, outR2 = 0.0f;
        read (readHead, outL1, outR1);
        read (wrapPos, outL2, outR2);

        const double wOut = std::cos (t * 0.5 * kPi);
        const double wIn = std::sin (t * 0.5 * kPi);
        sL = static_cast<float> (wOut * outL1 + wIn * outL2);
        sR = static_cast<float> (wOut * outR1 + wIn * outR2);
    }
    else if (ppXfade && pingPongXfadeParams (stepDir, readHead, lStart, lEnd, xLen, boundLo, boundHi, ppWrap, ppT))
    {
        float outL1 = 0.0f, outR1 = 0.0f;
        float outL2 = 0.0f, outR2 = 0.0f;
        read (readHead, outL1, outR1);
        read (ppWrap, outL2, outR2);
        sL = static_cast<float> ((1.0 - ppT) * outL1 + ppT * outL2);
        sR = static_cast<float> ((1.0 - ppT) * outR1 + ppT * outR2);
    }
    else
    {
        read (readHead, sL, sR);
    }
    recordSelfPd (sL, sR, selfPdFrames_ != 0.0 ? static_cast<float> (std::exp (-2.0 * kPi * 70.0 / std::max (8000.0, hostSampleRate_))) : 0.0f);

    // Panning (equal-power)
    const float pan = std::max (-1.0f, std::min (1.0f, params_.pan + unisonPan_));
    const float theta = (pan + 1.0f) * static_cast<float> (kPi * 0.25);
    const float gainL = std::cos (theta);
    const float gainR = std::sin (theta);
    float edge = 1.0f;
    if (params_.edgeFadeMs > 0.0f)
    {
        const double fadeFrames = std::max (1.0, static_cast<double> (params_.edgeFadeMs) * 0.001 * sample_->sampleRate);
        edge = static_cast<float> (std::max (0.0, std::min (1.0, std::min ((playhead_ - boundLo) / fadeFrames, (boundHi - playhead_) / fadeFrames))));
    }
    const float totalGain = std::max (0.0f, params_.level) * std::max (0.0f, unisonLevel_) * velocity_ * antiClickGain_ * edge;

    outL = sanitizeFloat (sL * gainL * totalGain);
    outR = sanitizeFloat (sR * gainR * totalGain);

    // Anti-click ramp update
    if (stopping_)
    {
        antiClickGain_ += antiClickStep_;
        if (antiClickGain_ <= 0.0f)
        {
            antiClickGain_ = 0.0f;
            active_ = false;
            return;
        }
    }
    else if (antiClickGain_ < 1.0f)
    {
        antiClickGain_ += antiClickStep_;
        if (antiClickGain_ >= 1.0f)
            antiClickGain_ = 1.0f;
    }

    // Advance playhead
    const double step = pitchRatio_ * speed_ * rateMult * direction_;
    playhead_ += step;
    const double dir = step >= 0.0 ? 1.0 : -1.0; // the effective direction (the scan can run the head backwards)

    // Looping / boundary state machine
    switch (mode)
    {
        case LoopMode::none:
        {
            if (dir > 0.0 && playhead_ >= boundHi)
                active_ = false;
            else if (dir < 0.0 && playhead_ <= boundLo)
                active_ = false;
            break;
        }
        case LoopMode::tailed: // handled as forward above
        case LoopMode::forward:
        {
            if (dir > 0.0 && playhead_ >= lEnd)
            {
                if (lLen > 1.0)
                {
                    const double span = std::max (1.0, lLen - xLen);
                    playhead_ = lStart + xLen + (playhead_ - lEnd);
                    if (playhead_ >= lEnd)
                    {
                        playhead_ -= span;
                        if (playhead_ >= lEnd)
                            playhead_ -= std::floor ((playhead_ - lEnd) / span + 1.0) * span;
                    }
                }
                else
                {
                    active_ = false;
                }
            }
            else if (dir < 0.0 && playhead_ <= lStart)
            {
                if (lLen > 1.0)
                    playhead_ = lEnd - (lStart - playhead_);
                else
                    active_ = false;
            }
            break;
        }
        case LoopMode::pingPong:
        {
            if (dir > 0.0 && playhead_ >= lEnd)
            {
                playhead_ = lEnd - (playhead_ - lEnd);
                direction_ = -direction_;
            }
            else if (dir < 0.0 && playhead_ <= lStart)
            {
                playhead_ = lStart + (lStart - playhead_);
                direction_ = -direction_;
            }
            break;
        }
        case LoopMode::reverse:
        {
            if (dir < 0.0 && playhead_ <= lStart)
            {
                if (lLen > 1.0)
                    playhead_ = lEnd - (lStart - playhead_);
                else
                    active_ = false;
            }
            else if (dir > 0.0 && playhead_ >= lEnd)
            {
                direction_ = -direction_;
            }
            break;
        }
    }
}

void SampleVoice::process (float* outLeft, float* outRight, int numFrames) noexcept
{
    if (outLeft == nullptr || numFrames <= 0)
        return;
    if (useKernel())
    {
        renderBlock (outLeft, outRight, numFrames, nullptr, false);
        return;
    }
    for (int i = 0; i < numFrames; ++i)
    {
        float l = 0.0f, r = 0.0f;
        renderFrame (l, r);
        outLeft[i] = l;
        if (outRight != nullptr)
            outRight[i] = r;
    }
}

void SampleVoice::processAdd (float* outLeft, float* outRight, int numFrames) noexcept
{
    if (outLeft == nullptr || numFrames <= 0)
        return;
    if (useKernel())
    {
        renderBlock (outLeft, outRight, numFrames, nullptr, true);
        return;
    }
    for (int i = 0; i < numFrames; ++i)
    {
        float l = 0.0f, r = 0.0f;
        renderFrame (l, r);
        outLeft[i] += l;
        if (outRight != nullptr)
            outRight[i] += r;
    }
}

// Within an uninterrupted forward read, both subframes share the region, pitch and gains.
void SampleVoice::renderClassicBlock (float* outLeft, float* outRight, int numFrames, const float* rateMod, bool add, const double* extPdFrames, const float* classicGain2x) noexcept
{
    const double step = pitchRatio_ * speed_ * direction_;
    const bool simple = active_ && sample_ && sample_->isValid() && step > 0.0 && !stopping_
                        && selfPdFrames_ == 0.0 && !extPdFrames && !rateMod && params_.edgeFadeMs == 0.0f
                        && (params_.loopMode == LoopMode::none || params_.loopMode == LoopMode::forward || params_.loopMode == LoopMode::tailed);
    double lo = 0.0, end = 0.0;
    if (simple)
    {
        const double n = static_cast<double> (sample_->numFrames);
        const double a = std::clamp<double> (params_.startOffset, 0.0, 1.0) * (n - 1.0);
        const double b = std::clamp<double> (params_.endOffset, 0.0, 1.0) * (n - 1.0);
        lo = std::min (a, b);
        end = std::max (a, b);
        if (end - lo < 1.0)
            end = lo;
        else if (params_.loopMode != LoopMode::none)
        {
            double lStart, lEnd;
            loopBounds (n, lo, end, lStart, lEnd);
            end = std::min (end, lEnd - std::clamp<double> (params_.loopCrossfade, 0.0, 0.49) * (lEnd - lStart));
        }
    }
    const float theta = (std::clamp (params_.pan + unisonPan_, -1.0f, 1.0f) + 1.0f) * static_cast<float> (kPi * 0.25);
    const float gainL = std::cos (theta), gainR = std::sin (theta);
    const float gain = std::max (0.0f, params_.level) * std::max (0.0f, unisonLevel_) * velocity_;
    for (int i = 0; i < numFrames; ++i)
    {
        float l, r;
        const float* gains = classicGain2x ? classicGain2x + i * 2 : nullptr;
        if (simple && active_ && antiClickGain_ == 1.0f && playhead_ >= lo && (playhead_ + step) + step < end)
        {
            float l0, r0, l1, r1;
            readClassicStereo (*sample_, playhead_, step, l0, r0);
            playhead_ += step;
            readClassicStereo (*sample_, playhead_, step, l1, r1);
            playhead_ += step;
            recordSelfPd (l1, r1, 0.0f);
            decimateClassic (l, r, sanitizeFloat (l0 * gainL * gain), sanitizeFloat (r0 * gainR * gain),
                             sanitizeFloat (l1 * gainL * gain), sanitizeFloat (r1 * gainR * gain), gains);
        }
        else
            renderFrame (l, r, rateMod ? rateMod[i] : 1.0, extPdFrames ? extPdFrames[i] : 0.0, gains);
        if (add)
        {
            outLeft[i] += l;
            if (outRight) outRight[i] += r;
        }
        else
        {
            outLeft[i] = l;
            if (outRight) outRight[i] = r;
        }
    }
}

void SampleVoice::renderBlock (float* outLeft, float* outRight, int numFrames, const float* rateMod, bool add, const double* extPdFrames, const float* classicGain2x) noexcept
{
    if (params_.classicRead)
    {
        renderClassicBlock (outLeft, outRight, numFrames, rateMod, add, extPdFrames, classicGain2x);
        return;
    }
    if (! active_ || sample_ == nullptr || ! sample_->isValid())
    {
        if (! add)
            for (int i = 0; i < numFrames; ++i)
            {
                outLeft[i] = 0.0f;
                if (outRight != nullptr)
                    outRight[i] = 0.0f;
            }
        return;
    }
    switch (params_.quality)
    {
        case QualityTier::low:
            if (add) renderBlockT<QualityTier::low, true> (outLeft, outRight, numFrames, rateMod, extPdFrames); else renderBlockT<QualityTier::low, false> (outLeft, outRight, numFrames, rateMod, extPdFrames);
            break;
        case QualityTier::medium:
            if (add) renderBlockT<QualityTier::medium, true> (outLeft, outRight, numFrames, rateMod, extPdFrames); else renderBlockT<QualityTier::medium, false> (outLeft, outRight, numFrames, rateMod, extPdFrames);
            break;
        default:
            if (add) renderBlockT<QualityTier::high, true> (outLeft, outRight, numFrames, rateMod, extPdFrames); else renderBlockT<QualityTier::high, false> (outLeft, outRight, numFrames, rateMod, extPdFrames);
            break;
    }
}

template <QualityTier Tier, bool Add>
void SampleVoice::renderBlockT (float* outLeft, float* outRight, int numFrames, const float* rateMod, const double* extPdFrames) noexcept
{
    const auto numFramesD = static_cast<double> (sample_->numFrames);
    const double fStart = std::max (0.0, std::min (1.0, static_cast<double> (params_.startOffset))) * (numFramesD - 1.0);
    const double fEnd = std::max (0.0, std::min (1.0, static_cast<double> (params_.endOffset))) * (numFramesD - 1.0);
    const double boundLo = std::min (fStart, fEnd);
    const double boundHi = std::max (fStart, fEnd);
    if (boundHi - boundLo < 1.0)
    {
        active_ = false;
        if (! Add)
            for (int i = 0; i < numFrames; ++i)
            {
                outLeft[i] = 0.0f;
                if (outRight != nullptr)
                    outRight[i] = 0.0f;
            }
        return;
    }

    double lStart, lEnd;
    loopBounds (numFramesD, boundLo, boundHi, lStart, lEnd);
    const double lLen = lEnd - lStart;

    const auto& tables = SincTables::instance();
    const float* const table = Tier == QualityTier::low ? tables.low : (Tier == QualityTier::medium ? tables.med : tables.high);
    // (the logarithm of the ratio and the pan gains are functions of values that rarely change from one block to the next: made again only when those change;
    // skipped when rateMod != nullptr because modulated calls select mip levels per sample in readSampleStereo)
    const double stepBase = pitchRatio_ * speed_;
    const double baseRatio = std::fabs (stepBase);
    double rho = 0.0;
    ReadPlan plan;
    if (rateMod == nullptr)
    {
        if (sample_->numMipLevels > 1 && baseRatio > 1.0)
        {
            if (! (baseRatio == cachedLogKey_))
            {
                cachedLog_ = std::log2 (baseRatio);
                cachedLogKey_ = baseRatio;
            }
            rho = cachedLog_;
        }
        plan = makePlan (*sample_, baseRatio, Tier, rho);
    }

    const LoopMode mode = params_.loopMode == LoopMode::tailed ? LoopMode::forward : params_.loopMode;
    const bool ppXfade = params_.classicPingPongXfade && mode == LoopMode::pingPong;
    const double xLen = ((mode == LoopMode::forward || ppXfade) && lLen > 2.0)
        ? std::max (0.0, std::min (0.49 * lLen, static_cast<double> (params_.loopCrossfade) * lLen))
        : 0.0;

    const float pan = std::max (-1.0f, std::min (1.0f, params_.pan + unisonPan_));
    if (! (pan == cachedPanKey_))
    {
        const float theta = (pan + 1.0f) * static_cast<float> (kPi * 0.25);
        cachedGainL_ = std::cos (theta);
        cachedGainR_ = std::sin (theta);
        cachedPanKey_ = pan;
    }
    const float gainL = cachedGainL_;
    const float gainR = cachedGainR_;
    const bool fadeEdges = params_.edgeFadeMs > 0.0f;
    const double fadeFrames = fadeEdges ? std::max (1.0, static_cast<double> (params_.edgeFadeMs) * 0.001 * sample_->sampleRate) : 1.0;
    const float levelPart = std::max (0.0f, params_.level) * std::max (0.0f, unisonLevel_) * velocity_;

#if SB_SAMPLE_NEON
    // a run of samples in which nothing but the plain read happens (no fade, no release, no rate modulation, no loop event, no crossfade, no mip blend): four at a time
    constexpr int kTaps = Tier == QualityTier::low ? 4 : (Tier == QualityTier::medium ? 8 : 16);
    const bool runOk = vectors_ && rateMod == nullptr && selfPdFrames_ == 0.0 && extPdFrames == nullptr && ! fadeEdges && plan.kind != ReadPlan::blend && ! plan.useUpper;
    // The positions (of the playhead) a run may visit: where no event can happen and every tap of the read lies inside the data. An event bound only matters in the direction the playhead
    // moves towards it: a head moving up meets the end bound (the loop or region end, or the start of the crossfade zone), a head moving down the start bound.
    double evLo = boundLo, evHi = boundHi;
    bool xfadeRunOk = false;
    double xfadeLo = 0.0, xfadeHi = 0.0;
    const bool zoneCap = mode == LoopMode::forward && xLen > 1.0;   // the crossfade zone changes how the playhead reads, whichever way it moves
    const bool ppZoneCap = ppXfade && xLen > 1.0;
    if (mode == LoopMode::forward || mode == LoopMode::pingPong || mode == LoopMode::reverse)
    {
        evLo = ppZoneCap ? lStart + xLen : lStart;
        evHi = (zoneCap || ppZoneCap) ? lEnd - xLen : lEnd;
    }
    double safeLo, safeHi;
    {
        const double inv = plan.kind == ReadPlan::oneLevel ? plan.invScale0 : 1.0;
        const double marginLo = static_cast<double> (kTaps / 2 - 1) + 1.0, marginHi = static_cast<double> (kTaps / 2) + 1.0;
        safeLo = marginLo / inv;
        safeHi = (static_cast<double> (plan.na) - marginHi) / inv;
        // the loop crossfade zone [lEnd - xLen, lEnd): the playhead reads there and the wrapped position lStart .. lStart + xLen; both must lie in the safe part of the data
        xfadeRunOk = runOk && zoneCap && lStart >= safeLo && lStart + xLen <= safeHi;
        xfadeLo = std::max (lEnd - xLen, safeLo);
        xfadeHi = std::min (lEnd, safeHi);
    }
#endif
    int i = 0;
    for (; i < numFrames; ++i)
    {
        if (! active_)
            break;
#if SB_SAMPLE_NEON
        const double runStep = pitchRatio_ * speed_ * 1.0 * direction_; // (the direction changes at a ping pong turn)
        const bool runNow = runOk && ! stopping_ && antiClickGain_ >= 1.0f && i + 4 <= numFrames && runStep != 0.0;
        if (runNow && xfadeRunOk && playhead_ > xfadeLo && playhead_ < xfadeHi)
        {
            // inside the loop crossfade: two reads per sample and the equal power weights, four samples at a time (the weights in float: within 2e-7 of the library's cos and sin)
            const double room = runStep > 0.0 ? (xfadeHi - playhead_) / runStep : (xfadeLo - playhead_) / runStep;
            const int fit = static_cast<int> (std::min (room, 1.0e6)) - 2;
            const int n = std::min (fit, numFrames - i) & ~3;
            if (n >= 4)
            {
                const double inv = plan.kind == ReadPlan::oneLevel ? plan.invScale0 : 1.0;
                const float32x4_t gL = vdupq_n_f32 (gainL), gR = vdupq_n_f32 (gainR), total = vdupq_n_f32 (levelPart * antiClickGain_ * 1.0f);
                const double zoneStart = lEnd - xLen, invXLen = 1.0 / xLen;
                for (int done = 0; done < n; done += 4)
                {
                    double pos[4];
                    pos[0] = playhead_;
                    pos[1] = pos[0] + runStep;
                    pos[2] = pos[1] + runStep;
                    pos[3] = pos[2] + runStep;
                    int32_t idx1[4], ph1[4], idx2[4], ph2[4];
                    float32x4_t theta = vdupq_n_f32 (0.0f);
                    for (int k = 0; k < 4; ++k)
                    {
                        const double t = (pos[k] - zoneStart) * invXLen;
                        const double wrapPos = lStart + t * xLen;
                        const double q1 = plan.kind == ReadPlan::oneLevel ? pos[k] * inv : pos[k];
                        const double q2 = plan.kind == ReadPlan::oneLevel ? wrapPos * inv : wrapPos;
                        idx1[k] = static_cast<int> (q1);
                        ph1[k] = static_cast<int> ((q1 - static_cast<double> (idx1[k])) * SincTables::kPhases);
                        idx2[k] = static_cast<int> (q2);
                        ph2[k] = static_cast<int> ((q2 - static_cast<double> (idx2[k])) * SincTables::kPhases);
                        theta = k == 0 ? vsetq_lane_f32 (static_cast<float> (t * 0.5 * kPi), theta, 0) : (k == 1 ? vsetq_lane_f32 (static_cast<float> (t * 0.5 * kPi), theta, 1)
                              : (k == 2 ? vsetq_lane_f32 (static_cast<float> (t * 0.5 * kPi), theta, 2) : vsetq_lane_f32 (static_cast<float> (t * 0.5 * kPi), theta, 3)));
                    }
                    float32x4_t wOut, wIn;
                    equalPower4 (theta, wOut, wIn);
                    const float32x4_t aL = interp4<Tier> (plan.a[0], idx1, ph1, table), bL = interp4<Tier> (plan.a[0], idx2, ph2, table);
                    const float32x4_t xL = vaddq_f32 (vmulq_f32 (wOut, aL), vmulq_f32 (wIn, bL));
                    float32x4_t xR = xL;
                    if (plan.stereo)
                    {
                        const float32x4_t aR = interp4<Tier> (plan.a[1], idx1, ph1, table), bR = interp4<Tier> (plan.a[1], idx2, ph2, table);
                        xR = vaddq_f32 (vmulq_f32 (wOut, aR), vmulq_f32 (wIn, bR));
                    }
                    const float32x4_t l = sanitize4 (vmulq_f32 (vmulq_f32 (xL, gL), total));
                    const float32x4_t r = sanitize4 (vmulq_f32 (vmulq_f32 (xR, gR), total));
                    if (Add)
                    {
                        vst1q_f32 (outLeft + i + done, vaddq_f32 (vld1q_f32 (outLeft + i + done), l));
                        if (outRight != nullptr)
                            vst1q_f32 (outRight + i + done, vaddq_f32 (vld1q_f32 (outRight + i + done), r));
                    }
                    else
                    {
                        vst1q_f32 (outLeft + i + done, l);
                        if (outRight != nullptr)
                            vst1q_f32 (outRight + i + done, r);
                    }
                    playhead_ = pos[3] + runStep;
                }
                i += n - 1;
                continue;
            }
        }
        const double runLo = runStep > 0.0 ? safeLo : std::max (evLo, safeLo);
        const double runHi = runStep > 0.0 ? std::min (evHi, safeHi) : std::min (zoneCap ? lEnd - xLen : safeHi, safeHi);
        if (runNow && playhead_ > runLo && playhead_ < runHi)
        {
            // whole samples that keep the playhead (and the next one) strictly inside the interval, with two samples of margin for the rounding of the repeated additions
            const double room = runStep > 0.0 ? (runHi - playhead_) / runStep : (runLo - playhead_) / runStep;
            const int fit = static_cast<int> (std::min (room, 1.0e6)) - 2;
            int n = std::min (fit, numFrames - i) & ~3;
            if (n >= 4)
            {
                const double inv = plan.kind == ReadPlan::oneLevel ? plan.invScale0 : 1.0;
                const float32x4_t gL = vdupq_n_f32 (gainL), gR = vdupq_n_f32 (gainR), total = vdupq_n_f32 (levelPart * antiClickGain_ * 1.0f);
                for (int done = 0; done < n;)
                {
                    const int groups = done + 8 <= n ? 2 : 1;
                    double pos[8];
                    pos[0] = playhead_;
                    for (int k = 1; k < 4 * groups; ++k)
                        pos[k] = pos[k - 1] + runStep;
                    int32_t idx[8], ph[8];
                    for (int k = 0; k < 4 * groups; ++k)
                    {
                        const double q = plan.kind == ReadPlan::oneLevel ? pos[k] * inv : pos[k];
                        idx[k] = static_cast<int> (q);
                        ph[k] = static_cast<int> ((q - static_cast<double> (idx[k])) * SincTables::kPhases);
                    }
                    float32x4_t sL[2], sR[2];
                    if (groups == 2)
                    {
                        interpN<Tier, 2> (plan.a[0], idx, ph, table, sL);
                        if (plan.stereo)
                            interpN<Tier, 2> (plan.a[1], idx, ph, table, sR);
                        else
                            sR[0] = sL[0], sR[1] = sL[1];
                    }
                    else
                    {
                        interpN<Tier, 1> (plan.a[0], idx, ph, table, sL);
                        sR[0] = plan.stereo ? interp4<Tier> (plan.a[1], idx, ph, table) : sL[0];
                    }
                    for (int u = 0; u < groups; ++u)
                    {
                        const float32x4_t l = sanitize4 (vmulq_f32 (vmulq_f32 (sL[u], gL), total));
                        const float32x4_t r = sanitize4 (vmulq_f32 (vmulq_f32 (sR[u], gR), total));
                        const int at = i + done + 4 * u;
                        if (Add)
                        {
                            vst1q_f32 (outLeft + at, vaddq_f32 (vld1q_f32 (outLeft + at), l));
                            if (outRight != nullptr)
                                vst1q_f32 (outRight + at, vaddq_f32 (vld1q_f32 (outRight + at), r));
                        }
                        else
                        {
                            vst1q_f32 (outLeft + at, l);
                            if (outRight != nullptr)
                                vst1q_f32 (outRight + at, r);
                        }
                    }
                    playhead_ = pos[4 * groups - 1] + runStep;
                    done += 4 * groups;
                }
                i += n - 1; // (the loop's own increment follows)
                continue;
            }
        }
#endif
        float sL = 0.0f;
        float sR = 0.0f;
        const double readHead = selfPdReadHead (boundLo, boundHi, extPdFrames != nullptr ? extPdFrames[i] : 0.0);
        const double blockStepDir = stepBase * (rateMod != nullptr ? static_cast<double> (rateMod[i]) : 1.0) * direction_;
        double ppWrap = 0.0, ppT = 0.0;
        if (mode == LoopMode::forward && xLen > 1.0 && readHead >= lEnd - xLen && readHead < lEnd)
        {
            const double t = (readHead - (lEnd - xLen)) / xLen;
            const double wrapPos = lStart + t * xLen;
            float outL1 = 0.0f, outR1 = 0.0f;
            float outL2 = 0.0f, outR2 = 0.0f;
            if (rateMod != nullptr)
            {
                const double effRatio = std::fabs (pitchRatio_ * speed_ * static_cast<double> (rateMod[i]));
                readSampleStereo (*sample_, readHead, effRatio, Tier, tables, outL1, outR1);
                readSampleStereo (*sample_, wrapPos, effRatio, Tier, tables, outL2, outR2);
            }
            else
            {
                readPlanned<Tier> (plan, table, readHead, outL1, outR1);
                readPlanned<Tier> (plan, table, wrapPos, outL2, outR2);
            }
            const double wOut = std::cos (t * 0.5 * kPi);
            const double wIn = std::sin (t * 0.5 * kPi);
            sL = static_cast<float> (wOut * outL1 + wIn * outL2);
            sR = static_cast<float> (wOut * outR1 + wIn * outR2);
        }
        else if (ppXfade && pingPongXfadeParams (blockStepDir, readHead, lStart, lEnd, xLen, boundLo, boundHi, ppWrap, ppT))
        {
            float outL1 = 0.0f, outR1 = 0.0f;
            float outL2 = 0.0f, outR2 = 0.0f;
            if (rateMod != nullptr)
            {
                const double effRatio = std::fabs (pitchRatio_ * speed_ * static_cast<double> (rateMod[i]));
                readSampleStereo (*sample_, readHead, effRatio, Tier, tables, outL1, outR1);
                readSampleStereo (*sample_, ppWrap, effRatio, Tier, tables, outL2, outR2);
            }
            else
            {
                readPlanned<Tier> (plan, table, readHead, outL1, outR1);
                readPlanned<Tier> (plan, table, ppWrap, outL2, outR2);
            }
            sL = static_cast<float> ((1.0 - ppT) * outL1 + ppT * outL2);
            sR = static_cast<float> ((1.0 - ppT) * outR1 + ppT * outR2);
        }
        else
        {
            if (rateMod != nullptr)
            {
                const double effRatio = std::fabs (pitchRatio_ * speed_ * static_cast<double> (rateMod[i]));
                readSampleStereo (*sample_, readHead, effRatio, Tier, tables, sL, sR);
            }
            else
            {
                readPlanned<Tier> (plan, table, readHead, sL, sR);
            }
        }
        recordSelfPd (sL, sR, selfPdFrames_ != 0.0 ? static_cast<float> (std::exp (-2.0 * kPi * 70.0 / std::max (8000.0, hostSampleRate_))) : 0.0f);

        float edge = 1.0f;
        if (fadeEdges)
            edge = static_cast<float> (std::max (0.0, std::min (1.0, std::min ((playhead_ - boundLo) / fadeFrames, (boundHi - playhead_) / fadeFrames))));
        const float totalGain = levelPart * antiClickGain_ * edge;
        const float l = sanitizeFloat (sL * gainL * totalGain);
        const float r = sanitizeFloat (sR * gainR * totalGain);
        if (Add)
        {
            outLeft[i] += l;
            if (outRight != nullptr)
                outRight[i] += r;
        }
        else
        {
            outLeft[i] = l;
            if (outRight != nullptr)
                outRight[i] = r;
        }

        // Anti-click ramp update
        if (stopping_)
        {
            antiClickGain_ += antiClickStep_;
            if (antiClickGain_ <= 0.0f)
            {
                antiClickGain_ = 0.0f;
                active_ = false;
                continue;
            }
        }
        else if (antiClickGain_ < 1.0f)
        {
            antiClickGain_ += antiClickStep_;
            if (antiClickGain_ >= 1.0f)
                antiClickGain_ = 1.0f;
        }

        // Advance playhead
        const double step = stepBase * (rateMod != nullptr ? static_cast<double> (rateMod[i]) : 1.0) * direction_;
        playhead_ += step;
        const double dir = step >= 0.0 ? 1.0 : -1.0;

        switch (mode)
        {
            case LoopMode::none:
            {
                if (dir > 0.0 && playhead_ >= boundHi)
                    active_ = false;
                else if (dir < 0.0 && playhead_ <= boundLo)
                    active_ = false;
                break;
            }
            case LoopMode::tailed:
            case LoopMode::forward:
            {
                if (dir > 0.0 && playhead_ >= lEnd)
                {
                    if (lLen > 1.0)
                    {
                        const double span = std::max (1.0, lLen - xLen);
                        playhead_ = lStart + xLen + (playhead_ - lEnd);
                        if (playhead_ >= lEnd)
                        {
                            playhead_ -= span;
                            if (playhead_ >= lEnd)
                                playhead_ -= std::floor ((playhead_ - lEnd) / span + 1.0) * span;
                        }
                    }
                    else
                        active_ = false;
                }
                else if (dir < 0.0 && playhead_ <= lStart)
                {
                    if (lLen > 1.0)
                        playhead_ = lEnd - (lStart - playhead_);
                    else
                        active_ = false;
                }
                break;
            }
            case LoopMode::pingPong:
            {
                if (dir > 0.0 && playhead_ >= lEnd)
                {
                    playhead_ = lEnd - (playhead_ - lEnd);
                    direction_ = -direction_;
                }
                else if (dir < 0.0 && playhead_ <= lStart)
                {
                    playhead_ = lStart + (lStart - playhead_);
                    direction_ = -direction_;
                }
                break;
            }
            case LoopMode::reverse:
            {
                if (dir < 0.0 && playhead_ <= lStart)
                {
                    if (lLen > 1.0)
                        playhead_ = lEnd - (lStart - playhead_);
                    else
                        active_ = false;
                }
                else if (dir > 0.0 && playhead_ >= lEnd)
                    direction_ = -direction_;
                break;
            }
        }
    }
    if (! Add)
        for (; i < numFrames; ++i)
        {
            outLeft[i] = 0.0f;
            if (outRight != nullptr)
                outRight[i] = 0.0f;
        }
}

} // namespace sampleosc
} // namespace synthyboy

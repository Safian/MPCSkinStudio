// SynthyBoy - shared reverb delay and decay geometry (DSP and parameter display).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>

namespace synthyboy { namespace synth { namespace reverbmodel {

inline constexpr float kFdnLengths[] = { 6753.2f, 9278.4f, 7704.5f, 11328.5f, 9701.12f, 5512.5f, 8480.45f, 5638.65f,
                                         3120.73f, 3429.5f, 3626.37f, 7713.52f, 4521.54f, 6518.97f, 5265.56f, 5630.25f };
inline constexpr int kFdnAllpass[] = { 1001, 799, 933, 876, 895, 807, 907, 853, 957, 1019, 711, 567, 833, 779, 663, 997 };
inline constexpr int kVintageComb[] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
inline constexpr float kPlateOutL[] = { 266.0f, 2974.0f, 606.5f, 1996.0f, 1990.0f, 187.0f, 1066.0f };
inline constexpr float kPlateOutR[] = { 353.0f, 3627.0f, 1228.0f, 2673.0f, 2111.0f, 335.0f, 121.0f };
inline constexpr int kPlateMod[] = { 672, 908 }, kPlateD1[] = { 4453, 4217 }, kPlateAp[] = { 1800, 2656 }, kPlateD2[] = { 3720, 3163 };
inline constexpr float kHall[] = { 41.7f, 53.9f, 61.3f, 71.1f, 79.7f, 89.9f, 101.3f, 113.9f };
inline constexpr float kBasin[] = { 17.3f, 21.1f, 23.9f, 27.7f, 31.3f, 34.9f, 39.1f, 43.7f };
inline constexpr float kApHall[] = { 4.3f, 5.1f, 6.7f, 7.9f, 9.1f, 10.9f, 12.7f, 14.3f };
inline constexpr float kApBasin[] = { 2.3f, 3.1f, 3.7f, 4.3f, 5.3f, 6.1f, 7.1f, 8.3f };
inline constexpr float kErL[] = { 7.3f, 13.1f, 19.7f, 29.3f, 37.9f, 47.1f };
inline constexpr float kErR[] = { 9.1f, 15.7f, 23.3f, 31.9f, 41.3f, 53.3f };
inline constexpr float kErG[] = { 0.8f, -0.7f, 0.6f, -0.5f, 0.4f, -0.35f };

inline float fdnScale (float size) noexcept { return std::exp2 (4.0f * size - 3.0f); }
inline float coreScale (float size, bool hallClassic) noexcept { return std::exp2 ((size - 0.5f) * (hallClassic ? 4.6f : 3.0f)); }
inline float decaySeconds (int type, float decay, float feedback) noexcept
{
    float t = std::clamp (decay, 0.1f, 100.0f);
    if (type == 4 || type == 5)
        t = std::max (t * std::exp2 ((feedback - 0.5f) * 4.0f), 0.05f);
    return t;
}
inline float plateLoopSeconds (int b, float scale) noexcept
{
    return static_cast<float> (kPlateMod[b] + kPlateD1[b] + kPlateAp[b] + kPlateD2[b]) / 29761.0f * scale;
}
inline void roomDelaysSeconds (int room, float (&base)[8]) noexcept
{
    static constexpr float kRooms[5][3] = { { 24, 32, 18 }, { 6.3f, 4.1f, 3.0f }, { 9.0f, 5.5f, 3.5f }, { 7.5f, 6.5f, 3.8f }, { 5, 5, 5 } };
    const float* rm = kRooms[std::clamp (room, 0, 4)];
    const float a = rm[0], b = rm[1], c = rm[2];
    const float path[8] = { 2 * a, 2 * b, 2 * c, 2 * std::sqrt (a * a + b * b), 2 * std::sqrt (a * a + c * c), 2 * std::sqrt (b * b + c * c),
                            2 * std::sqrt (a * a + b * b + c * c), a + b + c };
    for (int k = 0; k < 8; ++k)
        base[k] = path[k] / 343.0f * (1.0f + 0.0113f * static_cast<float> (k));
}
inline float earlyReflectionScale (float erSize) noexcept { return std::exp2 ((erSize - 0.5f) * 3.0f); }
inline float earlyReflectionLevel (int type, int room, bool classic) noexcept
{
    static constexpr float kEr[] = { 0.30f, 0.30f, 0.45f, 0.25f, 0.0f, 0.25f };
    static constexpr float kErRoom[] = { 0.15f, 0.60f, 0.40f, 0.40f, 0.45f };
    if (classic && (type == 2 || type == 3))
        return 0.0f;
    return type == 4 ? kErRoom[std::clamp (room, 0, 4)] : kEr[std::clamp (type, 0, 5)];
}
inline float highShelfGain (int type, int room, float highShelfDb) noexcept
{
    const float raw = std::pow (10.0f, std::clamp (highShelfDb, -24.0f, 0.0f) * 0.05f);
    static constexpr float kRoomK[] = { 1.45f, 0.40f, 1.0f, 1.0f, 0.80f };
    return type == 5 ? 1.0f - (1.0f - raw) * 0.35f
         : type == 4 ? 1.0f - (1.0f - raw) * kRoomK[std::clamp (room, 0, 4)] : raw;
}

// Imported Hall's target for a 30 dB fall below the level at note-off.
inline float classicHallT30 (float size, float decay, float lowCut, float highShelfDb) noexcept
{
    const float sizeMul = std::exp2 (5.0f * std::clamp (size, 0.0f, 1.0f));
    // The fitted Hall tail fall target is the root-sum-square of Size and Delay terms.
    const float tsSec = 0.190f * sizeMul;
    const float tdSec = std::clamp (decay, 0.0f, 30.0f);
    const float fbX2 = highShelfDb < -1e-4f ? std::clamp (-highShelfDb / 6.0f, 0.0f, 1.0f) : 0.0f;
    // Relative fall-time factors for the filter controls.
    static constexpr float kDampX[] = { 0.0f, 0.2f, 0.35f, 0.5f, 0.7f, 1.0f };
    static constexpr float kDampY[] = { 1.083f, 1.056f, 1.0f, 0.972f, 0.944f, 0.86f };
    const float freqKnob = lowCut > 20.1f ? std::sqrt (std::clamp (std::log (lowCut / 20.0f) / std::log (600.0f), 0.0f, 1.0f)) : 0.0f;
    const float freqBKnob = std::sqrt (fbX2);
    float dampFactor = kDampY[5];
    for (int k = 0; k < 5; ++k)
        if (freqBKnob <= kDampX[k + 1])
        {
            dampFactor = kDampY[k] + (kDampY[k + 1] - kDampY[k]) * (freqBKnob - kDampX[k]) / (kDampX[k + 1] - kDampX[k]);
            break;
        }
    return std::sqrt (tsSec * tsSec + tdSec * tdSec) * dampFactor * (1.0f - 0.114f * freqKnob);
}

}}} // namespace synthyboy::synth::reverbmodel

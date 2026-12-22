// SynthyBoy - wavetable-edit: resampling of a buffer to a wavetable frame.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/wavetable_edit.h"

#include <algorithm>
#include <cstring>

namespace synthyboy::wtedit
{
namespace
{
// Cubic Hermite interpolation
float cubicHermite(float y0, float y1, float y2, float y3, float t) noexcept
{
    const float a0 = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
    const float a1 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float a2 = -0.5f * y0 + 0.5f * y2;
    const float a3 = y1;
    return ((a0 * t + a1) * t + a2) * t + a3;
}
} // namespace

void resampleBuffer(const float* in, size_t inLength, float* out, size_t outLength) noexcept
{
    if (inLength == 0 || outLength == 0)
        return;

    if (inLength == 1)
    {
        for (size_t i = 0; i < outLength; ++i)
            out[i] = in[0];
        return;
    }

    if (inLength == outLength)
    {
        std::memcpy(out, in, outLength * sizeof(float));
        return;
    }

    const double ratio = static_cast<double>(inLength) / static_cast<double>(outLength);

    for (size_t i = 0; i < outLength; ++i)
    {
        const double pos = static_cast<double>(i) * ratio;
        const size_t i1 = static_cast<size_t>(pos);
        const float t = static_cast<float>(pos - static_cast<double>(i1));

        const size_t i0 = (i1 > 0) ? (i1 - 1) : 0;
        const size_t i2 = std::min(inLength - 1, i1 + 1);
        const size_t i3 = std::min(inLength - 1, i1 + 2);

        out[i] = cubicHermite(in[i0], in[i1], in[i2], in[i3], t);
    }
}
} // namespace synthyboy::wtedit

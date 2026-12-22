// SynthyBoy - wavetable-edit: Radix-2 FFT implementation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "synthyboy/wavetable_edit.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace synthyboy::wtedit
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr size_t kTableSize = kWaveformSize; // 2048

struct TwiddleTable
{
    float cosVal[kTableSize / 2];
    float sinVal[kTableSize / 2];
    TwiddleTable() noexcept
    {
        for (size_t k = 0; k < kTableSize / 2; ++k)
        {
            const double angle = -2.0 * kPi * static_cast<double>(k) / static_cast<double>(kTableSize);
            cosVal[k] = static_cast<float>(std::cos(angle));
            sinVal[k] = static_cast<float>(std::sin(angle));
        }
    }
};

const TwiddleTable& twiddles() noexcept
{
    static const TwiddleTable t;
    return t;
}

void bitReverse(float* real, float* imag, size_t size) noexcept
{
    size_t j = 0;
    for (size_t i = 0; i < size; ++i)
    {
        if (i < j)
        {
            std::swap(real[i], real[j]);
            std::swap(imag[i], imag[j]);
        }
        size_t bit = size >> 1;
        while (bit > 0 && (j & bit))
        {
            j &= ~bit;
            bit >>= 1;
        }
        j |= bit;
    }
}

void transform(float* real, float* imag, size_t size, bool inverse) noexcept
{
    if (real == nullptr || imag == nullptr || !Radix2Fft::isPowerOfTwo(size) || size <= 1)
        return;

    bitReverse(real, imag, size);

    // Stage len == 2: twiddle is exact (1, 0)
    for (size_t i = 0; i < size; i += 2)
    {
        const float uRe = real[i], uIm = imag[i];
        const float vRe = real[i + 1], vIm = imag[i + 1];
        real[i] = uRe + vRe;
        imag[i] = uIm + vIm;
        real[i + 1] = uRe - vRe;
        imag[i + 1] = uIm - vIm;
    }

    if (size <= kTableSize)
    {
        const TwiddleTable& tw = twiddles();
        const float sinSign = inverse ? -1.0f : 1.0f;
        for (size_t len = 4; len <= size; len <<= 1)
        {
            const size_t halfLen = len >> 1;
            const size_t step = kTableSize / len;

            for (size_t i = 0; i < size; i += len)
            {
                // k == 0: twiddle is exact (1, 0)
                {
                    const size_t vIdx = i + halfLen;
                    const float uRe = real[i], uIm = imag[i];
                    const float vRe = real[vIdx], vIm = imag[vIdx];
                    real[i] = uRe + vRe;
                    imag[i] = uIm + vIm;
                    real[vIdx] = uRe - vRe;
                    imag[vIdx] = uIm - vIm;
                }
                size_t twIdx = step;
                for (size_t k = 1; k < halfLen; ++k, twIdx += step)
                {
                    const size_t uIdx = i + k;
                    const size_t vIdx = uIdx + halfLen;
                    const float wRe = tw.cosVal[twIdx];
                    const float wIm = tw.sinVal[twIdx] * sinSign;
                    const float vRe = real[vIdx], vIm = imag[vIdx];
                    const float tRe = vRe * wRe - vIm * wIm;
                    const float tIm = vRe * wIm + vIm * wRe;
                    const float uRe = real[uIdx], uIm = imag[uIdx];
                    real[uIdx] = uRe + tRe;
                    imag[uIdx] = uIm + tIm;
                    real[vIdx] = uRe - tRe;
                    imag[vIdx] = uIm - tIm;
                }
            }
        }
    }
    else
    {
        const double angleSign = inverse ? 1.0 : -1.0;
        for (size_t len = 4; len <= size; len <<= 1)
        {
            const double angle = angleSign * 2.0 * kPi / static_cast<double>(len);
            const double wstepRe = std::cos(angle);
            const double wstepIm = std::sin(angle);
            const size_t halfLen = len >> 1;

            for (size_t i = 0; i < size; i += len)
            {
                double wRe = 1.0;
                double wIm = 0.0;
                for (size_t k = 0; k < halfLen; ++k)
                {
                    const size_t uIdx = i + k;
                    const size_t vIdx = uIdx + halfLen;
                    const double vRe = static_cast<double>(real[vIdx]);
                    const double vIm = static_cast<double>(imag[vIdx]);
                    const double tRe = vRe * wRe - vIm * wIm;
                    const double tIm = vRe * wIm + vIm * wRe;
                    const double uRe = static_cast<double>(real[uIdx]);
                    const double uIm = static_cast<double>(imag[uIdx]);
                    real[uIdx] = static_cast<float>(uRe + tRe);
                    imag[uIdx] = static_cast<float>(uIm + tIm);
                    real[vIdx] = static_cast<float>(uRe - tRe);
                    imag[vIdx] = static_cast<float>(uIm - tIm);
                    const double nextWre = wRe * wstepRe - wIm * wstepIm;
                    const double nextWim = wRe * wstepIm + wIm * wstepRe;
                    wRe = nextWre;
                    wIm = nextWim;
                }
            }
        }
    }

    if (inverse)
    {
        const float invScale = 1.0f / static_cast<float>(size);
        for (size_t i = 0; i < size; ++i)
        {
            real[i] *= invScale;
            imag[i] *= invScale;
        }
    }
}
} // namespace

void Radix2Fft::forward(float* real, float* imag, size_t size) noexcept
{
    transform(real, imag, size, false);
}

void Radix2Fft::inverse(float* real, float* imag, size_t size) noexcept
{
    transform(real, imag, size, true);
}

void Radix2Fft::realToPolar(const float* timeSamples, float* magnitudes, float* phases, size_t size) noexcept
{
    if (timeSamples == nullptr || magnitudes == nullptr || phases == nullptr || !isPowerOfTwo(size))
        return;

    auto run = [&](float* real, float* imag) noexcept
    {
        std::memcpy(real, timeSamples, size * sizeof(float));
        std::memset(imag, 0, size * sizeof(float));
        forward(real, imag, size);
        const size_t numBins = (size / 2) + 1;
        for (size_t k = 0; k < numBins; ++k)
        {
            const float r = real[k];
            const float im = imag[k];
            magnitudes[k] = std::sqrt(r * r + im * im);
            phases[k] = std::atan2(im, r);
        }
    };

    if (size <= kTableSize)
    {
        float real[kTableSize];
        float imag[kTableSize];
        run(real, imag);
        return;
    }

    try
    {
        std::vector<float> real(size), imag(size);
        run(real.data(), imag.data());
    }
    catch (...) {}
}

void Radix2Fft::polarToReal(const float* magnitudes, const float* phases, float* timeSamples, size_t size) noexcept
{
    if (magnitudes == nullptr || phases == nullptr || timeSamples == nullptr || !isPowerOfTwo(size))
        return;

    auto run = [&](float* real, float* imag) noexcept
    {
        const size_t half = size / 2;
        real[0] = magnitudes[0] * std::cos(phases[0]);
        imag[0] = 0.0f;
        if (half > 0)
        {
            real[half] = magnitudes[half] * std::cos(phases[half]);
            imag[half] = 0.0f;
        }
        for (size_t k = 1; k < half; ++k)
        {
            const float r = magnitudes[k] * std::cos(phases[k]);
            const float im = magnitudes[k] * std::sin(phases[k]);
            real[k] = r;
            imag[k] = im;
            real[size - k] = r;
            imag[size - k] = -im;
        }
        inverse(real, imag, size);
        std::memcpy(timeSamples, real, size * sizeof(float));
    };

    if (size <= kTableSize)
    {
        float real[kTableSize];
        float imag[kTableSize];
        run(real, imag);
        return;
    }

    try
    {
        std::vector<float> real(size), imag(size);
        run(real.data(), imag.data());
    }
    catch (...) {}
}

} // namespace synthyboy::wtedit

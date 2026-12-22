// SynthyBoy - wavetable-edit: Comprehensive unit tests.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "synthyboy/wavetable_edit.h"
#include "synthyboy/user_content.h"
#include "test_runner.h"

#include <cmath>
#include <cstring>
#include <vector>

using namespace synthyboy::wtedit;

//==============================================================================
TEST(fft_round_trip)
{
    std::array<float, kWaveformSize> input {};
    std::array<float, kWaveformSize> real {};
    std::array<float, kWaveformSize> imag {};

    // Synthesize a complex test signal with multiple sines and saw components
    for (size_t i = 0; i < kWaveformSize; ++i)
    {
        const double t = static_cast<double>(i) / static_cast<double>(kWaveformSize);
        input[i] = static_cast<float>(0.5 * std::sin(2.0 * 3.1415926535 * t * 3.0) +
                                      0.3 * std::cos(2.0 * 3.1415926535 * t * 7.0) +
                                      0.2 * (1.0 - 2.0 * t));
        real[i] = input[i];
        imag[i] = 0.0f;
    }

    // Forward FFT followed by Inverse FFT
    Radix2Fft::forward(real.data(), imag.data(), kWaveformSize);
    Radix2Fft::inverse(real.data(), imag.data(), kWaveformSize);

    float maxErr = 0.0f;
    for (size_t i = 0; i < kWaveformSize; ++i)
    {
        const float err = std::fabs(real[i] - input[i]);
        if (err > maxErr)
            maxErr = err;
        CHECK(std::fabs(imag[i]) < 1e-5f);
    }
    CHECK(maxErr < 1e-5f);

    // Test realToPolar -> polarToReal round trip
    std::array<float, kNumFftBins + 1> mags {};
    std::array<float, kNumFftBins + 1> phases {};
    std::array<float, kWaveformSize> reconstructed {};

    Radix2Fft::realToPolar(input.data(), mags.data(), phases.data(), kWaveformSize);
    Radix2Fft::polarToReal(mags.data(), phases.data(), reconstructed.data(), kWaveformSize);

    float maxPolarErr = 0.0f;
    for (size_t i = 0; i < kWaveformSize; ++i)
    {
        const float err = std::fabs(reconstructed[i] - input[i]);
        if (err > maxPolarErr)
            maxPolarErr = err;
    }
    CHECK(maxPolarErr < 1e-5f);
}

//==============================================================================
TEST(wavetable_model_invariants)
{
    Wavetable wt("TestWT");
    CHECK_EQ(wt.name(), "TestWT");
    CHECK_EQ(wt.numFrames(), 1u);
    CHECK_EQ(wt.getFrame(0).data.size(), kWaveformSize);

    // Metadata
    wt.setAuthor("Test Author");
    wt.setComment("Unit test wavetable");
    wt.setSampleRate(48000.0);
    CHECK_EQ(wt.author(), "Test Author");
    CHECK_EQ(wt.comment(), "Unit test wavetable");
    CHECK_NEAR(wt.sampleRate(), 48000.0, 1e-3);

    // Duplicate frame
    CHECK(wt.duplicateFrame(0));
    CHECK_EQ(wt.numFrames(), 2u);

    // Insert frame
    Frame customFrame;
    customFrame[0] = 0.75f;
    CHECK(wt.insertFrame(1, customFrame));
    CHECK_EQ(wt.numFrames(), 3u);
    CHECK_NEAR(wt.getFrame(1)[0], 0.75f, 1e-6);

    // Move frame
    CHECK(wt.moveFrame(1, 0));
    CHECK_NEAR(wt.getFrame(0)[0], 0.75f, 1e-6);

    // Remove frame
    CHECK(wt.removeFrame(0));
    CHECK_EQ(wt.numFrames(), 2u);

    // Cannot remove below 1 frame
    CHECK(wt.removeFrame(0));
    CHECK_EQ(wt.numFrames(), 1u);
    CHECK(!wt.removeFrame(0)); // Should fail, preserving 1 frame
    CHECK_EQ(wt.numFrames(), 1u);

    // Fill up to max capacity
    while (wt.numFrames() < kMaxFrames)
        wt.duplicateFrame(0);
    CHECK_EQ(wt.numFrames(), kMaxFrames);
    CHECK(!wt.duplicateFrame(0)); // Cannot exceed 256 frames
    CHECK(!wt.insertFrame(0, customFrame));
}

namespace
{
/** The samples of the "data" chunk of a 32-bit float WAV written by exportWav (nullptr when there is no such chunk). */
const float* dataChunkOf(const std::vector<uint8_t>& wav, uint32_t& bytes)
{
    for (size_t i = 12; i + 8 <= wav.size();)
    {
        uint32_t size = 0;
        std::memcpy(&size, wav.data() + i + 4, 4);
        if (std::memcmp(wav.data() + i, "data", 4) == 0)
        {
            bytes = size;
            return reinterpret_cast<const float*>(wav.data() + i + 8);
        }
        i += 8 + size + (size & 1u);
    }
    return nullptr;
}
} // namespace

TEST(wav_export_writes_the_frames_the_clm_chunk_and_the_single_cycle)
{
    Wavetable original("ExportTest");
    original.clear();
    for (size_t f = 0; f < 3; ++f)
    {
        Frame frame;
        for (size_t i = 0; i < kWaveformSize; ++i)
            frame[i] = static_cast<float>(0.8 * std::sin(2.0 * 3.1415926535 * (f + 1) * static_cast<double>(i) / static_cast<double>(kWaveformSize)));
        original.insertFrame(f, frame);
    }
    CHECK_EQ(original.numFrames(), 4u); // 1 cleared + 3 inserted

    ExportOptions opt32;
    opt32.format = ExportFormat::Wav32BitFloat;
    opt32.writeClmChunk = true;
    std::vector<uint8_t> wav32;
    CHECK(exportWav(original, opt32, wav32));
    bool foundClm = false;
    for (size_t i = 0; i + 4 < wav32.size(); ++i)
        foundClm = foundClm || std::memcmp(wav32.data() + i, "clm ", 4) == 0;
    CHECK(foundClm);
    uint32_t bytes = 0;
    const float* samples = dataChunkOf(wav32, bytes);
    CHECK(samples != nullptr);
    CHECK_EQ(bytes, static_cast<uint32_t>(4 * kWaveformSize * sizeof(float)));
    if (samples != nullptr)
        for (size_t f = 0; f < 4; ++f)
            for (size_t i = 0; i < kWaveformSize; ++i)
                CHECK_NEAR(samples[f * kWaveformSize + i], original.getFrame(f)[i], 1e-6);

    ExportOptions opt16;
    opt16.format = ExportFormat::Wav16Bit;
    std::vector<uint8_t> wav16;
    CHECK(exportWav(original, opt16, wav16));
    CHECK(wav16.size() < wav32.size());

    ExportOptions optSingle;
    optSingle.format = ExportFormat::SingleCycle;
    optSingle.singleFrameIndex = 1;
    std::vector<uint8_t> single;
    CHECK(exportWav(original, optSingle, single));
    samples = dataChunkOf(single, bytes);
    CHECK(samples != nullptr);
    CHECK_EQ(bytes, static_cast<uint32_t>(kWaveformSize * sizeof(float)));
    if (samples != nullptr)
        for (size_t i = 0; i < kWaveformSize; ++i)
            CHECK_NEAR(samples[i], original.getFrame(1)[i], 1e-5);
}

// The RIFF, WAVE and "fmt " bytes of every WAV writer (synthyboy/wav_header.h), written out: encodeWav (16 bit mono, 24 bit stereo, float) and
// exportWav (16 bit without the clm chunk, float with it: the clm chunk stands between "fmt " and "data").
TEST(wav_writers_write_these_header_bytes)
{
    const float l[2] = { 0.0f, 0.5f }, r[2] = { 0.25f, -0.5f };
    const std::vector<uint8_t> mono16 = synthyboy::encodeWav(l, nullptr, 1, 44100, 16);
    const uint8_t wantMono16[44] = { 'R', 'I', 'F', 'F', 0x26, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0, 0x44, 0xAC, 0, 0,
                                     0x88, 0x58, 0x01, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 2, 0, 0, 0 };
    CHECK_EQ(mono16.size(), size_t(46));
    CHECK(mono16.size() >= 44 && std::memcmp(mono16.data(), wantMono16, 44) == 0);

    const std::vector<uint8_t> stereo24 = synthyboy::encodeWav(l, r, 2, 48000, 24);
    const uint8_t wantStereo24[44] = { 'R', 'I', 'F', 'F', 0x30, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0, 0x80, 0xBB, 0, 0,
                                       0x00, 0x65, 0x04, 0, 6, 0, 24, 0, 'd', 'a', 't', 'a', 12, 0, 0, 0 };
    CHECK_EQ(stereo24.size(), size_t(56));
    CHECK(stereo24.size() >= 44 && std::memcmp(stereo24.data(), wantStereo24, 44) == 0);

    const std::vector<uint8_t> float32 = synthyboy::encodeWav(l, nullptr, 2, 44100, 32);
    const uint8_t wantFloat32[44] = { 'R', 'I', 'F', 'F', 0x2C, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 3, 0, 1, 0, 0x44, 0xAC, 0, 0,
                                      0x10, 0xB1, 0x02, 0, 4, 0, 32, 0, 'd', 'a', 't', 'a', 8, 0, 0, 0 };
    CHECK(float32.size() == 52 && std::memcmp(float32.data(), wantFloat32, 44) == 0);

    Wavetable one;
    ExportOptions o16;
    o16.format = ExportFormat::Wav16Bit;
    o16.writeClmChunk = false;
    std::vector<uint8_t> e16;
    CHECK(exportWav(one, o16, e16));
    const uint32_t data16 = static_cast<uint32_t>(one.numFrames() * kWaveformSize * 2), riff16 = 36 + data16;
    const uint8_t wantE16[44] = { 'R', 'I', 'F', 'F', uint8_t(riff16), uint8_t(riff16 >> 8), uint8_t(riff16 >> 16), uint8_t(riff16 >> 24), 'W', 'A', 'V', 'E',
                                  'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0, 0x44, 0xAC, 0, 0, 0x88, 0x58, 0x01, 0, 2, 0, 16, 0,
                                  'd', 'a', 't', 'a', uint8_t(data16), uint8_t(data16 >> 8), uint8_t(data16 >> 16), uint8_t(data16 >> 24) };
    CHECK_EQ(e16.size(), size_t(44) + data16);
    CHECK(e16.size() >= 44 && std::memcmp(e16.data(), wantE16, 44) == 0);

    ExportOptions o32;
    o32.format = ExportFormat::Wav32BitFloat;
    std::vector<uint8_t> e32;
    CHECK(exportWav(one, o32, e32));
    const uint32_t data32 = static_cast<uint32_t>(one.numFrames() * kWaveformSize * 4), riff32 = static_cast<uint32_t>(e32.size() - 8);
    const uint8_t wantE32[36] = { 'R', 'I', 'F', 'F', uint8_t(riff32), uint8_t(riff32 >> 8), uint8_t(riff32 >> 16), uint8_t(riff32 >> 24), 'W', 'A', 'V', 'E',
                                  'f', 'm', 't', ' ', 16, 0, 0, 0, 3, 0, 1, 0, 0x44, 0xAC, 0, 0, 0x10, 0xB1, 0x02, 0, 4, 0, 32, 0 };
    const uint8_t wantClm[8] = { 'c', 'l', 'm', ' ', 50, 0, 0, 0 };
    const uint8_t wantData32[8] = { 'd', 'a', 't', 'a', uint8_t(data32), uint8_t(data32 >> 8), uint8_t(data32 >> 16), uint8_t(data32 >> 24) };
    CHECK_EQ(e32.size(), size_t(36 + 8 + 50 + 8) + data32);
    CHECK(e32.size() >= 102 && std::memcmp(e32.data(), wantE32, 36) == 0);
    CHECK(e32.size() >= 102 && std::memcmp(e32.data() + 36, wantClm, 8) == 0);
    CHECK(e32.size() >= 102 && std::memcmp(e32.data() + 94, wantData32, 8) == 0);
}

// SynthyBoy - wavetable-edit: the wavetable data model, FFT, resampling and WAV export.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace synthyboy::wtedit
{
/// Standard samples per wavetable frame.
constexpr size_t kWaveformSize = 2048;

/// Maximum number of frames supported in a wavetable.
constexpr size_t kMaxFrames = 256;

/// Nyquist harmonic count (bins 1..1024, with bin 0 being DC).
constexpr size_t kNumFftBins = 1024;

//==============================================================================
/// A single single-cycle waveform frame of 2048 floating-point samples.
struct Frame
{
    std::array<float, kWaveformSize> data {};

    Frame() noexcept { data.fill(0.0f); }

    float& operator[] (size_t index) noexcept { return data[index]; }
    const float& operator[] (size_t index) const noexcept { return data[index]; }

    float* sampleData() noexcept { return data.data(); }
    const float* sampleData() const noexcept { return data.data(); }
};

//==============================================================================
/// Metadata and frame collection of a wavetable.
class Wavetable
{
public:
    Wavetable();
    explicit Wavetable(const std::string& name);

    /// Name of the wavetable.
    const std::string& name() const noexcept { return name_; }
    void setName(const std::string& name) { name_ = name; }

    /// Author metadata.
    const std::string& author() const noexcept { return author_; }
    void setAuthor(const std::string& author) { author_ = author; }

    /// Free-form comments or description.
    const std::string& comment() const noexcept { return comment_; }
    void setComment(const std::string& comment) { comment_ = comment; }

    /// Native sample rate associated with the wavetable (default 44100).
    double sampleRate() const noexcept { return sampleRate_; }
    void setSampleRate(double sr) noexcept { sampleRate_ = sr; }

    /// Current number of frames (1..256).
    size_t numFrames() const noexcept { return frames_.size(); }

    /// Access frame by 0-based index.
    const Frame& getFrame(size_t index) const;
    Frame& getFrame(size_t index);

    /// Replace frame at index. Returns false if index is out of range.
    bool setFrame(size_t index, const Frame& frame);

    /// Insert a new frame at index (0..numFrames). Returns false if table is at capacity (256).
    bool insertFrame(size_t index, const Frame& frame);

    /// Duplicate frame at index into index + 1. Returns false if table is at capacity or index invalid.
    bool duplicateFrame(size_t index);

    /// Remove frame at index. Minimum 1 frame is always preserved. Returns false on failure.
    bool removeFrame(size_t index);

    /// Relocate a frame from fromIndex to toIndex.
    bool moveFrame(size_t fromIndex, size_t toIndex);

    /// Clear all frames and reset to a single default sawtooth frame.
    void initDefault();

    /// Clear table to a single silent frame.
    void clear();

    /// Reserve space for frames.
    void reserve(size_t count) { frames_.reserve(count); }

    /// Direct frame vector access.
    const std::vector<Frame>& frames() const noexcept { return frames_; }
    std::vector<Frame>& frames() noexcept { return frames_; }

private:
    std::string name_ { "Default" };
    std::string author_ {};
    std::string comment_ {};
    double sampleRate_ { 44100.0 };
    std::vector<Frame> frames_;
};

//==============================================================================
/// Radix-2 Cooley-Tukey Fast Fourier Transform (in-place and out-of-place).
class Radix2Fft
{
public:
    /// Returns true if N is a non-zero power of 2.
    static constexpr bool isPowerOfTwo(size_t n) noexcept
    {
        return n > 0 && ((n & (n - 1)) == 0);
    }

    /// Forward FFT: converts complex time-domain (real, imag) into frequency spectrum.
    static void forward(float* real, float* imag, size_t size) noexcept;

    /// Inverse FFT: converts frequency spectrum back to time domain, dividing by size.
    static void inverse(float* real, float* imag, size_t size) noexcept;

    /// Transforms 2048 real samples into magnitudes [0..1024] and phases [0..1024].
    static void realToPolar(const float* timeSamples, float* magnitudes, float* phases, size_t size = kWaveformSize) noexcept;

    /// Synthesizes 2048 real samples from magnitudes [0..1024] and phases [0..1024].
    static void polarToReal(const float* magnitudes, const float* phases, float* timeSamples, size_t size = kWaveformSize) noexcept;
};

/// Resamples buffer of arbitrary inLength to 2048 samples using cubic interpolation.
void resampleBuffer(const float* in, size_t inLength, float* out, size_t outLength = kWaveformSize) noexcept;

//==============================================================================
/// Wavetable audio export formats.
enum class ExportFormat
{
    Wav16Bit,       ///< 16-bit PCM WAV, 44.1 kHz, 2048 samples per frame.
    Wav32BitFloat,  ///< 32-bit IEEE Float WAV, 44.1 kHz, 2048 samples per frame.
    SingleCycle     ///< Single-cycle 2048-sample WAV of a specific frame.
};

struct ExportOptions
{
    ExportFormat format { ExportFormat::Wav32BitFloat };
    size_t singleFrameIndex { 0 };      ///< Frame index when format == SingleCycle.
    uint32_t sampleRate { 44100 };
    bool writeClmChunk { true };   ///< Writes classic wavetable synth-compatible 'clm ' RIFF chunk with "<!>2048".
};

/// Encodes wavetable into WAV byte buffer.
bool exportWav(const Wavetable& wt, const ExportOptions& options, std::vector<uint8_t>& outBytes);

} // namespace synthyboy::wtedit

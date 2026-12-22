// SynthyBoy - core/fx-extra-b: classic wavetable synth FX 'Convolve' (Partitioned FFT convolution reverb/IR processor).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../include/synthyboy/convolve_shape.h"
#include "conv_plan.h"
#include "fft.h"
#include "real_fft.h"

namespace synthyboy::fx
{
/** Zero-latency non-uniform partitioned FFT convolution reverb matching the classic wavetable synth Convolve FX module.
    Controls per classic wavetable synth manual p.164-165:
      - IMPULSE: loaded via loadIr(data, frames, channels, irRate)
      - SIZE: Time stretch / contract factor (0.25 .. 4.0)
      - TONE: Spectral tilt filter (-1.0 .. +1.0)
      - phi MIN: Minimum phase conversion via cepstrum
      - PRE-DLY: Pre-delay in seconds or beat division
      - BPM: Pre-delay tempo sync flag
      - ATTACK: Impulse attack / fade-in time
      - DECAY: Impulse decay / shortening
      - DAMP: High-frequency damping over time
      - IR GAIN: Impulse gain in dB (-40 .. +24 dB)
      - MIX: Wet/dry mix (0.0 .. 1.0)
      - LEVEL: Output trim in dB
    Partitions: 128-sample direct head FIR + 3 non-uniform frequency-domain stages (128 / 1024 / 8192 per conv_plan.h),
    with staggered multi-tick scheduling to eliminate RT audio spikes.
    True zero latency: latency() == 0.
    Audio thread real-time safe: no allocations, locks, or system calls in process().
    IR length cap: 524,288 frames (~10.9 seconds at 48 kHz). */
class Convolve
{
public:
    static constexpr int kPartitionSize = 128;
    static constexpr int kFftSize = 256;
    static constexpr int kMaxIrFrames = kConvolveMaxIrFrames;
    static constexpr double kMaxIrSeconds = 10.0;

    struct Params
    {
        float size = 1.0f;         // 0.25 .. 4.0 (stretch/contract)
        float tone = 0.0f;         // -1.0 .. +1.0 (spectral tilt)
        bool minimumPhase = false; // phi MIN (cepstral min-phase conversion)
        float preDelay = 0.0f;     // seconds (0.0 .. 1.0)
        bool bpm = false;          // pre-delay tempo sync
        double tempoBpm = 120.0;
        double preDelayBeats = 0.25;
        float attack = 0.0f;       // seconds (fade-in)
        float decay = 0.0f;        // 0.0 = full decay, >0 shortens IR
        float damp = 0.0f;         // 0.0 .. 1.0 HF damping
        float irGain = 0.0f;       // dB (-40 .. +24)
        float mix = 1.0f;          // 0.0 (dry) .. 1.0 (wet)
        float level = 0.0f;        // output level in dB
        double hostRate = 0.0;     // the rate of the host (the engine runs the effects oversampled): the classic wavetable synth law scales the impulse by hostRate / sampleRate, the level of classic wavetable synth, which convolves at the host rate
        bool classicLaw = false;     // convolve.law = classic wavetable synth: the impulse is normalised to the peak 1 before IR GAIN, `decay` is the T60 of an exponential envelope in seconds, `size` reaches 0.1 .. 10
    };

    Params params;

    Convolve();
    ~Convolve() = default;

    /** Allocates real-time FFT and history buffers for the given sample rate and max block size. (non-RT) */
    void prepare (double sampleRate, int maxBlock);

    /** Resets the internal state of all filter partitions and delay buffers. (RT safe) */
    void reset() noexcept;

    /** Processes stereo in-place audio blocks. Block size n can be 1 to maxBlock. (RT safe) */
    void process (float* l, float* r, int n) noexcept;

    /** Reports processing latency in frames (0 for zero-latency partitioned convolution). */
    int latency() const noexcept { return 0; }

    /** Loads and partitions an impulse response. Channels: 1 (mono) or 2 (interleaved stereo). (non-RT) */
    bool loadIr (const float* data, int frames, int channels, double irRate);

    /** The impulse as loadIr () would cut it into partitions (stretched by `size`, shaped by attack, decay, damp and phi MIN, scaled by IR GAIN and the classic wavetable synth law), without the partitions:
        `params` as set, the raw impulse as given. Returns the number of frames of both channels. (non-RT) For the loudness model of a bypassed Convolve (fx_makeup.h). */
    int shapedIr (const float* data, int frames, int channels, double irRate, std::vector<float>& irL, std::vector<float>& irR);

    /** The corner (Hz) of the first order TONE filter of the classic wavetable synth law for a knob of -100 .. 100. */
    static double toneCornerHz (double toneKnob) noexcept;

    /** Total heap bytes held by the active partitions, delay lines and state buffers. */
    size_t memoryBytes() const noexcept;

private:
    static constexpr int kIrCrossfadeSamples = 64; // ~1.3 ms at 48 kHz for click-free IR switching

    struct StageState
    {
        int blockSize = 0;
        int fftSize = 0;
        int binStride = 0;
        int numPartitions = 0;
        int fdlHead = 0;
        std::vector<float> specReL, specImL, specReR, specImR;
        std::vector<float> fdlReL, fdlImL, fdlReR, fdlImR;
        std::vector<float> overlapL, overlapR;
        std::vector<float> inBufL[2], inBufR[2];
        std::vector<float> outBufL[2], outBufR[2];
        std::vector<float> accumReL, accumImL, accumReR, accumImR;

        void clear();
        void resetState() noexcept;
        size_t bytes() const noexcept;
    };

    double m_sampleRate = 48000.0;
    int m_maxBlock = 512;

    RealFft m_realFft[3];

    // Stored raw IR
    std::vector<float> m_rawIr;
    int m_rawFrames = 0;
    int m_rawChannels = 1;
    double m_rawIrRate = 48000.0;

    // Active partitioned IR
    // Head: first kPartitionSize samples stored time-reversed for forward sequential SIMD dot product
    std::vector<float> m_headRevL;
    std::vector<float> m_headRevR;
    int m_headStart = 0; // first index in [0, kPartitionSize] with non-zero head tap (4-aligned)

    // Non-uniform tail stages (stage 0: 128, stage 1: 1024, stage 2: 8192)
    ConvPlan m_plan {};
    StageState m_stages[3];
    bool m_hasTail = false;

    // Real-time state
    // Head history circular buffer (size kPartitionSize * 2 for seamless linear access)
    std::vector<float> m_headHistoryL;
    std::vector<float> m_headHistoryR;
    int m_headHistPos = 0;

    // Input block accumulator for tail ticks (size kPartitionSize)
    std::vector<float> m_blockInL;
    std::vector<float> m_blockInR;
    int m_blockPos = 0;
    uint64_t m_tick = 0;

    // Tail time-domain output block for the active 128-sample tick (size kPartitionSize)
    std::vector<float> m_currentTailBlockL;
    std::vector<float> m_currentTailBlockR;

    // Pre-allocated scratch buffer for RealFft inverse() in process() (max active fftSize)
    std::vector<float> m_scratchTime;

    // Pre-delay buffer
    std::vector<float> m_preDelayBufL;
    std::vector<float> m_preDelayBufR;
    int m_preDelayCapacity = 0;
    int m_preDelayWritePos = 0;

    // Real-time 1-pole tilt filter states and cached coefficients
    float m_toneStateL = 0.0f;
    float m_toneStateR = 0.0f;
    float m_tiltAlpha = 0.1f;
    float m_cachedTone = 0.0f;
    bool m_cachedClassicLaw = false;
    bool m_toneCacheValid = false;
    float m_cachedLowGain = 1.0f;
    float m_cachedHighGain = 1.0f;
    float m_cachedClassicAlpha = 0.0f;

    // Click-free IR switch crossfade state
    bool m_hasProcessed = false;
    float m_lastWetL = 0.0f;
    float m_lastWetR = 0.0f;
    float m_xfadeFromL = 0.0f;
    float m_xfadeFromR = 0.0f;
    int m_xfadeRemaining = 0;

    int shapeIr (std::vector<float>& irL, std::vector<float>& irR) const;
    void rebuildPartitions();
    void accumulateStageRange (int stageIdx, int channel, int pStart, int pEnd) noexcept;
    void finishStageChannel (int stageIdx, int channel, float* outBlock) noexcept;
    void advanceTailTick() noexcept;
    static void convertToMinimumPhase (std::vector<float>& ir, const Radix2FFT& fft);
};
} // namespace synthyboy::fx

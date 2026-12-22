// SynthyBoy - core/filters-extra: Unified classic wavetable synth filter interface.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "synthyboy/filters/filter_types.h"

namespace synthyboy::filters
{

inline constexpr float kMGLow12MinCutoffHz = 8.0f;

inline constexpr float minCutoffHz (FilterType type) noexcept
{
    return type == FilterType::MGLow12 ? kMGLow12MinCutoffHz : 20.0f;
}

struct PZCurvePoint
{
    float x = 0.0f; // normalized log frequency [0, 1] (20 Hz .. 20 kHz)
    float y = 0.0f; // gain in dB [-60, +60]
};

/** Plain C++ parameter struct for classic wavetable synth filter models. */
struct FilterParams
{
    float cutoff = 1000.0f;  // Primary cutoff / center frequency in Hz; the floor depends on the model
    float resonance = 0.0f; // Resonance / Q factor [0.0f, 1.0f]
    float drive = 0.0f;     // Input drive / saturation [0.0f, 1.0f]
    float var = 0.0f;       // Contextual Var parameter [0.0f, 1.0f] (FAT, FREQ, MORPH, etc.)
    float blend = 0.0f;     // Blend / morph / style parameter [0.0f, 1.0f]
    float mix = 1.0f;       // Dry/wet mix [0.0f, 1.0f] (1.0f = 100% wet)
    bool jump = false;      // quality.no_smoothing (engine): the smoothed cutoff and resonance are set to their targets at once
    bool fastCutoff = false;  // Rapid pitch tracking for the imported MG Low 12 model.
    bool linearLadderFeedback = false; // Imported MG Low 12 resonance follows the measured linear feedback law.
    bool classicImported = false; // Enable the measured transfer laws for the classic filter models.
    float classicDriveGain = 1.0f; // Precomputed drive scale for imported models that apply linear gain before feedback clipping.
    float classicDriveKnee = 0.0f; // Imported phaser: > 0 is the knee of the cubic input stage (small signal gain classicDriveGain), 0 = the tanh stage of the native drive.
    float classicDriveLoopKnee = 0.0f; // Imported phaser on the voice path: > 0 = the cubic stage also saturates the sum of the drive-scaled input and the resonance feedback, at this factor of the knee of the input stage (0 = the feedback is linear).
    float cutoffRampFrom = 0.0f; // When > 0, ramp log2(cutoff) linearly from this Hz across the call (imported continuous modulation).
    int phaserStages = 0;   // Imported phaser (Phs types): the number of all-pass sections of the source type (2, 4, 6, 8); 0 = the native phaser
    bool phaserNegative = false; // Imported phaser: the output is the input minus the all-pass output (the N types of the source), else plus (P)
    bool phaserVar = false;      // Imported L6 / H6 / HL6 phaser: Var sets the corner of the one pole filters of the all-pass branch; the plain Phase types ignore Var
    int coefHold = 1;       // Tier low (engine): the smoothed cutoff and resonance that the filter runs on are updated every coefHold samples (1 = every sample)
};

class FilterImpl;

/** Prebuilt delay arena for Filter::adoptDelayArena (built off the audio thread). */
struct DelayArenaData
{
    std::vector<float> buf;
    double sampleRate = 44100.0;
    size_t combLen = 0;
    size_t diffLen[8] = {};
    size_t revLen[4] = {};
    size_t ap0Len = 0, ap1Len = 0;
    size_t groupLen[3] = {};
};

/**
 * Real-time safe classic wavetable synth filter instance.
 *
 * All 80 filter types from the classic wavetable synth manual are supported.
 * Memory allocation is performed only during prepare(); process() is lock-free and allocation-free.
 */
class Filter
{
public:
    Filter();
    ~Filter();

    Filter (const Filter&) = delete;
    Filter& operator= (const Filter&) = delete;
    Filter (Filter&&) noexcept;
    Filter& operator= (Filter&&) noexcept;

    /**
     * Prepares internal delay buffers and smoothers for the given sample rate.
     * Allowed to allocate memory. Safe across sample rates [22050.0, 192000.0].
     */
    void prepare (double sampleRate);
    void prepare (double sampleRate, bool allocDelays);
    static bool needsDelays (int type) noexcept;
    static DelayArenaData makeDelayArena (double sampleRate);
    void prepareDelays();
    void adoptDelayArena (DelayArenaData&& arena) noexcept;
    bool hasDelays() const noexcept;

    /** Silences state buffers and resets smoothing filters to current parameter targets. */
    void reset() noexcept;

    /** The block after the round trip of the imported phaser's double rate chain (the latency and phase the phaser gives its own input); `slot` 0 .. 7 are independent branches
        (the dry branch of the Wet mix, the output of the filter beside it, the sends of a source). In place is allowed; the state is cleared by reset (). */
    void matchPhaserLatency (const float* in, float* out, int numSamples, int slot) noexcept;

    /** Sets active filter type from FilterType enum or integer index [0, 79]. */
    void setType (int type) noexcept;

    /** Returns currently selected filter type index. */
    int getType() const noexcept;

    /** Updates target filter parameters. */
    void setParams (const FilterParams& params) noexcept;

    /** Returns current filter parameters. */
    const FilterParams& getParams() const noexcept;

    /** Sets the drawn PZ SVF frequency-response curve (up to 16 ordered log-freq/dB points). Empty/flat = identity. */
    void setPZCurve (const PZCurvePoint* points, int count) noexcept;

    /** Processes a single sample (real-time safe, no allocation). */
    float process (float in) noexcept;

    /** Alias for process(float) for single-sample processing. */
    float processSample (float in) noexcept { return process (in); }

    /**
     * Processes a block of samples (real-time safe, no allocation).
     * @param in Input audio buffer.
     * @param out Output audio buffer (may be identical to in for in-place processing).
     * @param numSamples Number of samples to process (1 to 4096).
     * Cutoff and resonance come from setParams (); both are smoothed inside (the cutoff as a pitch).
     */
    void process (const float* in, float* out, int numSamples) noexcept;
    /** Processes a block of samples with instantaneous per-sample cutoff frequencies (Hz) for audio-rate cutoff modulation. */
    void processWithCutoffs (const float* in, float* out, const float* cutoffs, int numSamples) noexcept;
    static void processBothWithCutoffs (Filter& a, Filter& b, const float* inA, float* outA, const float* cutA,
                                        const float* inB, float* outB, const float* cutB, int numSamples) noexcept;

    /**
     * The two filters of a stereo pair in one pass: the same samples as `a.process (inA, outA, n); b.process (inB, outB, n);` to the last bit, with the arithmetic
     * of the two done side by side (NEON on ARM). Returns false, having done nothing, when there is no pair kernel for the case: a build without NEON, a type
     * other than Scream LP / BP, EMS Ladder, MG Ladder, Diffusor, Allpasses (Smear), the twelve Multi SVF types (LH .. NN) and the nine Flanges types (Cmb, Flg,
     * Phs L / H / HL) and Ring Mod / Ring Mod x2, two filters of different type or sample rate or coefficient hold, or a Diffusor whose two sides run a different number of stages; the
     * caller then calls process () twice. The four buffers must not overlap, except in with its own out.
     */
    static bool processPair (Filter& a, Filter& b, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept;
    /**
     * `a.process (inA, outA, n); b.process (inB, outB, n);` to the last bit, with b reading and writing a's cache of tangents and powers for the call: the two sides of a stereo
     * pair with the same cutoff (the pan of the filter is 0) ask for the same arguments, so b finds what a just computed. For the types the pair kernel does not cover.
     */
    static void processBoth (Filter& a, Filter& b, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept;
    /** Tests: the pair kernel in its reference form (two plain floats per value, any platform), and whether processPair () has a kernel in this build. */
    static bool processPairReference (Filter& a, Filter& b, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept;
    static bool pairKernelAvailable() noexcept;

    /** In-place block processing convenience overload. */
    void process (float* inOut, int numSamples) noexcept
    {
        process (inOut, inOut, numSamples);
    }

private:
    std::unique_ptr<FilterImpl> impl_;
};

} // namespace synthyboy::filters

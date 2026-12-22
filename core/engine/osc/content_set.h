// SynthyBoy - engine: the decoded content of a state (user wavetables, samples with their analysis, multisample instruments, drawn curves).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "synthyboy/content_state.h"
#include "synthyboy/content_store.h"
#include "synthyboy/filters/filter.h"
#include "synthyboy/multisample/multisample.h"
#include "synthyboy/sampleosc/sample_data.h"
#include "synthyboy/spectral/spectral.h"
#include "wavetable_bank.h"

namespace synthyboy
{
namespace synth
{
/** Everything the audio thread reads of the content section, decoded off the audio thread (IEngine::setContent / setContentStore) and handed over as one
    immutable object: the voices keep raw pointers into it, the engine frees it only when no block uses it any more. */
struct ContentSet
{
    /** index 0 .. 3 = oscillator 1 .. 4, 4 = the noise source */
    struct Sample
    {
        bool valid = false;
        sampleosc::SampleData data;
        sampleosc::SampleView view;
        spectral::Analysis analysis;
        std::vector<float> manualSlices;                      // content.samples[].slices
        std::vector<sampleosc::SampleData::Onset> onsets;     // for the Auto slice mode
    };
    Sample sample[5];
    std::shared_ptr<const Wavetable> userTable[4];
    std::unique_ptr<multisample::Instrument> instrument[4];
    std::vector<float> remap[4][4];                           // 257 points or empty (identity)
    std::vector<float> specFilterX[4], specFilterY[4];        // the drawn spectral filter mask (empty = flat)
    std::vector<float> shaper[2], shaperInt[2];               // the X-Shaper curves A and B: 513 points, and their cumulative integral (513 values); empty = the identity
    std::vector<filters::PZCurvePoint> filterCurve[3];        // PZ SVF drawn curves: 0 = filter1, 1 = filter2, 2 = fxfilter (empty = flat/identity)
    /** The impulse response of Convolve (content.impulses[0]): interleaved stereo float frames. Shared so a rebuild running on the helper thread keeps it alive. */
    struct Impulse
    {
        std::vector<float> data;
        int frames = 0;
        double rate = 48000.0;
    };
    std::shared_ptr<const Impulse> impulse;
    /** Rough memory use in bytes: per-set content (samples, impulses) plus each newly created user Wavetable counted once
        (tables reused from WavetableRegistry or shared across oscillators in the same ContentSet are not double-counted;
        see WavetableRegistry::totalMemoryBytes () for live process-wide shared wavetable RAM). */
    size_t bytes = 0;

    ContentSet() = default;
    ContentSet (const ContentSet&) = delete;
    ContentSet& operator= (const ContentSet&) = delete;

    /** Decodes `content` with `store` (null store: only what needs no file). `spectralMask` bits 0..3 gate spectral::Analysis::build for osc 1..4. Not real time. */
    static std::unique_ptr<ContentSet> build (const StateContent& content, const IContentStore* store, unsigned spectralMask = 0xFu);
};

/** A drawn curve (points with power) sampled at 257 positions. */
std::vector<float> sampleCurve257 (const std::vector<ContentPoint>& points);
/** The same at 513 positions (the X-Shaper curves). */
std::vector<float> sampleCurve513 (const std::vector<ContentPoint>& points);
} // namespace synth
} // namespace synthyboy

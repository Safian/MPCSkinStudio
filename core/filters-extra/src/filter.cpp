// SynthyBoy - core/filters-extra: Filter implementation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

// The pair kernels below (processPairT) do, per lane, the operations of the scalar functions one by one. On AArch64 GCC would fuse a * b + c in the scalar functions
// of this file (and not in the NEON forms), so here, where the kernels are used, nothing is fused: the two paths give the same samples, and the 64 bit build the
// samples of the 32 bit one (whose FPU has no fused form). Same rule and same pragma as core/engine/dsp/simd.h. It stands BEFORE the includes: the scalar
// functions live in filter_dsp.h, and the pragma acts on what is defined after it.
#if (defined(__arm__) || (defined(__aarch64__) && defined(__linux__))) && defined(__GNUC__) && !defined(__clang__)
 #pragma GCC optimize ("fp-contract=off")
#endif

#include "synthyboy/filters/filter.h"
#include "filter_dsp.h"
#include "filter_lanes.h"


#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace synthyboy::filters
{

// The imported Multi LH (a low pass at the cutoff, then a high pass whose corner the Var knob sets): the reference's high pass corner is absolute, independent of the cutoff:
// MIDI note 0 (8.1758 Hz) at Var 0 up to 128 semitones above it at Var 100, exponentially in Var (measured 107 / 326 / 1000 / 3038 / 13130 Hz at Var 35 / 50 / 65 / 80 / 100
// against 107 / 327 / 1000 / 3030 / 13290 Hz of the law, and the second section is a 12 dB per octave high pass).
static float importedLhHighPassHz (float var) noexcept
{
    return 8.175799f * std::exp2 (std::max (0.0f, std::min (var, 1.0f)) * (128.0f / 12.0f));
}

// Q of the low pass section of the imported LH over Reso (peak above the passband at Reso 10 / 20 / 35 / 50 / 75 / 100: 1.7 / 3.6 / 6.0 / 8.4 / 12.2 / 19.2 dB), interpolated in the logarithm.
static float importedLhQ (float res) noexcept
{
    static constexpr float kRes[] = { 0.0f, 0.1f, 0.2f, 0.35f, 0.5f, 0.75f, 1.0f };
    static constexpr float kQ[] = { 0.5f, 1.08f, 1.42f, 1.93f, 2.59f, 4.04f, 9.07f };
    const float r = std::max (0.0f, std::min (res, 1.0f));
    int i = 0;
    while (i < 5 && r > kRes[i + 1])
        ++i;
    const float t = (r - kRes[i]) / (kRes[i + 1] - kRes[i]);
    return kQ[i] * std::pow (kQ[i + 1] / kQ[i], t);
}
static constexpr float kImportedLhHighPassQ = 0.95f;

class FilterImpl
{
public:
    FilterImpl() = default;
    ~FilterImpl() = default;
    // the delay lines point into delayArena_: a copy would point into the other filter's arena
    FilterImpl (const FilterImpl&) = delete;
    FilterImpl& operator= (const FilterImpl&) = delete;

    static DelayArenaData buildDelayArena (double sampleRate)
    {
        DelayArenaData d;
        d.sampleRate = std::max (22050.0, std::min (sampleRate, 192000.0));
        const auto srFloat = static_cast<float> (d.sampleRate);

        const size_t maxDelaySamples = static_cast<size_t> (d.sampleRate * 0.25) + 64; // ~48000 samples (covers 2x oversampled imported FlangeHL down to 8 Hz)
        d.combLen = maxDelaySamples + 4;

        static constexpr float kDiffuserMs[8] = { 1.2f, 2.5f, 4.1f, 6.7f, 9.3f, 13.1f, 17.5f, 23.3f };
        size_t len1 = 0;
        for (int i = 0; i < 8; ++i)
        {
            d.diffLen[i] = static_cast<size_t> (kDiffuserMs[i] * 0.001f * srFloat) + 16 + 4;
            len1 += d.diffLen[i];
        }

        static constexpr float kReverbCombMs[4] = { 29.7f, 37.1f, 41.3f, 43.7f };
        size_t len2 = 0;
        for (int i = 0; i < 4; ++i)
        {
            d.revLen[i] = static_cast<size_t> (kReverbCombMs[i] * 0.001f * srFloat) + 16 + 4;
            len2 += d.revLen[i];
        }
        d.ap0Len = static_cast<size_t> (5.1f * 0.001f * srFloat) + 16 + 4;
        d.ap1Len = static_cast<size_t> (12.7f * 0.001f * srFloat) + 16 + 4;
        len2 += d.ap0Len + d.ap1Len;

        const size_t len0 = 2 * d.combLen;
        d.groupLen[0] = len0;
        d.groupLen[1] = len1;
        d.groupLen[2] = len2;
        d.buf.assign (std::max ({ len0, len1, len2 }), 0.0f);   // the only heap block of the delay lines
        return d;
    }

    void adoptDelayArena (DelayArenaData&& d) noexcept
    {
        if (!delayArena_.empty() || d.buf.empty())
            return;
        groupLen_[0] = d.groupLen[0];
        groupLen_[1] = d.groupLen[1];
        groupLen_[2] = d.groupLen[2];
        delayArena_ = std::move (d.buf);

        float* base = delayArena_.data();
        combDelay1_.bind (base, d.combLen);
        combDelay2_.bind (base + d.combLen, d.combLen);
        size_t off = 0;
        for (int i = 0; i < 8; ++i)
        {
            diffuserDelays_[i].bind (base + off, d.diffLen[i]);
            off += d.diffLen[i];
        }
        off = 0;
        for (int i = 0; i < 4; ++i)
        {
            reverbCombs_[i].bind (base + off, d.revLen[i]);
            off += d.revLen[i];
        }
        reverbAP_[0].bind (base + off, d.ap0Len, 0.7f);
        off += d.ap0Len;
        reverbAP_[1].bind (base + off, d.ap1Len, 0.7f);

        delayGroup_ = delayGroupFor (type_);
    }

    bool hasDelays() const noexcept { return !delayArena_.empty(); }
    void prepareDelays()
    {
        if (delayArena_.empty())
            adoptDelayArena (buildDelayArena (sampleRate_));
    }

    void prepare (double sampleRate, bool allocDelays = true)
    {
        sampleRate_ = std::max (22050.0, std::min (sampleRate, 192000.0));
        if (allocDelays)
        {
            delayArena_.clear();
            delayArena_.shrink_to_fit();
            adoptDelayArena (buildDelayArena (sampleRate_));
        }
        else
        {
            delayArena_.clear();
            delayArena_.shrink_to_fit();
            groupLen_[0] = groupLen_[1] = groupLen_[2] = 0;
            combDelay1_.bind (nullptr, 0);
            combDelay2_.bind (nullptr, 0);
            for (auto& dd : diffuserDelays_)
                dd.bind (nullptr, 0);
            for (auto& rc : reverbCombs_)
                rc.bind (nullptr, 0);
            reverbAP_[0].bind (nullptr, 0, 0.7f);
            reverbAP_[1].bind (nullptr, 0, 0.7f);
            delayGroup_ = -1;
        }

        updatePZCurveEq();
        reset();
    }

    void reset() noexcept
    {
        svf1_.reset();
        svf2_.reset();
        onePole1_.reset();
        onePole2_.reset();
        ladder_.reset();
        diodeLadder_.reset();
        biquad1_.reset();
        biquad2_.reset();
        for (auto& eq : pzCurveEq_)
            eq.reset();

        combDelay1_.reset();
        combDelay2_.reset();
        for (auto& d : diffuserDelays_)
            d.reset();
        for (auto& rc : reverbCombs_)
            rc.reset();
        reverbAP_[0].reset();
        reverbAP_[1].reset();

        for (auto& s : formantSVF_)
            s.reset();

        waspSVF_.reset();
        for (auto& lp : combFeedbackLP_)
            lp.reset();
        combFeedbackHP_.reset();
        for (auto& ap : phaserAP_)
            ap.reset();
        phaserOs_ = PhaserDoubleRate {};
        for (auto& m : matchOs_)
            m = PhaserDoubleRate {};

        ringModPhase1_ = 0.0f;
        ringModPhase2_ = 0.0f;
        shPhase_ = 1.0f;
        shHeld_ = 0.0f;
        eqDry1_ = eqBand1_ = eqBand2_ = 0.0f;
        flgX_[0] = flgX_[1] = flgX_[2] = 0.0f;

        smoothedCutoff_ = std::max (effectiveMinCutoff (type_, params_), std::min (params_.cutoff, static_cast<float> (sampleRate_ * 0.49)));
        smoothedLog_ = std::log2 (smoothedCutoff_);
        smoothedRes_ = std::max (0.0f, std::min (params_.resonance, 1.0f));
        heldCutoff_ = smoothedCutoff_;
        heldRes_ = smoothedRes_;
    }

    void setType (int type) noexcept
    {
        if (type >= 0 && type < kFilterTypeCount)
        {
            type_ = static_cast<FilterType> (type);
            const int newGroup = delayGroupFor (type_);
            if (newGroup >= 0 && newGroup != delayGroup_ && ! delayArena_.empty())
            {
                // another family of delay lines takes the arena over: it starts from silence, whatever the family before it left there
                std::fill (delayArena_.begin(), delayArena_.begin() + static_cast<std::ptrdiff_t> (groupLen_[newGroup]), 0.0f);
                combDelay1_.rewind();
                combDelay2_.rewind();
                for (auto& d : diffuserDelays_)
                    d.rewind();
                for (auto& rc : reverbCombs_)
                    rc.rewind();
                reverbAP_[0].delay.rewind();
                reverbAP_[1].delay.rewind();
                // the one-pole memories the families run on beside the lines (the feedback low-passes of the combs, the reverb and the comb combs, the feedback high-pass,
                // the phaser all-passes) belong to the family as well: the Combs and Reverb types read combFeedbackLP_ [0..3] and the Cmb / Flg / Phs types [0], and
                // another family leaves them where its last block ended
                for (auto& lp : combFeedbackLP_)
                    lp.reset();
                combFeedbackHP_.reset();
                for (auto& ap : phaserAP_)
                    ap.reset();
                phaserOs_ = PhaserDoubleRate {};
                eqDry1_ = eqBand1_ = eqBand2_ = 0.0f;
                flgX_[0] = flgX_[1] = flgX_[2] = 0.0f;
                delayGroup_ = newGroup;
            }
        }
    }

    /** Heap bytes / blocks of the delay lines (tests, through filterDelayBytes () / filterDelayAllocs ()). */
    float smoothedCutoffHz() const noexcept { return smoothedCutoff_; }
    size_t delayBytes() const noexcept
    {
        size_t n = delayArena_.capacity() * sizeof (float);
        n += combDelay1_.ownedBytes() + combDelay2_.ownedBytes() + reverbAP_[0].delay.ownedBytes() + reverbAP_[1].delay.ownedBytes();
        for (const auto& d : diffuserDelays_)
            n += d.ownedBytes();
        for (const auto& d : reverbCombs_)
            n += d.ownedBytes();
        return n;
    }
    size_t delayAllocs() const noexcept
    {
        size_t n = delayArena_.capacity() != 0 ? 1u : 0u;
        n += combDelay1_.ownedAllocs() + combDelay2_.ownedAllocs() + reverbAP_[0].delay.ownedAllocs() + reverbAP_[1].delay.ownedAllocs();
        for (const auto& d : diffuserDelays_)
            n += d.ownedAllocs();
        for (const auto& d : reverbCombs_)
            n += d.ownedAllocs();
        return n;
    }

    /** The family of delay lines a filter type runs on: 0 the combs, 1 the diffuser stages, 2 the reverb combs and allpasses, -1 none. */
    static int delayGroupFor (FilterType t) noexcept
    {
        switch (t)
        {
            case FilterType::CmbL: case FilterType::FlgL: case FilterType::PhsL:
            case FilterType::CmbH: case FilterType::FlgH: case FilterType::PhsH:
            case FilterType::CmbHL: case FilterType::FlgHL: case FilterType::PhsHL:
            case FilterType::DistComb1LP: case FilterType::DistComb1BP: case FilterType::DistComb2LP: case FilterType::DistComb2BP:
            case FilterType::Comb2:
                return 0;
            case FilterType::Allpasses:
            case FilterType::Diffusor:
                return 1;
            case FilterType::Combs:
            case FilterType::Reverb:
                return 2;
            default:
                return -1;
        }
    }

    int getType() const noexcept
    {
        return static_cast<int> (type_);
    }

    void setParams (const FilterParams& params) noexcept
    {
        params_ = params;
        if (params.jump)
        {
            smoothedCutoff_ = std::max (effectiveMinCutoff (type_, params), std::min (params.cutoff, static_cast<float> (sampleRate_ * 0.49)));
            smoothedLog_ = targetLog (smoothedCutoff_);
            smoothedRes_ = std::max (0.0f, std::min (params.resonance, 1.0f));
            heldCutoff_ = smoothedCutoff_;
            heldRes_ = smoothedRes_;
        }
    }

    const FilterParams& getParams() const noexcept
    {
        return params_;
    }

    void setPZCurve (const PZCurvePoint* points, int count) noexcept
    {
        const int clamped = (points != nullptr && count > 0) ? std::min (count, kMaxPZCurvePoints) : 0;
        bool same = (clamped == pzCurveCount_);
        if (same)
        {
            for (int i = 0; i < clamped; ++i)
            {
                if (pzCurvePts_[i].x != points[i].x || pzCurvePts_[i].y != points[i].y)
                {
                    same = false;
                    break;
                }
            }
        }
        if (same)
            return;
        pzCurveCount_ = clamped;
        for (int i = 0; i < clamped; ++i)
            pzCurvePts_[i] = points[i];
        updatePZCurveEq();
    }

    /** The signal after the interpolator and the decimator of the imported phaser (two path all-pass half-band at the double rate) and nothing in between: the latency and the
        phase the phaser gives its own input. The source phaser has none relative to the dry signal, so a branch that sums with the phaser output (the dry branch of the Wet
        mix, the output of the parallel filter) goes through this round trip to keep the phase relation the source has (`slot` 0 .. 7 are independent branches). */
    void matchPhaserLatency (const float* in, float* out, int numSamples, int slot) noexcept
    {
        PhaserDoubleRate& d = matchOs_[slot & 7];
        auto section = [] (float x, float c, float& st) noexcept
        {
            const float y = c * x + st;
            st = x - c * y;
            return y;
        };
        for (int n = 0; n < numSamples; ++n)
        {
            float even = in[n], odd = in[n];
            for (int i = 0; i < 3; ++i)
                even = section (even, kPhaserHalfbandPath0[i], d.up0[i]);
            for (int i = 0; i < 2; ++i)
                odd = section (odd, kPhaserHalfbandPath1[i], d.up1[i]);
            float a0 = even, a1 = d.previousOdd;
            for (int i = 0; i < 3; ++i)
                a0 = section (a0, kPhaserHalfbandPath0[i], d.down0[i]);
            for (int i = 0; i < 2; ++i)
                a1 = section (a1, kPhaserHalfbandPath1[i], d.down1[i]);
            d.previousOdd = odd;
            out[n] = 0.5f * (a0 + a1);
        }
    }

    float processSample (float in) noexcept
    {
        in = sanitize (in);

        // Smooth cutoff and resonance towards target
        const auto srFloat = static_cast<float> (sampleRate_);
        const float targetCutoff = std::max (effectiveMinCutoff (type_, params_), std::min (params_.cutoff, srFloat * 0.49f));
        const float targetRes = std::max (0.0f, std::min (params_.resonance, 1.0f));

        // One pole smoothers with the time constant 1 / 180 s (5.6 ms, a corner of 28.6 Hz); the coefficient is capped at 0.05 (rates below 3.6 kHz). The cutoff is smoothed
        // as a pitch (log2 of the frequency, see smoothLogStep ()), the resonance as it is.
        const float smoothCoeff = std::min (0.05f, 180.0f / srFloat);
        const float targetLogHz = targetLog (targetCutoff);
        const float cutoffCoeff = cutoffSmoothingCoefficient (srFloat, smoothCoeff, params_.fastCutoff);
        smoothLogStep (smoothedLog_, targetLogHz, cutoffCoeff, smoothSnap (cutoffCoeff));
        smoothedCutoff_ = logToHz (smoothedLog_, targetLogHz, targetCutoff);
        smoothedRes_ += smoothCoeff * (targetRes - smoothedRes_);

        const float g = needsPrimaryG (type_) ? tanM (kPi * smoothedCutoff_ / srFloat) : 0.0f;
        const float out = processInternal (in, smoothedCutoff_, smoothedRes_, g, callParams());
        return sanitize (out);
    }

    void processBlock (const float* in, float* out, int numSamples) noexcept
    {
        if (numSamples <= 0 || in == nullptr || out == nullptr)
            return;
        const auto srFloat = static_cast<float> (sampleRate_);
        const float smoothCoeff = std::min (0.05f, 180.0f / srFloat);
        const int hold = params_.coefHold;
        int holdCount = 0; // i % hold without the integer division, which 32 bit ARM makes through a library call, once per sample
        // what processInternal () took from the parameters every sample is the same for the whole call: clamped once here, the targets too
        const CallParams k = callParams();
        const float minCut = effectiveMinCutoff (type_, params_);
        const float fixedTargetCutoff = std::max (minCut, std::min (params_.cutoff, srFloat * 0.49f));
        const float fixedTargetRes = std::max (0.0f, std::min (params_.resonance, 1.0f));
        const float fixedTargetLog = targetLog (fixedTargetCutoff);
        const bool rampCutoff = params_.cutoffRampFrom > 0.0f && !params_.jump;
        const float rampStartLog = rampCutoff ? targetLog (std::max (minCut, std::min (params_.cutoffRampFrom, srFloat * 0.49f))) : fixedTargetLog;
        const float rampInvN = rampCutoff ? (1.0f / static_cast<float> (numSamples)) : 0.0f;
        const float cutoffCoeff = cutoffSmoothingCoefficient (srFloat, smoothCoeff, params_.fastCutoff);
        const float snap = smoothSnap (cutoffCoeff);
        // g = tanM (pi cutoff / sr) of processInternal (): skipped for the 22 types that never read g, and redone only when cutoff changes (bit for bit).
        const bool useG = needsPrimaryG (type_);
        uint32_t gCutoffBits = 0;
        bool haveG = false;
        float g = 0.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            const float targetCutoff = fixedTargetCutoff, targetLogHz = fixedTargetLog, targetRes = fixedTargetRes;

            // the cutoff moves as a pitch; its frequency is made where it is read: on the first sample of a hold (every sample without a hold) and on the last sample of the
            // call (the state the next call starts from)
            if (rampCutoff)
                smoothedLog_ = rampStartLog + (fixedTargetLog - rampStartLog) * (static_cast<float> (i + 1) * rampInvN);
            else
                smoothLogStep (smoothedLog_, targetLogHz, cutoffCoeff, snap);
            smoothedRes_ += smoothCoeff * (targetRes - smoothedRes_);
            if (hold <= 1 || holdCount == 0 || i == numSamples - 1)
                smoothedCutoff_ = logToHz (smoothedLog_, targetLogHz, targetCutoff);
            if (hold <= 1 || holdCount == 0)
            {
                heldCutoff_ = smoothedCutoff_;
                heldRes_ = smoothedRes_;
            }
            if (++holdCount >= hold)
                holdCount = 0;

            const float cutoff = hold <= 1 ? smoothedCutoff_ : heldCutoff_;
            if (useG)
            {
                uint32_t cutoffBits;
                std::memcpy (&cutoffBits, &cutoff, 4);
                if (!haveG || cutoffBits != gCutoffBits)
                {
                    g = tanM (kPi * cutoff / srFloat);
                    gCutoffBits = cutoffBits;
                    haveG = true;
                }
            }
            const float sampleIn = sanitize (in[i]);
            out[i] = sanitize (processInternal (sampleIn, cutoff, hold <= 1 ? smoothedRes_ : heldRes_, g, k));
        }
    }

    void processBlockWithCutoffs (const float* in, float* out, const float* cutoffs, int numSamples) noexcept
    {
        if (numSamples <= 0 || in == nullptr || out == nullptr || cutoffs == nullptr)
            return;
        const auto srFloat = static_cast<float> (sampleRate_);
        const float smoothCoeff = std::min (0.05f, 180.0f / srFloat);
        const CallParams k = callParams();
        const float minCut = effectiveMinCutoff (type_, params_);
        const float maxCut = srFloat * 0.49f;
        const float targetRes = std::max (0.0f, std::min (params_.resonance, 1.0f));
        const bool useG = needsPrimaryG (type_);
        uint32_t gCutoffBits = 0;
        bool haveG = false;
        float g = 0.0f;
        float lastCutoff = smoothedCutoff_;

        for (int i = 0; i < numSamples; ++i)
        {
            const float cutoff = std::max (minCut, std::min (cutoffs[i], maxCut));
            smoothedRes_ += smoothCoeff * (targetRes - smoothedRes_);
            if (useG)
            {
                uint32_t cutoffBits;
                std::memcpy (&cutoffBits, &cutoff, 4);
                if (!haveG || cutoffBits != gCutoffBits)
                {
                    g = tanM (kPi * cutoff / srFloat);
                    gCutoffBits = cutoffBits;
                    haveG = true;
                }
            }
            lastCutoff = cutoff;
            out[i] = sanitize (processInternal (sanitize (in[i]), cutoff, smoothedRes_, g, k));
        }
        smoothedCutoff_ = lastCutoff;
        smoothedLog_ = targetLog (lastCutoff);
        heldCutoff_ = lastCutoff;
        heldRes_ = smoothedRes_;
    }

    /** The values lane 0 of the pair kernel computed at the numbered sites of the code (`have` bit set), for lane 1 to take when it asks for the same argument. */
    struct LaneShare
    {
        float x[12] = {}, y[12] = {};
        unsigned have = 0;
    };
    static bool sameBitsF (float a, float b) noexcept
    {
        uint32_t ua, ub;
        std::memcpy (&ua, &a, 4);
        std::memcpy (&ub, &b, 4);
        return ua == ub;
    }
    /** tanM of lane l at a site of the pair kernel: lane 1 takes lane 0's value when lane 0 computed this site with the same argument bit for bit (then tan is the same, a pure function of its
        argument), else it asks its own memo as before. */
    static float tanLanes (LaneShare& sh, FilterImpl* const* f, int l, int site, float x) noexcept
    {
        if (l == 1 && (sh.have >> site & 1u) != 0u && sameBitsF (sh.x[site], x))
            return sh.y[site];
        const float y = f[l]->tanM (x);
        if (l == 0)
        {
            sh.x[site] = x;
            sh.y[site] = y;
            sh.have |= 1u << site;
        }
        return y;
    }
    static float pow2Lanes (LaneShare& sh, FilterImpl* const* f, int l, int site, float x) noexcept
    {
        if (l == 1 && (sh.have >> site & 1u) != 0u && sameBitsF (sh.x[site], x))
            return sh.y[site];
        const float y = f[l]->pow2M (x);
        if (l == 0)
        {
            sh.x[site] = x;
            sh.y[site] = y;
            sh.have |= 1u << site;
        }
        return y;
    }
    static float flgDelayLanes (LaneShare& sh, FilterImpl* const* f, int l, int site, float c, float srFloat) noexcept
    {
        if (l == 1 && (sh.have >> site & 1u) != 0u && sameBitsF (sh.x[site], c))
            return sh.y[site];
        const float y = f[l]->flgDelaySamplesM (c, srFloat);
        if (l == 0)
        {
            sh.x[site] = c;
            sh.y[site] = y;
            sh.have |= 1u << site;
        }
        return y;
    }

    /** The two filters of a pair in one pass (Filter::processPair). V is a lane type of filter_lanes.h. Everything that processBlock () and processInternal () compute
        per sample from values that do not change within the call is computed once, with the same expressions; the coefficients that follow the (held) cutoff are
        redone when it changes, through the same memos; the rest runs in the two lanes. */
    template <class V>
    static bool processPairT (FilterImpl& fa, FilterImpl& fb, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept
    {
        FilterImpl* const f[2] = { &fa, &fb };
        const FilterType type = fa.type_;
        if ((type == FilterType::EMSLadder || type == FilterType::MGLadder) && (fa.params_.classicImported || fb.params_.classicImported))
            return false;
        const bool scream = type == FilterType::ScreamLP || type == FilterType::ScreamBP;
        const bool ladder = type == FilterType::EMSLadder || type == FilterType::MGLadder;
        const bool diffusor = type == FilterType::Diffusor;
        const bool allpasses = type == FilterType::Allpasses; // Smear / Allpasses: the all-pass chain of the Diffusor with 6 stages, its own taps and gain
        const bool chain = diffusor || allpasses;
        const bool multi = type >= FilterType::LH && type <= FilterType::NN; // Multi SVF: two state variable filters in series, the second at a cutoff shifted by var
        const bool flanges = type >= FilterType::CmbL && type <= FilterType::PhsHL;
        const bool phaser = type == FilterType::PhsL || type == FilterType::PhsH || type == FilterType::PhsHL;
        if (phaser && (fa.params_.phaserStages > 0 || fb.params_.phaserStages > 0))   // the imported phaser (all-pass count and sign of the source) runs in processInternal ()
            return false;
        if (type == FilterType::FlgHL && (fa.params_.classicImported || fb.params_.classicImported))
            return false;
        if (type == FilterType::LH && (fa.params_.classicImported || fb.params_.classicImported))   // the imported LH (absolute high pass corner, its own Q law) runs in processInternal ()
            return false;
        if (type == FilterType::CmbL && (fa.params_.classicImported || fb.params_.classicImported))   // the imported CombP / CombN (no loop filter, its own gain law) runs in processInternal ()
            return false;
        const bool flg = type == FilterType::FlgL || type == FilterType::FlgH || type == FilterType::FlgHL;
        const bool comb = flanges && !phaser;                                  // Cmb and Flg: a delay line with a filtered feedback
        const bool fbLow = type == FilterType::CmbL || type == FilterType::FlgL || type == FilterType::PhsL;   // the feedback filter of a Flanges type: L, H or HL
        const bool fbHigh = type == FilterType::CmbH || type == FilterType::FlgH || type == FilterType::PhsH;
        const bool fbBand = flanges && !fbLow && !fbHigh;
        const bool ring2 = type == FilterType::RingModX2;
        const bool ring = type == FilterType::RingMod || ring2; // Ring Mod: the carrier of the two sides is made once when their phases are the same
        if (fb.type_ != type || !(scream || ladder || chain || multi || flanges || ring) || fa.sampleRate_ != fb.sampleRate_ || fa.params_.coefHold != fb.params_.coefHold
            || fa.params_.fastCutoff != fb.params_.fastCutoff || fa.params_.linearLadderFeedback != fb.params_.linearLadderFeedback)
            return false;
        if (comb && (fa.combDelay1_.empty() || fb.combDelay1_.empty()))
            return false;

        const auto srFloat = static_cast<float> (fa.sampleRate_);
        const float smoothCoeff = std::min (0.05f, 180.0f / srFloat);
        const int hold = fa.params_.coefHold;

        // per lane, what processBlock () and processInternal () take from the parameters
        float targetCutoff[2], targetRes[2], drive[2], var[2], blend[2], mix[2];
        for (int l = 0; l < 2; ++l)
        {
            const FilterParams& p = f[l]->params_;
            targetCutoff[l] = std::max (effectiveMinCutoff (f[l]->type_, p), std::min (p.cutoff, srFloat * 0.49f));
            targetRes[l] = std::max (0.0f, std::min (p.resonance, 1.0f));
            drive[l] = std::max (0.0f, std::min (p.drive, 1.0f));
            var[l] = std::max (0.0f, std::min (p.var, 1.0f));
            blend[l] = std::max (0.0f, std::min (p.blend, 1.0f));
            mix[l] = std::max (0.0f, std::min (p.mix, 1.0f));
        }
        int stages = 0;
        if (diffusor)
        {
            stages = std::max (1, std::min (static_cast<int> (1.0f + 7.0f * var[0]), 8));
            if (std::max (1, std::min (static_cast<int> (1.0f + 7.0f * var[1]), 8)) != stages)
                return false;
        }
        else if (allpasses)
            stages = 6;
        if (chain)
            for (int l = 0; l < 2; ++l)
                for (int i = 0; i < stages; ++i)
                    if (f[l]->diffuserDelays_[i].empty())
                        return false;

        const V vTargetRes = V::set (targetRes[0], targetRes[1]);
        const float targetLogHz[2] = { fa.targetLog (targetCutoff[0]), fb.targetLog (targetCutoff[1]) };
        float smoothedLog[2] = { fa.smoothedLog_, fb.smoothedLog_ };
        const bool rampCutoff[2] = { fa.params_.cutoffRampFrom > 0.0f && !fa.params_.jump, fb.params_.cutoffRampFrom > 0.0f && !fb.params_.jump };
        const float rampStartLog[2] = {
            rampCutoff[0] ? fa.targetLog (std::max (effectiveMinCutoff (type, fa.params_), std::min (fa.params_.cutoffRampFrom, srFloat * 0.49f))) : targetLogHz[0],
            rampCutoff[1] ? fb.targetLog (std::max (effectiveMinCutoff (type, fb.params_), std::min (fb.params_.cutoffRampFrom, srFloat * 0.49f))) : targetLogHz[1],
        };
        const float rampInvN = 1.0f / static_cast<float> (numSamples);
        const float cutoffCoeff = cutoffSmoothingCoefficient (srFloat, smoothCoeff, fa.params_.fastCutoff);
        const float snap = smoothSnap (cutoffCoeff);
        const V vSmooth = V::all (smoothCoeff);
        const V vDriveGain = V::set (1.0f + 2.5f * drive[0], 1.0f + 2.5f * drive[1]);
        const V vMix = V::set (mix[0], mix[1]), vOneMinusMix = V::set (1.0f - mix[0], 1.0f - mix[1]);
        const V vOne = V::all (1.0f);

        // The two lanes ask the transcendental memos for the same argument whenever the two sides have the same parameters (the pan of the filter is 0, the usual case): lane 1 then takes
        // what lane 0 just computed instead of asking its own memo (a miss costs the tan / pow; the value for the same argument is the same bit for bit). `site` names the place in the
        // code: lane 1 only takes a value lane 0 computed at the same place with the same argument (bits compared).
        LaneShare share;
        float screamFactor[2] = { 1.0f, 1.0f }, screamGain[2] = { 1.0f, 1.0f }, screamG[2] = { 0.0f, 0.0f };
        // Scream: the factor of the second cutoff and the gain of the loop (functions of var and drive)
        if (scream)
            for (int l = 0; l < 2; ++l)
            {
                screamFactor[l] = pow2Lanes (share, f, l, 0, (var[l] - 0.5f) * 4.0f);
                if (drive[l] > 0.5f)
                    screamGain[l] += 12.0f * (drive[l] - 0.5f) * (drive[l] - 0.5f);
            }
        const V vScreamGain = V::set (screamGain[0], screamGain[1]);
        // the ladders: EMS runs with FAT 0.3 and its drive raised by 0.2, MG with neither
        const float fat = type == FilterType::EMSLadder ? 0.3f : 0.0f;
        float ladderDrive[2] = { drive[0], drive[1] };
        if (type == FilterType::EMSLadder)
        {
            ladderDrive[0] = drive[0] + 0.2f;
            ladderDrive[1] = drive[1] + 0.2f;
        }
        const V vLadderDriveGain = V::set (1.0f + 2.0f * ladderDrive[0], 1.0f + 2.0f * ladderDrive[1]);
        const V vTwoFat = V::all (2.0f * fat);
        const bool fatOn = fat > 0.001f; // (a per call constant: tested once, not per sample)
        // Multi SVF: the factor of the second cutoff (FREQ, -4 to +4 octaves), the blend of the two stages, and which output each stage gives (per call constants)
        float multiFactor[2] = { 1.0f, 1.0f };
        if (multi)
            for (int l = 0; l < 2; ++l)
                multiFactor[l] = pow2Lanes (share, f, l, 1, (var[l] - 0.5f) * 8.0f);
        const V vBlendOut2 = V::set (1.0f - 0.5f * blend[0], 1.0f - 0.5f * blend[1]), vBlendOut1 = V::set (0.5f * blend[0], 0.5f * blend[1]);
        // stage 1: 0 low pass (LH LB LP LN), 1 high pass (HB HP HN), 2 band pass (BP BN), 3 peak (PP PN), 4 notch (NN)
        const int sel1 = (type == FilterType::HB || type == FilterType::HP || type == FilterType::HN) ? 1
                         : (type == FilterType::BP || type == FilterType::BN) ? 2 : (type == FilterType::PP || type == FilterType::PN) ? 3 : type == FilterType::NN ? 4 : 0;
        // stage 2: 0 high pass (LH), 1 band pass (LB HB), 2 peak (LP HP BP PP), 3 notch (LN HN BN PN NN)
        const int sel2 = (type == FilterType::LB || type == FilterType::HB) ? 1
                         : (type == FilterType::LP || type == FilterType::HP || type == FilterType::BP || type == FilterType::PP) ? 2
                         : (type == FilterType::LN || type == FilterType::HN || type == FilterType::BN || type == FilterType::PN || type == FilterType::NN) ? 3 : 0;
        // Flanges: the feedback filters of the L and H types follow var only (one coefficient per call), those of the HL types the cutoff (see the cutoff block)
        float bwFactor[2] = { 0.0f, 0.0f };
        V vFbLP = V::all (0.0f), vFbHP = V::all (0.0f);
        if (flanges)
            for (int l = 0; l < 2; ++l)
            {
                bwFactor[l] = 0.1f + 1.8f * var[l];
                if (fbLow)
                {
                    const float fLP = 50.0f + 18000.0f * var[l];
                    onePoleCoef (f[l]->combFeedbackLP_[0], tanLanes (share, f, l, 2, kPi * std::min (fLP, srFloat * 0.49f) / srFloat));
                }
                else if (fbHigh)
                {
                    const float fHP = 20.0f + 12000.0f * var[l];
                    onePoleCoef (f[l]->combFeedbackHP_, tanLanes (share, f, l, 3, kPi * std::min (fHP, srFloat * 0.49f) / srFloat));
                }
            }
        if (fbLow)
            vFbLP = V::set (fa.combFeedbackLP_[0].lastCoef, fb.combFeedbackLP_[0].lastCoef);
        else if (fbHigh)
            vFbHP = V::set (fa.combFeedbackHP_.lastCoef, fb.combFeedbackHP_.lastCoef);

        // Ring Mod x2: the factor of the second carrier (SPREAD), a per call constant
        float ringFactor[2] = { 1.0f, 1.0f };
        if (ring2)
            for (int l = 0; l < 2; ++l)
                ringFactor[l] = pow2Lanes (share, f, l, 4, (var[l] - 0.5f) * 4.0f);
        const float twoPi = 2.0f * kPi;
        V ringPhase1 = V::set (fa.ringModPhase1_, fb.ringModPhase1_), ringPhase2 = V::set (fa.ringModPhase2_, fb.ringModPhase2_);
        float ringInc1[2] = { 0.0f, 0.0f }, ringInc2[2] = { 0.0f, 0.0f };
        V vRingInc1 = V::all (0.0f), vRingInc2 = V::all (0.0f);

        V smoothedCutoff = V::set (fa.smoothedCutoff_, fb.smoothedCutoff_), smoothedRes = V::set (fa.smoothedRes_, fb.smoothedRes_);
        V heldCutoff = V::set (fa.heldCutoff_, fb.heldCutoff_), heldRes = V::set (fa.heldRes_, fb.heldRes_);

        // the states, sanitized as every scalar module does at the start of its call (they are stored sanitized, so once is the same as every sample)
        V s1 = V::sanitized (V::set (fa.svf1_.s1, fb.svf1_.s1)), s2 = V::sanitized (V::set (fa.svf1_.s2, fb.svf1_.s2));
        V t1 = V::sanitized (V::set (fa.svf2_.s1, fb.svf2_.s1)), t2 = V::sanitized (V::set (fa.svf2_.s2, fb.svf2_.s2));
        V ps = V::sanitized (V::set (fa.onePole1_.s, fb.onePole1_.s));
        V ls[4];
        for (int k = 0; k < 4; ++k)
            ls[k] = V::sanitized (V::set (fa.ladder_.s[k], fb.ladder_.s[k]));
        V fbLPs = V::sanitized (V::set (fa.combFeedbackLP_[0].s, fb.combFeedbackLP_[0].s)), fbHPs = V::sanitized (V::set (fa.combFeedbackHP_.s, fb.combFeedbackHP_.s));
        V aps[6];
        for (int k = 0; k < 6; ++k)
            aps[k] = V::sanitized (V::set (fa.phaserAP_[k].s, fb.phaserAP_[k].s));

        // what follows the cutoff of a lane; redone when that cutoff changes
        float lastCutoff[2] = { 0.0f, 0.0f }, g[2] = { 0.0f, 0.0f }, g2[2] = { 0.0f, 0.0f };
        bool haveCutoff[2] = { false, false };
        DelayLine::Tap taps[2][8];
        V vGSafe = V::all (0.0f), vGSafe2 = V::all (0.0f), vScreamCoef = V::all (0.0f), vPhCoef = V::all (0.0f);
        V vLG = V::all (0.0f), vLG0 = V::all (0.0f), vLG2 = V::all (0.0f), vLG3 = V::all (0.0f), vLG4 = V::all (0.0f);
        float lastR[2] = { 0.0f, 0.0f };
        bool haveR[2] = { false, false };
        V vDEff = V::all (0.0f), vDEff2 = V::all (0.0f);

        int holdCount = 0;
        for (int i = 0; i < numSamples; ++i)
        {
            // the cutoff smoother of processBlock (), lane by lane: the same calls, so the same bits
            if (rampCutoff[0])
                smoothedLog[0] = rampStartLog[0] + (targetLogHz[0] - rampStartLog[0]) * (static_cast<float> (i + 1) * rampInvN);
            else
                smoothLogStep (smoothedLog[0], targetLogHz[0], cutoffCoeff, snap);
            if (rampCutoff[1])
                smoothedLog[1] = rampStartLog[1] + (targetLogHz[1] - rampStartLog[1]) * (static_cast<float> (i + 1) * rampInvN);
            else
                smoothLogStep (smoothedLog[1], targetLogHz[1], cutoffCoeff, snap);
            smoothedRes = smoothedRes + vSmooth * (vTargetRes - smoothedRes);
            // the held cutoff and resonance are new only on the first sample of a hold (every sample without a hold): only there can the coefficients that follow
            // them change, so only there are the lanes' values compared with the last ones (the other samples would find them equal and skip the same work)
            const bool newHold = hold <= 1 || holdCount == 0;
            if (newHold || i == numSamples - 1)
                smoothedCutoff = V::set (logToHz (smoothedLog[0], targetLogHz[0], targetCutoff[0]), logToHz (smoothedLog[1], targetLogHz[1], targetCutoff[1]));
            if (newHold) // (i % hold) == 0
            {
                heldCutoff = smoothedCutoff;
                heldRes = smoothedRes;
            }
            if (++holdCount >= hold)
                holdCount = 0;
            const V cutoff = hold <= 1 ? smoothedCutoff : heldCutoff, res = hold <= 1 ? smoothedRes : heldRes;
            const V in = V::sanitized (V::set (inA[i], inB[i]));

            bool cutoffChanged = false;
            share.have = 0; // (the values of the sites of the cutoff block below are those of this sample only)
            for (int l = 0; l < 2 && newHold; ++l)
            {
                const float c = cutoff.get (l);
                if (haveCutoff[l] && c == lastCutoff[l])
                    continue;
                lastCutoff[l] = c;
                haveCutoff[l] = true;
                cutoffChanged = true;
                // g of processInternal (); the all-pass chains, the combs, the flangers and the ring modulators do not use it (processInternal () computes it for them through the
                // memo, which changes nothing but the memo)
                if (!chain && !comb && !ring)
                    g[l] = tanLanes (share, f, l, 5, kPi * c / srFloat);
                if (scream)
                {
                    const float screamFreq = std::max (20.0f, std::min (c * screamFactor[l], srFloat * 0.49f));
                    screamG[l] = tanLanes (share, f, l, 6, kPi * screamFreq / srFloat);
                    onePoleCoef (f[l]->onePole1_, screamG[l]);
                    haveR[l] = false; // the division of the state variable filter depends on g as well
                }
                else if (multi)
                {
                    const float fc2 = std::max (20.0f, std::min (c * multiFactor[l], srFloat * 0.49f));
                    g2[l] = tanLanes (share, f, l, 7, kPi * fc2 / srFloat);
                    haveR[l] = false; // the divisions of both state variable filters depend on their g as well
                }
                else if (ladder)
                {
                    Ladder4Pole& ld = f[l]->ladder_;
                    if (!(ld.haveG && g[l] == ld.lastG))
                    {
                        const float gSafe = std::max (1e-5f, std::min (g[l], 50.0f)); // never binds: the cutoff is clamped to 0.49 * sampleRate before, so g <= tan (0.49 * pi) = 31.8; the diode ladder below keeps 0.95 (unit delay in its feedback)
                        ld.cG = gSafe / (1.0f + gSafe);
                        ld.cG0 = 1.0f / (1.0f + gSafe);
                        ld.cG2 = ld.cG * ld.cG;
                        ld.cG3 = ld.cG2 * ld.cG;
                        ld.cG4 = ld.cG3 * ld.cG;
                        ld.lastG = g[l];
                        ld.haveG = true;
                    }
                }
                else if (ring)
                {
                    // the phase steps of processInternal (): 2 pi cutoff / sr, and 2 pi fc2 / sr with fc2 = clamp (cutoff * factor, 20, 0.49 sr)
                    ringInc1[l] = 2.0f * kPi * c / srFloat;
                    if (ring2)
                    {
                        const float fc2 = std::max (20.0f, std::min (c * ringFactor[l], srFloat * 0.49f));
                        ringInc2[l] = 2.0f * kPi * fc2 / srFloat;
                    }
                }
                else if (chain)
                {
                    // the delay of each stage as processInternal () computes it: max (2, (sr / max (20, cutoff)) * factor), then read ()'s clamp in tapFor ()
                    const float perCycle = srFloat / std::max (20.0f, c);
                    for (int k = 0; k < stages; ++k)
                        taps[l][k] = f[l]->diffuserDelays_[k].tapFor (std::max (2.0f, perCycle * (diffusor ? 0.2f + 0.15f * static_cast<float> (k) : 0.3f + 0.2f * static_cast<float> (k))));
                }
                else
                {
                    // Flanges: the delay of the comb or the flanger (cached per cutoff & shared across stereo lanes) and the HL feedback filters
                    if (comb)
                    {
                        const float delaySamples = flg ? flgDelayLanes (share, f, l, 10, c, srFloat) : (srFloat / std::max (20.0f, c));
                        taps[l][0] = f[l]->combDelay1_.tapFor (delaySamples);
                    }
                    else
                    {
                        onePoleCoef (f[l]->phaserAP_[0], g[l]);
                        const float pc = f[l]->phaserAP_[0].lastCoef;
                        for (int k = 1; k < 6; ++k)
                        {
                            f[l]->phaserAP_[k].lastG = g[l];
                            f[l]->phaserAP_[k].lastCoef = pc;
                            f[l]->phaserAP_[k].haveCoef = true;
                        }
                    }
                    if (fbBand)
                    {
                        const float fLP = std::min (c * (1.0f + bwFactor[l]), srFloat * 0.49f);
                        const float fHP = std::max (20.0f, c / (1.0f + bwFactor[l]));
                        const float gLP = tanLanes (share, f, l, 8, kPi * fLP / srFloat);
                        const float gHP = tanLanes (share, f, l, 9, kPi * fHP / srFloat);
                        onePoleCoef (f[l]->combFeedbackLP_[0], gLP);
                        onePoleCoef (f[l]->combFeedbackHP_, gHP);
                    }
                }
            }
            if (cutoffChanged)
            {
                if (scream)
                {
                    vGSafe = V::set (std::max (1e-5f, std::min (g[0], 50.0f)), std::max (1e-5f, std::min (g[1], 50.0f)));
                    vScreamCoef = V::set (fa.onePole1_.lastCoef, fb.onePole1_.lastCoef);
                }
                else if (multi)
                {
                    vGSafe = V::set (std::max (1e-5f, std::min (g[0], 50.0f)), std::max (1e-5f, std::min (g[1], 50.0f)));
                    vGSafe2 = V::set (std::max (1e-5f, std::min (g2[0], 50.0f)), std::max (1e-5f, std::min (g2[1], 50.0f)));
                }
                else if (ladder)
                {
                    vLG = V::set (fa.ladder_.cG, fb.ladder_.cG);
                    vLG0 = V::set (fa.ladder_.cG0, fb.ladder_.cG0);
                    vLG2 = V::set (fa.ladder_.cG2, fb.ladder_.cG2);
                    vLG3 = V::set (fa.ladder_.cG3, fb.ladder_.cG3);
                    vLG4 = V::set (fa.ladder_.cG4, fb.ladder_.cG4);
                }
                else if (ring)
                {
                    vRingInc1 = V::set (ringInc1[0], ringInc1[1]);
                    vRingInc2 = V::set (ringInc2[0], ringInc2[1]);
                }
                else if (flanges)
                {
                    if (phaser)
                        vPhCoef = V::set (fa.phaserAP_[0].lastCoef, fb.phaserAP_[0].lastCoef);
                    if (fbBand)
                    {
                        vFbLP = V::set (fa.combFeedbackLP_[0].lastCoef, fb.combFeedbackLP_[0].lastCoef);
                        vFbHP = V::set (fa.combFeedbackHP_.lastCoef, fb.combFeedbackHP_.lastCoef);
                    }
                }
            }

            const V drivenIn = V::softClipped (vDriveGain * in);
            V rawOut = drivenIn;
            if (scream || multi)
            {
                // SVFTPT::process without FAT: the damping is 2 R, its division is redone when g or R change
                const V R = vOne - V::all (0.96f) * res;
                const V damping = V::all (2.0f) * R;
                bool dChanged = false;
                for (int l = 0; l < 2 && newHold; ++l)
                {
                    const float Rl = R.get (l);
                    if (haveR[l] && Rl == lastR[l])
                        continue;
                    lastR[l] = Rl;
                    haveR[l] = true;
                    dChanged = true;
                    svfDivision (f[l]->svf1_, vGSafe.get (l), Rl, damping.get (l));
                    if (multi)
                        svfDivision (f[l]->svf2_, vGSafe2.get (l), Rl, damping.get (l));
                }
                if (dChanged)
                {
                    vDEff = V::set (fa.svf1_.dCached, fb.svf1_.dCached);
                    if (multi)
                        vDEff2 = V::set (fa.svf2_.dCached, fb.svf2_.dCached);
                }
                V lp, bp, hp;
                svfStep (drivenIn, damping, vGSafe, vDEff, s1, s2, lp, bp, hp);
                if (scream)
                {
                    const V primary = type == FilterType::ScreamBP ? bp : lp;
                    // OnePoleTPT::processLP at the second cutoff
                    const V pv = vScreamCoef * (primary - ps);
                    const V screamLP = pv + ps;
                    ps = V::sanitized (pv + screamLP);
                    rawOut = V::softClipped (primary + V::softClipped (vScreamGain * res * screamLP));
                }
                else
                {
                    // the Multi SVF case of processInternal (): the output of stage 1 by type, clipped, through stage 2 at the second cutoff, its output by type,
                    // clipped, and the blend of the two
                    V out1 = lp;
                    if (sel1 == 1)
                        out1 = hp;
                    else if (sel1 == 2)
                        out1 = bp;
                    else if (sel1 == 3)
                        out1 = V::softClipped (drivenIn + (vOne + V::all (1.5f) * res) * bp);
                    else if (sel1 == 4)
                        out1 = hp + lp;
                    out1 = V::softClipped (out1);
                    V lp2, bp2, hp2;
                    svfStep (out1, damping, vGSafe2, vDEff2, t1, t2, lp2, bp2, hp2);
                    V out2 = hp2;
                    if (sel2 == 1)
                        out2 = bp2;
                    else if (sel2 == 2)
                        out2 = V::softClipped (out1 + (vOne + V::all (1.5f) * res) * bp2);
                    else if (sel2 == 3)
                        out2 = hp2 + lp2;
                    out2 = V::softClipped (out2);
                    rawOut = vBlendOut2 * out2 + vBlendOut1 * out1;
                }
            }
            else if (ladder)
            {
                // Ladder4Pole::process
                const V S = vLG0 * (vLG3 * ls[0] + vLG2 * ls[1] + vLG * ls[2] + ls[3]);
                const V k = fa.params_.linearLadderFeedback ? V::all (3.99f) * res : V::all (3.85f) * res * (vOne - V::all (0.05f) * res);
                V fbk = V::softClipped (S);
                if (fatOn)
                    fbk = fbk / (vOne + vTwoFat * (S * S));
                const V u = V::softClipped ((vLadderDriveGain * drivenIn - k * fbk) / (vOne + k * vLG4));
                V y = u;
                for (int st = 0; st < 4; ++st)
                {
                    const V v = vLG * (y - ls[st]);
                    y = v + ls[st];
                    ls[st] = V::sanitized (v + y);
                }
                rawOut = y;
            }
            else if (ring)
            {
                // the Ring Mod cases of processInternal (): the phases step and wrap in the lanes; the sine of a phase is made once when the two lanes hold the same
                // phase (both sides at the same cutoff, as with the filter pan at 0: the same samples, one sinf instead of two)
                ringPhase1 = V::wrapped (ringPhase1 + vRingInc1, twoPi);
                float c0, c1;
                if (!ring2)
                {
                    c0 = std::sin (ringPhase1.get (0));
                    c1 = ringPhase1.lanesEqual() ? c0 : std::sin (ringPhase1.get (1));
                }
                else
                {
                    ringPhase2 = V::wrapped (ringPhase2 + vRingInc2, twoPi);
                    const float s10 = std::sin (ringPhase1.get (0)), s20 = std::sin (ringPhase2.get (0));
                    const float s11 = ringPhase1.lanesEqual() ? s10 : std::sin (ringPhase1.get (1));
                    const float s21 = ringPhase2.lanesEqual() ? s20 : std::sin (ringPhase2.get (1));
                    c0 = 0.5f * (s10 + s20);
                    c1 = 0.5f * (s11 + s21);
                }
                rawOut = drivenIn * V::set (c0, c1);
            }
            else if (chain)
            {
                // the all-pass chain of the Diffusor (gain 0.5 + 0.45 res) or of Smear / Allpasses (gain 0.6 res): the two lines of a stage are read and written one
                // after the other, the stage's arithmetic is side by side
                V ap = drivenIn;
                const V gDiff = diffusor ? V::all (0.5f) + V::all (0.45f) * res : V::all (0.6f) * res;
                for (int k = 0; k < stages; ++k)
                {
                    DelayLine& da = fa.diffuserDelays_[k];
                    DelayLine& db = fb.diffuserDelays_[k];
                    const V delayed = V::set (da.readTap (taps[0][k]), db.readTap (taps[1][k]));
                    const V x = ap - gDiff * delayed;
                    ap = delayed + gDiff * x;
                    // write () stores sanitize (x): the same value made in the lanes (sanitize gives what it is given for a sanitized value)
                    const V xs = V::sanitized (x);
                    da.writeSanitized (xs.get (0));
                    db.writeSanitized (xs.get (1));
                }
                rawOut = ap;
            }
            else
            {
                // the Flanges case of processInternal ()
                V x = drivenIn, delayed = drivenIn;
                if (comb)
                    x = delayed = V::set (fa.combDelay1_.readTap (taps[0][0]), fb.combDelay1_.readTap (taps[1][0]));
                else
                    for (int k = 0; k < 6; ++k)
                    {
                        // phaserAP_[k].processLP (ap, g, lp, hp); ap = lp - hp
                        const V pv = vPhCoef * (x - aps[k]);
                        const V lp = pv + aps[k];
                        aps[k] = V::sanitized (pv + lp);
                        const V hp = x - lp;
                        x = lp - hp;
                    }
                // the feedback filter: combFeedbackLP_.processLPOnly, combFeedbackHP_.processHPOnly, or the second after the first
                V fbFiltered = x;
                if (fbLow || fbBand)
                {
                    const V pv = vFbLP * (fbFiltered - fbLPs);
                    const V lp = pv + fbLPs;
                    fbLPs = V::sanitized (pv + lp);
                    fbFiltered = lp;
                }
                if (fbHigh || fbBand)
                {
                    const V pv = vFbHP * (fbFiltered - fbHPs);
                    const V lp = pv + fbHPs;
                    fbHPs = V::sanitized (pv + lp);
                    fbFiltered = fbFiltered - lp;
                }
                if (comb)
                {
                    const V toWrite = V::sanitized (drivenIn + V::softClipped (V::all (0.97f) * res * fbFiltered)); // write () stores sanitize (toWrite)
                    fa.combDelay1_.writeSanitized (toWrite.get (0));
                    fb.combDelay1_.writeSanitized (toWrite.get (1));
                    rawOut = V::all (0.5f) * (drivenIn + delayed);
                }
                else
                    rawOut = V::all (0.5f) * (drivenIn + V::softClipped (fbFiltered * (vOne + res)));
            }

            const V out = V::sanitized (vOneMinusMix * in + vMix * rawOut);
            outA[i] = out.get (0);
            outB[i] = out.get (1);
        }

        for (int l = 0; l < 2; ++l)
        {
            f[l]->smoothedCutoff_ = smoothedCutoff.get (l);
            f[l]->smoothedLog_ = smoothedLog[l];
            f[l]->smoothedRes_ = smoothedRes.get (l);
            f[l]->heldCutoff_ = heldCutoff.get (l);
            f[l]->heldRes_ = heldRes.get (l);
            if (scream || multi)
            {
                f[l]->svf1_.s1 = s1.get (l);
                f[l]->svf1_.s2 = s2.get (l);
            }
            if (scream)
                f[l]->onePole1_.s = ps.get (l);
            else if (multi)
            {
                f[l]->svf2_.s1 = t1.get (l);
                f[l]->svf2_.s2 = t2.get (l);
            }
            else if (ladder)
                for (int k = 0; k < 4; ++k)
                    f[l]->ladder_.s[k] = ls[k].get (l);
            else if (ring)
            {
                f[l]->ringModPhase1_ = ringPhase1.get (l);
                if (ring2)
                    f[l]->ringModPhase2_ = ringPhase2.get (l);
            }
            else if (flanges)
            {
                if (fbLow || fbBand)
                    f[l]->combFeedbackLP_[0].s = fbLPs.get (l);
                if (fbHigh || fbBand)
                    f[l]->combFeedbackHP_.s = fbHPs.get (l);
                if (phaser)
                    for (int k = 0; k < 6; ++k)
                        f[l]->phaserAP_[k].s = aps[k].get (l);
            }
        }
        return true;
    }

private:
    /** The coefficient memo of OnePoleTPT::processLP (): g / (1 + g), redone when g differs from the last one. */
    static void onePoleCoef (OnePoleTPT& op, float g) noexcept
    {
        if (!(op.haveCoef && g == op.lastG))
        {
            op.lastCoef = g / (1.0f + g);
            op.lastG = g;
            op.haveCoef = true;
        }
    }
    /** The kept division of SVFTPT::process () without FAT, redone when gSafe or R differ from the last ones. */
    static void svfDivision (SVFTPT& sv, float gSafe, float R, float damping) noexcept
    {
        if (!(sv.haveD && gSafe == sv.dG && R == sv.dR))
        {
            sv.dCached = 1.0f / (1.0f + damping * gSafe + gSafe * gSafe);
            sv.dG = gSafe;
            sv.dR = R;
            sv.haveD = true;
        }
    }
    /** One sample of SVFTPT::process () without FAT in the lanes (its operations one by one): the low, band and high pass outputs; notch = hp + lp. */
    template <class V>
    static void svfStep (const V& x, const V& damping, const V& gSafe, const V& dEff, V& a1, V& a2, V& lp, V& bp, V& hp) noexcept
    {
        hp = (x - (damping + gSafe) * a1 - a2) * dEff;
        const V v1 = gSafe * hp;
        bp = v1 + a1;
        a1 = V::sanitized (v1 + bp);
        const V v2 = gSafe * bp;
        lp = v2 + a2;
        a2 = V::sanitized (v2 + lp);
    }

    /** True for filter types whose processInternal () reads the primary g = tan (pi * cutoff / sr). */
    static bool needsPrimaryG (FilterType t) noexcept
    {
        switch (t)
        {
            case FilterType::CmbL: case FilterType::FlgL: case FilterType::CmbH: case FilterType::FlgH: case FilterType::CmbHL: case FilterType::FlgHL:
            case FilterType::LowEQ12: case FilterType::BandEQ12: case FilterType::HighEQ12:
            case FilterType::RingMod: case FilterType::RingModX2:
            case FilterType::SampHold: case FilterType::SampHoldMinus:
            case FilterType::Combs: case FilterType::Allpasses: case FilterType::Reverb:
            case FilterType::FormantI: case FilterType::FormantII: case FilterType::FormantIII:
            case FilterType::DJMixerXfer: case FilterType::Diffusor: case FilterType::Comb2:
                return false;
            default:
                return true;
        }
    }

    static float effectiveMinCutoff (FilterType t, const FilterParams& p) noexcept
    {
        if (p.classicImported
            && (((t == FilterType::PhsL || t == FilterType::PhsH || t == FilterType::PhsHL) && p.phaserStages > 0) || t == FilterType::FlgHL))
            return 4.0f;   // imported phaser and FlangeHL follow the source knob law down to ~8.2 Hz
        return (p.classicImported && t == FilterType::EMSLadder) ? kMGLow12MinCutoffHz : minCutoffHz (t);
    }

    /** The parameters processInternal () uses besides cutoff and resonance, clamped as it clamped them every sample: the same for a whole call. */
    struct CallParams
    {
        float drive, driveGain, var, blend, mix, oneMinusMix, emsDriveGain;
    };
    CallParams callParams() const noexcept
    {
        CallParams k;
        k.drive = std::max (0.0f, std::min (params_.drive, 1.0f));
        k.driveGain = 1.0f + 2.5f * k.drive;
        k.var = std::max (0.0f, std::min (params_.var, 1.0f));
        k.blend = std::max (0.0f, std::min (params_.blend, 1.0f));
        k.mix = std::max (0.0f, std::min (params_.mix, 1.0f));
        k.oneMinusMix = 1.0f - k.mix;
        k.emsDriveGain = std::max (0.0f, params_.classicDriveGain);
        return k;
    }
    /** One sample of the type; g = tanM (pi cutoff / sr) and the clamped parameters are given by the caller (computed once per cutoff and once per call). */
    float processInternal (float in, float cutoff, float res, float g, const CallParams& k) noexcept;

    // A small cache of the transcendental functions of the coefficients (the same argument gives the same result: nothing changes in the output). Cutoff and resonance move
    // slowly or not at all, so most samples ask for the arguments of the sample before.
    // (Inlined into processInternal (): with the pair kernels calling them as well, GCC stopped inlining them there, and the scalar path of the Multi SVF types
    // ran about 6 % more instructions on 32 bit ARM, which would also have inflated the --scalar-filters "before" of the bench. The same operations either way.)
#if defined(__GNUC__)
 #define SYNTHYBOY_FILTER_INLINE inline __attribute__ ((always_inline))
#else
 #define SYNTHYBOY_FILTER_INLINE inline
#endif
    struct MemoEntry { float x = 0.0f, y = 0.0f; bool valid = false; };
    struct DjMemo { bool valid = false; uint32_t cutBits = 0, srBits = 0; int mode = 0; float g = 0.0f; };
    struct FormantMemo { bool valid = false; int type = -1; uint32_t cutBits = 0, varBits = 0, srBits = 0; float g1 = 0.0f, g2 = 0.0f, g3 = 0.0f; };
    struct FlgMemo { bool valid = false; uint32_t cutBits = 0, srBits = 0; float delay = 2.0f; };
    struct VarMemo { bool valid = false; uint32_t varBits = 0, srBits = 0; float val = 0.0f; };
    static constexpr int kMemo = 16;
    struct MemoSet
    {
        MemoEntry tan[kMemo], pow2[kMemo], pow10[kMemo];
        MemoEntry sqrtR;
        DjMemo dj;
        FormantMemo formant;
        FlgMemo flg;
        VarMemo bandrejectR, distCombDelay;
    };
    MemoSet ownMemo_;
    MemoSet* memo_ = &ownMemo_; // the memo this filter reads and writes: its own, or for the length of a Filter::processBoth () call the one of the other side of the pair
public:
    /** The other side of a stereo pair, run right after this one with the same coefficients (pan 0): it asks the same tangents and powers, so it reads and writes this filter's memo for
        the call (a value is only a cached function of its argument: the samples do not change). */
    void borrowMemoOf (FilterImpl& owner) noexcept { memo_ = owner.memo_; }
    void returnMemo() noexcept { memo_ = &ownMemo_; }
private:
    static int memoSlot (float x) noexcept
    {
        uint32_t u;
        std::memcpy (&u, &x, 4);
        return static_cast<int> ((u ^ (u >> 11) ^ (u >> 19)) % kMemo);
    }
    SYNTHYBOY_FILTER_INLINE float tanM (float x) noexcept
    {
        MemoEntry& e = memo_->tan[memoSlot (x)];
        if (!(e.valid && e.x == x))
        {
            e.x = x;
            e.y = std::tan (x);
            e.valid = true;
        }
        return e.y;
    }
    SYNTHYBOY_FILTER_INLINE float pow2M (float x) noexcept
    {
        MemoEntry& e = memo_->pow2[memoSlot (x)];
        if (!(e.valid && e.x == x))
        {
            e.x = x;
            e.y = std::pow (2.0f, x);
            e.valid = true;
        }
        return e.y;
    }
    SYNTHYBOY_FILTER_INLINE float pow10M (float x) noexcept
    {
        MemoEntry& e = memo_->pow10[memoSlot (x)];
        if (!(e.valid && e.x == x))
        {
            e.x = x;
            e.y = std::pow (10.0f, x);
            e.valid = true;
        }
        return e.y;
    }
    SYNTHYBOY_FILTER_INLINE float sqrtRM (float R) noexcept
    {
        MemoEntry& e = memo_->sqrtR;
        if (!(e.valid && e.x == R))
        {
            e.x = R;
            e.y = std::sqrt (R);
            e.valid = true;
        }
        return e.y;
    }
    SYNTHYBOY_FILTER_INLINE float flgDelaySamplesM (float cutoff, float srFloat) noexcept
    {
        uint32_t cb, sb;
        std::memcpy (&cb, &cutoff, 4);
        std::memcpy (&sb, &srFloat, 4);
        FlgMemo& m = memo_->flg;
        if (!(m.valid && m.cutBits == cb && m.srBits == sb))
        {
            const float delaySec = 0.0002f + 0.0098f * (1.0f - std::log10 (std::max (20.0f, cutoff) / 20.0f) / 3.0f);
            m.delay = std::max (2.0f, delaySec * srFloat);
            m.cutBits = cb;
            m.srBits = sb;
            m.valid = true;
        }
        return m.delay;
    }
    SYNTHYBOY_FILTER_INLINE float bandrejectRM (float var) noexcept
    {
        uint32_t vb;
        std::memcpy (&vb, &var, 4);
        VarMemo& m = memo_->bandrejectR;
        if (!(m.valid && m.varBits == vb))
        {
            const float qVal = 0.2f * std::pow (75.0f, var);
            m.val = 1.0f / (2.0f * qVal);
            m.varBits = vb;
            m.valid = true;
        }
        return m.val;
    }
    SYNTHYBOY_FILTER_INLINE float distCombDelayM (float var, float srFloat) noexcept
    {
        uint32_t vb, sb;
        std::memcpy (&vb, &var, 4);
        std::memcpy (&sb, &srFloat, 4);
        VarMemo& m = memo_->distCombDelay;
        if (!(m.valid && m.varBits == vb && m.srBits == sb))
        {
            const float fComb = std::max (20.0f, std::min (20.0f * std::pow (500.0f, var), srFloat * 0.49f));
            m.val = srFloat / fComb;
            m.varBits = vb;
            m.srBits = sb;
            m.valid = true;
        }
        return m.val;
    }

    double sampleRate_ = 44100.0;
    FilterType type_ = FilterType::MGLow24;
    FilterParams params_;

    float smoothedCutoff_ = 1000.0f;
    float smoothedLog_ = 9.96578428f;      // log2 of smoothedCutoff_: the state of the cutoff smoother (it runs on the pitch)
    float targetLogOf_ = 1000.0f, targetLog_ = 9.96578428f; // the last target cutoff and its log2 (targetLog ())

    /** log2 of a target cutoff, kept for the last argument: the target changes once per control period at most, so the library call is not made per sample. */
    SYNTHYBOY_FILTER_INLINE float targetLog (float hz) noexcept
    {
        if (!sameBitsF (hz, targetLogOf_))
        {
            targetLogOf_ = hz;
            targetLog_ = std::log2 (hz);
        }
        return targetLog_;
    }
    static float cutoffSmoothingCoefficient (float sampleRate, float defaultCoeff, bool fastCutoff) noexcept
    {
        // The imported MG Low 12 has a sub-millisecond response to an abrupt cutoff step.
        return fastCutoff ? std::min (1.0f, 5000.0f / sampleRate) : defaultCoeff;
    }

    /** One sample of the cutoff smoother: the one pole on log2 (Hz), so a step takes the same time upwards and downwards and moves by the same share of the remaining
        interval per sample. Within `snap` octaves of the target the state is set to it: the cutoff then is the target itself and logToHz () makes nothing. */
    SYNTHYBOY_FILTER_INLINE static void smoothLogStep (float& state, float target, float coeff, float snap) noexcept
    {
        const float d = target - state;
        state = std::fabs (d) < snap ? target : state + coeff * d;
    }
    /** The snap distance of smoothLogStep (): a float state below 16 stops moving when coeff * d is under half its last bit (4.8e-7), so the snap must be wider than
        4.8e-7 / coeff, or the state would rest short of the target for ever. 1e-6 / coeff: 0.29 cent at 44.1 kHz, 0.64 cent at 96 kHz, 1.3 cent at 192 kHz. */
    SYNTHYBOY_FILTER_INLINE static float smoothSnap (float coeff) noexcept { return 1.0e-6f / coeff; }
    /** The frequency of the smoother's state: the target once the state has reached it, else 2^state by a series (no library call: floor and fraction, e^g for
        |g| <= 0.347 to g^6, the next term is below 1.2e-7). state is log2 of 20 Hz .. 0.49 of the rate, so it is positive and its whole part is below 31. */
    SYNTHYBOY_FILTER_INLINE static float logToHz (float state, float targetLogHz, float targetHz) noexcept
    {
        if (state == targetLogHz)
            return targetHz;
        const int whole = static_cast<int> (state);
        const float g = (state - static_cast<float> (whole) - 0.5f) * 0.69314718f;
        const float e = 1.0f + g * (1.0f + g * (0.5f + g * (0.16666667f + g * (0.041666667f + g * (0.0083333333f + g * 0.0013888889f)))));
        return e * 1.41421356f * static_cast<float> (1u << whole);
    }
    float smoothedRes_ = 0.0f;
    float heldCutoff_ = 1000.0f, heldRes_ = 0.0f; // what processBlock runs on while coefHold > 1

    // Filter DSP modules
    SVFTPT svf1_;
    SVFTPT svf2_;
    OnePoleTPT onePole1_;
    OnePoleTPT onePole2_;
    Ladder4Pole ladder_;
    DiodeLadder diodeLadder_;
    Biquad biquad1_;
    Biquad biquad2_;

    std::vector<float> delayArena_;   // the storage of all the delay lines below (they overlap: see prepare ())
    size_t groupLen_[3] = { 0, 0, 0 };
    int delayGroup_ = -1;             // the family that holds the arena (-1: none yet)
    DelayLine combDelay1_;
    DelayLine combDelay2_;
    DelayLine diffuserDelays_[8];
    DelayLine reverbCombs_[4];
    AllpassDiffuser reverbAP_[2];

    SVFTPT formantSVF_[3];
    SVFTPT waspSVF_;
    OnePoleTPT combFeedbackLP_[4];
    OnePoleTPT combFeedbackHP_;
    OnePoleTPT phaserAP_[8];

    /** The imported phaser runs at the double rate: states of the half-band interpolator (up) and decimator (down), the feedback sample and the odd output sample waiting for the next call.
        Coefficients of the two path all-pass half-band (order 11, 70 dB stopband). */
    static constexpr float kPhaserHalfbandPath0[3] = { 0.084927909f, 0.502607611f, 0.903745454f };
    static constexpr float kPhaserHalfbandPath1[2] = { 0.275733408f, 0.713682430f };
    /** Var of the imported L6 / H6 / HL6 phasers: the all-pass branch passes a one pole low-pass (L6; HL6 at the L6 Var 50 + Var / 2) or a one pole high-pass followed by a one pole
        low-pass (H6) at the double rate; the corners over Var are the fits of the weight of the all-pass branch of the reference at Reso 0 against the plain Phase48N
        (RMS error 0.001 .. 0.046). The L6 low-pass and the H6 high-pass corner sweep about 2.1x per 5 percent; the L6 corner ends at 21.1 kHz. */
    static constexpr float kPhaserVarPct[15] = { 0.0f, 10.0f, 20.0f, 30.0f, 35.0f, 40.0f, 45.0f, 50.0f, 55.0f, 60.0f, 65.0f, 70.0f, 75.0f, 80.0f, 85.0f };
    static constexpr float kPhaserVarLpHz[15] = { 0.24f, 1.1f, 5.1f, 22.0f, 46.0f, 96.5f, 201.7f, 420.5f, 872.7f, 1795.0f, 3634.1f, 7084.1f, 12583.2f, 18969.0f, 21081.7f };
    static constexpr float kPhaserVarHpHz[15] = { 0.19f, 0.5f, 4.3f, 21.6f, 45.8f, 96.8f, 203.2f, 425.5f, 888.2f, 1836.5f, 3752.1f, 7744.6f, 15358.8f, 25601.5f, 29131.4f };
    static constexpr float kPhaserVarHLpHz[15] = { 33794.0f, 33794.0f, 33795.0f, 33787.0f, 33811.0f, 33798.0f, 33801.0f, 33885.0f, 34372.0f, 36148.0f, 40665.0f, 45246.0f, 46923.0f, 47083.0f, 46539.0f };
    static float phaserVarCorner (const float* hz, float pct) noexcept
    {
        pct = std::min (std::max (pct, 0.0f), 100.0f);
        if (pct >= kPhaserVarPct[14])
            return hz[14];
        int i = 0;
        while (i < 13 && pct > kPhaserVarPct[i + 1])
            ++i;
        const float t = (pct - kPhaserVarPct[i]) / (kPhaserVarPct[i + 1] - kPhaserVarPct[i]);
        return hz[i] * std::pow (hz[i + 1] / hz[i], t);
    }
    struct PhaserDoubleRate
    {
        float up0[3] = {}, up1[2] = {}, down0[3] = {}, down1[2] = {};
        float feedback = 0.0f, previousOdd = 0.0f;
        float varPct = -1.0f;
    };
    PhaserDoubleRate phaserOs_;
    PhaserDoubleRate matchOs_[8];   // the round trip of matchPhaserLatency (): slot 0 the dry branch of this filter, slot 1 the output of the filter beside it, slots 2 .. 6 the sends of the sources

    static constexpr int kMaxPZCurvePoints = 16;
    static constexpr int kPZCurveBands = 6;

    float samplePZCurve (float x) const noexcept
    {
        if (pzCurveCount_ <= 0)
            return 0.0f;
        if (pzCurveCount_ == 1 || x <= pzCurvePts_[0].x)
            return pzCurvePts_[0].y;
        if (x >= pzCurvePts_[pzCurveCount_ - 1].x)
            return pzCurvePts_[pzCurveCount_ - 1].y;
        for (int i = 1; i < pzCurveCount_; ++i)
        {
            if (x < pzCurvePts_[i].x)
            {
                const float dx = pzCurvePts_[i].x - pzCurvePts_[i - 1].x;
                if (dx <= 1.0e-7f)
                    return pzCurvePts_[i].y;
                const float t = (x - pzCurvePts_[i - 1].x) / dx;
                return pzCurvePts_[i - 1].y + (pzCurvePts_[i].y - pzCurvePts_[i - 1].y) * t * t * (3.0f - 2.0f * t);
            }
        }
        return pzCurvePts_[pzCurveCount_ - 1].y;
    }

    void updatePZCurveEq() noexcept
    {
        if (pzCurveCount_ < 2)
        {
            pzCurveActive_ = false;
            return;
        }
        static constexpr float kBandX[kPZCurveBands] = {
            1.0f / 12.0f, 3.0f / 12.0f, 5.0f / 12.0f, 7.0f / 12.0f, 9.0f / 12.0f, 11.0f / 12.0f
        };
        const float sr = static_cast<float> (sampleRate_);
        bool anyActive = false;
        float gains[kPZCurveBands] {};
        for (int i = 0; i < kPZCurveBands; ++i)
        {
            gains[i] = std::max (-60.0f, std::min (60.0f, samplePZCurve (kBandX[i])));
            if (std::fabs (gains[i]) > 1.0e-4f)
                anyActive = true;
        }
        pzCurveActive_ = anyActive;
        if (! anyActive)
            return;
        for (int i = 0; i < kPZCurveBands; ++i)
        {
            const float fc = 20.0f * std::pow (1000.0f, kBandX[i]);
            if (i == 0)
                pzCurveEq_[i].setLowShelf (fc, sr, gains[i], 0.707f);
            else if (i == kPZCurveBands - 1)
                pzCurveEq_[i].setHighShelf (fc, sr, gains[i], 0.707f);
            else
                pzCurveEq_[i].setPeakingEQ (fc, sr, gains[i], 0.8f);
        }
    }

    /** The imported EQ types: the dry input delayed by one sample plus (A - 1) times the band output through the three taps of the source delay section (a delay of 1.115 samples,
        unit gain at DC, 1.3 dB less at 20 kHz). */
    float importedEqMix (float dry, float band, float amplitude) noexcept
    {
        static constexpr float kTap0 = -0.0529f, kTap1 = 0.9041f, kTap2 = 0.1488f;
        const float shifted = kTap0 * band + kTap1 * eqBand1_ + kTap2 * eqBand2_;
        const float out = eqDry1_ + (amplitude - 1.0f) * shifted;
        eqBand2_ = eqBand1_;
        eqBand1_ = band;
        eqDry1_ = dry;
        return sanitize (out);
    }

    float ringModPhase1_ = 0.0f;
    float ringModPhase2_ = 0.0f;
    float shPhase_ = 0.0f;
    float shHeld_ = 0.0f;
    float flgX_[3] = { 0.0f, 0.0f, 0.0f };
    float eqDry1_ = 0.0f;   // imported EQ types: the dry input and the band output of the last two samples
    float eqBand1_ = 0.0f;
    float eqBand2_ = 0.0f;

    std::array<PZCurvePoint, kMaxPZCurvePoints> pzCurvePts_ {};
    int pzCurveCount_ = 0;
    std::array<Biquad, kPZCurveBands> pzCurveEq_ {};
    bool pzCurveActive_ = false;
};

// The imported equaliser types (Var = gain of the EQ band, Reso = Q) are built as `x + (A - 1) * D (S (x))`: S is the band section (second order high-pass for HEQ12) at the corner
// frequency, A the linear gain of the band and D a delay of the filtered part by 0.115 samples against the dry part (1.3 dB less at 20 kHz); the engine realises it with the dry part delayed by one sample and a three tap section on the
// filtered part.
// Band gain: above the middle of Var 1 + 8 t^3 with t = 2 * (var - 0.5), below it 1 - |t|^2.9 (zero at Var 0).
static float importedEqAmplitude (float var) noexcept
{
    const float t = 2.0f * (std::max (0.0f, std::min (var, 1.0f)) - 0.5f);
    if (t >= 0.0f)
        return 1.0f + 8.0f * t * t * t;
    return 1.0f - std::pow (-t, 2.9f);
}

// The corner of the section over the Freq knob: MIDI 0 (8.1758 Hz) to 22050 Hz exponentially, from the engine's imported cutoff law (9.1774 Hz and 135 semitones for the knob range).
// The fitted corner of the pole matched section rises above that law with the knob, by factor * knob^4 (high-pass 0.045, low-pass and band-pass 0.08: 1.3 / 2.7 percent and
// 2.4 / 4.2 percent at the knob 0.8 / 0.9).
static float importedEqCornerHz (float importedCutoffHz, float factor) noexcept
{
    const float oct = std::log2 (std::max (1.0f, importedCutoffHz) / 9.177406f) * (136.7655f / 135.0f);
    const float knob = std::min (oct / 11.396f, 1.0f);
    const float k2 = knob * knob;
    return 8.175799f * std::exp2 (oct) * (1.0f + factor * k2 * k2);
}

// Q of the section over Reso: the measured values at every tenth of the knob, interpolated linearly in the logarithm.
static float importedEqQ (float res) noexcept
{
    static constexpr float kQ[] = { 0.469f, 1.103f, 1.471f, 1.883f, 2.395f, 3.082f, 4.087f, 5.733f, 8.987f, 18.51f, 39.71f };
    const float x = std::max (0.0f, std::min (res, 1.0f)) * 10.0f;
    const int i = std::min (static_cast<int> (x), 9);
    const float f = x - static_cast<float> (i);
    return kQ[i] * std::pow (kQ[i + 1] / kQ[i], f);
}

float FilterImpl::processInternal (float in, float cutoff, float res, float g, const CallParams& k) noexcept
{
    const auto srFloat = static_cast<float> (sampleRate_);
    const float R = 1.0f - 0.96f * res;
    const float drive = k.drive;
    const float var = k.var;
    const float blend = k.blend;
    const float mix = k.mix;

    // Input drive (imported FlangeHL and imported Phaser are linear at zero drive and use tanh saturation when driven)
    const bool isImportedPhaser = (type_ == FilterType::PhsL || type_ == FilterType::PhsH || type_ == FilterType::PhsHL) && params_.phaserStages > 0;
    const bool classicTanhDrive = params_.classicImported && (type_ == FilterType::FlgHL || isImportedPhaser);
    const bool classicLinearZeroMg24 = params_.classicImported && type_ == FilterType::MGLow24 && drive == 0.0f;
    // the imported phaser: the cubic input stage of the source drive (gain / knee times the cubic of the input scaled by the knee) runs at the double rate in the chain below
    const bool classicCubicDrive = isImportedPhaser && params_.classicDriveKnee > 0.0f;
    const float drivenIn = classicLinearZeroMg24 ? (k.driveGain * sanitize (in))
        : classicTanhDrive ? (drive == 0.0f ? in : std::tanh (k.driveGain * in))
        : softClip (k.driveGain * in);

    float rawOut = 0.0f;

    switch (type_)
    {
    // ==========================================
    // 1. NORMAL FAMILY (18 Types)
    // ==========================================
    case FilterType::MGLow6:
    case FilterType::MGLow12:
    case FilterType::MGLow18:
    case FilterType::MGLow24:
    {
        float y1 = 0.0f, y2 = 0.0f, y3 = 0.0f, y4 = 0.0f;
        ladder_.process (drivenIn, g, res, var, drive, y1, y2, y3, y4, params_.linearLadderFeedback, !classicLinearZeroMg24);
        if (type_ == FilterType::MGLow6)
            rawOut = y1;
        else if (type_ == FilterType::MGLow12)
            rawOut = y2;
        else if (type_ == FilterType::MGLow18)
            rawOut = y3;
        else
            rawOut = y4;
        break;
    }
    case FilterType::Low6:
    {
        rawOut = onePole1_.processLPOnly (drivenIn, g);
        break;
    }
    case FilterType::Low12:
    {
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp, bp, hp, notch, peak);
        rawOut = lp;
        break;
    }
    case FilterType::Low18:
    {
        const float stage1 = onePole1_.processLPOnly (drivenIn, g);
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (stage1, g, R, var, lp, bp, hp, notch, peak);
        rawOut = lp;
        break;
    }
    case FilterType::Low24:
    {
        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        const float R1 = sqrtRM (R);
        svf1_.process (drivenIn, g, R1, var, lp1, bp1, hp1, notch1, peak1);
        svf2_.process (lp1, g, R1, var, lp2, bp2, hp2, notch2, peak2);
        rawOut = lp2;
        break;
    }
    case FilterType::High6:
    {
        rawOut = onePole1_.processHPOnly (drivenIn, g);
        break;
    }
    case FilterType::High12:
    {
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp, bp, hp, notch, peak);
        rawOut = hp;
        break;
    }
    case FilterType::High18:
    {
        const float stage1 = onePole1_.processHPOnly (drivenIn, g);
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (stage1, g, R, var, lp, bp, hp, notch, peak);
        rawOut = hp;
        break;
    }
    case FilterType::High24:
    {
        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        const float R1 = sqrtRM (R);
        svf1_.process (drivenIn, g, R1, var, lp1, bp1, hp1, notch1, peak1);
        svf2_.process (hp1, g, R1, var, lp2, bp2, hp2, notch2, peak2);
        rawOut = hp2;
        break;
    }
    case FilterType::Band12:
    {
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp, bp, hp, notch, peak);
        rawOut = bp;
        break;
    }
    case FilterType::Band24:
    {
        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        const float R1 = sqrtRM (R);
        svf1_.process (drivenIn, g, R1, var, lp1, bp1, hp1, notch1, peak1);
        svf2_.process (bp1, g, R1, var, lp2, bp2, hp2, notch2, peak2);
        rawOut = bp2;
        break;
    }
    case FilterType::Peak12:
    {
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp, bp, hp, notch, peak);
        rawOut = drivenIn + softClip ((1.0f + 2.0f * res) * bp);
        break;
    }
    case FilterType::Peak24:
    {
        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp1, bp1, hp1, notch1, peak1);
        const float st1 = softClip (drivenIn + (1.0f + 1.5f * res) * bp1);
        svf2_.process (st1, g, R, var, lp2, bp2, hp2, notch2, peak2);
        rawOut = softClip (st1 + (1.0f + 1.5f * res) * bp2);
        break;
    }
    case FilterType::Notch12:
    {
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp, bp, hp, notch, peak);
        rawOut = notch;
        break;
    }
    case FilterType::Notch24:
    {
        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        svf1_.process (drivenIn, g, R, var, lp1, bp1, hp1, notch1, peak1);
        svf2_.process (notch1, g, R, var, lp2, bp2, hp2, notch2, peak2);
        rawOut = notch2;
        break;
    }

    // ==========================================
    // 2. MULTI FAMILY (16 Types)
    // ==========================================
    case FilterType::LH:
        if (params_.classicImported)
        {
            // the imported LH: a low pass at the cutoff with the source's Q law, then a 12 dB high pass at the absolute corner of Var (importedLhHighPassHz)
            const float fc2 = std::max (1.0f, std::min (importedLhHighPassHz (var), srFloat * 0.49f));
            const float g2 = kPi * fc2 / srFloat;   // not pre-warped: the reference high pass keeps the analog slope far below a corner near Nyquist (65 Hz at Var 100: -92.2 dB)
            float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
            svf1_.process (drivenIn, g, 0.5f / importedLhQ (res), 0.0f, lp1, bp1, hp1, notch1, peak1);
            const float out1 = softClip (lp1);
            float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
            svf2_.process (out1, g2, 0.5f / kImportedLhHighPassQ, 0.0f, lp2, bp2, hp2, notch2, peak2);
            rawOut = (1.0f - 0.5f * blend) * softClip (hp2) + (0.5f * blend) * out1;
            break;
        }
        [[fallthrough]];
    case FilterType::LB:
    case FilterType::LP:
    case FilterType::LN:
    case FilterType::HB:
    case FilterType::HP:
    case FilterType::HN:
    case FilterType::BP:
    case FilterType::BN:
    case FilterType::PP:
    case FilterType::PN:
    case FilterType::NN:
    {
        // Second cutoff shifted by Var (FREQ: -4 to +4 octaves)
        const float fc2 = std::max (20.0f, std::min (cutoff * pow2M ((var - 0.5f) * 8.0f), srFloat * 0.49f));
        const float g2 = tanM (kPi * fc2 / srFloat);

        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        svf1_.process (drivenIn, g, R, 0.0f, lp1, bp1, hp1, notch1, peak1);

        // Stage 1 output select
        float out1 = lp1;
        if (type_ == FilterType::HB || type_ == FilterType::HP || type_ == FilterType::HN)
            out1 = hp1;
        else if (type_ == FilterType::BP || type_ == FilterType::BN)
            out1 = bp1;
        else if (type_ == FilterType::PP || type_ == FilterType::PN)
            out1 = softClip (drivenIn + (1.0f + 1.5f * res) * bp1);
        else if (type_ == FilterType::NN)
            out1 = notch1;
        out1 = softClip (out1);

        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        svf2_.process (out1, g2, R, 0.0f, lp2, bp2, hp2, notch2, peak2);

        // Stage 2 output select
        float out2 = hp2;
        if (type_ == FilterType::LB || type_ == FilterType::HB)
            out2 = bp2;
        else if (type_ == FilterType::LP || type_ == FilterType::HP || type_ == FilterType::BP || type_ == FilterType::PP)
            out2 = softClip (out1 + (1.0f + 1.5f * res) * bp2);
        else if (type_ == FilterType::LN || type_ == FilterType::HN || type_ == FilterType::BN || type_ == FilterType::PN || type_ == FilterType::NN)
            out2 = notch2;
        out2 = softClip (out2);

        rawOut = (1.0f - 0.5f * blend) * out2 + (0.5f * blend) * out1;
        break;
    }
    case FilterType::LBH:
    case FilterType::LPH:
    case FilterType::LNH:
    case FilterType::BPN:
    {
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, 0.0f, lp, bp, hp, notch, peak);
        const float peakOut = drivenIn + (1.0f + 2.0f * res) * bp;

        float m1 = lp, m2 = bp, m3 = hp;
        if (type_ == FilterType::LPH)
        {
            m2 = peakOut;
        }
        else if (type_ == FilterType::LNH)
        {
            m2 = notch;
        }
        else if (type_ == FilterType::BPN)
        {
            m1 = bp;
            m2 = peakOut;
            m3 = notch;
        }

        if (var < 0.5f)
        {
            const float t = var * 2.0f;
            rawOut = (1.0f - t) * m1 + t * m2;
        }
        else
        {
            const float t = (var - 0.5f) * 2.0f;
            rawOut = (1.0f - t) * m2 + t * m3;
        }
        break;
    }

    // ==========================================
    // 3. FLANGES FAMILY (9 Types)
    // ==========================================
    case FilterType::CmbL:
    case FilterType::FlgL:
    case FilterType::PhsL:
    case FilterType::CmbH:
    case FilterType::FlgH:
    case FilterType::PhsH:
    case FilterType::CmbHL:
    case FilterType::FlgHL:
    case FilterType::PhsHL:
    {
        const bool isComb = (type_ == FilterType::CmbL || type_ == FilterType::CmbH || type_ == FilterType::CmbHL);
        const bool isFlg  = (type_ == FilterType::FlgL || type_ == FilterType::FlgH || type_ == FilterType::FlgHL);

        if (type_ == FilterType::FlgHL && params_.classicImported)
        {
            // Measured FlangeHL6P / FlangeHL6N: 2x oversampled fractional delay D = 2*sr/cutoff with 1-pole LP+HP bandpass
            // (cutoff * bw, cutoff / bw, bw = 2^(10.8*var)) in the feedback & output branch and 1/(1+res) dry normalization.
            const float sr2 = 2.0f * srFloat;
            const float d2 = sr2 / std::max (4.0f, cutoff);
            const float bw = pow2M (10.8f * var);
            const float fLP = std::min (18500.0f, cutoff * bw);
            const float fHP = std::max (0.05f, cutoff / bw);
            const float gLP = tanM (kPi * std::min (fLP, sr2 * 0.49f) / sr2);
            const float gHP = tanM (kPi * std::min (fHP, sr2 * 0.49f) / sr2);
            const float kFb = std::min (0.99f, res);
            const float inv1pk = 1.0f / (1.0f + kFb);
            const float sgn = params_.phaserNegative ? -1.0f : 1.0f;
            const float x3 = drivenIn;
            const float mid = (-flgX_[0] + 9.0f * (flgX_[1] + flgX_[2]) - x3) * 0.0625f;
            const float subs[2] = { mid, flgX_[2] };
            for (float sub : subs)
            {
                const float d = combDelay1_.readCubic (d2);
                const float fb = combFeedbackHP_.processHPOnly (combFeedbackLP_[0].processLPOnly (d, gLP), gHP);
                combDelay1_.write (sub + sgn * kFb * fb);
                rawOut = 0.5f * (sub * inv1pk + sgn * fb);
            }
            flgX_[0] = flgX_[1];
            flgX_[1] = flgX_[2];
            flgX_[2] = x3;
            break;
        }

        if (type_ == FilterType::CmbL && params_.classicImported)
        {
            // Measured CombP / CombN (single notes): a feedback comb y = g x + s k y (n - D) with the loop gain k = 1.3 Reso (at most 0.95), the sign s of the type, the output gain
            // g = 0.8 / (1 + k)^0.8, no loop filter and no Var; the comb frequency 1 / D = 8.7568 Hz * (cutoff / 9.1774 Hz)^1.01308 (9.4617 Hz in the source law; the 7.5 percent is the measured offset of this stage, fitted on the native side) (the source cutoff law with its slope of 136.77 semitones per knob, as FlangeHL).
            const float k = std::min (0.95f, 1.3f * res);
            const float sgn = params_.phaserNegative ? -1.0f : 1.0f;
            const float fComb = 8.7568f * std::pow (std::max (cutoff, 1.0f) / 9.177406f, 1.01308f);
            const float d = srFloat / std::max (20.0f, fComb);
            const float delayed = combDelay1_.read (d);
            const float y = (0.8f / std::pow (1.0f + k, 0.8f)) * drivenIn + softClip (sgn * k * delayed);
            combDelay1_.write (y);
            rawOut = y;
            break;
        }

        if (isComb || isFlg)
        {
            const float delaySamples = isFlg ? flgDelaySamplesM (cutoff, srFloat) : (srFloat / std::max (20.0f, cutoff));

            const float delayed = combDelay1_.read (delaySamples);

            // Filter in feedback path
            float fbFiltered = delayed;
            if (type_ == FilterType::CmbL || type_ == FilterType::FlgL)
            {
                const float fLP = 50.0f + 18000.0f * var;
                const float gLP = tanM (kPi * std::min (fLP, srFloat * 0.49f) / srFloat);
                fbFiltered = combFeedbackLP_[0].processLPOnly (delayed, gLP);
            }
            else if (type_ == FilterType::CmbH || type_ == FilterType::FlgH)
            {
                const float fHP = 20.0f + 12000.0f * var;
                const float gHP = tanM (kPi * std::min (fHP, srFloat * 0.49f) / srFloat);
                fbFiltered = combFeedbackHP_.processHPOnly (delayed, gHP);
            }
            else // HL
            {
                const float fCenter = cutoff;
                const float bwFactor = 0.1f + 1.8f * var;
                const float fLP = std::min (fCenter * (1.0f + bwFactor), srFloat * 0.49f);
                const float fHP = std::max (20.0f, fCenter / (1.0f + bwFactor));
                const float gLP = tanM (kPi * fLP / srFloat);
                const float gHP = tanM (kPi * fHP / srFloat);
                fbFiltered = combFeedbackHP_.processHPOnly (combFeedbackLP_[0].processLPOnly (delayed, gLP), gHP);
            }

            const float fbGain = 0.97f * res;
            const float toWrite = drivenIn + softClip (fbGain * fbFiltered);
            combDelay1_.write (toWrite);

            // Comb/Flange wet response: mix of dry and delayed
            rawOut = 0.5f * (drivenIn + delayed);
        }
        else // Phaser (Phs L, Phs H, Phs HL)
        {
            if (params_.classicImported && params_.phaserStages > 0)
            {
                // The classic phaser runs at double rate: `stages` identical bilinear one pole all-pass sections at twice the
                // sample rate, the feedback (the resonance, with the sign of the output) goes from the all-pass output of the previous double rate sample back to the input
                // of the chain, and the output is half of the input divided by 1 + the resonance plus (P) or minus (N) half of the all-pass output. The input is interpolated and the
                // output decimated with a two path all-pass half-band filter (elliptic, order 11).
                const int stages = std::min (8, params_.phaserStages);
                const float g2 = g / (1.0f + std::sqrt (1.0f + g * g));   // tan (x / 2) of the tan (x) of the sample rate
                const float fb = std::min (0.995f, std::max (0.0f, res));
                const float sgn = params_.phaserNegative ? -1.0f : 1.0f;
                const float dry = 0.5f / (1.0f + fb);
                // Var: a low-pass (PhsL, and PhsHL at Var 50 + Var / 2) or a high-pass and a low-pass (PhsH) of the all-pass branch
                const bool varHigh = type_ == FilterType::PhsH;
                if (params_.phaserVar)
                {
                    const float pct = var * 100.0f;
                    const float eff = type_ == FilterType::PhsHL ? 50.0f + 0.5f * pct : pct;
                    if (eff != phaserOs_.varPct)
                    {
                        auto gOf = [&] (float fc) { return std::tan (kPi * std::min (fc, 0.4995f * 2.0f * srFloat) / (2.0f * srFloat)); };
                        auto setG = [] (OnePoleTPT& s, float gv) { s.lastG = gv; s.lastCoef = gv / (1.0f + gv); s.haveCoef = true; };   // the stage keeps its g, the call below asks for the same one
                        setG (varHigh ? combFeedbackHP_ : combFeedbackLP_[0], gOf (phaserVarCorner (varHigh ? kPhaserVarHpHz : kPhaserVarLpHz, eff)));
                        if (varHigh)
                            setG (combFeedbackLP_[1], gOf (phaserVarCorner (kPhaserVarHLpHz, eff)));
                        phaserOs_.varPct = eff;
                    }
                }
                auto section = [] (float x, float c, float& st) noexcept
                {
                    const float y = c * x + st;
                    st = x - c * y;
                    return y;
                };
                PhaserDoubleRate& d = phaserOs_;
                float even = in, odd = in;
                for (int i = 0; i < 3; ++i)
                    even = section (even, kPhaserHalfbandPath0[i], d.up0[i]);
                for (int i = 0; i < 2; ++i)
                    odd = section (odd, kPhaserHalfbandPath1[i], d.up1[i]);
                const float evenLin = even, oddLin = odd;
                if (classicCubicDrive)   // the cubic drive stage saturates at the double rate (the input of the chain), the small signal gain included
                {
                    const float kneeIn = params_.classicDriveKnee, gainOverKnee = params_.classicDriveGain / kneeIn;
                    auto cubic = [kneeIn, gainOverKnee] (float x) noexcept
                    {
                        const float c = std::clamp (x * kneeIn, -1.0f, 1.0f);
                        return gainOverKnee * c * (1.0f - c * c * (1.0f / 3.0f));
                    };
                    even = cubic (even);
                    odd = cubic (odd);
                }
                else if (drive != 0.0f)   // the drive saturates at the double rate as well
                {
                    even = std::tanh (k.driveGain * even);
                    odd = std::tanh (k.driveGain * odd);
                }
                float out2[2];
                const float in2[2] = { even, odd };
                for (int j = 0; j < 2; ++j)
                {
                    float ap = in2[j] + sgn * fb * d.feedback;
                    if (classicCubicDrive && params_.classicDriveLoopKnee > 0.0f)
                    {
                        // the voice path: the same cubic saturates the sum of the drive-scaled input and the feedback (a large resonance peak compresses), in the units of the sum
                        const float kneeSum = params_.classicDriveLoopKnee * params_.classicDriveKnee / params_.classicDriveGain;
                        const float c = std::clamp ((params_.classicDriveGain * (j == 0 ? evenLin : oddLin) + sgn * fb * d.feedback) * kneeSum, -1.0f, 1.0f);
                        ap = c * (1.0f - c * c * (1.0f / 3.0f)) / kneeSum;
                    }
                    for (int i = 0; i < stages; ++i)
                    {
                        float lp = 0.0f, hp = 0.0f;
                        phaserAP_[i].processLP (ap, g2, lp, hp);
                        ap = lp - hp;
                    }
                    d.feedback = sanitize (ap);
                    const float wet = !params_.phaserVar ? ap : varHigh ? combFeedbackLP_[1].processLPOnly (combFeedbackHP_.processHPOnly (ap, combFeedbackHP_.lastG), combFeedbackLP_[1].lastG) : combFeedbackLP_[0].processLPOnly (ap, combFeedbackLP_[0].lastG);
                    out2[j] = dry * in2[j] + 0.5f * sgn * wet;
                }
                float a0 = out2[0], a1 = d.previousOdd;
                for (int i = 0; i < 3; ++i)
                    a0 = section (a0, kPhaserHalfbandPath0[i], d.down0[i]);
                for (int i = 0; i < 2; ++i)
                    a1 = section (a1, kPhaserHalfbandPath1[i], d.down1[i]);
                d.previousOdd = out2[1];
                rawOut = 0.5f * (a0 + a1);
                break;
            }
            // 6-stage TPT APF phaser
            float ap = drivenIn;
            for (int i = 0; i < 6; ++i)
            {
                float lp = 0.0f, hp = 0.0f;
                phaserAP_[i].processLP (ap, g, lp, hp);
                ap = lp - hp;
            }

            float fbFiltered = ap;
            if (type_ == FilterType::PhsL)
            {
                const float fLP = 50.0f + 18000.0f * var;
                const float gLP = tanM (kPi * std::min (fLP, srFloat * 0.49f) / srFloat);
                fbFiltered = combFeedbackLP_[0].processLPOnly (ap, gLP);
            }
            else if (type_ == FilterType::PhsH)
            {
                const float fHP = 20.0f + 12000.0f * var;
                const float gHP = tanM (kPi * std::min (fHP, srFloat * 0.49f) / srFloat);
                fbFiltered = combFeedbackHP_.processHPOnly (ap, gHP);
            }
            else // Phs HL
            {
                const float fCenter = cutoff;
                const float bwFactor = 0.1f + 1.8f * var;
                const float fLP = std::min (fCenter * (1.0f + bwFactor), srFloat * 0.49f);
                const float fHP = std::max (20.0f, fCenter / (1.0f + bwFactor));
                const float gLP = tanM (kPi * fLP / srFloat);
                const float gHP = tanM (kPi * fHP / srFloat);
                fbFiltered = combFeedbackHP_.processHPOnly (combFeedbackLP_[0].processLPOnly (ap, gLP), gHP);
            }

            rawOut = 0.5f * (drivenIn + softClip (fbFiltered * (1.0f + res)));
        }
        break;
    }

    // ==========================================
    // 4. MISC FAMILY (26 Types)
    // ==========================================
    case FilterType::LowEQ6:
    {
        if (params_.classicImported)
        {
            rawOut = importedEqMix (drivenIn, onePole1_.processLPOnly (drivenIn, g), importedEqAmplitude (var));
            break;
        }
        const float gainDb = (var - 0.5f) * 48.0f;
        const float A = pow10M (gainDb / 20.0f);
        const float lp = onePole1_.processLPOnly (drivenIn, g);
        rawOut = drivenIn + (A - 1.0f) * lp;
        break;
    }
    case FilterType::LowEQ12:
    {
        if (params_.classicImported)
        {
            biquad1_.setImportedSection (Biquad::CoefKind::importedLow2, importedEqCornerHz (cutoff, 0.08f), srFloat, importedEqQ (res));
            rawOut = importedEqMix (drivenIn, biquad1_.process (drivenIn), importedEqAmplitude (var));
            break;
        }
        const float gainDb = (var - 0.5f) * 48.0f;
        const float Q = 0.5f + 4.5f * res;
        biquad1_.setLowShelf (cutoff, srFloat, gainDb, Q);
        rawOut = biquad1_.process (drivenIn);
        break;
    }
    case FilterType::BandEQ6:
    {
        const float gainDb = (var - 0.5f) * 48.0f;
        const float A = pow10M (gainDb / 20.0f);
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, 1.0f, 0.0f, lp, bp, hp, notch, peak);
        rawOut = drivenIn + (A - 1.0f) * bp;
        break;
    }
    case FilterType::BandEQ12:
    {
        if (params_.classicImported)
        {
            biquad1_.setImportedSection (Biquad::CoefKind::importedBand2, importedEqCornerHz (cutoff, 0.08f), srFloat, importedEqQ (res));
            rawOut = importedEqMix (drivenIn, biquad1_.process (drivenIn), importedEqAmplitude (var));
            break;
        }
        const float gainDb = (var - 0.5f) * 48.0f;
        const float Q = 0.5f + 9.5f * res;
        biquad1_.setPeakingEQ (cutoff, srFloat, gainDb, Q);
        rawOut = biquad1_.process (drivenIn);
        break;
    }
    case FilterType::HighEQ6:
    {
        if (params_.classicImported)
        {
            rawOut = importedEqMix (drivenIn, onePole1_.processHPOnly (drivenIn, g), importedEqAmplitude (var));
            break;
        }
        const float gainDb = (var - 0.5f) * 48.0f;
        const float A = pow10M (gainDb / 20.0f);
        const float hp = onePole1_.processHPOnly (drivenIn, g);
        rawOut = drivenIn + (A - 1.0f) * hp;
        break;
    }
    case FilterType::HighEQ12:
    {
        if (params_.classicImported)
        {
            biquad1_.setImportedSection (Biquad::CoefKind::importedHigh2, importedEqCornerHz (cutoff, 0.045f), srFloat, importedEqQ (res));
            rawOut = importedEqMix (drivenIn, biquad1_.process (drivenIn), importedEqAmplitude (var));
            break;
        }
        const float gainDb = (var - 0.5f) * 48.0f;
        const float Q = 0.5f + 4.5f * res;
        biquad1_.setHighShelf (cutoff, srFloat, gainDb, Q);
        rawOut = biquad1_.process (drivenIn);
        break;
    }
    case FilterType::RingMod:
    {
        ringModPhase1_ += 2.0f * kPi * cutoff / srFloat;
        if (ringModPhase1_ >= 2.0f * kPi)
            ringModPhase1_ -= 2.0f * kPi;
        const float carrier = std::sin (ringModPhase1_);
        rawOut = drivenIn * carrier;
        break;
    }
    case FilterType::RingModX2:
    {
        const float fc2 = std::max (20.0f, std::min (cutoff * pow2M ((var - 0.5f) * 4.0f), srFloat * 0.49f));
        ringModPhase1_ += 2.0f * kPi * cutoff / srFloat;
        if (ringModPhase1_ >= 2.0f * kPi)
            ringModPhase1_ -= 2.0f * kPi;
        ringModPhase2_ += 2.0f * kPi * fc2 / srFloat;
        if (ringModPhase2_ >= 2.0f * kPi)
            ringModPhase2_ -= 2.0f * kPi;
        const float carrier = 0.5f * (std::sin (ringModPhase1_) + std::sin (ringModPhase2_));
        rawOut = drivenIn * carrier;
        break;
    }
    case FilterType::SampHold:
    {
        shPhase_ += cutoff / srFloat;
        if (shPhase_ >= 1.0f)
        {
            shPhase_ -= (shPhase_ < 2.0f) ? 1.0f : std::floor (shPhase_);
            shHeld_ = drivenIn;
        }
        rawOut = shHeld_;
        break;
    }
    case FilterType::SampHoldMinus:
    {
        shPhase_ += cutoff / srFloat;
        if (shPhase_ >= 1.0f)
        {
            shPhase_ -= (shPhase_ < 2.0f) ? 1.0f : std::floor (shPhase_);
            shHeld_ = drivenIn;
        }
        rawOut = drivenIn - shHeld_;
        break;
    }
    case FilterType::Combs:
    {
        // 4 parallel combs with prime ratios
        static constexpr float kCombRatios[4] = { 1.0f, 1.33f, 1.67f, 2.11f };
        const float baseDelay = std::max (2.0f, srFloat / std::max (20.0f, cutoff));
        float sum = 0.0f;
        const float dampG = tanM (kPi * std::max (100.0f, srFloat * (0.45f - 0.4f * var)) / srFloat);
        for (int i = 0; i < 4; ++i)
        {
            const float d = std::max (2.0f, std::min (baseDelay * kCombRatios[i], static_cast<float> (sampleRate_ * 0.05)));
            const float delayed = reverbCombs_[i].read (d);
            const float damped = combFeedbackLP_[i].processLPOnly (delayed, dampG);
            reverbCombs_[i].write (drivenIn + softClip (0.85f * res * damped));
            sum += delayed;
        }
        rawOut = 0.25f * sum;
        break;
    }
    case FilterType::Allpasses:
    {
        float ap = drivenIn;
        const float gAp = 0.6f * res;
        const float baseDelay = srFloat / std::max (20.0f, cutoff);
        for (int i = 0; i < 6; ++i)
        {
            const float d = std::max (2.0f, baseDelay * (0.3f + 0.2f * static_cast<float> (i)));
            const float delayed = diffuserDelays_[i].read (d);
            const float x = ap - gAp * delayed;
            ap = delayed + gAp * x;
            diffuserDelays_[i].write (x);
        }
        rawOut = ap;
        break;
    }
    case FilterType::Reverb:
    {
        // 4 combs into 2 allpasses
        float sum = 0.0f;
        const float dampG = tanM (kPi * std::max (200.0f, srFloat * (0.4f - 0.35f * var)) / srFloat);
        static constexpr float kRevDelayMs[4] = { 25.0f, 32.0f, 37.0f, 41.0f };
        for (int i = 0; i < 4; ++i)
        {
            const float d = kRevDelayMs[i] * 0.001f * srFloat;
            const float delayed = reverbCombs_[i].read (d);
            const float damped = combFeedbackLP_[i].processLPOnly (delayed, dampG);
            reverbCombs_[i].write (drivenIn + softClip (0.8f * res * damped));
            sum += delayed;
        }
        float rev = reverbAP_[0].process (sum * 0.25f);
        rev = reverbAP_[1].process (rev);
        rawOut = 0.5f * drivenIn + 0.5f * rev;
        break;
    }
    case FilterType::FrenchLP:
    {
        // Steiner-Parker diode LP with secondary BOEUF resonance
        const float boeufFreq = std::min (cutoff * (1.0f + 0.8f * var), srFloat * 0.49f);
        const float g2 = tanM (kPi * boeufFreq / srFloat);

        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        svf1_.process (drivenIn, g, R, 0.4f, lp1, bp1, hp1, notch1, peak1);
        svf2_.process (lp1, g2, 1.0f - 0.95f * var, 0.2f, lp2, bp2, hp2, notch2, peak2);
        rawOut = softClip (lp1 + 0.5f * lp2);
        break;
    }
    case FilterType::GermanLP:
    {
        // Clean ZDF 4-pole LP: the resonance lives in the first 12 dB stage, the second one is critically damped (R = 1), so the
        // type keeps a smooth 24 dB roll-off with one resonant peak, unlike the state variable Low 24 whose two stages share the resonance
        float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
        svf1_.process (drivenIn, g, R, 0.0f, lp1, bp1, hp1, notch1, peak1);
        svf2_.process (lp1, g, 1.0f, 0.0f, lp2, bp2, hp2, notch2, peak2);
        rawOut = lp2;
        break;
    }
    case FilterType::AddBass:
    {
        // Lowpass + 90 deg phase rotated dry signal (via 1st order allpass)
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, 0.0f, lp, bp, hp, notch, peak);

        // 90 deg allpass rotation around 150 Hz
        const float gAp = tanM (kPi * 150.0f / srFloat);
        float apLp = 0.0f, apHp = 0.0f;
        onePole1_.processLP (drivenIn, gAp, apLp, apHp);
        const float rotatedDry = apLp - apHp;

        rawOut = lp * (1.0f + 2.0f * drive) + var * rotatedDry;
        break;
    }
    case FilterType::FormantI:
    case FilterType::FormantII:
    case FilterType::FormantIII:
    {
        // Vowel formants (memoized on type, cutoff, var, sr — shared across stereo pair in processBoth).
        uint32_t cb, vb, sb;
        std::memcpy (&cb, &cutoff, 4);
        std::memcpy (&vb, &var, 4);
        std::memcpy (&sb, &srFloat, 4);
        FormantMemo& fm = memo_->formant;
        const int typeInt = static_cast<int> (type_);
        if (!(fm.valid && fm.type == typeInt && fm.cutBits == cb && fm.varBits == vb && fm.srBits == sb))
        {
            // Normalized vowel position from cutoff: 20..20000 -> 0..4
            const float normVowel = std::max (0.0f, std::min (std::log10 (std::max (20.0f, cutoff) / 20.0f) / 3.0f, 1.0f)) * 4.0f;
            const auto vIdx = static_cast<size_t> (normVowel);
            const size_t i0 = std::min (vIdx, size_t (3));
            const size_t i1 = i0 + 1;
            // Fix endpoint jump at cutoff >= 20000 Hz (vIdx == 4 -> vFrac = 1.0f so vowel 4 is reached smoothly).
            const float vFrac = (vIdx >= 4) ? 1.0f : (normVowel - static_cast<float> (i0));

            // Formant frequencies for Set 1 (A, E, I, O, U)
            static constexpr float kF1_1[5] = { 800.0f, 400.0f, 300.0f, 500.0f, 350.0f };
            static constexpr float kF2_1[5] = { 1200.0f, 2000.0f, 2500.0f, 900.0f, 700.0f };
            static constexpr float kF3_1[5] = { 2500.0f, 2800.0f, 3200.0f, 2500.0f, 2400.0f };

            // Set 2 (A, I, U, O)
            static constexpr float kF1_2[5] = { 800.0f, 300.0f, 350.0f, 500.0f, 800.0f };
            static constexpr float kF2_2[5] = { 1200.0f, 2500.0f, 700.0f, 900.0f, 1200.0f };
            static constexpr float kF3_2[5] = { 2500.0f, 3200.0f, 2400.0f, 2500.0f, 2500.0f };

            // Set 3 (Vocal tract / nasal)
            static constexpr float kF1_3[5] = { 300.0f, 550.0f, 750.0f, 450.0f, 250.0f };
            static constexpr float kF2_3[5] = { 900.0f, 1400.0f, 1900.0f, 1100.0f, 850.0f };
            static constexpr float kF3_3[5] = { 2200.0f, 2500.0f, 2900.0f, 2400.0f, 2100.0f };

            const float* f1Table = kF1_1;
            const float* f2Table = kF2_1;
            const float* f3Table = kF3_1;
            if (type_ == FilterType::FormantII)
            {
                f1Table = kF1_2;
                f2Table = kF2_2;
                f3Table = kF3_2;
            }
            else if (type_ == FilterType::FormantIII)
            {
                f1Table = kF1_3;
                f2Table = kF2_3;
                f3Table = kF3_3;
            }

            // Formant shift from Var (FORMNT: -1 to +1 octave)
            const float shift = pow2M ((var - 0.5f) * 2.0f);
            const float f1 = (f1Table[i0] * (1.0f - vFrac) + f1Table[i1] * vFrac) * shift;
            const float f2 = (f2Table[i0] * (1.0f - vFrac) + f2Table[i1] * vFrac) * shift;
            const float f3 = (f3Table[i0] * (1.0f - vFrac) + f3Table[i1] * vFrac) * shift;

            fm.g1 = tanM (kPi * std::min (f1, srFloat * 0.49f) / srFloat);
            fm.g2 = tanM (kPi * std::min (f2, srFloat * 0.49f) / srFloat);
            fm.g3 = tanM (kPi * std::min (f3, srFloat * 0.49f) / srFloat);
            fm.type = typeInt;
            fm.cutBits = cb;
            fm.varBits = vb;
            fm.srBits = sb;
            fm.valid = true;
        }
        const float g1 = fm.g1, g2_f = fm.g2, g3 = fm.g3;

        const float formR = 1.0f - 0.98f * (0.3f + 0.7f * res);
        float lpA = 0.0f, bpA = 0.0f, hpA = 0.0f, nA = 0.0f, pA = 0.0f;
        float lpB = 0.0f, bpB = 0.0f, hpB = 0.0f, nB = 0.0f, pB = 0.0f;
        float lpC = 0.0f, bpC = 0.0f, hpC = 0.0f, nC = 0.0f, pC = 0.0f;

        formantSVF_[0].process (drivenIn, g1, formR, 0.0f, lpA, bpA, hpA, nA, pA);
        formantSVF_[1].process (drivenIn, g2_f, formR, 0.0f, lpB, bpB, hpB, nB, pB);
        formantSVF_[2].process (drivenIn, g3, formR, 0.0f, lpC, bpC, hpC, nC, pC);

        rawOut = bpA + 0.8f * bpB + 0.5f * bpC;
        break;
    }
    case FilterType::Bandreject:
    {
        // Width controlled by Var (WIDTH: Q from 0.2 to 15.0)
        const float customR = bandrejectRM (var);
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, customR, 0.0f, lp, bp, hp, notch, peak);
        rawOut = notch;
        break;
    }
    case FilterType::DistComb1LP:
    case FilterType::DistComb1BP:
    case FilterType::DistComb2LP:
    case FilterType::DistComb2BP:
    {
        // Positive vs negative comb feedback
        const float sign = (type_ == FilterType::DistComb1LP || type_ == FilterType::DistComb1BP) ? 1.0f : -1.0f;
        const bool isBP = (type_ == FilterType::DistComb1BP || type_ == FilterType::DistComb2BP);

        // Comb frequency from Var (COMBFRQ: 20 Hz to 10 kHz), memoized per var & sr
        const float delaySamples = distCombDelayM (var, srFloat);
        const float delayed = combDelay1_.read (delaySamples);

        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (delayed, g, R, 0.0f, lp, bp, hp, notch, peak);
        const float filteredFb = isBP ? (2.0f * R * bp) : (2.0f * R * lp);

        const float toWrite = drivenIn + softClip (sign * 0.85f * res * filteredFb);
        combDelay1_.write (toWrite);

        rawOut = 0.5f * (drivenIn + delayed);
        break;
    }
    case FilterType::ScreamLP:
    case FilterType::ScreamBP:
    {
        // High feedback filter effect (screams when drive > 0.5)
        const float screamFreq = std::max (20.0f, std::min (cutoff * pow2M ((var - 0.5f) * 4.0f), srFloat * 0.49f));
        const float screamG = tanM (kPi * screamFreq / srFloat);

        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, 0.0f, lp, bp, hp, notch, peak);
        const float primary = (type_ == FilterType::ScreamBP) ? bp : lp;

        // Feedback screaming loop
        float screamLP = 0.0f, screamHP = 0.0f;
        onePole1_.processLP (primary, screamG, screamLP, screamHP);

        float screamGain = 1.0f;
        if (drive > 0.5f)
            screamGain += 12.0f * (drive - 0.5f) * (drive - 0.5f);

        rawOut = softClip (primary + softClip (screamGain * res * screamLP));
        break;
    }

    // ==========================================
    // 5. NEW FAMILY (11 Types)
    // ==========================================
    case FilterType::NewWsp:
    {
        // EDP Wasp OTA model: blend LP -> Notch -> HP
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        // Non-linear distortion inside Wasp loop
        // the Wasp overdrives its OTA input stage: a hard saturation in front of the loop (the buzz), unity gain for small signals
        waspSVF_.process (softClip (3.0f * drivenIn) * (1.0f / 3.0f), g, R, 0.5f, lp, bp, hp, notch, peak);

        if (var < 0.5f)
        {
            const float t = var * 2.0f;
            rawOut = (1.0f - t) * lp + t * notch;
        }
        else
        {
            const float t = (var - 0.5f) * 2.0f;
            rawOut = (1.0f - t) * notch + t * hp;
        }
        break;
    }
    case FilterType::DJMixerXfer:
    {
        // Center (cutoff ~ 1000 Hz) is flat bypass. Left = LP, Right = HP.
        // Memoized on (cutoff, sr) and shared across stereo pair in processBoth; hpCutoff clamped to 0.49*sr to prevent tan() wraparound at 22050 Hz.
        uint32_t cb, sb;
        std::memcpy (&cb, &cutoff, 4);
        std::memcpy (&sb, &srFloat, 4);
        DjMemo& dm = memo_->dj;
        if (!(dm.valid && dm.cutBits == cb && dm.srBits == sb))
        {
            const float normC = std::log10 (std::max (20.0f, cutoff) / 20.0f) / 3.0f; // 0..1
            if (normC < 0.48f)
            {
                const float lpCutoff = std::min (20.0f * std::pow (1000.0f / 20.0f, normC / 0.48f), srFloat * 0.49f);
                dm.mode = -1;
                dm.g = tanM (kPi * lpCutoff / srFloat);
            }
            else if (normC > 0.52f)
            {
                const float hpCutoff = std::min (1000.0f * std::pow (20000.0f / 1000.0f, (normC - 0.52f) / 0.48f), srFloat * 0.49f);
                dm.mode = 1;
                dm.g = tanM (kPi * hpCutoff / srFloat);
            }
            else
            {
                dm.mode = 0;
                dm.g = 0.0f;
            }
            dm.cutBits = cb;
            dm.srBits = sb;
            dm.valid = true;
        }
        if (dm.mode < 0)
        {
            float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
            float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
            svf1_.process (drivenIn, dm.g, R, 0.0f, lp1, bp1, hp1, notch1, peak1);
            svf2_.process (lp1, dm.g, R, 0.0f, lp2, bp2, hp2, notch2, peak2);
            rawOut = lp2;
        }
        else if (dm.mode > 0)
        {
            float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f, notch1 = 0.0f, peak1 = 0.0f;
            float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f, notch2 = 0.0f, peak2 = 0.0f;
            svf1_.process (drivenIn, dm.g, R, 0.0f, lp1, bp1, hp1, notch1, peak1);
            svf2_.process (hp1, dm.g, R, 0.0f, lp2, bp2, hp2, notch2, peak2);
            rawOut = hp2;
        }
        else
        {
            rawOut = drivenIn;
        }
        break;
    }
    case FilterType::Diffusor:
    {
        // Var controls active stages (1 to 8)
        const int activeStages = std::max (1, std::min (static_cast<int> (1.0f + 7.0f * var), 8));
        float ap = drivenIn;
        const float gDiff = 0.5f + 0.45f * res;
        const float baseDelay = srFloat / std::max (20.0f, cutoff);
        for (int i = 0; i < activeStages; ++i)
        {
            const float d = std::max (2.0f, baseDelay * (0.2f + 0.15f * static_cast<float> (i)));
            const float delayed = diffuserDelays_[i].read (d);
            const float x = ap - gDiff * delayed;
            ap = delayed + gDiff * x;
            diffuserDelays_[i].write (x);
        }
        rawOut = ap;
        break;
    }
    case FilterType::MGLadder:
    {
        if (params_.classicImported)
        {
            // Classic LadderMg: -1.95 dB passband (0.79891), (1 + kFb) DC compensation across res = 0..1,
            // and classicFilterDryDrive gain with linear saturation headroom up to +-4 (+12 dBFS).
            const float kFb = 3.99f * res;
            const float driveIn = 0.79891f * k.emsDriveGain * sanitize (in);
            float y1 = 0.0f, y2 = 0.0f, y3 = 0.0f, y4 = 0.0f;
            ladder_.process ((1.0f + kFb) * 0.25f * driveIn, g, res, 0.0f, 0.0f, y1, y2, y3, y4, true);
            rawOut = 4.0f * y4;
            break;
        }
        // Moog transistor ladder with clean ZDF modeling
        float y1 = 0.0f, y2 = 0.0f, y3 = 0.0f, y4 = 0.0f;
        ladder_.process (drivenIn, g, res, 0.0f, drive, y1, y2, y3, y4);
        rawOut = y4;
        break;
    }
    case FilterType::AcidLadder:
    {
        // TB-303 diode ladder
        rawOut = diodeLadder_.process (drivenIn, g, res, drive, srFloat);
        break;
    }
    case FilterType::EMSLadder:
    {
        // EMS VCS3 diode matrix ladder
        if (params_.classicImported)
        {
            static constexpr float kEmsPoles[4] = { 0.07016f, 1.04656f, 2.89665f, 4.74896f };
            const float effCutoff = std::clamp (0.7075f * cutoff * std::pow (cutoff * (1.0f / 452.893f), 0.0124f), 2.0f, srFloat * 0.49f);
            const float maxPoleHz = srFloat * 0.49f;
            float G[4];
            float S[4];
            float P = 1.0f;
            for (int st = 0; st < 4; ++st)
            {
                const float fc = std::min (effCutoff * kEmsPoles[st], maxPoleHz);
                const float gst = tanM (kPi * fc / srFloat);
                const float gstSafe = std::max (1.0e-5f, gst);
                G[st] = gstSafe / (1.0f + gstSafe);
                S[st] = sanitize (ladder_.s[st]) / (1.0f + gstSafe);
                P *= G[st];
            }
            const float Z = G[3] * (G[2] * (G[1] * S[0] + S[1]) + S[2]) + S[3];
            const float kFb = 35.9037f * res;
            // +1.00 dB passband gain and classicFilterDryDrive gain for the source drive knob (0 .. 100).
            const float dryDriveIn = 1.12202f * k.emsDriveGain * sanitize (in);
            const float D = (1.0f + kFb) * dryDriveIn;
            float u = D;
            if (kFb > 0.0f)
            {
                float d0 = 0.0f, d1 = 0.0f;
                const float sc0 = softClipAndSlope (0.125f * Z, d0);
                u = (D - kFb * (8.0f * sc0)) / (1.0f + kFb * P * d0);
                const float sc1 = softClipAndSlope (0.125f * (Z + P * u), d1);
                const float err = u - (D - kFb * (8.0f * sc1));
                u -= err / (1.0f + kFb * P * d1);
            }
            float y = u;
            for (int st = 0; st < 4; ++st)
            {
                const float stPrev = sanitize (ladder_.s[st]);
                const float v = G[st] * (y - stPrev);
                y = v + stPrev;
                ladder_.s[st] = sanitize (v + y);
            }
            rawOut = std::clamp (y, -4.0f, 4.0f);
            break;
        }
        float y1 = 0.0f, y2 = 0.0f, y3 = 0.0f, y4 = 0.0f;
        ladder_.process (drivenIn, g, res, 0.3f, drive + 0.2f, y1, y2, y3, y4);
        rawOut = y4;
        break;
    }
    case FilterType::MGDirty:
    {
        if (params_.classicImported)
        {
            // Classic DirtyMg: soft algebraic ceiling u / sqrt(1 + (u/0.78)^2) with 0.898 (-0.93 dB) passband scale,
            // asymmetric -0.012*sat^2 - 0.045*sat^4 DC shift, and unclipped ladder input.
            const float u = k.emsDriveGain * sanitize (in);
            const float sat = u / std::sqrt (1.0f + u * u * (1.0f / (0.78f * 0.78f)));
            const float s2 = sat * sat;
            const float asym = 0.898f * (sat - 0.012f * s2 - 0.045f * s2 * s2);
            float y1 = 0.0f, y2 = 0.0f, y3 = 0.0f, y4 = 0.0f;
            ladder_.process (asym, g, res, var, 0.0f, y1, y2, y3, y4, false, false);
            rawOut = y4;
            break;
        }
        // Overdriven Moog ladder with PAIN parameter
        const float painGain = 1.0f + 10.0f * var;
        const float overdriven = softClip (painGain * drivenIn + 0.15f * var);
        float y1 = 0.0f, y2 = 0.0f, y3 = 0.0f, y4 = 0.0f;
        ladder_.process (overdriven, g, res, var, drive + 0.5f * var, y1, y2, y3, y4);
        rawOut = softClip (y4 * (1.0f + var));
        break;
    }
    case FilterType::PZSVF:
    {
        // Pole-zero SVF with zero placement controlled by blend, plus optional drawn PZ curve EQ
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (drivenIn, g, R, 0.0f, lp, bp, hp, notch, peak);
        // Zero placement blends between pole output and notch
        float out = (1.0f - blend) * lp + blend * notch;
        if (pzCurveActive_)
        {
            for (auto& eq : pzCurveEq_)
                out = eq.process (out);
        }
        rawOut = out;
        break;
    }
    case FilterType::Comb2:
    {
        // Dual-tap resonant comb filter
        const float delay1 = srFloat / std::max (20.0f, cutoff);
        const float fc2 = std::max (20.0f, std::min (cutoff * pow2M ((var - 0.5f) * 4.0f), srFloat * 0.49f));
        const float delay2 = srFloat / fc2;

        const float tap1 = combDelay1_.read (delay1);
        const float tap2 = combDelay2_.read (delay2);

        const float fbGain = 0.95f * res;
        combDelay1_.write (drivenIn + softClip (fbGain * tap1));
        combDelay2_.write (drivenIn + softClip (fbGain * tap2));

        rawOut = 0.5f * (tap1 + tap2);
        break;
    }
    case FilterType::ExpMM:
    {
        // Oberheim SEM multimode: blend LP -> Notch -> HP via Var (MIX). The SEM state variable core has OTA input saturation, a gentler
        // resonance range than the plain SVF (R from 1 down to 0.3) and some feedback saturation
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (softClip (1.8f * drivenIn) * (1.0f / 1.8f), g, 1.0f - 0.7f * res, 0.3f, lp, bp, hp, notch, peak);

        if (var < 0.5f)
        {
            const float t = var * 2.0f;
            rawOut = (1.0f - t) * lp + t * notch;
        }
        else
        {
            const float t = (var - 0.5f) * 2.0f;
            rawOut = (1.0f - t) * notch + t * hp;
        }
        break;
    }
    case FilterType::ExpBPF:
    {
        // Oberheim SEM bandpass: the same core as Exp MM (OTA input saturation, gentler resonance), band output
        float lp = 0.0f, bp = 0.0f, hp = 0.0f, notch = 0.0f, peak = 0.0f;
        svf1_.process (softClip (1.8f * drivenIn) * (1.0f / 1.8f), g, 1.0f - 0.7f * res, 0.3f, lp, bp, hp, notch, peak);
        rawOut = bp;
        break;
    }
    default:
        rawOut = drivenIn;
        break;
    }

    // Dry / Wet Mix
    return k.oneMinusMix * in + mix * rawOut;
}

// ==========================================
// Filter Public API
// ==========================================

Filter::Filter()
    : impl_ (std::make_unique<FilterImpl>())
{
}

Filter::~Filter() = default;

Filter::Filter (Filter&&) noexcept = default;
Filter& Filter::operator= (Filter&&) noexcept = default;

void Filter::prepare (double sampleRate)
{
    impl_->prepare (sampleRate, true);
}

void Filter::prepare (double sampleRate, bool allocDelays)
{
    impl_->prepare (sampleRate, allocDelays);
}

bool Filter::needsDelays (int type) noexcept
{
    return type >= 0 && type < kFilterTypeCount && FilterImpl::delayGroupFor (static_cast<FilterType> (type)) >= 0;
}

DelayArenaData Filter::makeDelayArena (double sampleRate)
{
    return FilterImpl::buildDelayArena (sampleRate);
}

void Filter::prepareDelays()
{
    impl_->prepareDelays();
}

void Filter::adoptDelayArena (DelayArenaData&& arena) noexcept
{
    impl_->adoptDelayArena (std::move (arena));
}

bool Filter::hasDelays() const noexcept
{
    return impl_->hasDelays();
}

namespace
{
// The tests read the delay memory of a filter; filter.h has no accessor for it. Naming the private member through an explicit instantiation (which is not access checked) keeps the header untouched.
struct FilterImplAccess
{
    using type = std::unique_ptr<FilterImpl> Filter::*;
    friend type filterImplMember (FilterImplAccess);
};
template <typename Tag, typename Tag::type Member>
struct FilterImplAccessor
{
    friend typename Tag::type filterImplMember (Tag) { return Member; }
};
template struct FilterImplAccessor<FilterImplAccess, &Filter::impl_>;
} // namespace

size_t filterDelayBytes (const Filter& f) noexcept
{
    return (f.*filterImplMember (FilterImplAccess {}))->delayBytes();
}

size_t filterDelayAllocs (const Filter& f) noexcept
{
    return (f.*filterImplMember (FilterImplAccess {}))->delayAllocs();
}

/** Tests and measurements: the cutoff the filter runs on after its smoother, in Hz (as of the last processed sample). */
float filterSmoothedCutoff (const Filter& f) noexcept
{
    return (f.*filterImplMember (FilterImplAccess {}))->smoothedCutoffHz();
}

void Filter::reset() noexcept
{
    impl_->reset();
}

void Filter::matchPhaserLatency (const float* in, float* out, int numSamples, int slot) noexcept
{
    impl_->matchPhaserLatency (in, out, numSamples, slot);
}

void Filter::setType (int type) noexcept
{
    impl_->setType (type);
}

int Filter::getType() const noexcept
{
    return impl_->getType();
}

void Filter::setParams (const FilterParams& params) noexcept
{
    impl_->setParams (params);
}

const FilterParams& Filter::getParams() const noexcept
{
    return impl_->getParams();
}

void Filter::setPZCurve (const PZCurvePoint* points, int count) noexcept
{
    impl_->setPZCurve (points, count);
}

float Filter::process (float in) noexcept
{
    return impl_->processSample (in);
}

void Filter::process (const float* in, float* out, int numSamples) noexcept
{
    impl_->processBlock (in, out, numSamples);
}

void Filter::processWithCutoffs (const float* in, float* out, const float* cutoffs, int numSamples) noexcept
{
    impl_->processBlockWithCutoffs (in, out, cutoffs, numSamples);
}

void Filter::processBothWithCutoffs (Filter& a, Filter& b, const float* inA, float* outA, const float* cutA,
                                     const float* inB, float* outB, const float* cutB, int numSamples) noexcept
{
    a.impl_->processBlockWithCutoffs (inA, outA, cutA, numSamples);
    b.impl_->borrowMemoOf (*a.impl_);
    b.impl_->processBlockWithCutoffs (inB, outB, cutB, numSamples);
    b.impl_->returnMemo();
}

void Filter::processBoth (Filter& a, Filter& b, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept
{
    a.impl_->processBlock (inA, outA, numSamples);
    b.impl_->borrowMemoOf (*a.impl_);
    b.impl_->processBlock (inB, outB, numSamples);
    b.impl_->returnMemo();
}

bool Filter::processPair (Filter& a, Filter& b, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept
{
#if SYNTHYBOY_FILTER_NEON
    return FilterImpl::processPairT<NeonLanes> (*a.impl_, *b.impl_, inA, outA, inB, outB, numSamples);
#else
    (void) a; (void) b; (void) inA; (void) outA; (void) inB; (void) outB; (void) numSamples;
    return false;
#endif
}

bool Filter::processPairReference (Filter& a, Filter& b, const float* inA, float* outA, const float* inB, float* outB, int numSamples) noexcept
{
    return FilterImpl::processPairT<ScalarLanes> (*a.impl_, *b.impl_, inA, outA, inB, outB, numSamples);
}

bool Filter::pairKernelAvailable() noexcept
{
    return SYNTHYBOY_FILTER_NEON != 0;
}

} // namespace synthyboy::filters

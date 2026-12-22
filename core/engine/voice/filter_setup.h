// SynthyBoy - engine: the FilterSettings of a filter from the values of its parameter group (original code).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The one place that turns the parameters of filter 1 / 2 (as the voice hears them) into FilterSettings: Voice::tick and the display's
// FilterResponse (core/src/filter_response.cpp) both call it, so the curve is the one of the filter that sounds.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include "filter_unit.h"
#include "classic_filter_gain.h"
#include "param_index.h"

namespace synthyboy
{
namespace synth
{
/** Key of the imported Key switch at which the key tracked cutoff equals the cutoff knob (one octave per octave above it; measured). */
inline constexpr float kClassicKeyTrackOriginKey = 31.5f;

inline bool usesClassicMgLow12 (const FilterSettings& s, float sourceDrive, float gainLaw) noexcept
{
    return sourceDrive >= 0.0f && gainLaw == static_cast<float> (classicFilterGainId ("MgL12"))
        && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::MGLow12);
}

inline bool usesClassicMgLow24 (const FilterSettings& s, float sourceDrive, float gainLaw) noexcept
{
    return sourceDrive >= 0.0f && gainLaw == static_cast<float> (classicFilterGainId ("MgL24"))
        && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::MGLow24);
}

/** The imported MG Low 18: the third output of the same ladder, with the cutoff correction of the MG Low 12 / 24 (the sound of the static cutoff sweep of the source needs the same ratio, see classicMgLow12CutoffHz). */
inline bool usesClassicMgLow18 (const FilterSettings& s, float sourceDrive, float gainLaw) noexcept
{
    return sourceDrive >= 0.0f && gainLaw == static_cast<float> (classicFilterGainId ("MgL18"))
        && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::MGLow18);
}

inline bool usesClassicEmsLadder(const FilterSettings& s, float sourceDrive) noexcept
{
    return sourceDrive >= 0.0f && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::EMSLadder);
}

inline bool usesClassicMgLadder (const FilterSettings& s, float sourceDrive) noexcept
{
    return sourceDrive >= 0.0f && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::MGLadder);
}

inline bool usesClassicDirtyMg (const FilterSettings& s, float sourceDrive) noexcept
{
    return sourceDrive >= 0.0f && filters::extraFilterTypeOf (s.model, s.style) == static_cast<int> (filters::FilterType::MGDirty);
}

/** The imported phaser (Phase12 .. Phase48, the L6 / H6 / HL6 variants): its input stage is the measured cubic drive of the source. */
inline bool usesClassicPhaser (const FilterSettings& s, float sourceDrive) noexcept
{
    const int ft = filters::extraFilterTypeOf (s.model, s.style);
    using filters::FilterType;
    return sourceDrive >= 0.0f && s.phaserStages > 0
        && (ft == static_cast<int> (FilterType::PhsL) || ft == static_cast<int> (FilterType::PhsH) || ft == static_cast<int> (FilterType::PhsHL));
}

inline bool usesClassicFilterDryDrive (const FilterSettings& s) noexcept
{
    const int ft = filters::extraFilterTypeOf (s.model, s.style);
    using filters::FilterType;
    return ft != static_cast<int> (FilterType::NewWsp)
        && ft != static_cast<int> (FilterType::DJMixerXfer)
        && ft != static_cast<int> (FilterType::MGLadder)
        && ft != static_cast<int> (FilterType::AcidLadder)
        && ft != static_cast<int> (FilterType::EMSLadder)
        && ft != static_cast<int> (FilterType::MGDirty)
        && ft != static_cast<int> (FilterType::PZSVF)
        && ft != static_cast<int> (FilterType::ExpBPF);
}

inline void applyClassicMgLow12 (FilterSettings& s, ClassicFilterDryDrive drive) noexcept
{
    s.drive = 0.0f;
    s.cutoffHz = classicMgLow12CutoffHz (s.cutoffHz);
    s.cutoffHzR = classicMgLow12CutoffHz (s.cutoffHzR);
    s.inputHeadroomDb = kClassicMgLow12WetHeadroomDb;
    s.inputDriveScale = drive.gain / drive.knee;
    s.inputDriveKnee = drive.knee;
}

inline void applyClassicMgLadder (FilterSettings& s, ClassicFilterDryDrive drive) noexcept
{
    s.cutoffHz = classicMgLow12CutoffHz (s.cutoffHz);
    s.cutoffHzR = classicMgLow12CutoffHz (s.cutoffHzR);
    s.inputDriveScale = drive.gain;
}

/** The last results of the exp2 calls of fillFilterSettings () with the bit patterns of their arguments (a voice keeps one per filter): the key track, the voice control cutoff and the pan
    shift are the same period after period while the patch and the note stay, so the calls are made again only when an argument changed. An argument of exactly +-0 gives exp2 (+-0) = 1
    without a call. Each result is the function of its argument alone (the same libm in the same mode), so a hit returns the bits a call would. */
struct FilterSetupMemo
{
    uint32_t ktKey = 0, vcKey = 0, panKey = 0;   // +0.0f: the arguments the results below belong to (exp2 (0) = 1)
    float kt = 1.0f, vcCut = 1.0f, panMinus = 1.0f, panPlus = 1.0f;
};

namespace detail
{
/** semitonesToRatio (st) with the result kept under the bit pattern of st. */
inline float memoRatio (float st, uint32_t& key, float& value) noexcept
{
    uint32_t bits;
    std::memcpy (&bits, &st, sizeof bits);
    if ((bits << 1) == 0u) // +-0: exp2 (+-0 * 1/12) = 1
        return 1.0f;
    if (bits != key)
    {
        value = semitonesToRatio (st);
        key = bits;
    }
    return value;
}
} // namespace detail

/** Fills `s` from the parameters of filter group `fi`. P (index) is the value of a parameter in its plain unit for the left lane, PR (index) for the right lane (they
    differ only where a modulation slot has the stereo flag); cleanMode is the (unmodulated) clean mode switch, keyNum the key of the note (key tracking is relative to 60),
    vcCutSemis the cutoff offset of the voice control, fast the quality tier low flag; memo (null: every call is made) keeps the results of the exp2 calls of the voice between the periods. */
template <class GetL, class GetR>
inline void fillFilterSettings (FilterSettings& s, const FilterIdx& fi, GetL&& P, GetR&& PR, bool cleanMode, int keyNum, float vcCutSemis, bool fast, FilterSetupMemo* memo = nullptr) noexcept
{
    s.fast = fast;
    s.model = static_cast<int> (P (fi.model) + 0.5f);
    s.style = static_cast<int> (P (fi.style) + 0.5f);
    s.phaserStages = fi.phaserStages >= 0 ? static_cast<int> (P (fi.phaserStages) + 0.5f) : 0;
    s.phaserNegative = fi.phaserNegative >= 0 && P (fi.phaserNegative) >= 0.5f;
    s.phaserVar = fi.phaserVar >= 0 && P (fi.phaserVar) >= 0.5f;
    // The imported Key switch is on from 50 percent: the cutoff then follows the note one octave per octave from the origin key (32 for FlangeHL / Phaser, kClassicKeyTrackOriginKey otherwise).
    const bool importedKeyTrack = fi.sourceDrive >= 0 && P (fi.sourceDrive) >= 0.0f;
    const int extraType = filters::extraFilterTypeOf (s.model, s.style);
    const bool isImportedFlgHL = importedKeyTrack && extraType == static_cast<int> (filters::FilterType::FlgHL);
    const bool isImportedPhaser = importedKeyTrack && s.phaserStages > 0
                                  && (extraType == static_cast<int> (filters::FilterType::PhsL)
                                      || extraType == static_cast<int> (filters::FilterType::PhsH)
                                      || extraType == static_cast<int> (filters::FilterType::PhsHL));
    const float ktOrigin = (isImportedFlgHL || isImportedPhaser) ? 32.0f : kClassicKeyTrackOriginKey;
    const float ktArg = importedKeyTrack ? (P (fi.keytrack) >= 50.0f ? static_cast<float> (keyNum) - ktOrigin : 0.0f)
                                         : (static_cast<float> (keyNum) - 60.0f) * P (fi.keytrack) * 0.01f;
    const float pan = fi.pan >= 0 ? P (fi.pan) * 0.01f : 0.0f;
    // The imported Stereo control is cubic and spans 31.579 semitones on each side.
    const bool importedStereo = pan != 0.0f && fi.sourceDrive >= 0 && P (fi.sourceDrive) >= 0.0f;
    const float panShift = importedStereo ? pan * pan * pan * (31.57895f / 12.0f) : pan;
    float kt, vcCut, panMinus, panPlus;
    if (memo != nullptr)
    {
        kt = detail::memoRatio (ktArg, memo->ktKey, memo->kt);
        vcCut = detail::memoRatio (vcCutSemis, memo->vcKey, memo->vcCut);
        uint32_t panBits;
        std::memcpy (&panBits, &panShift, sizeof panBits);
        if ((panBits << 1) == 0u) // exp2 (-0) = exp2 (+0) = 1
            panMinus = panPlus = 1.0f;
        else
        {
            if (panBits != memo->panKey)
            {
                memo->panMinus = std::exp2 (-panShift);
                memo->panPlus = std::exp2 (panShift);
                memo->panKey = panBits;
            }
            panMinus = memo->panMinus;
            panPlus = memo->panPlus;
        }
    }
    else
    {
        kt = (ktArg == 0.0f) ? 1.0f : semitonesToRatio (ktArg);
        vcCut = (vcCutSemis == 0.0f) ? 1.0f : semitonesToRatio (vcCutSemis);
        panMinus = (panShift == 0.0f) ? 1.0f : std::exp2 (-panShift);
        panPlus = (panShift == 0.0f) ? 1.0f : std::exp2 (panShift);
    }
    const float baseCutL = isImportedFlgHL ? classicFlangeCutoffHz (P (fi.cutoff)) : P (fi.cutoff);
    const float baseCutR = isImportedFlgHL ? classicFlangeCutoffHz (PR (fi.cutoff)) : PR (fi.cutoff);
    s.cutoffHz = baseCutL * kt * vcCut * panMinus;
    s.cutoffHzR = baseCutR * kt * vcCut * panPlus;
    s.phaserBaseCutoffHz = isImportedPhaser ? baseCutL : -1.0f;
    s.clean = cleanMode;
    s.resonance = P (fi.resonance) * 0.01f;
    s.drive = P (fi.drive) * (1.0f / 20.0f);
    s.driveDb = P (fi.drive);
    s.combOffset = P (fi.combOffset);
    s.formantX = P (fi.formantX) * 0.01f;
    s.formantY = P (fi.formantY) * 0.01f;
    s.formantRes = P (fi.formantRes) * 0.01f;
    s.formantSpread = P (fi.formantSpread) * 0.01f;
    s.formantTranspose = P (fi.formantTranspose);
    s.blend = P (fi.blend) * 0.01f;
    s.mix = P (fi.mix) * 0.01f;
    s.var = P (fi.var) * 0.01f;
}
} // namespace synth
} // namespace synthyboy

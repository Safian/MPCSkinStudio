// SynthyBoy - MPC plugin-drawn layer: the FX DISPLAY component (FxDisplay), delegating each effect's
// dark-glass + glowing-cyan visualization to its dedicated header under shell-mpc/ui/fx_displays/.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core.h"
#include "fx_displays/bode.h"
#include "fx_displays/chorus.h"
#include "fx_displays/common.h"
#include "fx_displays/compressor.h"
#include "fx_displays/convolve.h"
#include "fx_displays/delay.h"
#include "fx_displays/distortion.h"
#include "fx_displays/eq.h"
#include "fx_displays/filter.h"
#include "fx_displays/flanger.h"
#include "fx_displays/hyperdim.h"
#include "fx_displays/phaser.h"
#include "fx_displays/reverb.h"
#include "fx_displays/utility.h"
#include "synthyboy/fx_types.h"

namespace synthyboy_mpc { namespace ui {

class FxDisplay : public Component
{
public:
    enum class Kind : uint8_t
    {
        None, Eq, Compressor, Delay, Filter, Distortion,
        Reverb, Chorus, Flanger, Phaser, HyperDim, Utility, Bode, Convolve
    };

    using EqBand = fxdisp::EqBand;
    using EqState = fxdisp::EqState;
    using CompBand = fxdisp::CompBand;
    using CompState = fxdisp::CompState;
    using DelayState = fxdisp::DelayState;
    using FilterState = fxdisp::FilterState;
    using DistState = fxdisp::DistState;
    using ReverbState = fxdisp::ReverbState;
    using ChorusState = fxdisp::ChorusState;
    using FlangerState = fxdisp::FlangerState;
    using PhaserState = fxdisp::PhaserState;
    using HyperDimState = fxdisp::HyperDimState;
    using UtilityState = fxdisp::UtilityState;
    using BodeState = fxdisp::BodeState;
    using ConvolveState = fxdisp::ConvolveState;
    using Echo = fxdisp::DelayEcho;

    static constexpr int kPoints = 192;

    Kind kind = Kind::None;
    EqState eq;
    CompState comp;
    DelayState delay;
    FilterState filter;
    DistState dist;
    ReverbState reverb;
    ChorusState chorus;
    FlangerState flanger;
    PhaserState phaser;
    HyperDimState hyperDim;
    UtilityState utility;
    BodeState bode;
    ConvolveState convolve;
    char title[24] = {};

    FxDisplay() = default;

    Size minSize() const override { return { 200, 120 }; }

    void setKind (Kind k, const char* name = nullptr)
    {
        kind = k;
        setText (title, sizeof title, name != nullptr ? name : "");
    }

    /** The kind of display an effect type has (None: no display). */
    static Kind kindOfType (int fxType) noexcept
    {
        switch (fxType)
        {
            case synthyboy::kFxTypeEq: return Kind::Eq;
            case synthyboy::kFxTypeCompressor: return Kind::Compressor;
            case synthyboy::kFxTypeDelay: return Kind::Delay;
            case synthyboy::kFxTypeFilter: return Kind::Filter;
            case synthyboy::kFxTypeDistortion: return Kind::Distortion;
            case synthyboy::kFxTypeReverb: return Kind::Reverb;
            case synthyboy::kFxTypeChorus: return Kind::Chorus;
            case synthyboy::kFxTypeFlanger: return Kind::Flanger;
            case synthyboy::kFxTypePhaser: return Kind::Phaser;
            case synthyboy::kFxTypeHyperDimension: return Kind::HyperDim;
            case synthyboy::kFxTypeUtility: return Kind::Utility;
            case synthyboy::kFxTypeBode: return Kind::Bode;
            case synthyboy::kFxTypeConvolve: return Kind::Convolve;
            default: return Kind::None;
        }
    }

    void setKindFromType (int fxType)
    {
        switch (kindOfType (fxType))
        {
            case Kind::Eq: setKind (Kind::Eq, "EQUALIZER"); break;
            case Kind::Compressor: setKind (Kind::Compressor, "COMPRESSOR"); break;
            case Kind::Delay: setKind (Kind::Delay, "ECHOES"); break;
            case Kind::Filter: setKind (Kind::Filter, "FILTER RESPONSE"); break;
            case Kind::Distortion: setKind (Kind::Distortion, "WAVESHAPER"); break;
            case Kind::Reverb: setKind (Kind::Reverb, "REVERB TAIL"); break;
            case Kind::Chorus: setKind (Kind::Chorus, "CHORUS"); break;
            case Kind::Flanger: setKind (Kind::Flanger, "FLANGER"); break;
            case Kind::Phaser: setKind (Kind::Phaser, "PHASER"); break;
            case Kind::HyperDim: setKind (Kind::HyperDim, "HYPER / DIM"); break;
            case Kind::Utility: setKind (Kind::Utility, "UTILITY"); break;
            case Kind::Bode: setKind (Kind::Bode, "BODE SHIFTER"); break;
            case Kind::Convolve: setKind (Kind::Convolve, "CONVOLVE IR"); break;
            default: setKind (Kind::None, ""); break;
        }
    }

    static float bandDb (int bandIndex, const EqBand& b, float f, int law = 0, float fs = 48000.0f) noexcept
    {
        return fxdisp::eqBandDb (bandIndex, b, f, law, fs);
    }

    static float compOut (const CompBand& b, float x, int mode = 0, float mix = 1.0f) noexcept
    {
        return fxdisp::compOut (b, x, mode, mix);
    }

    static float shape (int type, float driveDb, float x) noexcept
    {
        return fxdisp::distShape (type, driveDb, x);
    }

    static void delayLines (const DelayState& d, float& left, float& right) noexcept
    {
        fxdisp::delayLines (d, left, right);
    }

    static int delayEchoes (const DelayState& d, float spanMs, Echo* out) noexcept
    {
        return fxdisp::delayEchoes (d, spanMs, out);
    }

    void draw (gpu::SceneBuilder& sb) const override
    {
        if (kind == Kind::None)
            return;
        Pen p (sb, enabled_ || inactive_, inactive_);
        Cell cell (sb, rect_);
        fxdisp::drawInsetFrame (p, rect_);
        const Rect plot = fxdisp::innerRect (rect_, 12, 12);
        if (plot.w < 40 || plot.h < 30)
            return;
        switch (kind)
        {
            case Kind::Eq: fxdisp::drawEq (p, sb, rect_, plot, eq, kPoints); break;
            case Kind::Compressor: fxdisp::drawCompressor (p, sb, rect_, plot, comp, kPoints); break;
            case Kind::Delay: fxdisp::drawDelay (p, sb, plot, delay); break;
            case Kind::Filter: fxdisp::drawFilter (p, sb, rect_, plot, filter); break;
            case Kind::Distortion: fxdisp::drawDistortion (p, sb, rect_, plot, dist, kPoints); break;
            case Kind::Reverb: fxdisp::drawReverb (p, sb, rect_, plot, reverb); break;
            case Kind::Chorus: fxdisp::drawChorus (p, sb, rect_, plot, chorus, kPoints); break;
            case Kind::Flanger: fxdisp::drawFlanger (p, sb, rect_, plot, flanger, kPoints); break;
            case Kind::Phaser: fxdisp::drawPhaser (p, sb, rect_, plot, phaser, kPoints); break;
            case Kind::HyperDim: fxdisp::drawHyperDim (p, sb, plot, hyperDim); break;
            case Kind::Utility: fxdisp::drawUtility (p, sb, rect_, plot, utility, kPoints); break;
            case Kind::Bode: fxdisp::drawBode (p, sb, plot, bode); break;
            case Kind::Convolve: fxdisp::drawConvolve (p, sb, rect_, plot, convolve, kPoints); break;
            default: break;
        }
    }

    /** Distortion's input-level marks move independently of its transfer curve. Draw after the page's cache cells. */
    void drawLive (gpu::SceneBuilder& sb) const
    {
        if (kind != Kind::Distortion || ! enabled_ || dist.inLevel <= 0.0f)
            return;
        const Rect plot = fxdisp::innerRect (rect_, 12, 12);
        Pen p (sb, true, inactive_);
        fxdisp::drawDistortionLive (p, plot, dist);
    }

protected:
    void drawBody (Pen&) const override {}
};

}} // namespace synthyboy_mpc::ui

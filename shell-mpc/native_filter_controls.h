// SynthyBoy - the native standalone Filter editor's skin handles.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "native_fx_cells.h"

namespace synthyboy_mpc::nativeui
{
enum FilterSlot
{
    FilterPower, FilterCutoff, FilterResonance, FilterDrive, FilterMix,
    FilterKeytrack, FilterEnv1, FilterVar, FilterCombOffset, FilterBlend, FilterRouting,
    FilterFormantX, FilterFormantY, FilterFormantTranspose, FilterFormantResonance, FilterFormantSpread, FilterClean,
    FilterModel, FilterStyle,
    FilterPoint, FilterX, FilterY, FilterCurve, FilterGridX, FilterGridY, FilterSnap, FilterLegato,
    FilterAction, FilterSlots
};
enum FilterActionId
{
    FilterF1 = 1, FilterF2, FilterNote, FilterVelo, FilterBoth, FilterEditPz,
    FilterInit = 8, FilterUndo, FilterDelete, FilterTargets,
    FilterLastAction = FilterTargets
};
constexpr int kFilterLastViewFrame = 4;
constexpr int kFilterIndicators = 1;  // the dual-response toggle
constexpr int kFilterIndicatorLastFrame = 3;
constexpr int kFilterDualAvailableBit = 4;  // internal bit, published on a separate skin gate
constexpr int kFilterCurveFields = FilterLegato - FilterPoint;
constexpr int kFilterCurvePointCount = 2 * kFilterCurveFields;
constexpr int kFilterCurveXMin = kFilterCurvePointCount + 1;
constexpr int kFilterCurveXMax = kFilterCurveXMin + 1;
constexpr int kFilterCurveStateValues = kFilterCurveXMax + 1;
constexpr const char* kFilterNames[FilterSlots] = {
    "Filter Power", "Filter Cutoff", "Filter Resonance", "Filter Drive", "Filter Mix",
    "Filter Keytrack", "Filter Env 1", "Filter Var", "Filter Comb Offset", "Filter Blend", "Filter Routing",
    "Filter Formant X", "Filter Formant Y", "Filter Formant Transpose", "Filter Formant Resonance", "Filter Formant Spread", "Filter Clean",
    "Filter Model", "Filter Style", "Curve Point", "Curve X", "Curve Y", "Curve Bend", "Curve Grid X", "Curve Grid Y", "Curve Snap", "Curve Legato",
    "Filter Native Action"
};
using FilterCellBank = NativeCellBank<FilterSlots>;
}

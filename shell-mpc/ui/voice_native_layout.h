// Edit this file directly.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "core.h"
namespace synthyboy_mpc::ui::voicelayout {
constexpr Rect kRandPan { 20, 396, 116, 168 };
constexpr Rect kRandDetune { 140, 396, 116, 168 };
constexpr Rect kRandCutoff { 260, 396, 116, 168 };
constexpr Rect kRandEnv { 380, 396, 116, 168 };
constexpr Rect kRandDetune10x { 20, 564, 236, 56 };
constexpr Rect kScaleEnv { 528, 396, 124, 168 };
constexpr Rect kScaleLFO { 652, 396, 124, 168 };
constexpr Rect kScaleLFOMode { 776, 440, 100, 80 };
constexpr Rect kOscA { 908, 396, 172, 64 };
constexpr Rect kOscB { 1088, 396, 172, 64 };
constexpr Rect kOscC { 908, 466, 172, 64 };
constexpr Rect kOscD { 1088, 466, 172, 64 };
constexpr Rect kOscNoise { 908, 536, 172, 64 };
constexpr Rect kEnable { 1000, 0, 240, 56 };
constexpr Rect kLength { 426, 8, 200, 40 };
constexpr Rect kRowList { 20, 98, 240, 208 };
constexpr Rect kStepSelect { 198, 8, 220, 40 };
constexpr Rect kStepValue { 634, 8, 228, 40 };
constexpr Rect kSequenceGrid { 268, 94, 996, 206 };
constexpr int kStepPad = 4;
constexpr int kStepGap = 6;
constexpr Rect kBlockSequence { 8, 66, 1264, 296 };
constexpr Rect kBlockRandom { 8, 368, 500, 252 };
constexpr Rect kBlockScaling { 516, 368, 372, 252 };
constexpr Rect kBlockTargets { 896, 368, 376, 252 };
}

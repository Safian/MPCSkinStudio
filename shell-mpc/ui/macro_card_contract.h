// Macros tab bounds and card-local touch targets for the native skin.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>

#include "core.h"

namespace synthyboy_mpc::ui::macrocard
{
struct Point { int x, y; };

inline constexpr int kCardW = 152;
inline constexpr int kCardH = 274;

inline constexpr Rect kNativeKnobRect { 31, 4, 90, 90 };
inline constexpr Rect kNameHitRect { 4, 120, 144, 56 };
inline constexpr Rect kTargetRect { 4, 180, 144, 80 };

inline constexpr int kBarH = 64;
inline constexpr Rect kTitleRect { 14, 4, 260, 56 };

inline constexpr std::array<Point, 16> kCardPositions {{
    { 8, 66 },
    { 167, 66 },
    { 326, 66 },
    { 485, 66 },
    { 644, 66 },
    { 803, 66 },
    { 962, 66 },
    { 1121, 66 },
    { 8, 348 },
    { 167, 348 },
    { 326, 348 },
    { 485, 348 },
    { 644, 348 },
    { 803, 348 },
    { 962, 348 },
    { 1121, 348 }
}};
} // namespace synthyboy_mpc::ui::macrocard

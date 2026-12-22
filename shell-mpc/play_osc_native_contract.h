// Edit this file directly.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>

#include "native_play_osc.h"

namespace synthyboy_mpc::nativeui::playoscui
{
struct ContractRect { int x, y, w, h; };

inline constexpr std::array<ContractRect, kFields> kAbcContractRects {{ { 6, 10, 56, 56 }, { 350, 10, 72, 56 }, { 14, 439, 200, 60 }, { 14, 429, 408, 60 }, { 14, 524, 200, 94 }, { 222, 524, 200, 94 } }};
inline constexpr std::array<ContractRect, kFields> kNoiseContractRects {{ { 6, 10, 56, 56 }, { 350, 10, 72, 56 }, { 14, 439, 200, 60 }, { 222, 439, 200, 60 }, { 14, 524, 200, 94 }, { 222, 524, 200, 94 } }};

constexpr ContractRect contractRect (int layout, int field) noexcept
{
    if (field < 0 || field >= kFields)
        return {};
    return layout == Noise ? kNoiseContractRects[field] : kAbcContractRects[field];
}
} // namespace synthyboy_mpc::nativeui::playoscui

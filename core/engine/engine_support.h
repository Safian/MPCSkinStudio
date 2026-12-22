// SynthyBoy - engine: which keys the engine acts on.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

namespace synthyboy
{
namespace synth
{
/** True if the engine acts on the key at this table position (IEngine::supportsParam). */
bool isImplemented (size_t paramIndex) noexcept;
} // namespace synth
} // namespace synthyboy

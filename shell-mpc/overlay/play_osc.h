// SynthyBoy - MPC overlay: the five oscillator instances of the Play page's "Play Osc" selector, in the order of the selector: 1 A, 2 B, 3 C, 4 D, 5 Noise.
// Pure constants and functions, no dependencies, so that the plugin's parameter code (shell-mpc/play_params.h) and the overlay's views use ONE table.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace synthyboy_mpc { namespace playosc {

constexpr int kInstances = 5;
constexpr int kA = 1, kB = 2, kC = 3, kD = 4, kNoise = 5;
/** The key of an instance in the engine (core/engine/voice/param_index.cpp: voicectl.osc.<key>; Osc D keeps voicectl.osc.sub at position 2124). */
constexpr const char* kKeys[kInstances] = { "a", "b", "c", "sub", "noise" };

/** The number N of the engine's "oscN.*" parameters of a selector instance (1 ..): 1 .. 4 for A, B, C, D; 0 for Noise and for a value outside 1 .. 5. */
constexpr int oscNumber (int instance) noexcept { return instance >= kA && instance <= kD ? instance : 0; }

}} // namespace synthyboy_mpc::playosc

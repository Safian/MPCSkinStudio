// SynthyBoy - core: modulation matrix vocabulary (sources, destinations), see docs/ARCHITECTURE.md 3.5.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A modulation slot is described by seven ordinary parameters (modNN.source / destination / amount / power / bipolar /
// stereo / bypass) and four of the aux source (modNN.aux_source / aux_inv / aux_power / aux_output, state version 3). The source is a stepped choice over the table below (0 = none), the destination a stepped choice over
// every parameter flagged kParamModulatable in table order (0 = none).
#pragma once

#include <array>
#include <cstddef>

#include "params.h"

namespace synthyboy
{
/** Number of slots of the modulation matrix (mod01 .. mod64). */
constexpr int kNumModSlots = 64;

struct ModSourceInfo
{
    const char* key;  // "lfo3"
    const char* name; // "LFO 3"
    bool bipolar;     // the source swings around zero (LFOs, pitch wheel, ...) rather than 0..1
    bool signedReadout = false;  // LiveValues::source stores this source in -1..1
};

/** Number of modulation sources (without "none"). */
constexpr int kNumModSources = 69;
/** Size of the destination choice (modNN.destination): the number of parameters flagged kParamModulatable, in table order (choice value k = the k-th such key; 0 = none). Checked against the table by test_params.cpp. */
constexpr int kNumModDestinations = 1329;

/** Source k (0-based) has the choice value k + 1; the order is the one of the sources in docs/params.json. */
const ModSourceInfo* modSourceTable() noexcept;
size_t modSourceCount() noexcept;

/** Number of parameters flagged kParamModulatable; the destination choice has this many entries plus "none". */
size_t modDestinationCount() noexcept;
/** Destination choice value 1 .. modDestinationCount() -> index into paramTable(), or -1 (also for 0 = none). */
int modDestinationParamIndex (size_t choiceValue) noexcept;
/** Index into paramTable() -> destination choice value (1-based), 0 if the parameter is not modulatable. */
size_t modDestinationChoiceOf (size_t paramIndex) noexcept;

/** Parameter indices of the parameters of slot 0 .. kNumModSlots - 1 (looked up by key, the aux block sits at the end of the
    table), -1 if out of range. */
struct ModSlotParams
{
    int source, destination, amount, power, bipolar, stereo, bypass;
    int auxSource, auxInv, auxPower, auxOutput;
    int rise, fall, delay, delayBeats, delaySync; // block B31 (REMAINDER): RISE / FALL slew and DELAY of the slot

    /** All fields in reset order: disarm the source before changing the destination. */
    std::array<int, 16> indices() const noexcept
    {
        return { source, destination, amount, power, bipolar, stereo, bypass,
                 auxSource, auxInv, auxPower, auxOutput, rise, fall, delay, delayBeats, delaySync };
    }
};
ModSlotParams modSlotParams (int slot) noexcept;
} // namespace synthyboy

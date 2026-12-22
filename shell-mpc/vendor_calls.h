// SynthyBoy - the one vendor call of the plugin (effVendorSpecific), for tools that are not the MPC.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace synthyboy_mpc
{
/** effVendorSpecific, `index` = kVendorSynchronousLoads, `value` = 1 / 0: effSetProgram applies the whole state (the content built on the calling thread) before it returns, instead of building a content that is not
    ready on a job's thread and applying the audible state when it is done. Offline tools (the chunk dump, the load and render tools, the tests that look at the audio right after a load) send it once after
    effOpen; the MPC never does, and real-time use keeps the job. Answers 1 when the plugin took it. */
constexpr int32_t kVendorSynchronousLoads = 0x53425331;   // 'SBS1'
} // namespace synthyboy_mpc

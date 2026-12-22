// SynthyBoy - engine: the totals of the section timing and the read access of the benchmark (engine.h, section...).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "section_timing.h"

#include <chrono>

#include "synthyboy/engine.h"

namespace synthyboy
{
namespace synth
{
namespace sections
{
Totals& totals() noexcept
{
    static thread_local Totals t;
    return t;
}

uint64_t nowNs() noexcept
{
    // Portable (POSIX and Windows): a steady clock in nanoseconds.
    return static_cast<uint64_t> (std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now().time_since_epoch()).count());
}
} // namespace sections
} // namespace synth

bool sectionTimingAvailable() noexcept
{
#ifdef SB_SECTION_TIMING
    return true;
#else
    return false;
#endif
}

int sectionCount() noexcept { return synth::sections::kCount; }
const char* sectionName (int index) noexcept { return synth::sections::name (index); }

void sectionReset() noexcept { synth::sections::totals() = synth::sections::Totals(); }

void sectionRead (int index, double& totalMs, unsigned long long& calls) noexcept
{
    const auto& t = synth::sections::totals();
    totalMs = index >= 0 && index < synth::sections::kCount ? static_cast<double> (t.ns[index]) * 1.0e-6 : 0.0;
    calls = index >= 0 && index < synth::sections::kCount ? t.calls[index] : 0;
}

double sectionOscMs(int oscillator) noexcept
{ return oscillator>=0&&oscillator<4?static_cast<double>(synth::sections::totals().oscNs[oscillator])*1.0e-6:0.0; }

unsigned long long sectionChildCalls (int index) noexcept
{
    const auto& t = synth::sections::totals();
    return index >= 0 && index < synth::sections::kCount ? t.childCalls[index] : 0;
}

double sectionClockCostNs() noexcept
{
    // the cost of one scope (two clock reads and the bookkeeping) as the engine pays it: a loop of empty scopes
    constexpr int kN = 20000;
    const uint64_t t0 = synth::sections::nowNs();
    for (int i = 0; i < kN; ++i)
    {
        const uint64_t a = synth::sections::nowNs();
        volatile uint64_t sink = a;
        (void) sink;
        const uint64_t b = synth::sections::nowNs();
        volatile uint64_t sink2 = b;
        (void) sink2;
    }
    const uint64_t t1 = synth::sections::nowNs();
    return static_cast<double> (t1 - t0) / static_cast<double> (kN); // two reads per scope
}
} // namespace synthyboy

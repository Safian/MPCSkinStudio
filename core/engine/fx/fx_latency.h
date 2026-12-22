// SynthyBoy - engine: the latency compensation delays of the buses.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <vector>

#include "../dsp/util.h"

namespace synthyboy
{
namespace synth
{
/** An integer sample delay of a stereo pair, at most 8191 samples (a longer one is clamped). A change of the delay clears its history. */
class IntDelay
{
public:
    static constexpr int kMax = 8191;
    /** Allocates the two buffers. Called from the prepare of the owner, never from the audio thread: set () and process () do not allocate, a delay that was not prepared passes the signal through. */
    void prepare()
    {
        if (bufL.size() != kSize)
        {
            bufL.assign (kSize, 0.0f);
            bufR.assign (kSize, 0.0f);
            pos = 0;
            dirty = false;
        }
    }
    void set (int samples) noexcept
    {
        const int d = std::clamp (samples, 0, kMax);
        if (d != delay)
        {
            delay = d;
            clear();
        }
    }
    void clear() noexcept
    {
        if (!dirty || bufL.empty())
            return;
        std::fill (bufL.begin(), bufL.end(), 0.0f);
        std::fill (bufR.begin(), bufR.end(), 0.0f);
        pos = 0;
        dirty = false;
    }
    int get() const noexcept { return delay; }
    void process (float* l, float* r, int n) noexcept
    {
        if (delay == 0 || bufL.empty())
            return;
        dirty = true;
        int p = pos;
        const int d = delay;
        for (int i = 0; i < n; ++i)
        {
            const size_t wi = static_cast<size_t> (p & kMask);
            const size_t ri = static_cast<size_t> ((p - d) & kMask);
            bufL[wi] = l[i];
            bufR[wi] = r[i];
            l[i] = bufL[ri];
            r[i] = bufR[ri];
            p = (p + 1) & kMask; // never overflows signed int on multi-hour uptime
        }
        pos = p;
    }

private:
    static constexpr int kSize = 8192;
    static constexpr int kMask = 8191;
    std::vector<float> bufL, bufR;
    int delay = 0, pos = 0;
    bool dirty = false;
};

/** The latencies of the paths of the mixer and the delays that line them up. All values are integer samples of the chain rate. */
struct LatencyPlan
{
    int voicesToMain = 0, busOut[2] = {}, busIn[2] = {}, mainOut = 0, direct = 0, total = 0;

    /** lat0 = latency of the Main rack, lat[0..1] = of Bus 1 / Bus 2 (already 0 for a bypassed rack); dest[0..1]: 0 Main, 1 Direct, 2 Other bus (bus 2 acts as Main when both say Other). */
    static LatencyPlan compute (int lat0, const int lat[2], const int dest[2]) noexcept
    {
        LatencyPlan p;
        int LB[2] = { lat[0], lat[1] };
        bool feeds[2] = { dest[0] == 2, dest[1] == 2 };
        if (feeds[0])
        {
            p.busIn[1] = lat[0]; // the second bus waits for what the first one sends into it
            LB[1] = lat[0] + lat[1];
            feeds[1] = false;
        }
        else if (feeds[1])
        {
            p.busIn[0] = lat[1];
            LB[0] = lat[1] + lat[0];
        }
        int lmIn = 0;
        for (int b = 0; b < 2; ++b)
            if (!feeds[b] && dest[b] == 0)
                lmIn = std::max (lmIn, LB[b]);
        const int lm = lmIn + lat0;
        int total = lm;
        for (int b = 0; b < 2; ++b)
            if (!feeds[b] && dest[b] == 1)
                total = std::max (total, LB[b]);
        p.voicesToMain = lmIn;
        for (int b = 0; b < 2; ++b)
        {
            if (feeds[b])
                p.busOut[b] = 0;
            else if (dest[b] == 1)
                p.busOut[b] = total - LB[b];
            else
                p.busOut[b] = lmIn - LB[b];
        }
        p.mainOut = total - lm;
        p.direct = total;
        p.total = total;
        return p;
    }
};
} // namespace synth
} // namespace synthyboy

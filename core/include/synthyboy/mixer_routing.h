// SynthyBoy - shared Mixer routing closure for voice, bus and presentation.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "synthyboy/params.h"

namespace synthyboy
{

/** Visual presentation state for Mixer Solo / FX Enable / Mute buttons.
    Matches the FilmStrip frame indices in components/native/solo_mute/solo_mute.py. */
namespace mixer_visual
{
constexpr int kNeutral = 0;
constexpr int kActive = 1;            // explicit Solo (cyan), explicit Mute (red), or Master FX ON (blue)
constexpr int kImplicitSoloMute = 2;  // dimmed due to another channel's solo (without mutating writable Mute)
constexpr int kDisabled = 3;          // channel source OFF (Osc A..D, Noise)
} // namespace mixer_visual

struct MixerRouteParams
{
    int oscOn[4] = { -1, -1, -1, -1 }, noiseOn = -1;
    int oscDest[4] = { -1, -1, -1, -1 }, noiseDest = -1;
    int srcBlend[5] = { -1, -1, -1, -1, -1 };
    int oscSend1[4] = { -1, -1, -1, -1 }, oscSend2[4] = { -1, -1, -1, -1 };
    int noiseSend1 = -1, noiseSend2 = -1;
    int filterSend1[2] = { -1, -1 }, filterSend2[2] = { -1, -1 };
    int filterRouting = -1;
    int bus1Dest = -1, bus2Dest = -1;
    int mainFxBypass = -1;

    static const MixerRouteParams& get() noexcept
    {
        static const MixerRouteParams table = []
        {
            MixerRouteParams p;
            auto idx = [] (const char* key) noexcept { return findParamIndex (hashKey (key)); };
            static constexpr const char* const kOscOn[4]    = { "osc1.on", "osc2.on", "osc3.on", "osc4.on" };
            static constexpr const char* const kOscDest[4]  = { "osc1.destination", "osc2.destination", "osc3.destination", "osc4.destination" };
            static constexpr const char* const kOscBlend[4] = { "osc1.filter_blend", "osc2.filter_blend", "osc3.filter_blend", "osc4.filter_blend" };
            static constexpr const char* const kOscSend1[4] = { "osc1.bus1_send", "osc2.bus1_send", "osc3.bus1_send", "osc4.bus1_send" };
            static constexpr const char* const kOscSend2[4] = { "osc1.bus2_send", "osc2.bus2_send", "osc3.bus2_send", "osc4.bus2_send" };
            for (int o = 0; o < 4; ++o)
            {
                p.oscOn[o] = idx (kOscOn[o]);
                p.oscDest[o] = idx (kOscDest[o]);
                p.srcBlend[o] = idx (kOscBlend[o]);
                p.oscSend1[o] = idx (kOscSend1[o]);
                p.oscSend2[o] = idx (kOscSend2[o]);
            }
            p.srcBlend[4] = idx ("noise.filter_blend");
            p.noiseOn = idx ("noise.on");
            p.noiseDest = idx ("noise.destination");
            p.noiseSend1 = idx ("noise.bus1_send");
            p.noiseSend2 = idx ("noise.bus2_send");
            p.filterSend1[0] = idx ("filter1.bus1_send");
            p.filterSend2[0] = idx ("filter1.bus2_send");
            p.filterSend1[1] = idx ("filter2.bus1_send");
            p.filterSend2[1] = idx ("filter2.bus2_send");
            p.filterRouting = idx ("filter.routing");
            p.bus1Dest = idx ("bus1.destination");
            p.bus2Dest = idx ("bus2.destination");
            p.mainFxBypass = idx ("main.fx_bypass");
            return p;
        }();
        return table;
    }
};

// One atomic snapshot keeps the evaluated route closure and mixer masks together.
constexpr uint32_t kMixerRouteUnavailable = ~0u;
constexpr uint32_t packMixerRoute (uint32_t routes, uint32_t effectiveSolo, uint32_t mute) noexcept
{
    return (1u << 29) | (routes & 0x3ffu) | ((effectiveSolo & 0x1ffu) << 10) | ((mute & 0x3ffu) << 19);
}
constexpr bool mixerRouteMatches (uint32_t packed, uint32_t effectiveSolo, uint32_t mute) noexcept
{
    return (packed >> 10) == ((packMixerRoute (0, effectiveSolo, mute)) >> 10);
}
constexpr uint32_t mixerSendBit (int strip, int bus) noexcept { return 1u << (2 * strip + bus); }

// The seven strips' bus taps use bits 0..13. Bits 14..23 describe the
// two filter inputs for each source, including the endpoints of Filter blend.
constexpr uint32_t mixerFilterBits (int source, int dest, float blend) noexcept
{
    const bool first = dest == 0 || dest == 2 || (dest == 5 && blend < 1.0f);
    const bool second = dest == 1 || dest == 2 || (dest == 5 && blend > 0.0f);
    return ((first ? 1u : 0u) | (second ? 2u : 0u)) << (14 + 2 * source);
}

struct MixerRouteState
{
    uint32_t effectiveSoloMask = 0;
    std::array<bool, 10> stripOn {};
    std::array<bool, 10> routeActive {};
    bool filterLeads[2] {}, filterReached[2] {}, busLeads[2] {};
    uint32_t activeMask() const noexcept
    {
        uint32_t mask = 0;
        for (int s = 0; s < 10; ++s)
            if (routeActive[s]) mask |= 1u << s;
        return mask;
    }
    std::array<int, 10> soloVisual {};   // 0..8: Solo visual (0..3), 9: Master FX visual (0=off, 1=on)
    std::array<int, 10> muteVisual {};   // 0..9: Mute visual (0..3)
};

/** Computes the routing closure. A voice supplies its effective (post-matrix) bus and filter edges; idle presentation reads base settings. The live snapshot overrides the display closure only when its masks match. */
template <typename ReadParam>
inline MixerRouteState computeMixerRouteState (uint32_t rawSoloMask, uint32_t rawMuteMask, ReadParam&& readParam, uint32_t effectiveEdges = kMixerRouteUnavailable, uint32_t liveSnapshot = 0u) noexcept
{
    const auto& p = MixerRouteParams::get();
    auto val = [&] (int idx, float fallback = 0.0f) noexcept -> float {
        return idx >= 0 ? readParam (idx) : fallback;
    };
    auto choice = [&] (int idx) noexcept -> int {
        return idx >= 0 ? static_cast<int> (readParam (idx) + 0.5f) : 0;
    };
    auto hasSend = [&] (int idx, int strip, int bus) noexcept -> bool {
        return effectiveEdges != kMixerRouteUnavailable ? (effectiveEdges & mixerSendBit (strip, bus)) != 0 : idx >= 0 && readParam (idx) > 0.0f;
    };

    MixerRouteState out {};
    for (int o = 0; o < 4; ++o)
        out.stripOn[static_cast<size_t> (o)] = p.oscOn[o] < 0 || val (p.oscOn[o], 1.0f) >= 0.5f;
    out.stripOn[4] = p.noiseOn < 0 || val (p.noiseOn, 1.0f) >= 0.5f;
    for (int s = 5; s < 10; ++s)
        out.stripOn[static_cast<size_t> (s)] = true; // filters (bypass only), buses, master stay active

    // Effective solo mask excludes powered-off generators and Master (bit 9)
    uint32_t effSolo = 0;
    for (int s = 0; s < 9; ++s)
        if ((rawSoloMask & (1u << s)) != 0 && out.stripOn[static_cast<size_t> (s)])
            effSolo |= (1u << s);
    out.effectiveSoloMask = effSolo;

    const bool anySolo = effSolo != 0;
    const bool f0Muted = (rawMuteMask & (1u << 5)) != 0;
    const bool f1Muted = (rawMuteMask & (1u << 6)) != 0;
    const bool b1Muted = (rawMuteMask & (1u << 7)) != 0;
    const bool b2Muted = (rawMuteMask & (1u << 8)) != 0;

    // A muted solo still isolates the selection but cannot open another path.
    const uint32_t audibleSolo = effSolo & ~rawMuteMask;
    const bool f1Solo = (audibleSolo & (1u << 5)) != 0;
    const bool f2Solo = (audibleSolo & (1u << 6)) != 0;
    const bool b1Solo = (audibleSolo & (1u << 7)) != 0;
    const bool b2Solo = (audibleSolo & (1u << 8)) != 0;

    const int b1Dest = choice (p.bus1Dest);
    const int b2Dest = choice (p.bus2Dest);
    const int fRouting = choice (p.filterRouting);

    const bool b1LeadsToSolo = b1Solo || (b2Solo && b1Dest == 2 && ! b1Muted);
    const bool b2LeadsToSolo = b2Solo || (b1Solo && b2Dest == 2 && b1Dest != 2 && ! b2Muted);

    bool f1LeadsToSolo = f1Solo || (! f0Muted && ((hasSend (p.filterSend1[0], 5, 0) && b1LeadsToSolo) || (hasSend (p.filterSend2[0], 5, 1) && b2LeadsToSolo)));
    bool f2LeadsToSolo = f2Solo || (! f1Muted && ((hasSend (p.filterSend1[1], 6, 0) && b1LeadsToSolo) || (hasSend (p.filterSend2[1], 6, 1) && b2LeadsToSolo)));
    if (fRouting == 1 && ! f0Muted && f2LeadsToSolo)
        f1LeadsToSolo = true;
    else if (fRouting == 2 && ! f1Muted && f1LeadsToSolo)
        f2LeadsToSolo = true;

    uint32_t filters = effectiveEdges;
    if (filters == kMixerRouteUnavailable)
    {
        filters = 0;
        for (int s = 0; s < 5; ++s)
        {
            const int dest = choice (s < 4 ? p.oscDest[s] : p.noiseDest);
            filters |= mixerFilterBits (s, dest, dest == 5 ? val (p.srcBlend[s]) * 0.01f : 0.0f);
        }
    }
    const auto feedsFilter = [filters] (int s, int f) noexcept {
        return (filters & mixerFilterBits (s, f, 0.0f)) != 0;
    };
    const bool srcSend1[5] {
        hasSend (p.oscSend1[0], 0, 0), hasSend (p.oscSend1[1], 1, 0), hasSend (p.oscSend1[2], 2, 0), hasSend (p.oscSend1[3], 3, 0), hasSend (p.noiseSend1, 4, 0)
    };
    const bool srcSend2[5] {
        hasSend (p.oscSend2[0], 0, 1), hasSend (p.oscSend2[1], 1, 1), hasSend (p.oscSend2[2], 2, 1), hasSend (p.oscSend2[3], 3, 1), hasSend (p.noiseSend2, 4, 1)
    };

    bool f1Reached = f1Solo;
    bool f2Reached = f2Solo;
    for (int s = 0; s < 5; ++s)
    {
        if ((audibleSolo & (1u << s)) != 0)
        {
            if (feedsFilter (s, 0)) f1Reached = true;
            if (feedsFilter (s, 1)) f2Reached = true;
        }
    }
    if (fRouting == 1 && f1Reached && ! f0Muted)
        f2Reached = true;
    else if (fRouting == 2 && f2Reached && ! f1Muted)
        f1Reached = true;

    out.filterLeads[0] = f1LeadsToSolo;
    out.filterLeads[1] = f2LeadsToSolo;
    out.filterReached[0] = f1Reached;
    out.filterReached[1] = f2Reached;
    out.busLeads[0] = b1LeadsToSolo;
    out.busLeads[1] = b2LeadsToSolo;
    bool b1Reached = b1Solo || (f1Reached && !f0Muted && hasSend (p.filterSend1[0], 5, 0))
                            || (f2Reached && !f1Muted && hasSend (p.filterSend1[1], 6, 0));
    bool b2Reached = b2Solo || (f1Reached && !f0Muted && hasSend (p.filterSend2[0], 5, 1))
                            || (f2Reached && !f1Muted && hasSend (p.filterSend2[1], 6, 1));
    for (int s = 0; s < 5; ++s)
    {
        if (! out.stripOn[static_cast<size_t> (s)])
            out.routeActive[static_cast<size_t> (s)] = false;
        else if (! anySolo)
            out.routeActive[static_cast<size_t> (s)] = true;
        else
        {
            if ((audibleSolo & (1u << s)) != 0)
            {
                b1Reached |= srcSend1[s];
                b2Reached |= srcSend2[s];
            }
            const bool selfSolo = (effSolo & (1u << s)) != 0;
            const bool feedsActiveFilter = (feedsFilter (s, 0) && f1LeadsToSolo)
                                        || (feedsFilter (s, 1) && f2LeadsToSolo);
            const bool sendsToActiveBus = (srcSend1[s] && b1LeadsToSolo) || (srcSend2[s] && b2LeadsToSolo);
            out.routeActive[static_cast<size_t> (s)] = selfSolo || feedsActiveFilter || sendsToActiveBus;
        }
    }
    out.routeActive[5] = ! anySolo || f1LeadsToSolo || f1Reached;
    out.routeActive[6] = ! anySolo || f2LeadsToSolo || f2Reached;
    // If both select Other bus, only Bus 1 feeds Bus 2, matching the audio graph.
    if (b1Dest == 2 && !b1Muted)
        b2Reached |= b1Reached;
    else if (b2Dest == 2 && b1Dest != 2 && !b2Muted)
        b1Reached |= b2Reached;
    out.routeActive[7] = !anySolo || b1LeadsToSolo || b1Reached;
    out.routeActive[8] = !anySolo || b2LeadsToSolo || b2Reached;
    out.routeActive[9] = true; // Master is never implicitly muted by channel solo

    if (anySolo && mixerRouteMatches (liveSnapshot, effSolo, rawMuteMask))
        for (int s = 0; s < 10; ++s)
            out.routeActive[s] = out.stripOn[s] && (liveSnapshot & (1u << s)) != 0;

    for (int s = 0; s < 10; ++s)
    {
        const bool on = out.stripOn[static_cast<size_t> (s)];
        const bool uSolo = s < 9 && (rawSoloMask & (1u << s)) != 0;
        const bool uMute = (rawMuteMask & (1u << s)) != 0;
        const bool implicitMuted = on && ! uMute && anySolo && ! out.routeActive[static_cast<size_t> (s)];

        if (s == 9)
        {
            const bool fxEnabled = p.mainFxBypass < 0 || val (p.mainFxBypass, 0.0f) < 0.5f;
            out.soloVisual[9] = fxEnabled ? mixer_visual::kActive : mixer_visual::kNeutral;
        }
        else if (! on)
            out.soloVisual[static_cast<size_t> (s)] = mixer_visual::kDisabled;
        else if (uSolo)
            out.soloVisual[static_cast<size_t> (s)] = mixer_visual::kActive;
        else if (implicitMuted)
            out.soloVisual[static_cast<size_t> (s)] = mixer_visual::kImplicitSoloMute;
        else
            out.soloVisual[static_cast<size_t> (s)] = mixer_visual::kNeutral;

        if (! on)
            out.muteVisual[static_cast<size_t> (s)] = mixer_visual::kDisabled;
        else if (uMute)
            out.muteVisual[static_cast<size_t> (s)] = mixer_visual::kActive;
        else if (implicitMuted)
            out.muteVisual[static_cast<size_t> (s)] = mixer_visual::kImplicitSoloMute;
        else
            out.muteVisual[static_cast<size_t> (s)] = mixer_visual::kNeutral;
    }

    return out;
}

} // namespace synthyboy

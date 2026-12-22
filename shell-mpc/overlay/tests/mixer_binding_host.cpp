// SynthyBoy - MPC overlay Mixer tests: actual strip touches select Key 61 Q banks, XL levels stay fixed, powered-off generators remove their Q targets, and filter bypass retains them.
// The native binding test covers the skin cells; mixer_stereo_host covers actual VST writes.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdio>
#include <string>

#include "../mixer_ui.h"
#include "demo_common.h"

using namespace synthyboy_mpc;
using namespace synthyboy_mpc::overlay;

namespace
{
int g_fails = 0;
void check (bool ok, const std::string& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (! ok)
        ++g_fails;
}
std::string keyOf (int code)
{
    if (code < 0)
        return "";
    return synthyboy::paramTable()[QRouter::indexOf (code)].key;
}

void touchStrip (demo::Rig<MixerUi>& r, int strip)
{
    const auto rect = r.ui.stripRect (strip);
    check (! r.ui.touch ({TouchEvent::Down, rect.x + 1, rect.y + 1}, r.stack, r.inst, 0.0),
           "Mixer: strip selection leaves the native gesture to the host");
    r.refresh();
}

void testQ()
{
    demo::Rig<MixerUi> r;
    for (const char* key : { "osc1.on", "osc2.on", "osc3.on", "osc4.on", "noise.on", "filter1.on", "filter2.on" })
        r.inst.set (key, 1.0f);
    ui::QGroup::setWideDevice (false);
    const char* const key61[3][4] = { { "osc1.level", "osc2.level", "osc3.level", "osc4.level" }, { "noise.level", "filter1.level", "filter2.level", "master.volume" }, { "bus1.level", "bus2.level", "", "" } };
    for (int g = 0; g < 3; ++g)
    {
        const int strips[] = { 0, 4, 7 };
        touchStrip (r, strips[g]);
        bool ok = r.inst.qN == 16;
        for (int k = 0; k < 4; ++k)
            ok = ok && keyOf (r.inst.q[k]) == key61[g][k];
        check (ok, "Mixer, Key 61: group " + std::to_string (g) + " active: Q 1 .. 4 are its levels, sixteen slots published");
        // the next group follows on 5 .. 8 (wrapping)
        const int next = (g + 1) % 3;
        bool follows = true;
        for (int k = 0; k < 4; ++k)
            follows = follows && keyOf (r.inst.q[4 + k]) == key61[next][k];
        check (follows, "Mixer, Key 61: the next group (wrapping) is on Q 5 .. 8");
    }
    ui::QGroup::setWideDevice (true);
    touchStrip (r, 6);
    const char* order[] = { "osc1.level", "osc2.level", "osc3.level", "osc4.level", "noise.level", "filter1.level", "filter2.level", "bus1.level", "bus2.level", "master.volume" };
    bool xl = true;
    for (int q = 0; q < 10; ++q)
        xl = xl && keyOf (r.inst.q[q]) == order[q];
    check (xl, "Mixer, XL: the ten levels are Q 1 .. 10 in strip order");
    touchStrip (r, 9);
    check (keyOf (r.inst.q[9]) == "master.volume", "Mixer, XL: MAIN remains fixed on Q10 after touch");
    ui::QGroup::setWideDevice (false);
    r.refresh();
    check (keyOf (r.inst.q[3]) == "master.volume", "Mixer, Key 61: MAIN is in the second bank again after the device rule changed");
    bool noPanOrSend = true;
    for (int i = 0; i < 16; ++i)
    {
        const std::string k = keyOf (r.inst.q[i]);
        noPanOrSend = noPanOrSend && k.find (".pan") == std::string::npos && k.find ("send") == std::string::npos;
    }
    check (noPanOrSend, "Mixer: no PAN and no bus send is a Q target (touch only)");
}

void testPowerChangesQTargets()
{
    demo::Rig<MixerUi> r;
    ui::QGroup::setWideDevice (true);
    for (const char* key : { "osc1.on", "osc2.on", "osc3.on", "osc4.on", "noise.on" })
        r.inst.set (key, 1.0f);
    r.refresh();
    const char* const powers[] = { "osc1.on", "osc2.on", "osc3.on", "osc4.on", "noise.on" };
    for (int s = 0; s < 5; ++s)
    {
        const int before = r.inst.q[s];
        r.inst.set (powers[s], 0.0f);
        r.refresh();
        check (before >= 0 && r.inst.q[s] < 0, "Mixer: a switched-off generator loses its fixed Q target");
        r.inst.set (powers[s], 1.0f);
        r.refresh();
        check (r.inst.q[s] == before, "Mixer: switching a generator back on restores its Q target");
    }
    ui::QGroup::setWideDevice (false);
}

void testFilterBypassAndGeometry()
{
    demo::Rig<MixerUi> r;
    r.inst.set ("filter1.on", 0.0f);
    r.inst.set ("filter2.on", 0.0f);
    r.inst.set ("filter1.level", 0.0f);
    r.inst.set ("filter2.level", 0.0f);
    ui::QGroup::setWideDevice (false);
    touchStrip (r, 5);
    check (keyOf (r.inst.q[1]) == "filter1.level" && keyOf (r.inst.q[2]) == "filter2.level",
           "Mixer, Key 61: bypassed filters retain their level Q targets");
    ui::QGroup::setWideDevice (true);
    r.refresh();
    check (keyOf (r.inst.q[5]) == "filter1.level" && keyOf (r.inst.q[6]) == "filter2.level",
           "Mixer, XL: bypassed filters retain their fixed Q 6 and Q 7 slots");
    ui::QGroup::setWideDevice (false);

    bool exact = true;
    for (int i = 0; i < MixerUi::kStrips; ++i)
    {
        const ui::Rect rect = r.ui.stripRect (i);
        exact = exact && rect == ui::Rect { 10 + i * 127, 120, 115, 606 };
        exact = exact && r.ui.tabRect().contains (rect);
        if (i > 0) exact = exact && ! rect.overlaps (r.ui.stripRect (i - 1));
    }
    check (exact, "Mixer geometry: the native apertures and touch selection use the exact strip frame bounds");
}

void testPresentationStates()
{
    demo::Rig<MixerUi> r;
    r.inst.set ("osc1.on", 1.0f);
    r.inst.set ("osc2.on", 1.0f);
    r.inst.set ("osc1.destination", 4.0f);
    r.inst.set ("osc2.destination", 4.0f);
    r.inst.set ("osc1.bus1_send", 0.0f);
    r.inst.set ("osc1.bus2_send", 0.0f);
    r.inst.set ("osc2.bus1_send", 0.0f);
    r.inst.set ("osc2.bus2_send", 0.0f);
    r.inst.set ("filter1.on", 0.0f);
    r.inst.set ("filter2.on", 0.0f);
    using namespace synthyboy::mixer_visual;
    const auto state = [&] (uint32_t solo, uint32_t mute) {
        return synthyboy::computeMixerRouteState (solo, mute, [&] (int idx) noexcept { return r.inst.param (idx); });
    };
    const auto normal = state (0, 0);
    check (normal.soloVisual[1] == kNeutral && normal.muteVisual[1] == kNeutral,
           "Mixer: normal active source has neutral S and M");
    check (normal.soloVisual[5] == kNeutral && normal.muteVisual[5] == kNeutral
           && normal.soloVisual[6] == kNeutral && normal.muteVisual[6] == kNeutral,
           "Mixer: bypassed filters are active routing nodes, not disabled channels");
    const auto solo = state (1u, 0);
    check (solo.soloVisual[0] == kActive && solo.muteVisual[0] == kNeutral,
           "Mixer: explicit solo highlights only S on its own strip");
    check (solo.soloVisual[1] == kImplicitSoloMute && solo.muteVisual[1] == kImplicitSoloMute,
           "Mixer: an implicitly excluded strip dims both S and M");
    const auto mute = state (1u, 2u);
    check (mute.soloVisual[1] == kNeutral && mute.muteVisual[1] == kActive,
           "Mixer: explicit mute is distinct from implicit solo exclusion");
    r.inst.set ("osc2.on", 0.0f);
    const auto disabled = state (2u, 2u);
    check (disabled.soloVisual[1] == kDisabled && disabled.muteVisual[1] == kDisabled,
           "Mixer: generator-off state takes priority over stored solo and mute");
}

} // namespace

int main()
{
    testQ();
    testPowerChangesQTargets();
    testFilterBypassAndGeometry();
    testPresentationStates();
    std::printf ("%s\n", g_fails == 0 ? "ALL PASS" : "FAILURES");
    return g_fails == 0 ? 0 : 1;
}

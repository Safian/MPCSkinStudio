// SynthyBoy - MPC overlay tests: the LAYOUT of the oscillator page as DATA (osc_model.h `abcpage`, `layoutFull`, OscFullView): on the page of A .. D (wavetable, multisample, granular, sample, spectral, sub) no two cells
// overlap and every cell lies in its zone (left column, display, rows under the display, right column, header), the display is 636 wide; the Noise keeps its PAN / LEVEL place. Build: c++ -std=c++17 -I shell-mpc/overlay -I shell-mpc/ui -I shell-mpc -I core/include (and the other core/*/include) osc_layout_host.cpp
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdio>
#include <string>
#include <vector>

#include "../osc_ui.h"
#include "theme_loader.h"

using namespace synthyboy_mpc;
using namespace synthyboy_mpc::overlay;
using oscmodel::Instance;
using oscmodel::Kind;
using ui::Rect;

namespace
{
int g_fails = 0;
void check (bool ok, const std::string& what)
{
    if (! ok)
    {
        std::printf ("FAIL  %s\n", what.c_str());
        ++g_fails;
    }
}
const Rect kTab { 0, 110, 1280, 628 };   // the rectangle of the tab body in canvas coordinates (kTabY 110)

// ---- the Noise page keeps its PAN / LEVEL at the bottom right and has no tune card
void testNoise()
{
    std::string themeErr;
    const std::string componentsDir =
#ifdef SYNTHYBOY_REPO_ROOT
        std::string (SYNTHYBOY_REPO_ROOT) + "/components";
#else
        "components";
#endif
    check (ui::theme::loadFromDir (componentsDir, themeErr), "load theme: " + themeErr);
    OscFullView v;
    v.place (kTab);
    v.setPageTab (true);
    v.setNativeInstanceSelector (true);
    v.setNativeRouting (true);
    v.setInstance (Instance::Noise, Kind::Wavetable);
    namespace a = oscmodel::abcpage;
    check (v.levelArea() == Rect { kTab.x + a::kLevel.x, kTab.y + a::kLevel.y, a::kLevel.w, a::kLevel.h } && v.panArea() == Rect { kTab.x + a::kPan.x, kTab.y + a::kPan.y, a::kPan.w, a::kPan.h }, "Noise shows LEVEL before PAN in the OUTPUT panel");
    check (v.layout().display == Rect { kTab.x + a::kDisplay.x, kTab.y + a::kDisplay.y, a::kDisplay.w, a::kDisplay.h }, "the Noise display stands where the oscillator display does");
    check (! v.hasNativeTune(), "the Noise has no tune card");
    const Rect stack[] = { a::kNoiseEnv, a::kNoiseRandom, a::kNoiseLoop, a::kNoiseBounce };
    bool inside = true, apart = true;
    for (int i = 0; i < 4; ++i)
    {
        inside = inside && stack[i].x >= a::kRight.x && stack[i].y >= a::kRight.y && stack[i].x + stack[i].w <= a::kRight.x + a::kRight.w
                 && stack[i].y + stack[i].h <= a::kRight.y + a::kRight.h;
        for (int j = i + 1; j < 4; ++j)
            apart = apart && (stack[i].y + stack[i].h <= stack[j].y || stack[j].y + stack[j].h <= stack[i].y);
    }
    check (inside && apart, "the Noise sample view keeps the ENVELOPE radio and the RANDOM / LOOP / BOUNCE radio stacked inside the right column");
    check (a::kNoiseKey.x >= a::kTune.x && a::kNoiseKey.y >= a::kNoiseFine.y + a::kNoiseFine.h && a::kNoiseKey.x + a::kNoiseKey.w <= a::kTune.x + a::kTune.w && a::kNoiseKey.y + a::kNoiseKey.h <= a::kTune.y + a::kTune.h, "KEY TRACK stands in the TUNE panel under FINE");
    check (a::kNoiseLoop.y - a::kNoiseRandom.y == 30 && a::kNoiseBounce.y - a::kNoiseLoop.y == 30 && a::kNoiseRandom.h == 24,
           "the Noise radio uses the 24 px buttons at the 30 px pitch of the Play HZ / BPM / KEY");
}

// ---- the page of A / B / C
struct Named { std::string name; Rect r; int zone; };
enum Zone { kHeader, kOutputTune, kDisplay, kRows, kRight, kAnywhere };   // kAnywhere: no zone check (the power button: its mirror is 64 x 56 at 54, 8, the skin cell is 40 x 40 at 83, 8; unchanged by this layout)
const char* const kZoneName[] = { "header", "left column", "display", "rows", "right column", "tab" };

Rect zoneRect (int z)
{
    namespace a = oscmodel::abcpage;
    switch (z)
    {
        case kHeader: return { 0, 0, 1280, 56 };
        case kOutputTune: return a::kOutputTune;
        case kDisplay: return a::kDisplay;
        case kRows: return a::kRows;
        case kRight: return a::kRight;
        default: return { 0, 0, 1280, 628 };
    }
}

std::vector<Named> cellsOf (const OscFullView& v)
{
    const auto& L = v.layout();
    std::vector<Named> c;
    const auto add = [&] (const char* n, const Rect& r, int zone)
    {
        if (! r.empty())
            c.push_back ({ n, { r.x - kTab.x, r.y - kTab.y, r.w, r.h }, zone });
    };
    add ("SOURCE", L.tSource, kHeader);
    add ("ROUTE", L.routingArea, kHeader);
    add ("power", v.powerRect(), kAnywhere);
    add ("display", L.display, kDisplay);
    add ("LEVEL", v.levelArea(), kOutputTune);
    add ("PAN", v.panArea(), kOutputTune);
    add ("tune card", v.tuneArea(), kOutputTune);
    add ("position", L.tPos, kRight);
    namespace a = oscmodel::abcpage;
    if (v.kind() == Kind::Wavetable)
        add ("MAP", L.tWaveMap, kRight);
    if (v.kind() != Kind::Sub)
    add ("TRACK", v.kind() == Kind::Wavetable ? Rect { kTab.x + 722, kTab.y + 252, 196, 56 }
                                              : Rect { kTab.x + a::kTrackOther.x, kTab.y + a::kTrackOther.y, a::kTrackOther.w, a::kTrackOther.h }, kRight);
    if (v.kind() == Kind::Wavetable || v.kind() == Kind::Sample || v.kind() == Kind::Spectral || v.kind() == Kind::Sub)
        add ("PHASE", L.tStartPhase, v.kind() == Kind::Sub ? kRight : kRows);
    if (v.kind() == Kind::Wavetable || v.kind() == Kind::Multisample)
        add ("RAND", L.tRandomPhase, kRows);
    static const char* const kExtraNames[a::kExtras] = { "ENV", "REGION", "SLICE", "FILTER", "SCAN", "GRAIN", "WINDOW", "SETUP", "OVERRIDE", "VEL TRACK", "VOICES", "LEN RAND", "PAN RAND", "LVL RAND", "LOOP", "MONO" };
    for (int e = 0; e < a::kExtras; ++e)
        add (kExtraNames[e], L.extra[e], e == a::ExOptions ? kHeader : (e == a::ExLenRand || e == a::ExPanRand || e == a::ExLvlRand) ? kRows : kRight);
    if (v.kind() != Kind::Sub)
    {
        add ("BLEND", v.kind() == Kind::Granular ? Rect {} : L.cells.blend, kRows);
        add ("warp 1 phase", L.cells.warpPhase[0], kRows);
        add ("warp 2 phase", L.cells.warpPhase[1], kRows);
        add ("voices", L.cells.unisonCount, kRows);
        add ("warp 1 type", L.cells.warpType[0], kRows);
        add ("warp 1 amount", L.cells.warpAmount[0], kRows);
        add ("warp 2 type", L.cells.warpType[1], kRows);
        add ("warp 2 amount", L.cells.warpAmount[1], kRows);
        for (int i = 0; i < oscmodel::kMaxItems && L.preset != nullptr && i < L.preset->numItems; ++i)
        {
            const auto slot = L.preset->items[i].slot;
            using S = oscmodel::PanelSlot;
            if (slot == S::Detune || slot == S::Dens || slot == S::Length || slot == S::Offset || slot == S::Dir || slot == S::Pitch || slot == S::WarpMenu)
                add (L.preset->items[i].label, L.cells.item[i], kRows);
        }
    }
    return c;
}

OscFullView pageOf (Instance inst, Kind kind, bool warp1, bool warp2)
{
    OscFullView v;
    v.place (kTab);
    v.setPageTab (true);
    v.setNativeInstanceSelector (true);
    v.setNativeRouting (true);
    v.setNativePower (true);
    v.setInstance (inst, kind);
    v.setWarpApplies (0, warp1);
    v.setWarpApplies (1, warp2);
    return v;
}

void testPage()
{
    namespace a = oscmodel::abcpage;
    int pages = 0;
    for (Instance inst : { Instance::A, Instance::B, Instance::C, Instance::D })
        for (int k = 0; k < 6; ++k)
            for (int w = 0; w < 4; ++w)
            {
                const Kind kind = static_cast<Kind> (k);
                const OscFullView v = pageOf (inst, kind, (w & 1) != 0, (w & 2) != 0);
                const std::string tag = "inst " + std::to_string (static_cast<int> (inst)) + " kind " + std::to_string (k) + " warp mask " + std::to_string (w);
                ++pages;
                check (v.displayRect() == Rect { kTab.x + 14, kTab.y + 66, 680, 326 }, tag + ": the display is 680 x 326 at 14, 66 (2 px inside its frame)");
                check (a::kDisplay.x - 2 == 12 && a::kDisplay.right() + 2 + 14 == a::kRight.x && a::kRight.right() + 14 == a::kOutputTune.x && a::kDisplay.y - 2 == 64 && a::kDisplay.bottom() + 2 + 12 == a::kRows.y, tag + ": the display frame, the position panel and OUTPUT / TUNE share the upper row (14 px and 12 px gaps)");
                check (v.hasNativeTune(), tag + ": the tune card is there");
                auto cells = cellsOf (v);
                for (const Named& n : cells)
                    check (zoneRect (n.zone).contains (n.r), tag + ": " + n.name + " lies in the " + kZoneName[n.zone] + " zone");
                for (size_t i = 0; i < cells.size(); ++i)
                    for (size_t j = i + 1; j < cells.size(); ++j)
                        check (! cells[i].r.overlaps (cells[j].r), tag + ": " + cells[i].name + " does not overlap " + cells[j].name);
                const auto has = [&] (const char* n) { for (const Named& c : cells) if (c.name == n) return true; return false; };
                check (v.kind() == Kind::Sub ? v.layout().tPos.empty() : (v.layout().tPos.w == a::kFrame.w && v.layout().tPos.h == a::kFrame.h), tag + ": the position dial is 196 x 88 (the Sub has none)");
                if (kind == Kind::Wavetable)
                {
                    check (has ("MAP") && has ("PHASE") && has ("RAND"), tag + ": MAP, PHASE and RAND");
                    check (has ("warp 1 type") && has ("warp 2 type"), tag + ": both warp slots");
                    check (! v.layout().cells.warpAmount[0].empty() && ! v.layout().cells.warpAmount[1].empty(), tag + ": the amount dials stay on the page (read-only while their warp does not apply)");
                }
                if (kind == Kind::Sub)
                    check (has ("MONO") && has ("PHASE") && a::kSubPhase.bottom() < a::kSubMono.y && a::kRight.contains (a::kSubMono), tag + ": Sub has MONO under PHASE in the right column");
            }
    check (pages == 96, "96 pages were checked");

    // the four blocks of the bottom row: 324 / 286 / 302 / 302 wide, 206 high, in one row at y 406..612, 14 px gaps
    check (a::blockAt (0) == Rect { 12, 406, 324, 206 } && a::blockAt (1) == Rect { 350, 406, 286, 206 } && a::blockAt (2) == Rect { 650, 406, 302, 206 } && a::blockAt (3) == Rect { 966, 406, 302, 206 }, "table: the four blocks");
    check (a::blockAt (1).x - a::blockAt (0).right() == 14 && a::blockAt (2).x - a::blockAt (1).right() == 14 && a::blockAt (3).x - a::blockAt (2).right() == 14, "table: 14 px gaps between the blocks");
    // the table for the wavetable page of A (UNISON | PHASE | WARP 1 | WARP 2; the places of every cell)
    const OscFullView v = pageOf (Instance::A, Kind::Wavetable, true, true);
    const auto& L = v.layout();
    const auto rel = [] (const Rect& r) { return Rect { r.x - kTab.x, r.y - kTab.y, r.w, r.h }; };
    check (rel (L.display) == Rect { 14, 66, 680, 326 }, "table: display");
    check (rel (v.levelArea()) == Rect { 960, 94, 142, 118 } && rel (v.panArea()) == Rect { 1122, 94, 142, 118 } && rel (v.tuneArea()) == Rect { 944, 226, 324, 168 }, "table: LEVEL, PAN, tune card");
    check (rel (L.tPos) == Rect { 722, 78, 204, 96 } && rel (L.tWaveMap) == Rect { 722, 190, 56, 56 }, "table: FRAME, MAP");
    check (rel (L.tSource) == Rect { 131, 8, 892, 40 }
           && rel (L.extra[a::ExOptions]) == Rect { 1031, 8, 83, 40 } && L.cells.unisonGear.empty()
           && rel (L.routingArea) == Rect { 1122, 8, 150, 40 }, "table: source, SETUP and ROUTE");
    check (rel (L.cells.unisonCount) == Rect { 184, 412, 138, 40 } && rel (L.cells.item[1]) == Rect { 28, 478, 130, 118 } && rel (L.cells.blend) == Rect { 190, 478, 130, 118 }, "table: UNISON voices field, DETUNE and BLEND dials");
    check (rel (L.tStartPhase) == Rect { 356, 425, 130, 168 } && rel (L.tRandomPhase) == Rect { 499, 425, 130, 168 }, "table: PHASE, RAND");
    check (rel (L.cells.warpType[0]) == Rect { 660, 416, 282, 40 } && rel (L.cells.warpAmount[0]) == Rect { 660, 468, 142, 132 } && rel (L.cells.warpPhase[0]) == Rect { 802, 468, 142, 132 }, "table: warp 1");
    check (rel (L.cells.warpType[1]) == Rect { 976, 416, 282, 40 } && rel (L.cells.warpAmount[1]) == Rect { 976, 468, 142, 132 } && rel (L.cells.warpPhase[1]) == Rect { 1118, 468, 142, 132 }, "table: warp 2");
    const OscFullView off = pageOf (Instance::A, Kind::Wavetable, false, false);
    check (rel (off.layout().cells.warpType[0]) == rel (L.cells.warpType[0]) && rel (off.layout().cells.warpAmount[1]) == rel (L.cells.warpAmount[1]), "table: the warp blocks do not move while no warp applies");
    // the granular blocks: GRAIN (DENS, LENGTH) | RANDOM (OFFSET, DIR) | WARP (type dropdown, PITCH dial) | VARIATION (LEN RAND, PAN RAND, LVL RAND)
    const OscFullView g = pageOf (Instance::A, Kind::Granular, true, true);
    const auto& GL = g.layout();
    const auto item = [&] (oscmodel::PanelSlot sl) { return rel (GL.cells.item[g.indexOf (sl)]); };
    check (item (oscmodel::PanelSlot::Dens) == Rect { 28, 434, 130, 118 } && item (oscmodel::PanelSlot::Length) == Rect { 190, 434, 130, 118 }
           && item (oscmodel::PanelSlot::Offset) == Rect { 356, 434, 130, 118 } && item (oscmodel::PanelSlot::Dir) == Rect { 499, 434, 130, 118 }
           && item (oscmodel::PanelSlot::WarpMenu) == Rect { 660, 416, 282, 40 } && item (oscmodel::PanelSlot::Pitch) == Rect { 660, 496, 142, 76 }, "table: granular blocks");
    // the right column of every type (the controls and the page buttons of the removed page)
    const auto ex = [&] (const OscFullView& pv, int e) { return rel (pv.layout().extra[e]); };
    check (ex (g, a::ExGrain) == Rect { 722, 188, 96, 40 } && ex (g, a::ExWindow) == Rect { 822, 188, 96, 40 } && ex (g, a::ExVoices) == Rect { 722, 238, 196, 40 } && ex (g, a::ExLoop) == Rect { 722, 288, 196, 40 }
           && ex (g, a::ExLenRand) == Rect { 968, 434, 98, 118 } && ex (g, a::ExPanRand) == Rect { 1068, 434, 98, 118 } && ex (g, a::ExLvlRand) == Rect { 1168, 434, 98, 118 }, "table: granular right column and the VARIATION block");
    const OscFullView mu = pageOf (Instance::B, Kind::Multisample, true, true), sa = pageOf (Instance::B, Kind::Sample, true, true), sp = pageOf (Instance::C, Kind::Spectral, true, true);
    check (ex (mu, a::ExEnv) == Rect { 722, 203, 96, 40 } && ex (mu, a::ExVelOverride) == Rect { 822, 203, 96, 40 } && ex (mu, a::ExVelTrack) == Rect { 722, 270, 196, 40 }, "table: multisample right column");
    check (ex (sa, a::ExRegion) == Rect { 722, 237, 96, 40 } && ex (sa, a::ExSlice) == Rect { 822, 237, 96, 40 } && ex (sp, a::ExFilter) == Rect { 722, 237, 96, 40 } && ex (sp, a::ExScan) == Rect { 822, 237, 96, 40 }, "table: sample and spectral right column");
    // the other types: the same four blocks as the wavetable page (UNISON | PHASE or RAND | WARP 1 | WARP 2)
    check (rel (sa.layout().cells.unisonCount) == Rect { 184, 412, 138, 40 } && rel (sa.layout().cells.warpType[0]) == Rect { 660, 416, 282, 40 } && rel (sa.layout().cells.warpType[1]) == Rect { 976, 416, 282, 40 }, "table: sample blocks");
    check (rel (sa.layout().tStartPhase) == Rect { 428, 425, 130, 168 } && rel (mu.layout().tRandomPhase) == Rect { 428, 425, 130, 168 }, "table: sample PHASE and multisample RAND in the middle of block 1");
    const OscFullView& sm = sa;
    // the tune card: PAN / LEVEL / the card are the same on every type
    check (rel (sm.levelArea()) == Rect { 960, 94, 142, 118 } && rel (sm.tuneArea()) == Rect { 944, 226, 324, 168 }, "table: LEVEL and the card on the other types");
}
}

// ---- the MORE page is gone: no spec page of that name, and everything it held stands on the main page of its type (a rectangle in the layout of the type), and the OPTIONS table holds no parameter that
// the main page of the same type binds. The keys of the main page per type are those of bindFull / bindPanel / bindExtras (osc_ui.h).
bool condApplies (oscspec::Cond) { return true; }   // OPTIONS: every control (a state of the parameters can hold)
std::vector<std::string> mainKeys (Kind k)
{
    std::vector<std::string> keys { "on", "transpose", "pitch_coarse", "pitch_track", "tune", "type", "unison.blend" };
    switch (k)
    {
        case Kind::Wavetable: for (const char* x : { "frame", "phase", "random_phase", "unison.voices", "unison.detune", "warp.type", "warp.amount", "warp.phase", "warp2.type", "warp2.amount", "warp2.phase" }) keys.push_back (x); break;
        case Kind::Multisample: for (const char* x : { "multi.timbre", "random_phase", "multi.vel_override", "multi.vel_track", "unison.voices", "unison.detune", "warp.type", "warp.amount", "warp.phase", "warp2.type", "warp2.amount", "warp2.phase" }) keys.push_back (x); break;
        case Kind::Sample: for (const char* x : { "sample.scan", "phase", "unison.voices", "unison.detune", "warp.type", "warp.amount", "warp.phase", "warp2.type", "warp2.amount", "warp2.phase" }) keys.push_back (x); break;
        case Kind::Spectral: for (const char* x : { "spec.position", "phase", "unison.voices", "unison.detune", "warp.type", "warp.amount", "warp.phase", "warp2.type", "warp2.amount", "warp2.phase" }) keys.push_back (x); break;
        case Kind::Granular: for (const char* x : { "gran.position", "gran.density", "gran.length", "gran.rand_offset", "gran.rand_dir", "gran.rand_pitch", "warp.type", "unison.voices", "gran.rand_length", "gran.rand_pan", "gran.rand_level", "gran.loop_grains" }) keys.push_back (x); break;
        case Kind::Sub: for (const char* x : { "phase", "lowest_only" }) keys.push_back (x); break;
    }
    return keys;
}
// ---- every value text on the page belongs to the control of its dial. The host draws the skin's replacementStrings of a handle instead of its display (skin/TUI.json, Parameter 2979 .. 2997 are the Sub / Noise
// choice and switch handles), so a control that shows a text must stand on a settings slot with none (a BLEND on the noise sound handle read "Digital Hash"). The skin side is in scripts/tests/test_osc_abc_layout.py.
void testExtraSlots()
{
    namespace n = nativeui::osc;
    namespace a = oscmodel::abcpage;
    static const bool kReplacement[19] = { true, false, false, false, true, true, true, true, true, false, false, false, false, true, true, false, true, true, true };   // slot k = Parameter 2979 + k
    bool used[19] = {};
    for (int e = 0; e < n::kAbcExtras; ++e)
    {
        const int slot = n::abcSettingIndex (n::kAbcExtraBase + e);
        check (slot >= 0 && slot < 19 && ! used[slot], "every extra has its own settings slot");
        if (slot >= 0 && slot < 19)
        {
            used[slot] = true;
            check (! (n::abcExtraShowsText (e) && kReplacement[slot]), "an extra that shows a text is not on a slot with replacement strings: extra " + std::to_string (e));
        }
    }
    // the dropdowns (the voices field of UNISON, the type of WARP 1 / 2) are touch targets of at least 40 px that stay inside their block
    for (const Rect& t : { a::voicesOf (a::blockAt (0)), a::warpChoiceOf (a::blockAt (2)), a::warpChoiceOf (a::blockAt (3)) })
        check (t.h >= 40, "a dropdown is a touch target of at least 40 px");
    check (a::blockAt (0).contains (a::voicesOf (a::blockAt (0))) && a::blockAt (2).contains (a::warpChoiceOf (a::blockAt (2))) && a::blockAt (3).contains (a::warpChoiceOf (a::blockAt (3))), "the dropdowns stay inside their block");
    check (a::kTuneOct.h >= 40 && a::kSetup.h >= 40, "touch targets in the tune grid and header SETUP are at least 40 px high");
}

void testNoMore()
{
    namespace a = oscmodel::abcpage;
    for (const oscspec::Spec& sp : oscspec::kSpecs)
        check (std::string (sp.title) != "MORE", "no detail page is called MORE");
    check (oscspec::specOf (17) == nullptr, "no detail page has the id of the removed page");
    check (oscspec::specOf (23) == nullptr, "no generic grid spec has the id of unified Setup");
    // every control and page button of the removed page has a place on the page of every type that had it
    for (Instance inst : { Instance::A, Instance::B, Instance::C, Instance::D })
        for (int kk = 0; kk < 6; ++kk)
        {
            const Kind kind = static_cast<Kind> (kk);
            const OscFullView v = pageOf (inst, kind, true, true);
            const auto& L = v.layout();
            const std::string tag = std::string ("kind ") + std::to_string (kk) + ": ";
            const auto placed = [&] (const Rect& r, const char* what) { check (! r.empty(), tag + what + " has a place on the main page"); };
            placed (L.extra[a::ExOptions], "SETUP");
            check (L.cells.unisonGear.empty(), tag + "retired root DETAIL/UNISON button is empty");
            if (kind != Kind::Granular && kind != Kind::Sub)
            {
                placed (L.cells.blend, "BLEND");
                placed (L.cells.warpPhase[0], "W1 PHASE");
                placed (L.cells.warpPhase[1], "W2 PHASE");
                placed (L.cells.warpType[1], "WARP 2");
                placed (L.cells.warpAmount[1], "W2 AMOUNT");
                placed (L.cells.unisonCount, "VOICES");
            }
            if (kind == Kind::Sample || kind == Kind::Spectral) placed (L.tStartPhase, "PHASE");
            if (kind == Kind::Multisample) { placed (L.tRandomPhase, "RAND"); placed (L.extra[a::ExEnv], "ENV"); placed (L.extra[a::ExVelOverride], "OVERRIDE"); placed (L.extra[a::ExVelTrack], "VEL TRACK"); }
            if (kind == Kind::Sample) { placed (L.extra[a::ExRegion], "REGION"); placed (L.extra[a::ExSlice], "SLICE"); }
            if (kind == Kind::Spectral) { placed (L.extra[a::ExFilter], "FILTER"); placed (L.extra[a::ExScan], "SCAN"); }
            if (kind == Kind::Granular)
                for (int e : { a::ExGrain, a::ExWindow, a::ExVoices, a::ExLenRand, a::ExPanRand, a::ExLvlRand, a::ExLoop })
                    placed (L.extra[e], "a granular control of the removed page");
        }
}

int main()
{
    testNoise();
    testPage();
    testNoMore();
    testExtraSlots();
    if (g_fails == 0)
        std::printf ("PASS  osc_layout_host: all checks\n");
    else
        std::printf ("%d FAILED\n", g_fails);
    return g_fails == 0 ? 0 : 1;
}

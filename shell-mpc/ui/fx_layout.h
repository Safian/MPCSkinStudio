// SynthyBoy - MPC plugin-drawn layer: the TABLES of the effect pages (FxLayout). ONE mechanism for every effect the FX page can show: for each of the 13 effect types of the pool (kFxTypeChorus .. kFxTypeConvolve) and for
// the three splitters (kKindSplitterLh / Lmh / Ms, modules of the fixed chain without a type of the pool) a table of its controls in the standard rows of four cells. A ROW is one block of the effect and ONE Q group (in reading
// order: the rows of the page on Q 1 .. 16). A control is named by its ENGINE KEY ("chorus.rate"), so the name, the range, the unit and the choices come from the parameter table (one source of truth); the table says only
// where it stands and when it is live.
//
// THE RULE (one, for every effect): every control has a condition (a parameter of the same effect and the values of it the control does something under: `Live`; none = always).
//   1. A cell can hold TWO controls that exclude each other (RATE / DIVISION, TIME / DIVISION, COMB OFFSET / FORMANT X ...): the cell shows the one that is live, the other is not on the page.
//   2. A control that is not live is ALWAYS HIDDEN (bold cut, never dim): the live controls of a row stand together from the left (its Q group has fewer members), a row with nothing live is gone and the rows
//      below move up.
// FUNCTIONAL PANELS: panelsOf(kind) assigns every row to one named panel.
// Small effects show all rows together; larger effects group related parameters
// into two or three explicit tabs. Conditional rows compact within their panel.
// The display keeps its own renderer and yields space only for a dense panel.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "choice_names.h"
#include "synthyboy/fx_types.h"
#include "synthyboy/params.h"

namespace synthyboy_mpc { namespace ui { namespace fxl {

/** The pages of the effects: kind 1 .. 13 is a type of the pool (synthyboy::FxInstanceType), then the three splitters (modules of the fixed chain: item index 13 .. 15 of the racks, no type of the pool). */
constexpr int kKindSplitterLh = synthyboy::kNumFxInstanceTypes, kKindSplitterLmh = kKindSplitterLh + 1, kKindSplitterMs = kKindSplitterLh + 2;
constexpr int kNumKinds = kKindSplitterMs + 1;
constexpr int kMaxRows = 8, kMaxPageRows = 4;
constexpr int kMaxPanels = 3, kPanelChoices = 4, kPanelSlots = 10;

/** The condition a control is live under: the parameter `key` (of the same effect) rounds to one of the values whose bit is set in `modes`; key == nullptr: always live. */
struct Live
{
    const char* key = nullptr;
    uint32_t modes = 0;
    const char* key2 = nullptr;   // an optional second condition (both must hold): the second time of the Delay is live in the sync AND in a style that has a second time
    uint32_t modes2 = 0;
    bool always() const noexcept { return key == nullptr; }
    static bool in (uint32_t set, float plainValue) noexcept
    {
        const long v = std::lround (plainValue);
        return v >= 0 && v < 32 && ((set >> v) & 1u) != 0;
    }
    bool holds (float plainValue) const noexcept { return in (modes, plainValue); }
};

/** One control of a cell: its engine key, when it is live, and a label where the one of the engine would not read well (nullptr: derived from the engine's name). */
struct Alt
{
    const char* key = nullptr;
    Live live;
    const char* name = nullptr;
};
/** A cell: one control, or two that exclude each other (the first live one is shown). A cell without a key is empty. */
constexpr int kAlts = 3;   // the most controls that exclude each other in one cell (the compressor's THRESHOLD of the selected band: LOW / MID / HIGH)
struct Cell
{
    Alt alt[kAlts];
    Cell() = default;
    Cell (const Alt& a) { alt[0] = a; }   // a cell of one control
    Cell (const Alt& a, const Alt& b) { alt[0] = a; alt[1] = b; }
    Cell (const Alt& a, const Alt& b, const Alt& c) { alt[0] = a; alt[1] = b; alt[2] = c; }
};
/** The VIEW-LOCAL selector of the compressor (not an engine parameter, no Q slot): a cell whose control key is kViewBand is the BAND selector (LOW / MID / HIGH) of the editor, and the condition key kViewBand in a `Live`
    stands for the EFFECTIVE selected band (0 low, 1 mid, 2 high; the editor clamps the selection to the bands the mode has: single band = mid). */
constexpr const char* kViewBand = "@band";
inline bool isView (const char* key) noexcept { return key != nullptr && key[0] == '@'; }
struct Row
{
    Cell cell[4];
    const char* title = "";   // the name of the block: the name of the Q group on the Q-Link panel
};
struct Panel
{
    const char* name = nullptr;
    Cell choice[kPanelChoices];
    Cell slot[kPanelSlots];
};
struct Layout
{
    int kind = 0;
    const char* name = "";
    int numPanels = 1;
    Panel panel[kMaxPanels];
    int numRows = 0;
    Row row[kMaxRows];          // Q-Link groups (4 controls per row, in reading order)
    int rowPanel[kMaxRows] = {};
};

/** View-local functional panels. Rows own the Q groups; Panel::choice[0..3] and Panel::slot[0..9] own the fixed panel positions. */
struct Panels
{
    int count = 1;
    const char* names[kMaxPanels] = { "MAIN", nullptr, nullptr };
    int rows[kMaxRows] = {};
};

// the sync of the effects: 0 Free (Hz), 1 Tempo, 2 Tempo dotted, 3 Tempo triplet
constexpr uint32_t kSyncFree = 1u << 0, kSyncTempo = (1u << 1) | (1u << 2) | (1u << 3);
// every FX filter model but Formant (model 5; 27 models)
constexpr uint32_t kNotFormant = ((1u << 27) - 1u) & ~(1u << 5);
// the styles of the Delay (delay.style: 0 Mono, 1 Stereo, 2 Ping pong, 3 Mid ping pong, 4 Tap->Delay): every style but Mono reads the second time (core/engine/fx/fx_effects.h: the right side of Mono uses the left time)
constexpr uint32_t kStyleSecondTime = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);

namespace dsl {
inline Alt k (const char* key, const char* name = nullptr) { return Alt { key, {}, name }; }
inline Alt when (const char* key, const char* liveKey, uint32_t modes, const char* name = nullptr) { return Alt { key, Live { liveKey, modes }, name }; }
inline Alt when2 (const char* key, const char* liveKey, uint32_t modes, const char* liveKey2, uint32_t modes2, const char* name = nullptr) { return Alt { key, Live { liveKey, modes, liveKey2, modes2 }, name }; }
inline Cell triple (Alt a, Alt b, Alt c3) { return Cell (a, b, c3); }
/** The BAND selector cell: live while the compressor has more than one band (its `bands` mode is not Single band). */
inline Cell bandSelector() { return Cell (Alt { kViewBand, Live { "compressor.bands", (1u << 0) | (1u << 1) | (1u << 2) }, "BAND" }); }
inline Cell c (Alt a) { return Cell (a); }
inline Cell c (const char* key, const char* name = nullptr) { return c (k (key, name)); }
inline Cell pair (Alt a, Alt b) { return Cell (a, b); }
inline Cell none() { return Cell {}; }
inline Row row (const char* title, Cell a, Cell b = none(), Cell cc = none(), Cell d = none())
{
    Row r;
    r.title = title;
    r.cell[0] = a; r.cell[1] = b; r.cell[2] = cc; r.cell[3] = d;
    return r;
}
struct Choices { Cell c[kPanelChoices]; };
inline Choices ch (Cell a = none(), Cell b = none(), Cell cc = none(), Cell d = none()) { return Choices { { a, b, cc, d } }; }
inline Panel pan (const char* name, Choices cs,
                  Cell s0 = none(), Cell s1 = none(), Cell s2 = none(), Cell s3 = none(), Cell s4 = none(),
                  Cell s5 = none(), Cell s6 = none(), Cell s7 = none(), Cell s8 = none(), Cell s9 = none())
{
    Panel p;
    p.name = name;
    for (int i = 0; i < kPanelChoices; ++i)
        p.choice[i] = cs.c[i];
    p.slot[0] = s0; p.slot[1] = s1; p.slot[2] = s2; p.slot[3] = s3; p.slot[4] = s4;
    p.slot[5] = s5; p.slot[6] = s6; p.slot[7] = s7; p.slot[8] = s8; p.slot[9] = s9;
    return p;
}
/** RATE / DIVISION: the value that is live in the sync of the effect (`sync` the key of its sync). */
inline Cell rate (const char* rateKey, const char* divKey, const char* syncKey, const char* name = nullptr, const char* divName = nullptr)
{
    return pair (when (rateKey, syncKey, kSyncFree, name), when (divKey, syncKey, kSyncTempo, divName));
}
}

inline const Layout& layoutOf (int kind) noexcept
{
    using namespace dsl;
    static const Layout kAll[kNumKinds] = {
        // 0: none
        Layout { 0, "None", 1, { pan ("MAIN", ch()) }, 0, {}, {} },
        // 1: Chorus (12 params)
        Layout { synthyboy::kFxTypeChorus, "Chorus", 1, {
            pan ("MAIN",
                 ch (c ("chorus.voices", "VOICES"), c ("chorus.sync", "SYNC"), c (when ("chorus.division", "chorus.sync", kSyncTempo, "DIVISION"))),
                 c (when ("chorus.rate", "chorus.sync", kSyncFree, "RATE")), c ("chorus.depth", "DEPTH"), c ("chorus.delay1", "DELAY"), c ("chorus.feedback", "FEEDBACK"), c ("chorus.mix", "MIX"),
                 c ("chorus.delay2", "DELAY 2"), c ("chorus.filter_cutoff", "CUTOFF"), c ("chorus.filter_spread", "SPREAD"), c ("chorus.level", "LEVEL")) },
            3, {
                row ("MODULATION", rate ("chorus.rate", "chorus.division", "chorus.sync"), c ("chorus.sync"), c ("chorus.depth"), c ("chorus.feedback")),
                row ("VOICES & MIX", c ("chorus.voices"), c ("chorus.delay1"), c ("chorus.delay2"), c ("chorus.mix")),
                row ("FILTER & OUT", c ("chorus.filter_cutoff"), c ("chorus.filter_spread"), c ("chorus.level")) },
            { 0, 0, 0 } },
        // 2: Compressor (24 params)
        Layout { synthyboy::kFxTypeCompressor, "Compressor", 3, {
            pan ("MAIN",
                 ch (c ("compressor.bands", "BANDS"), c ("compressor.limit", "MODE"), bandSelector()),
                 c ("compressor.attack", "ATTACK"), c ("compressor.release", "RELEASE"),
                 triple (when ("compressor.low.upper_threshold", kViewBand, 1u << 0, "THRESH"),
                         when ("compressor.mid.upper_threshold", kViewBand, 1u << 1, "THRESH"),
                         when ("compressor.high.upper_threshold", kViewBand, 1u << 2, "THRESH")),
                 triple (when2 ("compressor.low.upper_ratio", kViewBand, 1u << 0, "compressor.limit", (1u << 0) | (1u << 2), "RATIO"),
                         when2 ("compressor.mid.upper_ratio", kViewBand, 1u << 1, "compressor.limit", (1u << 0) | (1u << 2), "RATIO"),
                         when2 ("compressor.high.upper_ratio", kViewBand, 1u << 2, "compressor.limit", (1u << 0) | (1u << 2), "RATIO")),
                 c ("compressor.mix", "MIX"),
                 c ("compressor.level", "LEVEL")),
            pan ("BANDS",
                 ch (),
                 c (when ("compressor.low.gain", "compressor.bands", (1u << 0) | (1u << 1), "LOW GAIN")),
                 c ("compressor.mid.gain", "MID GAIN"),
                 c (when ("compressor.high.gain", "compressor.bands", (1u << 0) | (1u << 2), "HIGH GAIN")),
                 c (when ("compressor.crossover_low", "compressor.bands", (1u << 0) | (1u << 1), "LOW XOVER")),
                 c (when ("compressor.crossover_high", "compressor.bands", (1u << 0) | (1u << 2), "HIGH XOVER")),
                 none(), none(),
                 c (when ("compressor.limit_latency_comp", "compressor.limit", 1u << 1, "LAT COMP"))),
            pan ("UPWARD",
                 ch (),
                 c (when ("compressor.low.lower_threshold", "compressor.bands", (1u << 0) | (1u << 1), "LOW THR")),
                 c (when ("compressor.low.lower_ratio", "compressor.bands", (1u << 0) | (1u << 1), "LOW RAT")),
                 c ("compressor.mid.lower_threshold", "MID THR"),
                 c ("compressor.mid.lower_ratio", "MID RAT"),
                 c (when ("compressor.high.lower_threshold", "compressor.bands", (1u << 0) | (1u << 2), "HIGH THR")),
                 c (when ("compressor.high.lower_ratio", "compressor.bands", (1u << 0) | (1u << 2), "HIGH RAT"))) },
            4, {
                row ("COMPRESSOR", c ("compressor.mix"), c ("compressor.attack"), c ("compressor.release"), c ("compressor.bands")),
                row ("BAND", c ("compressor.limit"),
                     triple (when ("compressor.low.upper_threshold", kViewBand, 1u << 0, "THRESH"),
                             when ("compressor.mid.upper_threshold", kViewBand, 1u << 1, "THRESH"),
                             when ("compressor.high.upper_threshold", kViewBand, 1u << 2, "THRESH")),
                     triple (when2 ("compressor.low.upper_ratio", kViewBand, 1u << 0, "compressor.limit", (1u << 0) | (1u << 2), "RATIO"),
                             when2 ("compressor.mid.upper_ratio", kViewBand, 1u << 1, "compressor.limit", (1u << 0) | (1u << 2), "RATIO"),
                             when2 ("compressor.high.upper_ratio", kViewBand, 1u << 2, "compressor.limit", (1u << 0) | (1u << 2), "RATIO")),
                     c ("compressor.level", "LEVEL")),
                row ("GAINS & XOVER", when ("compressor.low.gain", "compressor.bands", (1u << 0) | (1u << 1)), c ("compressor.mid.gain"),
                     when ("compressor.high.gain", "compressor.bands", (1u << 0) | (1u << 2)),
                     when ("compressor.crossover_low", "compressor.bands", (1u << 0) | (1u << 1), "LOW XOVER")),
                row ("UPWARD", when ("compressor.low.lower_threshold", "compressor.bands", (1u << 0) | (1u << 1), "LOW THR"),
                     when ("compressor.low.lower_ratio", "compressor.bands", (1u << 0) | (1u << 1), "LOW RAT"),
                     c ("compressor.mid.lower_threshold", "MID THR"), c ("compressor.mid.lower_ratio", "MID RAT")) },
            { 0, 0, 1, 2 } },
        // 3: Delay (14 params)
        Layout { synthyboy::kFxTypeDelay, "Delay", 2, {
            pan ("MAIN",
                 ch (c ("delay.style", "STYLE"), c ("delay.sync", "SYNC"),
                     c (when ("delay.division", "delay.sync", kSyncTempo, "DIV L")),
                     c (when2 ("delay.division2", "delay.sync", kSyncTempo, "delay.style", kStyleSecondTime, "DIV R"))),
                 c (when ("delay.time", "delay.sync", kSyncFree, "TIME L")),
                 c (when2 ("delay.time2", "delay.sync", kSyncFree, "delay.style", kStyleSecondTime, "TIME R")),
                 c ("delay.feedback", "FEEDBACK"), c ("delay.filter_cutoff", "CUTOFF"), c ("delay.mix", "MIX"),
                 c ("delay.filter_spread", "SPREAD")),
            pan ("OUTPUT",
                 ch (),
                 c ("delay.offset_left", "OFFSET L"), c ("delay.offset", "OFFSET R"), c ("delay.level", "LEVEL"), c ("delay.hq", "HQ")) },
            3, {
                row ("TIME", c ("delay.style"), c ("delay.sync"),
                     pair (when ("delay.time", "delay.sync", kSyncFree), when ("delay.division", "delay.sync", kSyncTempo)),
                     pair (when2 ("delay.time2", "delay.sync", kSyncFree, "delay.style", kStyleSecondTime), when2 ("delay.division2", "delay.sync", kSyncTempo, "delay.style", kStyleSecondTime))),
                row ("FEEDBACK & MIX", c ("delay.feedback"), c ("delay.filter_cutoff"), c ("delay.filter_spread"), c ("delay.mix")),
                row ("OUTPUT", c ("delay.offset_left", "OFFSET L"), c ("delay.offset", "OFFSET R"), c ("delay.level"), c ("delay.hq", "HQ")) },
            { 0, 0, 1 } },
        // 4: Distortion (9 params)
        Layout { synthyboy::kFxTypeDistortion, "Distortion", 1, {
            pan ("MAIN",
                 ch (c ("distortion.type", "TYPE"), c ("distortion.filter_order", "FILTER")),
                 c ("distortion.drive", "DRIVE"), c ("distortion.mix", "MIX"), c ("distortion.level", "LEVEL"), none(), none(),
                 c (when ("distortion.filter_cutoff", "distortion.filter_order", (1u << 1) | (1u << 2), "CUTOFF")),
                 c (when ("distortion.filter_resonance", "distortion.filter_order", (1u << 1) | (1u << 2), "RESO")),
                 c (when ("distortion.filter_blend", "distortion.filter_order", (1u << 1) | (1u << 2), "BLEND")),
                 none(),
                 c (when ("distortion.filter_keytrack", "distortion.filter_order", (1u << 1) | (1u << 2), "KEY TRACK"))) },
            3, {
                row ("DISTORTION", c ("distortion.type"), c ("distortion.drive"), c ("distortion.mix"), c ("distortion.level")),
                row ("FILTER", c ("distortion.filter_order"),
                     when ("distortion.filter_cutoff", "distortion.filter_order", (1u << 1) | (1u << 2)),
                     when ("distortion.filter_resonance", "distortion.filter_order", (1u << 1) | (1u << 2)),
                     when ("distortion.filter_blend", "distortion.filter_order", (1u << 1) | (1u << 2))),
                row ("TRACK", when ("distortion.filter_keytrack", "distortion.filter_order", (1u << 1) | (1u << 2))) },
            { 0, 0, 0 } },
        // 5: EQ (18 params)
        Layout { synthyboy::kFxTypeEq, "EQ", 3, {
            pan ("MAIN",
                 ch (c ("eq.law", "BAND SHAPE")),
                 c ("eq.low.cutoff", "LOW FREQ"),
                 c (when ("eq.low.gain", "eq.low.mode", 1u << 0, "LOW GAIN")),
                 c ("eq.mid.cutoff", "MID FREQ"),
                 c (when ("eq.mid.gain", "eq.mid.mode", 1u << 0, "MID GAIN")),
                 c ("eq.high.cutoff", "HIGH FREQ"),
                 c (when ("eq.high.gain", "eq.high.mode", 1u << 0, "HIGH GAIN")),
                 c ("eq.level", "LEVEL")),
            pan ("TONE",
                 ch (c ("eq.low.mode", "LOW MODE"), c ("eq.mid.mode", "MID MODE"), c ("eq.high.mode", "HIGH MODE")),
                 c ("eq.low.resonance", "LOW RESO"), c ("eq.mid.resonance", "MID RESO"), c ("eq.high.resonance", "HIGH RESO")),
            pan ("MID 2",
                 ch (c ("eq.mid2.mode", "MID 2 MODE")),
                 c (when ("eq.mid2.cutoff", "eq.mid2.mode", (1u << 1) | (1u << 2), "MID 2 FREQ")),
                 c (when ("eq.mid2.gain", "eq.mid2.mode", 1u << 1, "MID 2 GAIN")),
                 c (when ("eq.mid2.resonance", "eq.mid2.mode", (1u << 1) | (1u << 2), "MID 2 RESO"))) },
            4, {
                row ("LOW & MID", c ("eq.low.cutoff", "LOW FREQ"), when ("eq.low.gain", "eq.low.mode", 1u << 0, "LOW GAIN"),
                     c ("eq.mid.cutoff", "MID FREQ"), when ("eq.mid.gain", "eq.mid.mode", 1u << 0, "MID GAIN")),
                row ("HIGH & OUT", c ("eq.high.cutoff", "HIGH FREQ"), when ("eq.high.gain", "eq.high.mode", 1u << 0, "HIGH GAIN"),
                     c ("eq.level"), c ("eq.law")),
                row ("RESONANCE", c ("eq.low.resonance", "LOW RESO"), c ("eq.mid.resonance", "MID RESO"), c ("eq.high.resonance", "HIGH RESO")),
                row ("MID 2", c ("eq.mid2.mode"), when ("eq.mid2.cutoff", "eq.mid2.mode", (1u << 1) | (1u << 2), "MID 2 FREQ"),
                     when ("eq.mid2.gain", "eq.mid2.mode", 1u << 1, "MID 2 GAIN"), when ("eq.mid2.resonance", "eq.mid2.mode", (1u << 1) | (1u << 2), "MID 2 RESO")) },
            { 0, 0, 1, 2 } },
        // 6: FX Filter (18 params); the formant model (bit 5) reads none of CUTOFF, RESO, DRIVE, BLEND, KEY TRACK and VAR, so those cells are live in every other model
        Layout { synthyboy::kFxTypeFilter, "FX Filter", 2, {
            pan ("MAIN",
                 ch (c ("fxfilter.style", "STYLE")),
                 pair (when ("fxfilter.cutoff", "fxfilter.model", kNotFormant, "CUTOFF"), when ("fxfilter.formant.x", "fxfilter.model", 1u << 5, "FORMANT X")),
                 pair (when ("fxfilter.resonance", "fxfilter.model", kNotFormant, "RESO"), when ("fxfilter.formant.y", "fxfilter.model", 1u << 5, "FORMANT Y")),
                 pair (when ("fxfilter.drive", "fxfilter.model", kNotFormant, "DRIVE"), when ("fxfilter.formant.transpose", "fxfilter.model", 1u << 5, "F. TRANS")),
                 c ("fxfilter.mix", "MIX"),
                 pair (when ("fxfilter.blend", "fxfilter.model", kNotFormant, "BLEND"), when ("fxfilter.formant.spread", "fxfilter.model", 1u << 5, "F. SPREAD")),
                 pair (when ("fxfilter.keytrack", "fxfilter.model", kNotFormant, "KEY TRACK"), when ("fxfilter.formant.resonance", "fxfilter.model", 1u << 5, "F. RESO")),
                 c (when ("fxfilter.comb_offset", "fxfilter.model", 1u << 6, "COMB OFF"))),
            pan ("SHAPE",
                 ch (),
                 c ("fxfilter.level", "LEVEL"), c ("fxfilter.pan", "PAN"), c (when ("fxfilter.var", "fxfilter.model", kNotFormant, "VAR")), c ("fxfilter.clean_mode", "CLEAN")) },
            4, {
                row ("FILTER", c ("fxfilter.model"), c ("fxfilter.style"), c (when ("fxfilter.cutoff", "fxfilter.model", kNotFormant)), c (when ("fxfilter.resonance", "fxfilter.model", kNotFormant, "RESO"))),
                row ("DRIVE & SHAPE", c (when ("fxfilter.drive", "fxfilter.model", kNotFormant)), c ("fxfilter.mix"), c (when ("fxfilter.blend", "fxfilter.model", kNotFormant)), c (when ("fxfilter.keytrack", "fxfilter.model", kNotFormant, "KEY TRACK"))),
                row ("OUTPUT", c ("fxfilter.level"), c ("fxfilter.pan"), c (when ("fxfilter.var", "fxfilter.model", kNotFormant)), c ("fxfilter.clean_mode", "CLEAN")),
                row ("FORMANT", pair (when ("fxfilter.comb_offset", "fxfilter.model", 1u << 6, "COMB OFF"), when ("fxfilter.formant.x", "fxfilter.model", 1u << 5)),
                     when ("fxfilter.formant.y", "fxfilter.model", 1u << 5),
                     when ("fxfilter.formant.resonance", "fxfilter.model", 1u << 5),
                     when ("fxfilter.formant.spread", "fxfilter.model", 1u << 5)) },
            { 0, 0, 1, 1 } },
        // 7: Flanger (9 params)
        Layout { synthyboy::kFxTypeFlanger, "Flanger", 1, {
            pan ("MAIN",
                 ch (c ("flanger.sync", "SYNC"), c (when ("flanger.division", "flanger.sync", kSyncTempo, "DIVISION"))),
                 c (when ("flanger.rate", "flanger.sync", kSyncFree, "RATE")), c ("flanger.depth", "DEPTH"), c ("flanger.center", "CENTER"), c ("flanger.feedback", "FEEDBACK"), c ("flanger.mix", "MIX"),
                 c ("flanger.phase_offset", "PHASE"), c ("flanger.level", "LEVEL")) },
            2, {
                row ("MODULATION", rate ("flanger.rate", "flanger.division", "flanger.sync"), c ("flanger.sync"), c ("flanger.depth"), c ("flanger.center")),
                row ("FEEDBACK & OUT", c ("flanger.feedback"), c ("flanger.phase_offset", "PHASE"), c ("flanger.mix"), c ("flanger.level")) },
            { 0, 0 } },
        // 8: Phaser (11 params)
        Layout { synthyboy::kFxTypePhaser, "Phaser", 1, {
            pan ("MAIN",
                 ch (c ("phaser.sync", "SYNC"), c (when ("phaser.division", "phaser.sync", kSyncTempo, "DIVISION"))),
                 c (when ("phaser.rate", "phaser.sync", kSyncFree, "RATE")), c ("phaser.depth", "DEPTH"), c ("phaser.center", "CENTER"), c ("phaser.feedback", "FEEDBACK"), c ("phaser.mix", "MIX"),
                 c ("phaser.phase_offset", "PHASE"), c ("phaser.depth2", "DEPTH 2"), c ("phaser.blend", "BLEND"), c ("phaser.level", "LEVEL")) },
            3, {
                row ("MODULATION", rate ("phaser.rate", "phaser.division", "phaser.sync"), c ("phaser.sync"), c ("phaser.depth"), c ("phaser.center")),
                row ("FEEDBACK & OUT", c ("phaser.feedback"), c ("phaser.phase_offset", "PHASE"), c ("phaser.mix"), c ("phaser.level")),
                row ("SWEEP", c ("phaser.depth2", "DEPTH 2"), c ("phaser.blend")) },
            { 0, 0, 0 } },
        // 9: Reverb (21 editable params)
        Layout { synthyboy::kFxTypeReverb, "Reverb", 3, {
            pan ("MAIN",
                 ch (c ("reverb.type", "ALGORITHM"), c (when ("reverb.room", "reverb.type", 1u << 4, "ROOM"))),
                 c ("reverb.predelay", "PRE-DELAY"), c ("reverb.decay", "DECAY"), c ("reverb.high_shelf_gain", "DAMP"), c ("reverb.width", "WIDTH"), c ("reverb.mix", "MIX")),
            pan ("TONE",
                 ch (),
                 c ("reverb.pre_low_cut", "PRE LOW"), c ("reverb.pre_high_cut", "PRE HIGH"), c ("reverb.low_shelf_cutoff", "LOW FREQ"),
                 c ("reverb.low_shelf_gain", "LOW DAMP"), c ("reverb.high_shelf_cutoff", "HIGH FREQ"),
                 c ("reverb.size", "SIZE"), c ("reverb.level", "LEVEL"), none(), none(), c ("reverb.force_enable", "FORCE ON")),
            pan ("MOD",
                 ch (),
                 c ("reverb.er_size", "ER SIZE"), c ("reverb.diff_a", "DIFF A"), c ("reverb.diff_b", "DIFF B"),
                 c (when ("reverb.feedback", "reverb.type", (1u << 4) | (1u << 5), "FEEDBACK")), none(),
                 c ("reverb.chorus_amount", "CHORUS AMT"), c ("reverb.chorus_rate", "CHORUS RATE")) },
            4, {
                row ("REVERB", c ("reverb.predelay", "PRE-DELAY"), c ("reverb.decay", "DECAY"), c ("reverb.high_shelf_gain", "DAMP"), c ("reverb.width", "WIDTH")),
                row ("MIX & SPACE", c ("reverb.mix", "MIX"), c ("reverb.type", "ALGORITHM"), c ("reverb.size", "SIZE"), c ("reverb.level", "LEVEL")),
                row ("INPUT & LOW", c ("reverb.pre_low_cut", "PRE LOW"), c ("reverb.pre_high_cut", "PRE HIGH"), c ("reverb.low_shelf_cutoff", "LOW FREQ"), c ("reverb.low_shelf_gain", "LOW DAMP")),
                row ("DIFFUSION & MOD", c ("reverb.er_size", "ER SIZE"), c ("reverb.diff_a", "DIFF A"), c ("reverb.chorus_amount", "CHORUS AMT"), c ("reverb.chorus_rate", "CHORUS RATE")) },
            { 0, 0, 1, 2 } },
        // 10: Hyper / Dimension (8 params)
        Layout { synthyboy::kFxTypeHyperDimension, "Hyper/Dimension", 1, {
            pan ("MAIN",
                 ch (c ("hyperdim.unison", "UNISON")),
                 c ("hyperdim.rate", "RATE"), c ("hyperdim.detune", "DETUNE"), c ("hyperdim.mix", "HYPER MIX"), c ("hyperdim.dim_size", "DIM SIZE"), c ("hyperdim.dim_mix", "DIM MIX"),
                 none(), c ("hyperdim.level", "LEVEL"), none(), c ("hyperdim.retrig", "RETRIG")) },
            2, {
                row ("HYPER", c ("hyperdim.rate"), c ("hyperdim.unison"), c ("hyperdim.detune"), c ("hyperdim.retrig", "RETRIG")),
                row ("DIMENSION", c ("hyperdim.dim_size", "DIM SIZE"), c ("hyperdim.dim_mix", "DIM MIX"), c ("hyperdim.mix", "HYPER MIX"), c ("hyperdim.level", "LEVEL")) },
            { 0, 0 } },
        // 11: Utility (10 params)
        Layout { synthyboy::kFxTypeUtility, "Utility", 1, {
            pan ("MAIN",
                 ch (),
                 c ("utility.width", "WIDTH"), c ("utility.pan", "PAN"), c ("utility.hpf", "HPF"), c ("utility.lpf", "LPF"), c ("utility.mix", "MIX"),
                 c (when ("utility.mono_freq", "utility.mono_bass", 1u << 1, "MONO FREQ")), c ("utility.level", "LEVEL"),
                 c ("utility.mono_bass", "MONO BASS"), c ("utility.polarity_l", "POL L"), c ("utility.polarity_r", "POL R")) },
            3, {
                row ("STEREO & FILTERS", c ("utility.width"), c ("utility.pan"), c ("utility.hpf", "HPF"), c ("utility.lpf", "LPF")),
                row ("MONO & MIX", c ("utility.mono_bass", "MONO BASS"), when ("utility.mono_freq", "utility.mono_bass", 1u << 1, "MONO FREQ"), c ("utility.mix"), c ("utility.level")),
                row ("POLARITY", c ("utility.polarity_l", "POL L"), c ("utility.polarity_r", "POL R")) },
            { 0, 0, 0 } },
        // 12: Bode (14 params)
        Layout { synthyboy::kFxTypeBode, "Bode", 2, {
            pan ("SHIFT",
                 ch (),
                 c ("bode.shift", "SHIFT"), c ("bode.range", "RANGE"), c ("bode.dir", "DIRECTION"), c ("bode.balance", "BALANCE"), c ("bode.feed", "FEEDBACK"),
                 c ("bode.mix", "MIX"), c ("bode.level", "LEVEL")),
            pan ("DELAY",
                 ch (c ("bode.sync", "SYNC"), c (when ("bode.division", "bode.sync", kSyncTempo, "DIVISION"))),
                 c (when ("bode.delay", "bode.sync", kSyncFree, "DELAY")), c ("bode.blur", "BLUR"), c ("bode.width", "WIDTH"), none(), none(),
                 none(), none(), c ("bode.mono_input", "MONO IN"), c ("bode.retrig", "RETRIG")) },
            4, {
                row ("SHIFT", c ("bode.shift"), c ("bode.range"), c ("bode.dir", "DIRECTION"), c ("bode.balance")),
                row ("FEEDBACK & MIX", c ("bode.feed", "FEEDBACK"), c ("bode.mix"), c ("bode.level")),
                row ("DELAY", rate ("bode.delay", "bode.division", "bode.sync", "DELAY", "DIVISION"), c ("bode.sync"), c ("bode.blur"), c ("bode.width")),
                row ("STEREO", c ("bode.mono_input", "MONO IN"), c ("bode.retrig", "RETRIG")) },
            { 0, 0, 1, 1 } },
        // 13: Convolve (14 params)
        Layout { synthyboy::kFxTypeConvolve, "Convolve", 2, {
            pan ("MAIN",
                 ch (c ("convolve.ir", "IMPULSE"), c ("convolve.law", "SCALING"), c ("convolve.sync", "SYNC"),
                     c (when ("convolve.division", "convolve.sync", kSyncTempo, "DIVISION"))),
                 c (when ("convolve.predelay", "convolve.sync", kSyncFree, "PRE-DELAY")), c ("convolve.size", "SIZE"), c ("convolve.tone", "TONE"),
                 c ("convolve.attack", "ATTACK"), c ("convolve.decay", "DECAY"),
                 c ("convolve.mix", "MIX")),
            pan ("TAIL",
                 ch (),
                 c ("convolve.damp", "DAMP"), c ("convolve.ir_gain", "IR GAIN"), c ("convolve.level", "LEVEL"), c ("convolve.phi_min", "MIN PHASE")) },
            4, {
                row ("IMPULSE", c ("convolve.ir"), c ("convolve.size"), c ("convolve.tone"),
                     rate ("convolve.predelay", "convolve.division", "convolve.sync", "PRE-DELAY", "PRE-DELAY")),
                row ("ENVELOPE", c ("convolve.attack"), c ("convolve.decay"), c ("convolve.mix"), c ("convolve.law", "SCALING")),
                row ("TAIL", c ("convolve.sync"), c ("convolve.phi_min", "MIN PHASE"), c ("convolve.damp", "DAMP"), c ("convolve.ir_gain", "IR GAIN")),
                row ("OUTPUT", c ("convolve.level")) },
            { 0, 0, 1, 1 } },
        // 14: Splitter L/H (4 params, Row 2 Slots 5..8)
        Layout { kKindSplitterLh, "Splitter L/H", 1, {
            pan ("MAIN",
                 ch (),
                 none(), none(), none(), none(), none(),
                 c ("splitter_lh.freq", "SPLIT FREQ"), c ("splitter_lh.level", "LEVEL"), c ("splitter_lh.low_bypass", "LOW BYPASS"), c ("splitter_lh.high_bypass", "HIGH BYPASS")) },
            1, {
                row ("SPLIT", c ("splitter_lh.freq", "SPLIT FREQ"), c ("splitter_lh.low_bypass", "LOW BYPASS"), c ("splitter_lh.high_bypass", "HIGH BYPASS"), c ("splitter_lh.level", "LEVEL")) },
            { 0 } },
        // 15: Splitter L/M/H (6 params, 2 tabs SPLIT | BYPASS, Row 2 Slots 5..9)
        Layout { kKindSplitterLmh, "Splitter L/M/H", 2, {
            pan ("SPLIT",
                 ch (),
                 none(), none(), none(), none(), none(),
                 c ("splitter_lmh.freq_low", "LOW SPLIT"), c ("splitter_lmh.freq_high", "HIGH SPLIT"), none(), c ("splitter_lmh.level", "LEVEL")),
            pan ("BYPASS",
                 ch (),
                 none(), none(), none(), none(), none(),
                 none(), none(), c ("splitter_lmh.low_bypass", "LOW BYPASS"), c ("splitter_lmh.mid_bypass", "MID BYPASS"), c ("splitter_lmh.high_bypass", "HIGH BYPASS")) },
            2, {
                row ("SPLIT", c ("splitter_lmh.freq_low", "LOW SPLIT"), c ("splitter_lmh.freq_high", "HIGH SPLIT"), c ("splitter_lmh.level", "LEVEL")),
                row ("BYPASS", c ("splitter_lmh.low_bypass", "LOW BYPASS"), c ("splitter_lmh.mid_bypass", "MID BYPASS"), c ("splitter_lmh.high_bypass", "HIGH BYPASS")) },
            { 0, 1 } },
        // 16: Splitter M/S (3 params, Row 2 Slots 6..8)
        Layout { kKindSplitterMs, "Splitter M/S", 1, {
            pan ("MAIN",
                 ch (),
                 none(), none(), none(), none(), none(),
                 none(), c ("splitter_ms.level", "LEVEL"), c ("splitter_ms.mid_bypass", "MID BYPASS"), c ("splitter_ms.side_bypass", "SIDE BYPASS")) },
            1, {
                row ("MID / SIDE", c ("splitter_ms.mid_bypass", "MID BYPASS"), c ("splitter_ms.side_bypass", "SIDE BYPASS"), c ("splitter_ms.level", "LEVEL")) },
            { 0 } },
    };
    return kAll[kind >= 0 && kind < kNumKinds ? kind : 0];
}

inline Panels panelsOf (int kind) noexcept
{
    const Layout& l = layoutOf (kind);
    Panels p;
    p.count = std::clamp (l.numPanels, 1, kMaxPanels);
    for (int i = 0; i < kMaxPanels; ++i)
        p.names[i] = i < p.count ? l.panel[i].name : nullptr;
    for (int r = 0; r < kMaxRows; ++r)
        p.rows[r] = l.rowPanel[r];
    return p;
}

// THE RACKS OF THE BANDS (engine racks 3 .. 9, docs/params.json "FX / Racks"): rack 3 L/H low, 4 L/H high, 5 L/M/H low, 6 mid, 7 high, 8 M/S mid, 9 M/S side. Only the 13 modules of instance 0 that are no splitters sit in
// them (the slots of the pool and the splitters stay in Main / Bus 1 / Bus 2).
constexpr int kFirstBandRack = 3, kNumBandRacks = 7, kNumRacks = kFirstBandRack + kNumBandRacks;
/** The bands of a splitter kind (kKindSplitter*): 2, 3, 2; 0 for any other kind. */
inline int bandsOfSplitter (int kind) noexcept { return kind == kKindSplitterLmh ? 3 : (kind == kKindSplitterLh || kind == kKindSplitterMs ? 2 : 0); }
/** The engine rack of band `band` of the splitter `kind`, -1 where there is none. */
inline int bandRack (int kind, int band) noexcept
{
    if (band < 0 || band >= bandsOfSplitter (kind))
        return -1;
    return kFirstBandRack + (kind == kKindSplitterLh ? 0 : (kind == kKindSplitterLmh ? 2 : 5)) + band;
}
/** The splitter kind and the band of a band rack (3 .. 9); false for the buses. */
inline bool bandOfRack (int rack, int& kind, int& band) noexcept
{
    if (rack < kFirstBandRack || rack >= kNumRacks)
        return false;
    const int r = rack - kFirstBandRack;
    kind = r < 2 ? kKindSplitterLh : (r < 5 ? kKindSplitterLmh : kKindSplitterMs);
    band = r < 2 ? r : (r < 5 ? r - 2 : r - 5);
    return true;
}
/** The name of a band: LOW / HIGH, LOW / MID / HIGH, MID / SIDE. */
inline const char* bandName (int kind, int band) noexcept
{
    static const char* const kLh[2] = { "LOW", "HIGH" };
    static const char* const kLmh[3] = { "LOW", "MID", "HIGH" };
    static const char* const kMs[2] = { "MID", "SIDE" };
    if (band < 0 || band >= bandsOfSplitter (kind))
        return "";
    return kind == kKindSplitterLmh ? kLmh[band] : (kind == kKindSplitterLh ? kLh[band] : kMs[band]);
}
/** The name of a rack as the rack switch and the tag of a card show it: MAIN, BUS 1, BUS 2, L/H LOW ... M/S SIDE. */
inline const char* rackName (int rack) noexcept
{
    static const char* const k[kNumRacks] = { "MAIN", "BUS 1", "BUS 2", "L/H LOW", "L/H HIGH", "L/M/H LOW", "L/M/H MID", "L/M/H HIGH", "M/S MID", "M/S SIDE" };
    return rack >= 0 && rack < kNumRacks ? k[rack] : "";
}

/** The name the panel of the effect gives the control of `key` (the label on the screen), or null when no panel names it: a control has ONE label, the Q-Link rows and the host's parameter names use it too. */
inline const char* panelNameOf (const char* key) noexcept
{
    if (key == nullptr)
        return nullptr;
    for (int kind = 1; kind < kNumKinds; ++kind)
    {
        const Layout& l = layoutOf (kind);
        for (int p = 0; p < std::clamp (l.numPanels, 1, kMaxPanels); ++p)
        {
            for (const Cell& c : l.panel[p].choice)
                for (const Alt& a : c.alt)
                    if (a.key != nullptr && a.name != nullptr && std::strcmp (a.key, key) == 0)
                        return a.name;
            for (const Cell& c : l.panel[p].slot)
                for (const Alt& a : c.alt)
                    if (a.key != nullptr && a.name != nullptr && std::strcmp (a.key, key) == 0)
                        return a.name;
        }
    }
    return nullptr;
}

/** The label of a control: the table's name, else the name the panel gives it (one label per control), else the engine's name for it in capitals without the name of its effect in front ("Delay Time" -> TIME); the laws and types with their own label (choice_names.h). */
inline void controlName (const Alt& a, const synthyboy::ParamInfo& pi, const char* typeName, char* out, size_t cap)
{
    const char* named = a.name != nullptr ? a.name : panelNameOf (a.key);
    if (named != nullptr)
    {
        std::snprintf (out, cap, "%.*s", static_cast<int> (cap) - 1, named);
        return;
    }
    if (const char* lab = shownLabel (pi.key))
    {
        std::snprintf (out, cap, "%.*s", static_cast<int> (cap) - 1, lab);
        return;
    }
    std::string s = pi.name != nullptr ? pi.name : "";
    const char* prefixes[] = { typeName, "Compressor", "Distortion", "EQ", "Delay", "Chorus", "Flanger", "Phaser", "Reverb", "FX Filter", "Hyper", "Utility", "Bode", "Convolve" };
    for (const char* pre : prefixes)
    {
        const size_t n = pre != nullptr ? std::strlen (pre) : 0;
        if (n > 0 && s.size() > n + 1 && s.compare (0, n, pre) == 0 && s[n] == ' ')
        {
            s = s.substr (n + 1);
            break;
        }
    }
    for (char& ch : s)
        ch = static_cast<char> (std::toupper (static_cast<unsigned char> (ch)));
    std::snprintf (out, cap, "%.*s", static_cast<int> (cap) - 1, s.c_str());
}

}}} // namespace synthyboy_mpc::ui::fxl

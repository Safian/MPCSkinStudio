// SynthyBoy - MPC overlay: the PANEL PRESETS of the oscillator pages as plain DATA (the C++ layer has no UI elements): the slots of the parts, the grid cells and blocks of every full screen and detail
// page of an oscillator, and the Q groups (four slots each). Nothing here draws or handles a control.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace synthyboy_mpc { namespace overlay { namespace oscmodel {

/** The place of a part in a preset: the owner finds a child by it (`KnobPanel::part (slot)`). */
enum class PanelSlot : uint8_t { WtPos, Unison, Detune, Warp, WarpMenu, Scan, Dens, Length, Offset, Dir, Pitch, Filter,
                                 Mode, Stack, Width, Range, WtSpread, Warp1Spread, Warp2Spread, Amount, AmountRand, Skew, SkewRand, Shape, Timbre, Start, Delay, Attack, Hold, Decay, Sustain, Release, Override,
                                 NoiseType, NoiseStart, NoiseRand, NoiseLoop, NoiseBounce,
                                 NoiseStereo, NoiseEnvelope,
                                 FilterBlend,
                                 SampleScan, SpecPos, Span,
                                 Fin, NoisePitch, NoiseFine, NoiseKey,
                                 Count };
enum class PartKind : uint8_t { Dial, Unison, WarpPair, Menu, Choice, Toggle, Number };   // Number: a whole-number field (FIN, the noise's PITCH and FINE)

/** One part of a preset: what, which slot, its label, and the cells it covers in the grid. */
struct PanelItem
{
    PartKind kind;
    PanelSlot slot;
    const char* label;
    uint8_t col, row, colSpan, rowSpan;
    bool bipolar;
    uint8_t block = 0;   // in a preset with blocks: the block the cells belong to (the cells are those of the block's inner grid)
};

/** A titled, bordered block of a preset (one Q group): its cells in the outer grid of the preset and its own inner grid for the items. */
struct PanelBlock
{
    const char* title;
    uint8_t col, row, colSpan, rowSpan;
    uint8_t innerCols, innerRows;
    uint8_t firstRowH = 0;   // > 0: the first row of the block's inner grid is this many pixels high (a row of steppers), the other rows share the rest
};

/** A preset: the grid and its parts. */
/** The four values of one Q group by slot (Count = an empty place). */
struct QSpec { PanelSlot slot[4]; };

struct PanelPreset
{
    const char* name;
    int cols, rows;
    const PanelItem* items;
    int numItems;
    const QSpec* q = nullptr;   // the Q groups of the preset (a DetailPage activates them one at a time)
    int numQ = 0;
    int displayH = 0;           // a DetailPage: the height of the display area above the grid (0: none)
    const PanelBlock* blocks = nullptr;   // the full screen's bottom band: blocks side by side, each with a title and a thin outline (the grid of the preset is the grid of the blocks)
    int numBlocks = 0;
};

namespace presets
{
constexpr PanelItem kGrainDetailItems[] = {
    { PartKind::Choice, PanelSlot::Shape, "SHAPE", 0, 0, 4, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Amount, "AMOUNT", 0, 1, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::AmountRand, "AMT RAND", 1, 1, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Skew, "SKEW", 2, 1, 1, 1, true, 0 },
    { PartKind::Dial, PanelSlot::SkewRand, "SKEW RAND", 3, 1, 1, 1, false, 0 },
};
constexpr PanelBlock kGrainDetailBlocks[] = { { "WINDOW", 0, 0, 1, 1, 4, 2, 64 } };
constexpr QSpec kGrainDetailQ[] = { { { PanelSlot::Amount, PanelSlot::AmountRand, PanelSlot::Skew, PanelSlot::SkewRand } },
                                    { { PanelSlot::Shape, PanelSlot::Count, PanelSlot::Count, PanelSlot::Count } } };
// The bottom band of the full screen of an oscillator (screen.h): the blocks UNISON (the unison box, DETUNE and FIN) and WARP at the right (wavetable: both warps; multisample, sample, spectral: warp 1 only, the screen says `setSingle`; WARP 2 and the PHASE knobs are behind MORE).
// The first Q group (Basic: TYPE, SOURCE, the position knob, OCT) is the top row (OscTopRow).
constexpr PanelBlock kWavetableBlocks[] = { { "UNISON", 0, 0, 1, 1, 3, 2 }, { "WARP", 1, 0, 1, 1, 1, 1 } };
constexpr PanelItem kWavetableFullItems[] = {
    { PartKind::Unison, PanelSlot::Unison, "", 0, 0, 1, 2, false, 0 },
    { PartKind::Dial, PanelSlot::Detune, "DETUNE", 1, 0, 1, 2, false, 0 },
    { PartKind::Number, PanelSlot::Fin, "FIN", 2, 0, 1, 1, false, 0 },
    { PartKind::WarpPair, PanelSlot::Warp, "", 0, 0, 1, 1, false, 1 },
};
constexpr QSpec kWavetableFullQ[] = { { { PanelSlot::Unison, PanelSlot::Detune, PanelSlot::Fin, PanelSlot::Count } } };
// the spectral type has no FIN in the default view (it is behind MORE): its block has two cells
constexpr PanelBlock kSpectralBlocks[] = { { "UNISON", 0, 0, 1, 1, 2, 2 }, { "WARP", 1, 0, 1, 1, 1, 1 } };
constexpr PanelItem kSpectralFullItems[] = {
    { PartKind::Unison, PanelSlot::Unison, "", 0, 0, 1, 2, false, 0 },
    { PartKind::Dial, PanelSlot::Detune, "DETUNE", 1, 0, 1, 2, false, 0 },
    { PartKind::WarpPair, PanelSlot::Warp, "", 0, 0, 1, 1, false, 1 },
};
constexpr QSpec kSpectralFullQ[] = { { { PanelSlot::Unison, PanelSlot::Detune, PanelSlot::Count, PanelSlot::Count } } };
// granular: GRAIN (DENS, LENGTH, WARP type) and PLAYBACK (OFFSET, DIR, PITCH, FIN); the first Q group is the top row (TYPE, SOURCE, SCAN, OCT)
constexpr PanelBlock kGranularBlocks[] = { { "GRAIN", 0, 0, 3, 1, 3, 1 }, { "PLAYBACK", 3, 0, 4, 1, 4, 1 } };
constexpr PanelItem kGranularFullItems[] = {
    { PartKind::Dial, PanelSlot::Dens, "DENS", 0, 0, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Length, "LENGTH", 1, 0, 1, 1, false, 0 },
    { PartKind::Menu, PanelSlot::WarpMenu, "WARP", 2, 0, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Offset, "OFFSET", 0, 0, 1, 1, false, 1 },
    { PartKind::Dial, PanelSlot::Dir, "DIR", 1, 0, 1, 1, false, 1 },
    { PartKind::Dial, PanelSlot::Pitch, "PITCH", 2, 0, 1, 1, true, 1 },
    { PartKind::Number, PanelSlot::Fin, "FIN", 3, 0, 1, 1, false, 1 },
};
constexpr QSpec kGranularFullQ[] = { { { PanelSlot::Dens, PanelSlot::Length, PanelSlot::WarpMenu, PanelSlot::Count } },
                                     { { PanelSlot::Offset, PanelSlot::Dir, PanelSlot::Pitch, PanelSlot::Fin } } };
// ---- THE DEFAULT VIEWS of the bold cut: the bottom band of the full screen of an oscillator instance. The top band (OscTopRow, screen.h) holds the first Q group (Basic); the blocks
// here are the other groups, in reading order. Level, pan and destination are not here (read-only indicator in the top band: their home is the Mixer); everything that is not in the default view is behind the ONE MORE button.
constexpr PanelItem kNoiseGenItems[] = {
    { PartKind::Number, PanelSlot::NoisePitch, "PITCH", 0, 0, 1, 1, false, 0 },
    { PartKind::Number, PanelSlot::NoiseFine, "FINE", 1, 0, 1, 1, false, 0 },
    { PartKind::Toggle, PanelSlot::NoiseKey, "KEY TRACK", 2, 0, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Filter, "FILTER", 0, 0, 1, 1, true, 1 },
    { PartKind::Dial, PanelSlot::NoiseStereo, "STEREO", 1, 0, 1, 1, false, 1 },
    { PartKind::Choice, PanelSlot::NoiseEnvelope, "ENVELOPE", 2, 0, 1, 1, false, 1 },
    { PartKind::Dial, PanelSlot::FilterBlend, "BLEND", 3, 0, 1, 1, false, 1 },
};
constexpr PanelBlock kNoiseGenBlocks[] = { { "TUNE", 0, 0, 3, 1, 3, 1 }, { "CHARACTER", 3, 0, 4, 1, 4, 1 } };
constexpr QSpec kNoiseGenQ[] = { { { PanelSlot::NoisePitch, PanelSlot::NoiseFine, PanelSlot::NoiseKey, PanelSlot::Count } },
    { { PanelSlot::Filter, PanelSlot::NoiseStereo, PanelSlot::NoiseEnvelope, PanelSlot::FilterBlend } } };
constexpr PanelPreset kNoiseGenFull { "noise (full screen, generated)", 7, 1, kNoiseGenItems, 7, kNoiseGenQ, 2, 0, kNoiseGenBlocks, 2 };
/** The sample mode: the generator's filter and stereo do not act on a sample, so only the tune, the filter routing (ENV 1, BLEND) and the playback stand on the page. */
constexpr PanelItem kNoiseSampleItems[] = {
    kNoiseGenItems[0], kNoiseGenItems[1], kNoiseGenItems[2],
    { PartKind::Choice, PanelSlot::NoiseEnvelope, "ENVELOPE", 0, 0, 1, 1, false, 1 },
    { PartKind::Dial, PanelSlot::FilterBlend, "BLEND", 1, 0, 1, 1, false, 1 },
    { PartKind::Dial, PanelSlot::NoiseStart, "START", 0, 0, 1, 1, false, 2 },
    { PartKind::Toggle, PanelSlot::NoiseRand, "RANDOM", 1, 0, 1, 1, false, 2 },
    { PartKind::Toggle, PanelSlot::NoiseLoop, "LOOP", 2, 0, 1, 1, false, 2 },
    { PartKind::Toggle, PanelSlot::NoiseBounce, "BOUNCE", 3, 0, 1, 1, false, 2 },
};
constexpr PanelBlock kNoiseSampleBlocks[] = { { "TUNE", 0, 0, 3, 1, 3, 1 }, { "CHARACTER", 3, 0, 2, 1, 2, 1 }, { "PLAYBACK", 5, 0, 4, 1, 4, 1 } };
constexpr QSpec kNoiseSampleQ[] = { kNoiseGenQ[0],
    { { PanelSlot::NoiseEnvelope, PanelSlot::FilterBlend, PanelSlot::Count, PanelSlot::Count } },
    { { PanelSlot::NoiseStart, PanelSlot::NoiseRand, PanelSlot::NoiseLoop, PanelSlot::NoiseBounce } } };
constexpr PanelPreset kNoiseSampleFull { "noise (full screen, sample)", 9, 1, kNoiseSampleItems, 9, kNoiseSampleQ, 3, 0, kNoiseSampleBlocks, 3 };

constexpr PanelPreset kWavetableFull { "wavetable (full screen)", 2, 1, kWavetableFullItems, 4, kWavetableFullQ, 1, 0, kWavetableBlocks, 2 };
constexpr PanelPreset kGranularFull { "granular (full screen)", 7, 1, kGranularFullItems, 7, kGranularFullQ, 2, 0, kGranularBlocks, 2 };
constexpr PanelPreset kMultisampleFull { "multisample (full screen)", 2, 1, kWavetableFullItems, 4, kWavetableFullQ, 1, 0, kWavetableBlocks, 2 };
// The envelope page of the multisample oscillator: the groups of the Env page (ADSR, TIME) in the same order; OVERRIDE closes the TIME group.
constexpr PanelItem kEnvelopeItems[] = {
    { PartKind::Dial, PanelSlot::Attack, "ATTACK", 0, 0, 1, 1, false, 0 }, { PartKind::Dial, PanelSlot::Decay, "DECAY", 1, 0, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Sustain, "SUSTAIN", 2, 0, 1, 1, false, 0 }, { PartKind::Dial, PanelSlot::Release, "RELEASE", 3, 0, 1, 1, false, 0 },
    { PartKind::Dial, PanelSlot::Delay, "DELAY", 0, 0, 1, 1, false, 1 }, { PartKind::Dial, PanelSlot::Hold, "HOLD", 1, 0, 1, 1, false, 1 },
    { PartKind::Toggle, PanelSlot::Override, "OVERRIDE", 2, 0, 2, 1, false, 1 },
};
constexpr PanelBlock kEnvelopeBlocks[] = { { "ADSR", 0, 0, 1, 1, 4, 1 }, { "TIME", 0, 1, 1, 1, 4, 1 } };
constexpr QSpec kEnvelopeQ[] = { { { PanelSlot::Attack, PanelSlot::Decay, PanelSlot::Sustain, PanelSlot::Release } }, { { PanelSlot::Delay, PanelSlot::Hold, PanelSlot::Override, PanelSlot::Count } } };
constexpr PanelPreset kSampleFull { "sample (full screen)", 2, 1, kWavetableFullItems, 4, kWavetableFullQ, 1, 0, kWavetableBlocks, 2 };
constexpr PanelPreset kSpectralFull { "spectral (full screen)", 2, 1, kSpectralFullItems, 3, kSpectralFullQ, 1, 0, kSpectralBlocks, 2 };
constexpr PanelPreset kEnvelopeDetail { "multisample envelope", 1, 2, kEnvelopeItems, 7, kEnvelopeQ, 2, 140, kEnvelopeBlocks, 2 };
constexpr PanelPreset kGrainDetail { "grain window", 1, 1, kGrainDetailItems, 5, kGrainDetailQ, 2, 140, kGrainDetailBlocks, 1 };
}

}}} // namespace synthyboy_mpc::overlay::oscmodel

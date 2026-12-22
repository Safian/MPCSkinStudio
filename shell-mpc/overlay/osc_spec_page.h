// SynthyBoy - MPC overlay: the DETAIL PAGES of the oscillator types that hold the parameters the full screen has no room for.
// A page is DATA (a Spec: title, whether the display of the type is above it, blocks, controls with the key of the parameter, the state in which the control is shown). The controls are native cells of the host skin
// the C++ layer has no UI elements); `OscSpecPage` is plain data: which controls apply in the current state, the Q groups (each titled block with a visible control is one group of up to four controls in reading order, a
// block with nothing to show is left out) and the rectangle of the display. Pure: no OS headers; the owner (OscUi) binds the controls to the parameters and says which controls are visible.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>

#include "../ui/model.h"

namespace synthyboy_mpc { namespace overlay { namespace oscspec {

enum class K : uint8_t { Dial, Choice, Toggle, Number, List, Mask, Page };   // List: a short list (all options visible); Mask: the twelve notes of the transpose snap; Page: a button that opens another detail page (`key` is its token, osc_ui.h pageOfToken; no parameter, no Q slot)
/** The state a control is shown in (Always: every state); the owner evaluates them from the parameters of the oscillator. */
enum class Cond : uint8_t { Always, LoopOn, SliceAuto, SliceManual, SliceAny, KeytrackOn, DensSync, DensGrains, LenSync, LenPercent, RemapOn, FltOn, SpecYAxis, GranYAxis, TrackOff, TempoLen, NotSub, TrackOffNotSub, Count };
struct Ctl { K kind; const char* label; const char* key; Cond cond; uint8_t weight; };
struct Block { const char* title; uint8_t row, first, n; };
struct Spec
{
    int page;               // the id of the page in the UiStack
    const char* title;
    bool display;           // the picture of the type above the blocks (at least 240 px)
    const Block* blocks; int numBlocks;
    const Ctl* ctls; int numCtls;
    int rows;               // rows of blocks
};

enum PageId { kWtMap = 16, /* 17: reserved */ kSampleRegion = 18, kSampleSlice = 19, kGrain = 20, kSpecFilter = 21, kSpecScan = 22, kFirstPage = 16, kLastPage = 22 };

// ---- Wavetable: MAP (the remap curve of the frame position and the spectral morph)
constexpr Ctl kWtMapCtls[] = {
    { K::Toggle, "REMAP", "remap.on", Cond::Always, 1 }, { K::List, "CURVE", "remap.slot", Cond::RemapOn, 3 }, { K::Dial, "RISE", "remap.rise", Cond::RemapOn, 1 }, { K::Dial, "FALL", "remap.fall", Cond::RemapOn, 1 },
    { K::Choice, "TYPE", "morph.type", Cond::Always, 2 }, { K::Dial, "AMOUNT", "morph.amount", Cond::Always, 1 }, { K::Dial, "SPREAD", "morph.spread", Cond::Always, 1 },
};
constexpr Block kWtMapBlocks[] = { { "FRAME REMAP", 0, 0, 4 }, { "SPECTRAL MORPH", 1, 4, 3 } };
// ---- Sample: REGION (region, loop, edit) and SLICE (slices, playback, scan, tempo)
constexpr Ctl kSampleRegionCtls[] = {
    { K::Dial, "START", "sample.start", Cond::Always, 1 }, { K::Dial, "END", "sample.end", Cond::Always, 1 }, { K::Number, "ROOT", "sample.root", Cond::KeytrackOn, 1 }, { K::Toggle, "KEY TRACK", "sample.keytrack", Cond::Always, 1 },
    { K::Choice, "MODE", "sample.loop_mode", Cond::Always, 2 }, { K::Dial, "START", "sample.loop_start", Cond::LoopOn, 1 }, { K::Dial, "END", "sample.loop_end", Cond::LoopOn, 1 }, { K::Dial, "XFADE", "sample.loop_xfade", Cond::LoopOn, 1 },
    { K::Toggle, "RELATIVE", "sample.loop_relative", Cond::LoopOn, 1 }, { K::Toggle, "EXIT", "sample.loop_exit", Cond::LoopOn, 1 },
    { K::Choice, "FADE", "sample.fade_edges", Cond::Always, 2 }, { K::Toggle, "NORMALIZE", "sample.normalize", Cond::Always, 1 }, { K::Toggle, "REVERSE", "sample.reverse", Cond::Always, 1 },
};
constexpr Block kSampleRegionBlocks[] = { { "REGION", 0, 0, 4 }, { "LOOP", 0, 4, 4 }, { "LOOP OPTIONS", 1, 8, 2 }, { "EDIT", 1, 10, 3 } };
constexpr Ctl kSampleSliceCtls[] = {
    { K::List, "MODE", "sample.slice_mode", Cond::Always, 3 }, { K::Dial, "THRESHOLD", "sample.slice_threshold", Cond::SliceAuto, 1 }, { K::Dial, "SLICE SELECT", "sample.slice", Cond::SliceManual, 1 },
    { K::Choice, "PLAY", "sample.slice_play", Cond::SliceAny, 2 }, { K::Number, "ROOT", "sample.slice_root", Cond::SliceAny, 1 },
    { K::List, "RANGE", "sample.scan_range", Cond::Always, 3 }, { K::Toggle, "REVERSE", "sample.scan_reverse", Cond::Always, 1 },
    { K::Toggle, "LOCK", "sample.scan_lock_tempo", Cond::Always, 1 }, { K::Toggle, "TO BPM", "sample.scan_to_bpm", Cond::Always, 1 }, { K::Dial, "BEATS", "sample.length_beats", Cond::TempoLen, 1 },
};
constexpr Block kSampleSliceBlocks[] = { { "SLICE", 0, 0, 3 }, { "PLAYBACK", 0, 3, 2 }, { "SCAN", 1, 5, 2 }, { "TEMPO", 1, 7, 3 } };
// ---- Granular: GRAIN (density, length, spawn, random warp, position, y axis)
constexpr Ctl kGrainCtls[] = {
    { K::List, "MODE", "gran.density_mode", Cond::Always, 3 }, { K::Choice, "DIVISION", "gran.density_sync", Cond::DensSync, 2 }, { K::Dial, "GRAINS", "gran.density_grains", Cond::DensGrains, 1 },
    { K::List, "MODE", "gran.length_mode", Cond::Always, 3 }, { K::Choice, "DIVISION", "gran.length_sync", Cond::LenSync, 2 }, { K::Dial, "PERCENT", "gran.length_percent", Cond::LenPercent, 1 },
    { K::List, "PATTERN", "gran.spawn_pattern", Cond::Always, 3 }, { K::Dial, "MAX", "gran.max_grains", Cond::Always, 1 }, { K::Toggle, "JUMP", "gran.jump_start", Cond::Always, 1 }, { K::Toggle, "REVERSE", "gran.reverse_grains", Cond::Always, 1 },
    { K::Dial, "WARP 1", "gran.rand_warp", Cond::Always, 1 }, { K::Dial, "WARP 2", "gran.rand_warp2", Cond::Always, 1 },
    { K::Toggle, "MANUAL", "gran.manual", Cond::Always, 1 }, { K::Toggle, "KEY TRACK", "gran.scan_keytrack", Cond::Always, 1 }, { K::Dial, "XFADE", "sample.loop_xfade", Cond::Always, 1 },
    { K::Choice, "AXIS", "gran.y_axis", Cond::Always, 2 }, { K::Dial, "Y", "gran.xy_y", Cond::GranYAxis, 1 },
};
constexpr Block kGrainBlocks[] = { { "DENSITY", 0, 0, 3 }, { "LENGTH", 0, 3, 3 }, { "SPAWN", 0, 6, 4 }, { "RANDOM WARP", 1, 10, 2 }, { "POSITION", 1, 12, 3 }, { "Y AXIS", 1, 15, 2 } };
// ---- Spectral: FILTER (band, filter, mask) and SCAN (scan, morph, y axis)
constexpr Ctl kSpecFilterCtls[] = {
    { K::Dial, "LOW", "spec.freq_lo", Cond::Always, 1 }, { K::Dial, "HIGH", "spec.freq_hi", Cond::Always, 1 }, { K::Toggle, "SMOOTH", "spec.lohi_smooth", Cond::Always, 1 }, { K::Toggle, "AFTER WARP", "spec.lohi_post_warp", Cond::Always, 1 },
    { K::Dial, "CUT", "spec.cut", Cond::Always, 1 }, { K::Dial, "MIX", "spec.mix", Cond::Always, 1 }, { K::Dial, "SHIFT", "spec.freq_shift", Cond::Always, 1 },
    { K::Toggle, "WAVETABLE", "spec.flt_use", Cond::Always, 1 }, { K::Choice, "TABLE", "spec.flt_table", Cond::FltOn, 2 }, { K::Dial, "FRAME", "spec.flt_frame", Cond::FltOn, 1 },
};
constexpr Block kSpecFilterBlocks[] = { { "BAND", 0, 0, 4 }, { "FILTER", 0, 4, 3 }, { "FILTER FROM WAVETABLE", 1, 7, 3 } };
constexpr Ctl kSpecScanCtls[] = {
    { K::Toggle, "MANUAL", "spec.manual", Cond::Always, 1 }, { K::Toggle, "KEY TRACK", "spec.scan_keytrack", Cond::Always, 1 }, { K::Toggle, "PHASE LOCK", "spec.phase_lock", Cond::Always, 1 }, { K::Toggle, "TRANSIENTS", "spec.transients", Cond::Always, 1 },
    { K::Choice, "TYPE", "morph.type", Cond::Always, 2 }, { K::Dial, "AMOUNT", "morph.amount", Cond::Always, 1 }, { K::Dial, "SPREAD", "morph.spread", Cond::Always, 1 },
    { K::Choice, "AXIS", "spec.y_axis", Cond::Always, 2 }, { K::Dial, "Y", "spec.xy_y", Cond::SpecYAxis, 1 },
};
constexpr Block kSpecScanBlocks[] = { { "SCAN", 0, 0, 4 }, { "SPECTRAL MORPH", 0, 4, 3 }, { "Y AXIS", 1, 7, 2 } };

#define SB_SPEC(arr) arr, static_cast<int> (sizeof arr / sizeof arr[0])
constexpr Spec kSpecs[] = {
    { kWtMap, "FRAME MAP", true, SB_SPEC (kWtMapBlocks), SB_SPEC (kWtMapCtls), 2 },
    { kSampleRegion, "SAMPLE REGION", true, SB_SPEC (kSampleRegionBlocks), SB_SPEC (kSampleRegionCtls), 2 },
    { kSampleSlice, "SAMPLE SLICES AND SCAN", true, SB_SPEC (kSampleSliceBlocks), SB_SPEC (kSampleSliceCtls), 2 },
    { kGrain, "GRAIN ENGINE", true, SB_SPEC (kGrainBlocks), SB_SPEC (kGrainCtls), 2 },
    { kSpecFilter, "SPECTRAL FILTER", true, SB_SPEC (kSpecFilterBlocks), SB_SPEC (kSpecFilterCtls), 2 },
    { kSpecScan, "SPECTRAL SCAN", true, SB_SPEC (kSpecScanBlocks), SB_SPEC (kSpecScanCtls), 2 },
};
#undef SB_SPEC
inline const Spec* specOf (int page) noexcept { for (const Spec& s : kSpecs) if (s.page == page) return &s; return nullptr; }
inline bool isSpecPage (int page) noexcept { return specOf (page) != nullptr; }

// ===============================================================================================================================================================
class OscSpecPage
{
public:
    static constexpr int kBarH = 64, kDisplayH = 244, kMaxCtl = 32, kMaxBlocks = 8;

    void place (const ui::Rect& r) { rect_ = r; relayout(); }
    ui::Rect rect() const noexcept { return rect_; }

    /** Takes the spec: all its controls apply (the owner says which do not, `setVisible`). */
    void loadSpec (const Spec& s)
    {
        spec_ = &s;
        for (int i = 0; i < kMaxCtl; ++i)
            vis_[i] = i < s.numCtls;
        relayout();
    }
    const Spec* spec() const noexcept { return spec_; }
    void relayoutNow() { relayout(); }
    bool visible (int i) const noexcept { return spec_ != nullptr && i >= 0 && i < spec_->numCtls && vis_[i]; }
    /** The owner says which controls apply now; the groups are made again when the set changed. */
    void setVisible (const bool* v)
    {
        if (spec_ == nullptr)
            return;
        bool changed = false;
        for (int i = 0; i < spec_->numCtls; ++i)
            if (vis_[i] != v[i]) { vis_[i] = v[i]; changed = true; }
        if (changed)
            relayout();
    }
    ui::Rect displayRect() const noexcept { return display_; }

    /** The blocks that are on the page now (a block with no visible control, or with page buttons only, is left out): the Q groups are theirs in this order. */
    int numGroups() const noexcept { return nGroups_; }
    /** The index of the control that is member `slot` (0 .. 3) of group `g` (-1: none). */
    int member (int g, int slot) const noexcept { return g >= 0 && g < nGroups_ && slot >= 0 && slot < 4 ? members_[g][slot] : -1; }
    int groupOf (int ctl, int* slot = nullptr) const noexcept
    {
        for (int g = 0; g < nGroups_; ++g)
            for (int k = 0; k < 4; ++k)
                if (members_[g][k] == ctl && ctl >= 0)
                {
                    if (slot != nullptr)
                        *slot = k;
                    return g;
                }
        return -1;
    }
    int activeGroup() const noexcept { return active_; }
    void setActiveGroup (int g) noexcept { active_ = g >= 0 && g < nGroups_ ? g : -1; }

private:
    void relayout()
    {
        display_ = spec_ != nullptr && spec_->display ? ui::Rect { rect_.x + 4, rect_.y + kBarH + 4, rect_.w - 8, kDisplayH } : ui::Rect {};
        nGroups_ = 0;
        if (spec_ != nullptr)
            for (int b = 0; b < spec_->numBlocks && b < kMaxBlocks; ++b)
            {
                const Block& bl = spec_->blocks[b];
                int m[4] = { -1, -1, -1, -1 }, n = 0;
                for (int k = 0; k < bl.n && n < 4; ++k)
                    if (vis_[bl.first + k] && spec_->ctls[bl.first + k].kind != K::Page)   // a page button has no parameter: no Q slot
                        m[n++] = bl.first + k;
                if (n == 0)
                    continue;   // a block of page buttons only, or with nothing to show: no Q group
                for (int k = 0; k < 4; ++k)
                    members_[nGroups_][k] = m[k];
                ++nGroups_;
            }
        const int keep = active_ >= 0 && active_ < nGroups_ ? active_ : (nGroups_ > 0 ? 0 : -1);
        active_ = keep;
    }

    ui::Rect rect_ {}, display_ {};
    const Spec* spec_ = nullptr;
    bool vis_[kMaxCtl] = {};
    int members_[kMaxBlocks][4] = {};
    int nGroups_ = 0, active_ = -1;
};

}}} // namespace synthyboy_mpc::overlay::oscspec

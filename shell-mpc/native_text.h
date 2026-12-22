// SynthyBoy - native read-only text of the Mod page and the lists of the oscillator pages: what the plugin writes (the overlay thread) and the host reads through effGetParamDisplay.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Two plain data holders, no control and no drawing (the C++ layer has no UI elements):
//  * `Lines`: a few text lines (the Mod page title, the slot count, the title of the slot page, the two lines of the empty matrix). A line is a parameter of the host skin (nativeui::kNativeText + line) shown by a native Label of type
//    Value; its display text is the line, its value changes with every new text (the host reads the text again only when the value changed, docs/dsp-knowledge/skin-host-behaviour.md).
//  * `ListText`: the names of the rows of a list the host skin shows with native cells (the file browsers and the source of a new modulation of the oscillator pages): the title and the rows of ONE page of the list. The cells are
//    the modulation picker's (nativeui::modboard); this holds the text those cells show while the page is active.
// The writer is the overlay thread, the reader the host's UI thread: a mutex guards the characters (held for a copy of a few dozen bytes, never in the audio thread).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "synthyboy/params.h"

#include "host_strings.h"
#include "native_mod_controls.h"

namespace synthyboy_mpc::nativeui::nativetext
{
enum Line
{
    ModTitle, ModCount, ModDetail, ModEmpty1, ModEmpty2,
    kLegacyLines,   // the lines above sit at nativeui::kNativeText; the ones below at nativeui::kDrawText (appended: the texts the pages of the overlay used to draw)
    TargetsTitle = kLegacyLines, TargetsCount, TargetsEmpty,                                  // the TARGETS / MODULATIONS pages (mod_rows_page.h): title, count (or the value of the control), the empty hint
    EdSelected, EdHint, EdGrid, EdTrigger, EdInfo, EdStatus, EdMarkerHint, PointModSummary,   // the LFO shape editor and its point modulation page
    OscDetailTitle, OscDetailBlock0, OscDetailBlock1, OscDetailBlock2, OscDetailBlock3, OscDetailBlock4, OscDetailBlock5, OscDetailBlock6, OscDetailBlock7,   // the title and the block titles of the oscillator detail pages
    OscMissingCompact, OscMissingPage, OscMessage,
    OscDetailGraph,                                                                                                                                 // a detail page with a graph: "1" at the lower rows
    // appended (ng/drawenvfx): the target tags of the Env page, the filter page title and block names, the NOTE / VELO used-by list, the FX gallery headline
    EnvTag0, EnvTag1, EnvTag2, EnvTagMore,                                                // the first three targets and "+n"
    FilterTitle, FilterTitleOff,                                                          // the page title of Filter 1 / 2 (on / off: the colour differs)
    FilterBlock0, FilterBlock1, FilterBlock2,                               // the block names, dim
    FilterBlockActive0, FilterBlockActive1, FilterBlockActive2,       // the block names of the active Q group
    CurveUsed0, CurveUsed1, CurveUsed2, CurveUsed3,                                       // NOTE / VELO used-by: the destination of a row
    CurveUsedFaint0, CurveUsedFaint1, CurveUsedFaint2, CurveUsedFaint3,                   // the same for a bypassed row
    CurveUsedAmount0, CurveUsedAmount1, CurveUsedAmount2, CurveUsedAmount3,               // the depth of a row
    CurveUsedMore, CurveUsedEmpty,                                                        // "+ n more", "NOT ROUTED: tap TARGETS to add"
    TargetsRow0, TargetsRowLast = TargetsRow0 + 5,   // shared route captions (Targets / Modulations)
    kLines
};
constexpr int kDrawLines = TargetsRow0 - kLegacyLines; // original contiguous draw-text block
/** The text lines of the Macros tab: the names and target counts of the sixteen cards (the targets page of a macro writes the shared TargetsTitle / TargetsCount / TargetsEmpty lines like every other targets page). */
enum MacroLine { MacroName0, MacroNameLast = MacroName0 + synthyboy::kNumMacros - 1,
                 MacroTargetText0 = MacroNameLast + 1, MacroTargetTextLast = MacroTargetText0 + synthyboy::kNumMacros - 1, kMacroLines };
constexpr int kLineLen = 80;

template <int N>
class BasicLines
{
public:
    /** Set a line; the revision (and with it the value the host sees) changes only when the text does. */
    void set (int line, const char* text) noexcept
    {
        if (line < 0 || line >= N)
            return;
        char next[kLineLen] {};
        putBounded (next, sizeof next, text);
        std::lock_guard<std::mutex> guard (mutex_);
        if (std::strcmp (text_[line], next) == 0)
            return;
        std::memcpy (text_[line], next, sizeof next);
        ++revision_[line];
    }
    void copy (int line, char* out, size_t cap) const noexcept
    {
        if (out == nullptr || cap == 0)
            return;
        out[0] = '\0';
        if (line < 0 || line >= N)
            return;
        std::lock_guard<std::mutex> guard (mutex_);
        putBounded (out, cap, text_[line]);
    }
    /** 0 while the line is empty (the skin uses that as a gate: a native cell that belongs to the line shows only while it has text); otherwise a value in (0, 1] that differs from the one before at every new text. */
    float value (int line) const noexcept
    {
        if (line < 0 || line >= N)
            return 0.0f;
        std::lock_guard<std::mutex> guard (mutex_);
        return text_[line][0] == '\0' ? 0.0f : static_cast<float> ((revision_[line] - 1) % 250 + 1) / 251.0f;
    }

private:
    mutable std::mutex mutex_;
    char text_[N][kLineLen] {};
    uint32_t revision_[N] {};
};

using Lines = BasicLines<kLines>;
using MacroLines = BasicLines<kMacroLines>;

constexpr int kRowLen = 64;

/** One page of a list: the title, the rows (at most modboard::kListRows), and whether the header is a way UP (a browser) or the group list (the modulation sources). */
struct ListPage
{
    char title[kRowLen] {};
    char rows[modboard::kListRows][kRowLen] {};
    int count = 0;
    bool up = false;
};

class ListText
{
public:
    void set (const ListPage& page) noexcept
    {
        std::lock_guard<std::mutex> guard (mutex_);
        page_ = page;
        active_ = true;
    }
    void clear() noexcept
    {
        std::lock_guard<std::mutex> guard (mutex_);
        page_ = {};
        active_ = false;
    }
    bool active() const noexcept
    {
        std::lock_guard<std::mutex> guard (mutex_);
        return active_;
    }
    bool up() const noexcept
    {
        std::lock_guard<std::mutex> guard (mutex_);
        return active_ && page_.up;
    }
    /** The title (row < 0) or the text of row `row` into `out`; false while no page is active (the caller then uses the modulation picker's own names). */
    bool copy (int row, char* out, size_t cap) const noexcept
    {
        if (out == nullptr || cap == 0)
            return false;
        out[0] = '\0';
        std::lock_guard<std::mutex> guard (mutex_);
        if (! active_)
            return false;
        const char* source = row < 0 ? page_.title : row < page_.count && row < modboard::kListRows ? page_.rows[row] : "";
        if (row < 0)
            putElided (out, cap, source, true);   // a long title (a path) shows its end
        else
            putElidedMiddle (out, cap, source);   // a long row name keeps its start and its end: two names that begin alike stay apart
        return true;
    }

private:
    mutable std::mutex mutex_;
    ListPage page_;
    bool active_ = false;
};
}

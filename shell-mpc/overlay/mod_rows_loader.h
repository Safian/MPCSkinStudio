// SynthyBoy - MPC overlay: the ONE loader of the rows of a ModRowsPage. Every page that shows "targets of a source" or "modulations of a
// control" (Env, LFO, Filter, Macro, Mod, Osc) reads the matrix through these two windows and loads its page with the two functions.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>

#include "mod_rows_page.h"
#include "modulation_window.h"
#include "ui_bind.h"

namespace synthyboy_mpc::overlay::uibind
{
/** The rows one page of a ModRowsPage shows: what each row displays and the matrix slot it stands for. */
struct RowsWindow
{
    ModRowsPage::Entry entries[ModRowsPage::kPerPage];
    ModRow routes[ModRowsPage::kPerPage];
    int count = 0, total = 0, page = 0;
    int focusRow = -1;   // the row of the slot the caller asked to focus (-1: none)
};

/** The slots whose source is `source`, page `requestedPage` of them (clamped to the pages there are). */
inline RowsWindow targetsWindow (const IInstanceView& v, int source, int requestedPage)
{
    constexpr int perPage = ModRowsPage::kPerPage;
    RowsWindow w;
    int slots[kMaxTargetSlots];
    w.total = slotsOfSource (v, source, slots, kMaxTargetSlots);
    w.page = std::clamp (requestedPage, 0, std::max (1, (w.total + perPage - 1) / perPage) - 1);
    const int first = w.page * perPage;
    w.count = std::clamp (w.total - first, 0, perPage);
    for (int i = 0; i < w.count; ++i)
    {
        const int slot = slots[first + i];
        const synthyboy::ModSlotParams sp = synthyboy::modSlotParams (slot);
        ModRowsPage::Entry& e = w.entries[i];
        ui::setText (e.name, sizeof e.name, slotDestinationLabel (v, slot, static_cast<int> (std::lround (v.param (sp.destination)))).c_str());
        e.depth = std::clamp (static_cast<double> (v.param (sp.amount)) / 100.0, -1.0, 1.0);
        e.bidirectional = sp.bipolar >= 0 && v.param (sp.bipolar) >= 0.5f;
        e.bypassed = sp.bypass >= 0 && v.param (sp.bypass) >= 0.5f;
        w.routes[i] = { slot, source };
    }
    return w;
}

/** The slots that modulate `parameter`, page `requestedPage` of them; `focusSlot` >= 0 picks the page and the row of that slot. */
inline RowsWindow modulationsWindow (const IInstanceView& v, int parameter, int selectedSource, int requestedPage, int focusSlot = -1)
{
    RowsWindow w;
    const ModulationWindow m = modulationWindow (v, parameter, selectedSource, requestedPage, w.routes, focusSlot);
    w.total = m.total;
    w.page = m.page;
    w.focusRow = m.focusRow;
    w.count = std::clamp (m.entries.numMods, 0, ModRowsPage::kPerPage);
    for (int i = 0; i < w.count; ++i)
    {
        const ui::ModEntry& mod = m.entries.mods[i];
        ModRowsPage::Entry& e = w.entries[i];
        ui::setText (e.name, sizeof e.name, mod.name);
        e.depth = std::clamp (mod.depth, -1.0, 1.0);
        e.bidirectional = mod.bidirectional;
        e.bypassed = mod.bypassed;
    }
    return w;
}

/** True when `page` with the routes `routes` already shows exactly this window under this title (a reload resets the touch of a row that is being dragged). */
inline bool rowsShown (const ModRowsPage& page, const ModRow* routes, const RowsWindow& w, const char* title) noexcept
{
    if (w.count != page.numRows() || w.total != page.total() || w.page != page.pageIndex() || std::strcmp (title, page.title()) != 0)
        return false;
    for (int i = 0; i < ModRowsPage::kPerPage; ++i)
        if (routes[i].slot != w.routes[i].slot || routes[i].source != w.routes[i].source || (i < w.count && ! page.sameRow (i, w.entries[i])))
            return false;
    return true;
}

/** Loads `page` and the page's routes (`routes`, kPerPage of them) from the window. `fresh` false: nothing is touched when the page shows it already.
    Returns whether the page was loaded. */
inline bool loadRows (ModRowsPage& page, ModRow* routes, const RowsWindow& w, const char* title, uint32_t colour, bool fresh = true)
{
    if (! fresh && rowsShown (page, routes, w, title))
        return false;
    std::copy_n (w.routes, ModRowsPage::kPerPage, routes);
    page.load (w.entries, w.count, title, colour, w.total, w.page);
    if (w.focusRow >= 0)
        page.selectRow (w.focusRow);
    return true;
}

/** The value of the control a modulations page is about, beside its title (`parameter` < 0: none). */
inline void showTargetValue (ModRowsPage& page, const IInstanceView& v, int parameter)
{
    char text[16] = "";
    if (parameter >= 0)
        formatValue (info (parameter), v.param (parameter), text, sizeof text);
    page.setTargetValue (text);
}
}

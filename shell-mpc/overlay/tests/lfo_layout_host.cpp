// SynthyBoy - MPC overlay tests: the GEOMETRY of the LFO page and of the shape editor as DATA (lfo_layout.h `lfolayout::full`, shape_editor.h `ShapeEditorModel::place`): the curve of the page is the rectangle of the editor's
// canvas (956 x 438), the controls of the page lie inside the tab and do not overlap, the controls of the editor lie inside the tab and do not overlap the canvas or each other.
// Build: c++ -std=c++17 -I shell-mpc/overlay -I shell-mpc/ui -I shell-mpc -I core/include (and the other core/*/include) lfo_layout_host.cpp
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "../lfo_layout.h"
#include "../../ui/shape_editor.h"

using namespace synthyboy_mpc;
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
const Rect kTab { 0, 110, 1280, 628 };

bool overlaps (const Rect& a, const Rect& b)
{
    return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
}

void noOverlap (const std::vector<std::pair<std::string, Rect>>& cells, const std::string& page)
{
    for (size_t i = 0; i < cells.size(); ++i)
    {
        check (! cells[i].second.empty (), page + ": " + cells[i].first + " has a rectangle");
        check (cells[i].second.x >= kTab.x && cells[i].second.right() <= kTab.right() && cells[i].second.y >= kTab.y && cells[i].second.bottom() <= kTab.bottom(),
               page + ": " + cells[i].first + " lies inside the tab");
        for (size_t j = i + 1; j < cells.size(); ++j)
            check (! overlaps (cells[i].second, cells[j].second), page + ": " + cells[i].first + " and " + cells[j].first + " do not overlap");
    }
}

void testPage (bool key)
{
    const auto f = overlay::lfolayout::full (kTab, false, key);
    ui::ShapeEditorModel editor;
    editor.place (kTab);
    check (f.display == editor.canvas.rect (), "the page's curve is the rectangle of the editor's canvas");
    check (f.display.w == 956 && f.display.h == 438, "the curve is 956 x 438");
    std::vector<std::pair<std::string, Rect>> cells {
        { "display", f.display }, { "targets", f.targets }, { "view", f.view }, { "waveform", f.namedPicker }, { "syncMode", f.syncMode }, { "mode", f.mode },
        { "phase", f.phase }, { "delay", f.delay }, { "rise", f.rise }, { "direction", f.direction }, { "swing", f.swing }, { "stereo", f.stereo }, { "mono", f.mono },
        { "smooth", f.smoothArea } };
    if (key)
    {
        cells.push_back ({ "transpose", f.keyTranspose });
        cells.push_back ({ "tune", f.keyTune });
    }
    else
    {
        cells.push_back ({ "rate", f.rate });
        cells.push_back ({ "host", f.host });
    }
    noOverlap (cells, key ? "page (key)" : "page");
    check (f.view.right() < f.targets.x && f.namedPicker.right() < f.view.x, "the toggle stands between the waveform choice and TARGETS in the header row");
    check (f.smoothTime.x >= f.smoothArea.x && f.smoothTime.right() <= f.smoothArea.right(), "the SMOOTH time lies inside the SMOOTH area");
    check (f.rate.h >= 56 && f.phase.h >= 56 && f.mono.h >= 56 && f.host.h >= 56, "touch targets are at least 56 px");
}

void testEditor()
{
    ui::ShapeEditorModel e;
    e.place (kTab);
    std::vector<std::pair<std::string, Rect>> cells { { "canvas", e.canvas.rect() } };
    static const char* const names[ui::ShapeEditorModel::kFields] = { "BACK", "TOOL", "SHAPES", "MORE", "UNDO", "REDO", "DELETE", "MOD", "SNAP", "LOOP", "SMOOTH",
                                                                      "CYCLE LINK", "LOOP LINK", "POINT", "X", "Y", "CURVE", "GRID X", "GRID Y", "PHASE", "BEND ALL", "MODE" };
    for (int f = 0; f < ui::ShapeEditorModel::kFields; ++f)
        if (f != ui::ShapeEditorModel::kMod)   // reserved: the MODULATION column follows the selection, there is no MOD button
            cells.push_back ({ names[f], e.rect (f) });
    noOverlap (cells, "editor");
    const Rect c = e.canvas.rect();
    check (c.w == 956 && c.h == 438, "the editor canvas is 956 x 438");
    check (e.rect (ui::ShapeEditorModel::kMode).x == 972 && e.rect (ui::ShapeEditorModel::kGridX).right() == 1272, "the right column is 300 px wide from x 972");
}
}

int main()
{
    testPage (false);
    testPage (true);
    testEditor();
    if (g_fails == 0)
        std::printf ("lfo_layout_host: all checks passed\n");
    return g_fails == 0 ? 0 : 1;
}

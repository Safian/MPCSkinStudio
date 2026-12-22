// SynthyBoy - window-relative native Mod controls.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace synthyboy_mpc::nativeui::mod
{
enum View { Hidden = 0, Matrix, MatrixScroll, DetailDelay, DetailBeats };
constexpr int kLastView = DetailBeats;
constexpr int kRows = 7;
constexpr int kLastSlot = 64;
enum RowField { Amount, Polarity, Bypass, kRowFields };
enum DetailField
{
    DetailAmount, DetailPolarity, DetailBypass,
    AuxScale, AuxInvert, AuxCurve, ShapeCurve, Stereo, Rise, Fall, Delay, DelaySync, kDetailFields
};
constexpr int kDetail = kRows * kRowFields;
constexpr int kFields = kDetail + kDetailFields;
constexpr int kOffsets = 1 + kRows + kFields;
enum Navigation { Mode, SourceGroup, DestinationGroup, Add, kHeaderNavigation };
enum RowNavigation { OpenSource, OpenDestination, OpenMore, kRowNavigation };
constexpr int kNavigation = kHeaderNavigation + kRows * kRowNavigation;
constexpr int kLastMode = 3;   // hidden, All, By Source, By Destination
constexpr int kLastSourceGroup = 5, kLastDestinationGroup = 11;
constexpr int navigationField (int row, RowNavigation action) noexcept
{
    return kHeaderNavigation + row * kRowNavigation + action;
}
constexpr const char* kNavigationNames[] {"Mode", "Source Group", "Destination Group", "Add"};
constexpr const char* kRowNavigationNames[] {"Source", "Target", "More"};
constexpr const char* kRowNames[] { "Amount", "Polarity", "Bypass" };
constexpr const char* kDetailNames[] {
    "Amount", "Polarity", "Bypass", "Aux Scale", "Aux Invert", "Aux Curve", "Shape Curve",
    "Stereo", "Rise", "Fall", "Delay", "Delay Sync"
};
}

namespace synthyboy_mpc::nativeui::moddetail
{
enum Navigation { Back, Delete, Source, Target, AuxSource, Confirm, kHandles };
constexpr const char* kNavigationNames[] { "Back", "Delete", "Source", "Target", "Aux Source", "Confirm" };
}

namespace synthyboy_mpc::nativeui::modboard
{
// Rows of a list page: ten rows of 62 px (a flat list shows ten item rows, a list on a deeper level keeps its back arrow row as row 0 and shows nine). The cells of rows 1 .. kBaseRows keep their place
// inside the host block (nativeui::kModBoardControl, kBaseHandles cells), the cells of rows 8 .. 10 sit in the appended tail (nativeui::kModBoardMore, kExtraHandles cells), so no skin Parameter N of another cell
// renumbers. A Field is the LOGICAL number (rows contiguous); baseSlot / extraSlot map it to the host block. The tail holds rows 8 and 9 first (the nine-row page: kMidRows, choice cells then gates, the kModBoardMore handles 0 ..
// 3) and row 10 after them (kLateRows, its choice cell and its gate, handles 4, 5).
constexpr int kListRows = 10;
constexpr int kBaseRows = 7;
constexpr int kExtraRows = kListRows - kBaseRows;
constexpr int kNineRows = 9;                                   // the page of the earlier build: rows 8 and 9 are the first appended rows
constexpr int kMidRows = kNineRows - kBaseRows;
constexpr int kLateRows = kListRows - kNineRows;
enum Field { Source, Group, Gate, ListRow, ListBack = ListRow + kListRows,
             ListPrev, ListNext, ListGroups, ListGate, ListTitle, ListRowGate,
             kHandles = ListRowGate + kListRows };
constexpr int kExtraHandles = 2 * kExtraRows;          // the choice cells and the gates of the further rows
constexpr int kBaseHandles = kHandles - kExtraHandles;
/** The item rows of a page: a list on a deeper level keeps its back arrow row as row 0, a flat list uses all rows. */
constexpr int rowsPerPage (bool deeperLevel) noexcept { return deeperLevel ? kListRows - 1 : kListRows; }
/** The row (cell) of the first item of a page. */
constexpr int firstItemRow (bool deeperLevel) noexcept { return deeperLevel ? 1 : 0; }
/** The slot of a field inside the host block of kBaseHandles cells, or -1 for the cells of the further rows. */
constexpr int baseSlot (int field) noexcept
{
    if (field < ListRow + kBaseRows) return field;
    if (field < ListBack) return -1;
    if (field < ListRowGate + kBaseRows) return field - kExtraRows;
    return -1;
}
/** The slot of a further-row field inside the appended tail (rows 8, 9: choice cells then gates; row 10: choice cell, gate), or -1. */
constexpr int extraSlot (int field) noexcept
{
    if (field >= ListRow + kBaseRows && field < ListBack)
    {
        const int row = field - ListRow;
        return row < kNineRows ? row - kBaseRows : 2 * kMidRows + 2 * (row - kNineRows);
    }
    if (field >= ListRowGate + kBaseRows)
    {
        const int row = field - ListRowGate;
        return row < kNineRows ? kMidRows + row - kBaseRows : 2 * kMidRows + 2 * (row - kNineRows) + 1;
    }
    return -1;
}
constexpr int fieldOfBaseSlot (int slot) noexcept { return slot < ListRow + kBaseRows ? slot : slot + kExtraRows; }
constexpr int fieldOfExtraSlot (int slot) noexcept
{
    if (slot < kMidRows) return ListRow + kBaseRows + slot;
    if (slot < 2 * kMidRows) return ListRowGate + kBaseRows + slot - kMidRows;
    const int late = slot - 2 * kMidRows;
    return (late % 2 == 0 ? ListRow : ListRowGate) + kNineRows + late / 2;
}
constexpr int kChoiceBias = 1024;
constexpr const char* fieldName (int field) noexcept
{
    if (field >= ListRow && field < ListBack) return "Choice";
    if (field >= ListRowGate) return "Visible";
    constexpr const char* names[] { "Source", "All Sources", "Gate", "Back", "Previous", "Next", "Groups", "List", "Select" };
    return field < ListRow ? names[field] : names[field - kListRows];
}
}

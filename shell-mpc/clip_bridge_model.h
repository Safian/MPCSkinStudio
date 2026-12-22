// SynthyBoy - selected MPC clip to drawn modulation shape result.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "synthyboy/content_state.h"
#include <cstdint>
#include <string>

namespace synthyboy_mpc {
struct ClipSelection
{
    int col=-1,row=-1;
    int64_t epoch=0,rev=-1;
    bool operator==(const ClipSelection& x)const noexcept
    {return col==x.col&&row==x.row&&epoch==x.epoch&&rev==x.rev;}
    bool valid()const noexcept{return col>=0&&col<128&&row>=0&&row<128&&epoch>0&&epoch<=UINT32_MAX&&rev>=0&&rev<=UINT32_MAX;}
};
struct ClipWritePlan
{
    ClipSelection selection;
    int64_t length=-1,count=-1;
    std::vector<synthyboy::ContentClipNote> notes;
};
enum class ClipAction { Import, Preview, Write };
struct ClipShapeResult
{
    uint64_t ticket = 0;
    ClipAction action=ClipAction::Import;
    ClipWritePlan plan;
    std::string status;
    synthyboy::ContentLfoShape shape;
    double beats = 0;
    bool ok = false;
};
}

// SynthyBoy - MPC shell: the chunk of effGetChunk, written in one pass.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The chunk is the state document (synthyboy::saveState) with the shell's members around its own: the program head in front, then the members of the state, then the Play selectors, the tab views, the
// output limiter and, last, the pad pressure (its reader looks at the very end). Each member's text has one writer (append... in the header of its reader); this header puts them in their order into
// one string that is reserved once, so the text of the state is copied once.
#pragma once

#include <string>
#include <string_view>
#include "external_matrix_model.h"

#include "output_stage.h"
#include "pad_pressure.h"
#include "play_params.h"
#include "program_list.h"
#include "tab_view.h"

namespace synthyboy_mpc {

/** What the shell adds to the state document. */
struct ChunkMembers
{
    int program = 0;
    std::string programName;
    std::string localModIdentity;
    int playSel[play::kGroups] = {};
    int tabView[tabview::kFields] = {};
    bool outputLimiter = false;
    bool padPressure = false;
    float padPressureAmount = 0.0f;
};

/** The room the shell's members need besides the state text and the program name (escaped: at most 6 bytes per byte): the head (36 with a 10 digit number) and the four fixed size
    append... texts (96 bytes each at most, their snprintf buffers), rounded up. */
constexpr size_t kChunkMemberRoom = 512;

/** The chunk for a state document (`stateText` = "{...}"). A text without a closing brace gets the program head only, as chunkWithProgram gives it. */
inline std::string composeStateChunk (const std::string& stateText, const ChunkMembers& m)
{
    std::string out;
    out.reserve (stateText.size() + 6 * m.programName.size() + kChunkMemberRoom);
    appendProgramHead (out, m.program, m.programName);
    const size_t close = stateText.rfind ('}');
    if (close == std::string::npos || close == 0)
    {
        out.append (stateText, 1, std::string::npos);
        return out;
    }
    out.append (stateText, 1, close - 1);   // the members of the state, without its braces
    play::appendPlayMembers (out, m.playSel);
    tabview::appendTabViewMember (out, m.tabView);
    appendOutputLimiterMember (out, m.outputLimiter);
    if(validLocalIdentity(m.localModIdentity))out+=",\"localModIdentity\":\""+m.localModIdentity+"\"";
    appendPadPressureMembers (out, m.padPressure, m.padPressureAmount);
    out.append (stateText, close, std::string::npos);   // the closing brace (and whatever followed it)
    return out;
}

inline std::string localModIdentityFromChunk(const void* data,size_t size)
{
    if(!data||!size)return {};
    const std::string_view text(static_cast<const char*>(data),size);
    constexpr std::string_view field=",\"localModIdentity\":\"";
    const auto at=text.rfind(field);
    if(at==std::string_view::npos)return {};
    const auto start=at+field.size(),end=text.find('"',start);
    if(end==std::string_view::npos||end-start>64)return {};
    std::string key(text.substr(start,end-start));
    return validLocalIdentity(key)?key:std::string{};
}
} // namespace synthyboy_mpc

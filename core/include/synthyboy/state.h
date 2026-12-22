// SynthyBoy - core: versioned state (deterministic JSON), see docs/ARCHITECTURE.md 4.2.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string>

#include "content_state.h"
#include "params.h"

namespace synthyboy
{
/** Version of the host chunk and the nested state in .sbpreset. Only this version is read (an older document is `invalid`; a newer one
    is applied as far as it is known). */
constexpr int kStateVersion = 6;

/** Largest accepted state document. */
constexpr size_t kMaxStateBytes = 2u << 20;

/** Strips of the Mixer page: the mute / solo masks have this many bits, higher bits are masked off on save and load. */
constexpr int kMixerStripCount = 10;
constexpr unsigned kMixerMaskBits = (1u << kMixerStripCount) - 1u;

/** Plain values of all parameters, indexed like paramTable(). */
struct ParamValues
{
    float plain[kMaxParams] = {};

    /** The Mixer page's Mute and Solo masks (bit i = strip i: Osc 1..4, Noise, Filter 1, Filter 2, Bus 1, Bus 2, Master). Part of the
        preset and the project state: saved as the "mixer" block (omitted when both are 0), a load without the block gives 0 (clears). */
    unsigned mixerMute = 0;
    unsigned mixerSolo = 0;

    /** All parameters at their table defaults. */
    static ParamValues defaults() noexcept;
};

enum class LoadStatus
{
    ok,            // parsed and applied
    empty,         // size 0: nothing to load, inOut untouched
    invalid,       // not a valid state document: inOut untouched
    newer_version  // written by a newer version: the parameters known here were applied
};

/** What happened to the additive `content` section of a document (content_state.h). */
enum class ContentStatus
{
    absent,   // no content section
    ok,       // parsed, validated and handed to the caller (loadStateWithContent)
    rejected, // present but outside the caps / ranges: dropped as a whole, the parameters were still applied
    ignored   // present but not parsed: loadState () without a StateContent
};

struct LoadResult
{
    LoadStatus status = LoadStatus::invalid;
    int applied = 0; // number of distinct parameters taken from the document
    int version = 0; // version found in the document (0 if none)
    ContentStatus content = ContentStatus::absent;
};

/** Deterministic text: {"format":"synthyboy-state","version":6,"params":{"master.volume":-12,...}}, only the parameters that differ from
    their table default (the defaults are frozen at the release; a parameter at its default has no key), in table order,
    floats as "%.9g" (locale independent), no white space. Allocates: not for the audio thread. */
std::string saveState (const ParamValues& values);

/** The same, followed by the `content` section ("content":{"wavetables":[..],"samples":[..],"lfo_shapes":[..],"curves":{..},
    "tuning":{..},"impulses":[..],"filter_curves":[..],..., "mod_curves":[..],"macro_names":[16 strings], only the non-empty parts, in this order) unless content is empty or fails
    validateContent (). Host state and .sbpreset use this one writer. */
std::string saveState (const ParamValues& values, const StateContent& content);

/** Parses a state document into inOut. Bounded (kMaxStateBytes, small nesting), never reads outside [data, data+size),
    never throws, never allocates. Unknown keys are ignored, a parameter without a key is set to its table default (the
    document is a whole patch), values are clamped to the range and snapped (stepped/interval). On `invalid` and `empty` inOut is left unchanged. A document of
    a version below kStateVersion is `invalid`. `applied` counts the parameters that were set. */
LoadResult loadState (const void* data, size_t size, ParamValues& inOut) noexcept;

/** loadState () that also takes the `content` section. Allocates (only for the content), never throws (an allocation failure is
    `invalid`). On ok / newer_version contentInOut is replaced by the document's section, or cleared if there is none or it is
    rejected (a loaded document is a whole patch: the content of the previous one must not leak into it); on invalid / empty it is
    left unchanged. Not for the audio thread. */
LoadResult loadStateWithContent (const void* data, size_t size, ParamValues& inOut, StateContent& contentInOut) noexcept;

/** The loader for a state document that is a member of a larger text (the `state` object of a preset file): [data, data+size) begins with the document's object and may go on after its closing brace;
    the parse ends at that brace and nothing after it is read, so the enclosing text is walked once. `consumed` is the length of the object (0 when it could not be parsed to its end).
    `contentInOut` null: loadState (), else loadStateWithContent (); the results and the limits are theirs (`size`, not `consumed`, is held against kMaxStateBytes). */
LoadResult loadStateObject (const void* data, size_t size, ParamValues& inOut, StateContent* contentInOut, size_t& consumed) noexcept;
} // namespace synthyboy

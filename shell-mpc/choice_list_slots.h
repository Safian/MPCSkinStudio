// SynthyBoy - the Data handle of every choice list opener slot (the table of shell-mpc/native_choice_list.h's slots).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A slot is the index of an opener of the skin: its `ListOpen` Button writes the handle `Choice List <slot>` (slotParameter), the plugin opens the list of the Data handle the
// slot names (slotHandle) and applies a final tap to it. A new opener takes the next slot (and the late block grows). A retired opener reserves its numbered slot with a negative offset; active slots must have a skin opener.
// A handle is named, never counted: an engine parameter by its key, a native UI handle by a constant of shell-mpc/native_ui_params.h plus its place in that bank.
#pragma once

#include "native_filter_controls.h"
#include "host_param_map.h"

namespace synthyboy_mpc::nativeui::choicelist
{
struct SlotHandle
{
    const char* engineKey;   // an engine parameter (its place on the host list: hostmap::engineToInternal), else nullptr
    int offset;              // the native UI handle offset when engineKey is nullptr
};

inline constexpr SlotHandle kSlotTable[] = {
    { "osc1.destination", 0 },
    { "osc2.destination", 0 },
    { "osc3.destination", 0 },
    { "noise.destination", 0 },
    { "master.scale.key", 0 },
    { "master.scale.type", 0 },
    { "master.scale.mode", 0 },
    { "master.tuning.scale", 0 },
    { "filter1.destination", 0 },
    { "filter2.destination", 0 },
    { "bus1.destination", 0 },
    { "bus2.destination", 0 },
    { "osc4.destination", 0 },
    { "master.voice.same_note", 0 },
    { "master.voice.steal_priority", 0 },
    { "master.voice_override", 0 },
    { "master.mpe.xyz_macro", 0 },
    { "voicectl.scale.lfo_mode", 0 },
    { nullptr, -1 }, // Reserved: the filter MODEL is the group of the STYLE list (kFilterStyleMenu).
    { nullptr, kFilterStyleMenu },
    { nullptr, -1 }, // Reserved: Setup Envelope radio.
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, kModNavigation + 1 },
    { nullptr, kModNavigation + 2 },
    { nullptr, kVoiceSequence + 1 },
    { nullptr, kOscRoutingBySource + 1 },
    { nullptr, kOscRoutingBySource + 4 },
    { nullptr, kLfoDetail + 1 },
    { nullptr, kOscDetail + 67 },
    { nullptr, kOscDetail + 68 },
    { nullptr, kOscDetail + 69 },
    { nullptr, kOscDetail + 70 },
    { nullptr, kOscDetail + 71 },
    { nullptr, kOscDetail + 72 },
    { nullptr, kOscDetail + 73 },
    { nullptr, -1 }, // Reserved: OSC Setup Stack Intervals uses its Setup opener.
    { nullptr, kOscDetail + 76 },
    { nullptr, kLfoPick + 1 },
    { nullptr, kLfoPick + 2 },
    { nullptr, -1 },
    { nullptr, kLfoPick + 4 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, -1 },
    { nullptr, kOscAbcSettings + osc::AbcWarp1Type },
    { nullptr, kOscAbcSettings + osc::AbcWarp2Type },
    { nullptr, -1 }, // Reserved: WARP 2 uses the oscillator's main-page opener.
    { nullptr, -1 }, // Reserved: Noise Kind radio.
    { nullptr, kOscSettings + 8 },
    { nullptr, kLfoBase },
    { nullptr, kLfoBase + 1 },
    { nullptr, kLfoBase + 7 },
    { nullptr, kLfoBase + 11 },
    { nullptr, kFilterChainMenu },
    { nullptr, kFilterChainMenu + 1 },
    { nullptr, kFilterChainMenu + 2 },
    { nullptr, kFxChain + 34 },
    { nullptr, kFxHeader + 3 },
    { nullptr, kFxHeader + 7 },
    { nullptr, kFxHeader + 11 },
    { nullptr, kFxHeader + 15 },
    { nullptr, kFxHeader + 19 },
    { nullptr, kOscAbcSettings + osc::AbcUnisonCount },
    { nullptr, -1 }, // Reserved: OSC Setup Detune Mode uses its Setup opener.
    { nullptr, kOscDetailExtraMenus + 1 },
    { nullptr, -1 }, // Reserved: Sample Slice Play radio.
    { nullptr, -1 }, // Reserved: Grain Density Mode radio.
    { nullptr, -1 }, // Reserved: Grain Length Mode radio.
    { nullptr, -1 }, // Reserved: Setup Pitch Mode radio.
    { nullptr, kOscDetail + 2 },
    { nullptr, -1 }, // Reserved: Setup Memory radio.
    { nullptr, kOscDetail + 15 },
    { nullptr, -1 }, // Reserved: Setup Scale radio.
    { nullptr, kOscDetail + 19 },
    { nullptr, kOscDetail + 22 },
    { nullptr, -1 }, // Reserved: Setup Envelope radio.
    { nullptr, kFilterValueBase + FilterPoint },
    { nullptr, kFilterValueBase + FilterX },
    { nullptr, kFilterValueBase + FilterY },
    { nullptr, kFilterValueBase + FilterCurve },
    { nullptr, kFilterValueBase + FilterGridX },
    { nullptr, kFilterValueBase + FilterGridY },
};
static_assert (sizeof (kSlotTable) / sizeof (kSlotTable[0]) == kSlots, "the slot table and the slot blocks of native_choice_list.h list the same slots");

/** The place on the host list of the Data handle slot `slot` opens the list of, -1 when the key names no parameter (a probe without the engine table). */
inline int slotHandle (int slot) noexcept
{
    const SlotHandle& entry = kSlotTable[slot];
    if (entry.engineKey == nullptr)
        return entry.offset >= 0 ? hostmap::kNativeUiBase + entry.offset : -1;
    const int engine = synthyboy::findParamIndex (synthyboy::hashKey (entry.engineKey));
    return engine >= 0 ? hostmap::engineToInternal (engine) : -1;
}

/** The place on the host list of the handle "Choice List <slot>" the skin's opener writes (the skin's Parameter N of ListOpen). */
constexpr int slotParameter (int slot) noexcept
{
    if (slot < kFirstBlockSlots) return hostmap::kNativeUiBase + kChoiceList + slot;
    if (slot < kFirstBlockSlots + kTailBlockSlots) return hostmap::kNativeUiBase + kChoiceListTail + (slot - kFirstBlockSlots);
    if (slot < kFirstBlockSlots + kTailBlockSlots + kLateBlockSlots) return hostmap::kNativeUiBase + kChoiceListLate + (slot - kFirstBlockSlots - kTailBlockSlots);
    const int setupStart = kFirstBlockSlots + kTailBlockSlots + kLateBlockSlots;
    return hostmap::kNativeUiBase + (slot < setupStart + kSetupBlockSlots ? kChoiceListSetup + slot - setupStart
        : kChoiceListFilterCurve + slot - setupStart - kSetupBlockSlots);
}

/** The slot of host index `handle`, -1 when no opener lists it. */
inline int slotOfHandle (int handle) noexcept
{
    if (handle < 0)
        return -1;
    for (int s = 0; s < kSlots; ++s)
        if (slotHandle (s) == handle)
            return s;
    return -1;
}
}

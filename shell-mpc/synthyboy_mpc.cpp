// SynthyBoy - MPC VST2 shell (headless).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <functional>
#include <algorithm>
#include <array>
#include <sstream>
#include <cctype>
#include <cmath>
#include <dirent.h>
#include <sys/stat.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "synthyboy/content_decode.h"
#include "synthyboy/content_store.h"
#include "list_container.h"
#include "list_end.h"
#include "synthyboy/engine.h"
#include "synthyboy/events.h"
#include "synthyboy/helper_thread_hook.h"
#include "synthyboy/midi_events.h"
#include "synthyboy/mixer_routing.h"
#include "synthyboy/multisample/multisample.h"
#include "synthyboy/params.h"
#include "synthyboy/quality.h"
#include "synthyboy/state.h"
#include "synthyboy/user_content.h"
#include "synthyboy/wavetable_catalogue.h"
#include "synthyboy/wavetable_file.h"

#include "mpc_vst2_abi.h"
#include "thread_policy.h"
#include "vendor_calls.h"
#if defined(__linux__)
#include "overlay/cpu_plan_linux.h"   // the plan of the cores (standalone; also used by the engine helper threads below)
#endif
#include "device_profile.h"
#include "output_peak.h"
#include "startup_timing.h"
#if MPCKIT_DEV_LOG
#include "performance_debug.h"
#endif
#include "kit/log.h"
#include "kit/display_thread.h"   // the LFO display thread of the build without the overlay uses it too
#include "host_strings.h"
#include "denormal_scope.h"
#include "event_inbox.h"
#include "external_matrix.h"
#include "local_mod_bus.h"
#include "clip_bridge.h"
#include "output_stage.h"
#include "safe_file.h"
#include "plugin_paths.h"
#include "poll_guard.h"
#include "program_list.h"
#include "native_ui_params.h"
#include "native_osc_settings_bank.h"
#include "native_env_bank.h"
#include "warp_choice_groups.h"
#include "filter_style_groups.h"

#ifndef SYNTHYBOY_VST2_VERSION
#error "SYNTHYBOY_VST2_VERSION must come from the build"
#endif

#include <chrono>
#include <cstdio>
#include <thread>
#include "thread_policy.h"
#include "synthyboy/readout.h"

// Pad pressure to Filter 1 cutoff. Two automatable parameters "Pad Pressure" and "Pad Pressure Amount"
// after the four LFO cursors (host_param_map.h), saved in the state chunk (pad_pressure.h). The engine does the work (setPadPressureToCutoff).
#include "pad_pressure.h"

// Make-up gain of the output stage in dB: synthyboy::kMakeupGainDb (core/include/synthyboy/output_stage.h, the one value of every shell) . The look-ahead peak limiter behind it is the plugin setting LIMIT (the environment variable SYNTHYBOY_MPC_OUTPUT_LIMITER forces it for tests).

// Live pictures on a free display plane (docs/MPC.md "Overlay and display", docs/dsp-knowledge/mpc-display.md). The overlay is always part of the plugin. The module itself is shell-mpc/overlay/; the shell only tells it when an
// instance exists (attach / detach) and answers its two questions (a parameter value, the live cutoff and resonance of filter 1). Needs a skin made with the overlay layout.
namespace nativeui = synthyboy_mpc::nativeui;
#include "kit/q_targets.h"
#include "kit/synthyboy_adapter.h"
#include "native_filter_controls.h"
#include "overlay/pages.h"
#include "ui/theme_loader.h"
#include "ui/voice_grid.h"
#include "overlay/service.h"
#include <exception>
#include "play_log.h"
#include "play_params.h"
#include "tab_view.h"
#include "state_chunk.h"
#include "q_router.h"
#include "macro_names.h"
#include "native_text_entry.h"
#include "content_undo_ring.h"
#include "content_undo_curves.h"
#include "filter_curve_edits.h"
#include "q_step_rule.h"
#include "host_param_map.h"
#include "choice_list_slots.h"

namespace
{
using synthyboy_mpc::stepCountOf;   // the rule of the relative Q proxies: q_step_rule.h
} // namespace
#include "synthyboy/readout.h"

/** The most a preset file may have (a preset is a few KB; the content folder is on user writable media). */
static constexpr size_t kMaxPresetFileBytes = 4u * 1024u * 1024u;

// ---------------------------------------------------------------------------
// VSTPluginMain forward declaration (used for dladdr content path)
// ---------------------------------------------------------------------------

extern "C" AEffect* VSTPluginMain(audioMasterCallback audioMaster);

// ---------------------------------------------------------------------------
// Plugin instance state
// ---------------------------------------------------------------------------

// The audio thread's own buffer of one block (no allocation there): events beyond it stay in the inbox (event_inbox.h, a ring of 4096) and are taken by the next block, so the size drops no event; the slot after the
// host events is for a separate All Sound Off at the front.
struct EventBuffer
{
    static constexpr size_t kHostCapacity = 1024;
    synthyboy::Event slots[kHostCapacity + 1];
    size_t count = 0;
};

/** Generator and field of an oscillator/noise parameter (the same source order as the Mixer). */
static int mixerGeneratorField (const char* key, const char*& field) noexcept
{
    field = nullptr;
    if (std::strncmp (key, "osc", 3) == 0 && key[3] >= '1' && key[3] <= '4' && key[4] == '.')
    {
        field = key + 5;
        return key[3] - '1';
    }
    if (std::strncmp (key, "noise.", 6) == 0)
    {
        field = key + 6;
        return 4;
    }
    return -1;
}

static bool mixerGeneratorLevelField (const char* field) noexcept
{
    if (field == nullptr)
        return false;
    for (const char* name : { "level", "pan", "bus1_send", "bus2_send" })
        if (std::strcmp (field, name) == 0)
            return true;
    return false;
}

struct PluginInstance;
static void writeRealParam (PluginInstance* inst, size_t index, float parameter);
static std::string buildStateChunk (PluginInstance* inst);   // the chunk effGetChunk returns (the developer parameter dump writes it too)
#if SYNTHYBOY_MPC_WRITE_FILES
static void serveParameterDump();   // the developer parameter dump (below, after engineParamDisplay)

/** The instances by overlay slot, for the developer parameter dump (SYNTHYBOY_MPC_WRITE_FILES builds only). The overlay thread serves the dump while holding `m`; an instance leaves the table (under `m`) before effClose frees it. */
struct DevDumpRegistry
{
    std::mutex m;
    std::array<PluginInstance*, 16> bySlot {};
    static DevDumpRegistry& get() { static DevDumpRegistry r; return r; }
};
#endif

// The plugin is ONE translation unit: this file and the textual parts `synthyboy_mpc_*.inc` it includes, in this order (the parts are not compiled alone; the host tests include this file).
// The class body of PluginInstance: instance_state (core, programs, mixer, output stage, host gate), content (content to the overlay, the content job), native_state (Play state,
// restore window, UI writes, Q bank, native banks), native_values (the values the host reads of the native handles), native_report (the display thread's report loop), lifecycle
// (overlay start and stop, construction, program load jobs). After the class: program_state (state chunk, applying a state), param_info / param_text / param_properties (what the
// host reads of a parameter), dev_dump (developer parameter dump), dispatch (the VST2 dispatcher), param_write (writeRealParam, setInternalParameter and its table), choice_list
// (native choice lists), entry (parameter read, audio, VSTPluginMain).
struct PluginInstance
{
#include "synthyboy_mpc_instance_state.inc"
#include "synthyboy_mpc_content.inc"
#include "synthyboy_mpc_native_state.inc"
#include "synthyboy_mpc_native_values.inc"
#include "synthyboy_mpc_native_report.inc"
#include "synthyboy_mpc_lifecycle.inc"
};

static_assert (PluginInstance::nativeUiBase() + nativeui::kCount == synthyboy_mpc::hostmap::kInternalCount, "the native UI bank is the last internal block");

#include "synthyboy_mpc_program_state.inc"
#include "synthyboy_mpc_param_info.inc"
#include "synthyboy_mpc_dev_dump.inc"
#include "synthyboy_mpc_param_text.inc"
#include "synthyboy_mpc_param_properties.inc"
#include "synthyboy_mpc_dispatch.inc"
#include "synthyboy_mpc_param_write.inc"
#include "synthyboy_mpc_choice_list.inc"
#include "synthyboy_mpc_entry.inc"

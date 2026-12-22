// SynthyBoy - engine: which keys the engine acts on.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine_support.h"

#include <cstring>
#include <string>
#include <vector>

#include "synthyboy/params.h"

namespace synthyboy
{
namespace synth
{
namespace
{
bool inList (const std::string& rest, std::initializer_list<const char*> names)
{
    for (const char* n : names)
        if (rest == n)
            return true;
    return false;
}

bool implementedKey (const std::string& k)
{
    auto dot = k.find ('.');
    if (dot == std::string::npos)
        return false;
    const std::string head = k.substr (0, dot), rest = k.substr (dot + 1);
    if (head == "master")
        return inList (rest, { "volume", "polyphony", "bend_range", "bend_down_range", "bend_down_link", "velocity_track", "transpose", "tune", "legato",
                               "portamento.time", "portamento.slope", "portamento.always", "portamento.scaled", "stereo_spread", "voice.same_note",
                               "voice.steal_priority", "poly_legato", "stereo_routing", "voice_override", "scale.key", "scale.type", "scale.mode",
                               "tuning.a4", "tuning.scale", "tuning.mts_esp", "tuning.mts_note_on_only", "mpe.on", "mpe.bend_range", "mpe.xyz_macro",
                               "mpe.y_modwheel", "mpe.bend_to_x", "mpe.y_bipolar" });
    if (head == "osc1" || head == "osc2" || head == "osc3" || head == "osc4")
    {
        if (rest == "classic_sub") return head == "osc4";
        if (rest.rfind ("unison.", 0) == 0)
            return inList (rest.substr (7), { "voices", "detune", "detune_curve", "spread", "blend", "mode", "range", "law", "blend_shape", "stack", "stack_repeat" });
        if (rest.rfind ("warp.", 0) == 0 || rest.rfind ("warp2.", 0) == 0)
            return true;
        if (rest.rfind ("map.", 0) == 0)
            return inList (rest.substr (4), { "key_low", "key_high", "vel_low", "vel_high", "key_fold", "key_warp" });
        if (rest.rfind ("morph.", 0) == 0)
            return inList (rest.substr (6), { "type", "amount", "spread" });
        if (rest.rfind ("sample.", 0) == 0)
            return true;
        if (rest.rfind ("gran.", 0) == 0)
            return true;
        if (rest.rfind ("spec.", 0) == 0)
            return true;
        if (rest.rfind ("multi.", 0) == 0)
            return true;
        return inList (rest, { "on", "level", "pan", "transpose", "tune", "wavetable", "frame", "frame_spread", "phase", "random_phase", "destination", "env",
                               "pitch_coarse", "pitch_track", "pitch_bend_track", "type", "pitch_mode", "ratio_src", "smooth_interp", "remap.on", "remap.slot", "remap.rise", "remap.fall", "filter_blend", "bus1_send", "bus2_send",
                               "fixed_pitch", "transpose_snap", "phase_legato", "phase_memory", "lowest_only" });
    }
    if (head == "clip")
        return true; // the key clip player, read by SynthEngine::handleEvent
    if (head == "matrix")
        return rest == "classic_transfer";
    if (head == "warp")
        return rest == "classic_transfer";
    if (head == "noise")
        return inList (rest, { "on", "level", "pan", "destination", "env1", "sample", "stereo", "type", "pitch", "fine", "keytrack", "phase", "random_phase", "loop", "bounce", "filter", "filter_blend", "bus1_send", "bus2_send", "map.key_low", "map.key_high" });
    if (head == "filter1" || head == "filter2")
        return inList (rest, { "on", "model", "style", "cutoff", "resonance", "drive", "source_drive", "source_gain_law", "source_wet_trim", "blend", "mix", "keytrack", "var", "level", "env1", "destination", "pan", "clean_mode",
                               "comb_offset", "formant.x", "formant.y", "formant.resonance", "formant.spread", "formant.transpose", "bus1_send", "bus2_send" });
    if (head == "bus1" || head == "bus2")
        return inList (rest, { "level", "destination", "fx_bypass" });
    if (head == "direct")
        return rest == "level";
    if (head == "main")
        return rest == "fx_bypass";
    if (head == "bode")
        return inList (rest, { "on", "mono_input", "shift", "range", "dir", "width", "delay", "sync", "division", "feed", "balance", "blur", "retrig", "mix", "level", "rack" });
    if (head == "splitter_lh")
        return inList (rest, { "on", "freq", "low_bypass", "high_bypass", "level", "rack" });
    if (head == "splitter_lmh")
        return inList (rest, { "on", "freq_low", "freq_high", "low_bypass", "mid_bypass", "high_bypass", "level", "rack" });
    if (head == "splitter_ms")
        return inList (rest, { "on", "mid_bypass", "side_bypass", "level", "rack" });
    if (head == "filter")
        return rest == "routing" || rest == "linear_blend" || rest == "classic_cutoff_depth";
    if (head == "voice")
        return rest == "phase_legato"; // read by SynthEngine::startNote (voice.phase_legato)
    if (head == "quality")
        return rest == "oversample_4x" || rest == "no_smoothing";
    if (head == "curve")
        return rest == "velocity.legato" || rest == "note.legato";
    if (head == "voicectl")
        return true;
    if (head.size() == 4 && head.rfind ("env", 0) == 0 && head[3] >= '1' && head[3] <= '6')
        return inList (rest, { "delay", "attack", "hold", "decay", "sustain", "release", "attack_curve", "decay_curve", "release_curve", "units", "legato_inverted",
                               "delay_beats", "attack_beats", "hold_beats", "decay_beats", "release_beats" });
    if (head.rfind ("lfo", 0) == 0 && head.size() >= 4)
        return inList (rest, { "shape", "rate", "sync", "division", "sync_type", "phase", "fade_in", "delay", "smooth", "smooth_time", "keytrack_transpose",
                               "keytrack_tune", "mono", "direction", "host", "swing", "stereo" });
    if (head.rfind ("rlfo", 0) == 0)
        return inList (rest, { "style", "rate", "sync", "division", "sync_type", "keytrack_transpose", "keytrack_tune", "stereo" });
    if (head == "macro")
        return true;
    // ---- the effect chain (fx/)
    if (rest == "rack" && (head == "chorus" || head == "compressor" || head == "delay" || head == "distortion" || head == "eq" || head == "fxfilter" || head == "flanger"
                           || head == "phaser" || head == "reverb" || head == "hyperdim" || head == "utility"))
        return true;
    if (head == "chorus")
        return inList (rest, { "on", "mix", "rate", "sync", "division", "depth", "feedback", "delay1", "delay2", "voices", "filter_cutoff", "filter_spread", "level", "classic_phase" });
    if (head == "compressor")
        return rest.rfind ("low.", 0) == 0 || rest.rfind ("mid.", 0) == 0 || rest.rfind ("high.", 0) == 0 || inList (rest, { "on", "mix", "attack", "release", "bands", "level", "crossover_low", "crossover_high", "limit", "limit_latency_comp" });
    if (head == "delay")
        return inList (rest, { "on", "mix", "feedback", "time", "time2", "sync", "division", "division2", "style", "filter_cutoff", "filter_spread", "level", "hq", "offset", "offset_left" });
    if (head == "distortion")
        return inList (rest, { "on", "type", "tape_mode", "drive", "mix", "filter_order", "filter_cutoff", "filter_resonance", "filter_blend", "filter_keytrack", "level" });
    if (head == "eq")
        return rest.rfind ("low.", 0) == 0 || rest.rfind ("mid.", 0) == 0 || rest.rfind ("high.", 0) == 0 || rest.rfind ("mid2.", 0) == 0 || inList (rest, { "on", "level", "law" });
    if (head == "flanger" || head == "phaser")
        return inList (rest, { "on", "mix", "feedback", "rate", "sync", "division", "depth", "center", "phase_offset", "blend", "level" }) || (head == "phaser" && (rest == "depth2" || rest == "start_phase"));
    if (head == "reverb")
        return inList (rest, { "on", "mix", "size", "decay", "predelay", "pre_low_cut", "pre_high_cut", "high_shelf_cutoff", "high_shelf_gain", "low_shelf_cutoff", "low_shelf_gain", "chorus_amount", "chorus_rate",
                               "type", "room", "width", "er_size", "diff_a", "diff_b", "feedback", "level", "force_enable", "vintage_bandwidth" });
    if (head == "convolve")
        return inList (rest, { "on", "ir", "size", "tone", "phi_min", "predelay", "sync", "division", "attack", "decay", "damp", "ir_gain", "mix", "level", "law", "rack" });
    if (head.size() == 5 && head.rfind ("fxi", 0) == 0 && head[3] >= '0' && head[3] <= '9')
        return true;
    if (head == "fxfilter")
        return inList (rest, { "on", "model", "style", "cutoff", "resonance", "drive", "blend", "mix", "var", "level", "keytrack", "pan", "comb_offset", "formant.x", "formant.y", "formant.resonance", "formant.spread", "formant.transpose", "clean_mode" });
    if (head == "hyperdim")
        return inList (rest, { "on", "rate", "unison", "detune", "retrig", "mix", "dim_size", "dim_mix", "level" });
    if (head == "utility")
        return inList (rest, { "on", "polarity_l", "polarity_r", "lpf", "hpf", "mono_bass", "mono_freq", "width", "pan", "mix", "level" });
    if (head == "fx" && rest.rfind ("order.", 0) == 0)
        return true;
    if (head.rfind ("mod", 0) == 0 && head.size() == 5)
        return inList (rest, { "source", "destination", "amount", "power", "bipolar", "bypass", "aux_source", "aux_inv", "aux_power", "aux_output", "stereo", "rise", "fall", "delay", "delay_beats", "delay_sync" });
    return false;
}
} // namespace

bool isImplemented (size_t paramIndex) noexcept
{
    static const std::vector<bool> table = []
    {
        std::vector<bool> v (paramCount(), false);
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = implementedKey (paramTable()[i].key);
        return v;
    }();
    return paramIndex < table.size() && table[paramIndex];
}
} // namespace synth
} // namespace synthyboy

// SynthyBoy - host parameter dump: what the host sees of every parameter of the built plugin.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Usage: dump_host_params <plugin library in a plugin folder (Content/colors.json, sizes.json next to it)>
// Prints one line per host parameter: index <TAB> effGetParamName <TAB> effCanBeAutomated. The numParams of the plugin is the line count.
// Built and run by tools/host-param-map/host_param_map.py (c++ -std=c++17 -I <MPC SDK>/framework).
#include "mpc_vst2_abi.h"

#include <cstdio>
#include <cstring>
#include <dlfcn.h>

static VstIntPtr hostCallback (AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void*, float)
{
    return opcode == audioMasterVersion ? 2400 : 0;
}

int main (int argc, char** argv)
{
    if (argc < 2) { std::fprintf (stderr, "usage: dump_host_params <plugin library>\n"); return 2; }
    void* lib = dlopen (argv[1], RTLD_NOW | RTLD_LOCAL);
    if (lib == nullptr) { std::fprintf (stderr, "dlopen: %s\n", dlerror()); return 2; }
    using MainProc = AEffect* (*) (audioMasterCallback);
    auto entry = reinterpret_cast<MainProc> (dlsym (lib, "VSTPluginMain"));
    if (entry == nullptr) { std::fprintf (stderr, "no VSTPluginMain\n"); return 2; }
    AEffect* e = entry (hostCallback);
    if (e == nullptr || e->magic != kEffectMagic) { std::fprintf (stderr, "bad AEffect\n"); return 2; }
    e->dispatcher (e, effOpen, 0, 0, nullptr, 0.0f);
    e->dispatcher (e, effSetSampleRate, 0, 0, nullptr, 48000.0f);
    e->dispatcher (e, effSetBlockSize, 0, 256, nullptr, 0.0f);
    for (int i = 0; i < e->numParams; ++i)
    {
        char name[256];
        std::memset (name, 0, sizeof (name));
        e->dispatcher (e, effGetParamName, i, 0, name, 0.0f);
        name[255] = 0;
        const VstIntPtr automatable = e->dispatcher (e, effCanBeAutomated, i, 0, nullptr, 0.0f);
        std::printf ("%d\t%s\t%d\n", i, name, static_cast<int> (automatable));
    }
    e->dispatcher (e, effClose, 0, 0, nullptr, 0.0f);
    return 0;
}

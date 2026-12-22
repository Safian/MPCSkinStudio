// SynthyBoy - the GPU helper of the MPC overlay: the process entry (what the process does: helper.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "helper.h"

namespace gpuhelper
{
volatile sig_atomic_t g_stop = 0;
} // namespace gpuhelper

namespace
{
void onSignal (int) { gpuhelper::g_stop = 1; }
} // namespace


int main()
{
    // On MPC devices /root is read-only; point Mesa's shader cache at /tmp so Panfrost does not recompile shaders on every helper start.
    mkdir ("/tmp/sb-mesa-cache", 0755);
    mkdir ("/tmp/sb-cache", 0755);
    setenv ("MESA_SHADER_CACHE_DIR", "/tmp/sb-mesa-cache", 0);
    setenv ("XDG_CACHE_HOME", "/tmp/sb-cache", 0);
    struct sigaction sa;
    std::memset (&sa, 0, sizeof sa);
    sa.sa_handler = onSignal;   // no SA_RESTART: a signal interrupts poll
    sigaction (SIGTERM, &sa, nullptr);
    sigaction (SIGINT, &sa, nullptr);
    sigaction (SIGHUP, &sa, nullptr);
    signal (SIGPIPE, SIG_IGN);
    setvbuf (stderr, nullptr, _IOLBF, 0);
    int rc;
    {
        gpuhelper::Helper h;
        rc = h.run();
    }
    // the plugin raises the lowest clock of the GPU while the picture moves (gpu_clock.h) and keeps the level it replaced in a file; when the plugin died raised (the socket ended), this puts it back
    {
        synthyboy_mpc::overlay::GpuClock leftover;
        leftover.open();
    }
    return rc;
}

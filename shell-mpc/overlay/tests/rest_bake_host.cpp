// SynthyBoy - MPC overlay tests: scoped host-primary pixel composition, mismatch probing, and safe restoration (rest_bake.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../rest_bake.h"
#include "fakes.h"

using namespace ovt;
using namespace synthyboy_mpc::overlay;

namespace
{
std::vector<uint32_t> makeSolid (int w, int h, uint32_t argb)
{
    return std::vector<uint32_t> (static_cast<size_t> (w) * static_cast<size_t> (h), argb);
}
} // namespace

int main()
{
    // ---- compositePremul matches hardware Porter-Duff over on ARGB8888 over XRGB host ----
    {
        const uint32_t bg = 0xff121930u;
        check (restbake::compositePremul (bg, 0x00abcdefu) == bg, "transparent overlay pixel leaves host untouched");
        check (restbake::compositePremul (bg, 0xff090d19u) == 0xff090d19u, "opaque overlay pixel replaces host RGB");
        const uint32_t semiFg = (0x80u << 24) | (0x40u << 16) | (0x20u << 8) | 0x10u;   // 50% premul
        const uint32_t comp = restbake::compositePremul (0x00804020u, semiFg);
        check ((comp >> 24) == 0x00u, "top byte of host is preserved");
        const int r = static_cast<int> ((comp >> 16) & 0xffu);
        check (r >= 0x7e && r <= 0x81, "premultiplied 50% blend matches Porter-Duff");
    }

    check (restbake::intersectRect ({ 0, 0, 10, 4 }, { 2, 1, 7, 8 }) == Rect { 2, 1, 7, 3 },
           "the intersection ends at the shorter first rectangle's bottom edge");

    // ---- scoped bake honors clip rectangle, exclusion apertures, and alpha == 0 pixels ----
    {
        const int w = 40, h = 30;
        std::vector<uint32_t> hostBuf = makeSolid (w, h, 0xff112233u);
        std::vector<uint32_t> planeBuf = makeSolid (w, h, 0x00000000u);
        // Paint opaque canvas inside [4..36, 3..27] on the overlay plane
        for (int y = 3; y < 27; ++y)
            for (int x = 4; x < 36; ++x)
                planeBuf[static_cast<size_t> (y) * w + x] = 0xff090d19u;
        // Put a bright curve pixel inside the clipped region
        planeBuf[12u * w + 16] = 0xff30d0f0u;

        WritableFrame host { 101, hostBuf.data(), static_cast<size_t> (w) * 4u, w, h };
        restbake::PanelArea plane { planeBuf.data(), static_cast<uint32_t> (w) * 4u, 0xff000000u, 0, 0, w, h };
        const Rect clip { 8, 6, 20, 16 };
        const Rect excludes[2] { { 10, 8, 4, 4 }, { 22, 16, 4, 4 } };

        restbake::Record rec;
        const size_t n = restbake::bake (rec, host.id, host, plane, &clip, excludes, 2);
        const size_t wantArea = static_cast<size_t> (20 * 16 - 4 * 4 - 4 * 4);
        check (n == wantArea, "baked count excludes excluded apertures inside clip (" + std::to_string (n) + ")");
        check (hostBuf[4u * w + 5] == 0xff112233u, "pixels outside clip remain untouched even if plane is opaque there");
        check (hostBuf[9u * w + 11] == 0xff112233u, "pixels inside excluded aperture remain untouched");
        check (hostBuf[18u * w + 24] == 0xff112233u, "pixels inside second excluded aperture remain untouched");
        check (hostBuf[12u * w + 16] == 0xff30d0f0u, "curve pixel inside clip and outside excludes is baked");

        // Mismatches probing across prime stride detects single-pixel repaint within <= stride probes
        bool detected = false;
        hostBuf[12u * w + 16] = 0xff112233u;
        for (size_t ph = 0; ph < 17; ++ph)
            if (restbake::mismatches (rec, host, 17, ph) > 0)
                detected = true;
        check (detected, "rotating-phase stride check detects single-pixel host repaint");

        // A partial repaint may leave other baked pixels intact. Re-baking must remember
        // their original host colour rather than recording its own previous drawing.
        restbake::Record updated;
        check (restbake::bake (updated, host.id, host, plane, &clip, excludes, 2, &rec) == wantArea,
               "partial repaint can be re-baked over the original host pixels");
        check (restbake::restore (updated, host) == wantArea && hostBuf[12u * w + 15] == 0xff112233u,
               "restoring a re-baked picture removes pixels that survived the partial repaint");
        check (restbake::bake (rec, host.id, host, plane, &clip, excludes, 2) == wantArea,
               "rebuilds the resting picture for the restore check");
        hostBuf[12u * w + 16] = 0xff112233u;

        // Restore restores untouched baked pixels, and preserves host's repainted pixel at (16, 12)
        const size_t restored = restbake::restore (rec, host);
        check (restored == wantArea - 1, "restore restores only pixels that still hold baked RGB (" + std::to_string (restored) + ")");
        check (hostBuf[12u * w + 16] == 0xff112233u, "host repainted pixel was not overwritten by stale saved value");
        check (hostBuf[12u * w + 15] == 0xff112233u, "baked pixel returned to original saved host pixel");
        check (rec.empty(), "restore clears record");
    }

    // ---- invalid arguments fail safely without writing ----
    {
        std::vector<uint32_t> hostBuf = makeSolid (16, 16, 0xffabcdefu);
        std::vector<uint32_t> planeBuf = makeSolid (16, 16, 0xff123456u);
        WritableFrame badId { 0, hostBuf.data(), 64, 16, 16 };
        restbake::PanelArea plane { planeBuf.data(), 64, 0xff000000u, 0, 0, 16, 16 };
        restbake::Record rec;
        check (restbake::bake (rec, 0, badId, plane) == 0 && rec.empty(), "zero buffer id refuses bake");
        check (hostBuf[0] == 0xffabcdefu, "failed bake leaves host untouched");
        const Rect disjoint { 32, 32, 8, 8 };
        WritableFrame goodHost { 7, hostBuf.data(), 64, 16, 16 };
        check (restbake::bake (rec, 7, goodHost, plane, &disjoint) == 0 && rec.empty(), "disjoint clip returns 0 cleanly");
    }

    std::printf ("%s: %d failed\n", g_fails ? "FAIL" : "PASS", g_fails);
    return g_fails ? 1 : 0;
}

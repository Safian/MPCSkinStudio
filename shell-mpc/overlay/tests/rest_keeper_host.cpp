// SynthyBoy - MPC overlay tests: RestKeeper lifecycle, delayed-ack gating, per-buffer verification, and non-scribbling restore (rest_keeper.h).
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../rest_keeper.h"
#include "fakes.h"

using namespace ovt;
using namespace synthyboy_mpc::overlay;

namespace
{
class MockPlane final : public IPlaneBackend
{
public:
    bool open (int& w, int& h, std::string&) override { w = this->w; h = this->h; return true; }
    bool createBuffers (int, int, std::string&) override { return true; }
    uint32_t* buffer (int, size_t&) noexcept override { return nullptr; }
    bool setPlane (int, const Rect&, std::string&) override { return true; }
    void disablePlane() noexcept override {}
    void destroyBuffers() noexcept override {}

    bool copyPlanePicture (std::vector<uint32_t>& px, int& ow, int& oh) override
    {
        if (! allowCopy)
            return false;
        ow = w;
        oh = h;
        px = pixels;
        return true;
    }

    int w = 40, h = 30;
    bool allowCopy = true;
    std::vector<uint32_t> pixels = std::vector<uint32_t> (40u * 30u, 0xff090d19u);
};

class MockMultiHost final : public IFrameSource
{
public:
    struct Buf
    {
        uint64_t id = 0;
        uint32_t tag = 0;   // synthetic marker tag used by test's VerifyFn
        bool writable = true;
        std::vector<uint32_t> px;
    };

    MockMultiHost (int w, int h, int count) : w_ (w), h_ (h)
    {
        bufs_.resize (static_cast<size_t> (count));
        for (int i = 0; i < count; ++i)
        {
            bufs_[static_cast<size_t> (i)].id = static_cast<uint64_t> (100 + i);
            bufs_[static_cast<size_t> (i)].tag = 1;   // expected page tag
            bufs_[static_cast<size_t> (i)].px.assign (static_cast<size_t> (w) * static_cast<size_t> (h), 0xff121930u);
        }
    }

    bool begin (int& pw, int& ph) override
    {
        if (! readable)
            return false;
        pw = w_;
        ph = h_;
        inRead_ = true;
        return true;
    }

    bool pixel (int px, int py, uint32_t& rgb) noexcept override
    {
        if (! inRead_ || px < 0 || py < 0 || px >= w_ || py >= h_)
            return false;
        rgb = bufs_[front_].px[static_cast<size_t> (py) * w_ + static_cast<size_t> (px)] & 0x00ffffffu;
        return true;
    }

    void end() noexcept override { inRead_ = false; }
    uint64_t bufferId() const noexcept override { return inRead_ ? bufs_[front_].id : 0; }

    int writableFrames (WritableFrame* out, int max) noexcept override
    {
        int n = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (size_t i = 0; i < bufs_.size() && n < max; ++i)
            {
                if ((pass == 0) != (i == front_) || ! bufs_[i].writable)
                    continue;
                out[n++] = WritableFrame { bufs_[i].id, bufs_[i].px.data(), static_cast<size_t> (w_) * 4u, w_, h_ };
            }
        return n;
    }

    uint32_t tagOf (uint64_t id) const noexcept
    {
        for (const auto& b : bufs_)
            if (b.id == id)
                return b.tag;
        return 0;
    }

    int w_, h_;
    size_t front_ = 0;
    bool readable = true, inRead_ = false;
    std::vector<Buf> bufs_;
};

RestKeeper::Target makeTarget (int w, int h)
{
    RestKeeper::Target t;
    t.eligible = true;
    t.settled = true;
    t.key = 42;
    t.panelPlane = { 0, 0, w, h };
    t.panelClip = { 4, 4, 24, 18 };
    t.panelExcludes[0] = { 6, 6, 4, 4 };
    t.numExcludes = 1;
    return t;
}
} // namespace

int main()
{
    // ---- per-buffer page verification refuses baking foreign back buffer ----
    {
        MockPlane plane;
        MockMultiHost host (40, 30, 3);
        host.bufs_[2].tag = 999;   // back buffer #2 belongs to another page / modal
        host.bufs_[2].px.assign (40u * 30u, 0xffaaaaaau);
        RestKeeper rk (plane, host);
        const auto verify = [&] (const WritableFrame& wf) { return host.tagOf (wf.id) == 1; };
        const RestKeeper::Target tgt = makeTarget (40, 30);
        gpu::SceneData scene {};
        scene.numOps = 3;

        check (! rk.tryRest (0.0, tgt, true, scene, verify), "does not rest at the first sighting of the settled target");
        check (! rk.tryRest (200.0, tgt, false, scene, verify), "does not rest while planeShows is false (delayed ack)");
        check (rk.tryRest (200.0, tgt, true, scene, verify) && rk.resting(), "rests once settled AND planeShows");
        check (rk.bakedBufferCount() == 2 && rk.skippedBackBuffers() == 1, "front + matching back buffer baked, foreign back buffer skipped");
        check (host.bufs_[0].px[10u * 40 + 10] == 0xff090d19u, "front buffer received baked curve pixel");
        check (host.bufs_[0].px[7u * 40 + 7] == 0xff121930u, "excluded aperture left untouched on front buffer");
        check (host.bufs_[2].px[10u * 40 + 10] == 0xffaaaaaau, "foreign back buffer was never scribbled on");

        // IFrameSource adapter exposes original host pixel while Resting
        int pw = 0, ph = 0;
        uint32_t origRgb = 0;
        check (rk.begin (pw, ph) && rk.pixel (10, 10, origRgb) && origRgb == 0x121930u, "RestKeeper::pixel returns pre-bake original pixel");
        rk.end();

        // flip onto unbaked foreign buffer or repaint detected at once
        host.front_ = 2;
        check (! rk.peekFrontIntact(), "peekFrontIntact immediately catches unbaked buffer on scanout");
        host.front_ = 0;

        // pageGone verifies before restoring: mark buffer 1 as switched page, leave buffer 0 matching
        host.bufs_[1].tag = 777;
        host.bufs_[1].px.assign (40u * 30u, 0xff555555u);
        rk.pageGone (verify, "tab switched");
        check (rk.live(), "returned to Live");
        check (host.bufs_[0].px[10u * 40 + 10] == 0xff121930u, "verified buffer 0 was cleanly restored");
        check (host.bufs_[1].px[10u * 40 + 10] == 0xff555555u, "mismatched buffer 1 was never scribbled on during restore");
    }

    // ---- failed front verify or unwritable front or copy failure degrades cleanly ----
    {
        MockPlane plane;
        MockMultiHost host (40, 30, 2);
        RestKeeper rk (plane, host);
        const auto verify = [&] (const WritableFrame& wf) { return host.tagOf (wf.id) == 1; };
        const RestKeeper::Target tgt = makeTarget (40, 30);
        gpu::SceneData scene {};

        host.bufs_[0].tag = 2;   // front buffer fails page verification
        rk.tryRest (0.0, tgt, true, scene, verify);
        check (! rk.tryRest (200.0, tgt, true, scene, verify) && rk.live(), "front page mismatch refuses rest and keeps GPU live");
        check (host.bufs_[0].px[10u * 40 + 10] == 0xff121930u && host.bufs_[1].px[10u * 40 + 10] == 0xff121930u, "no buffer written when front fails verification");

        host.bufs_[0].tag = 1;
        host.bufs_[0].writable = false;
        rk.tryRest (250.0, tgt, false, scene, verify);   // a new frame is in flight: the failed bake may be tried again
        rk.tryRest (300.0, tgt, true, scene, verify);
        check (! rk.tryRest (500.0, tgt, true, scene, verify) && rk.live(), "unwritable front degrades cleanly without hiding GPU");

        host.bufs_[0].writable = true;
        plane.allowCopy = false;
        rk.tryRest (550.0, tgt, false, scene, verify);
        rk.tryRest (600.0, tgt, true, scene, verify);
        check (! rk.tryRest (800.0, tgt, true, scene, verify) && rk.live(), "copyPlanePicture failure degrades cleanly");
    }

    std::printf ("%s: %d failed\n", g_fails ? "FAIL" : "PASS", g_fails);
    return g_fails ? 1 : 0;
}

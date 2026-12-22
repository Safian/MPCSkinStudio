// SynthyBoy - the GPU helper of the MPC overlay: the hello, the message loop and the show / hide handling.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "helper.h"

namespace gpuhelper
{
int Helper::run()
{
    startMs_ = nowMs();
    if (! receiveHello())
        return 1;
    std::string error;
    if (! initGl (error))
    {
        sendError (error);
        cleanupAll();
        return 1;
    }
    char text[32];
    std::snprintf (text, sizeof text, "%s", reinterpret_cast<const char*> (api_.glGetString (GL_RENDERER)));
    send (makeMsg (kMsgReady, static_cast<uint32_t> (nowMs() - startMs_ + 0.5), 0, 0, 0, 0, 0, text));
    std::fprintf (stderr, "helper %d: ready in %.1f ms, renderer %s, render node %s, drm fd %d, crtc %u plane %u, pace stride %d vblanks (period %.3f ms, %s), fs %s, fence %s\n",
                  static_cast<int> (getpid()), nowMs() - startMs_, text, renderNode_.c_str(), drmFd_, crtc_, plane_, stride_, periodMs_, (flags_ & kFlagVblank) ? "vblank grid" : "timer",
                  highpFs_ ? "highp" : "mediump", fenceSync_ ? "IN_FENCE_FD" : "glFinish");
    loop();
    std::fprintf (stderr, "helper %d: leaving (%s), %lu pictures, %lu late SETPLANE calls, %lu skipped vblanks\n",
                  static_cast<int> (getpid()), g_stop ? "signal" : exitCode_ ? "error" : endReason_, frames_, late_, skipped_);
    cleanupAll();
    std::fprintf (stderr, "helper %d: plane off, framebuffers and handles removed\n", static_cast<int> (getpid()));
    return exitCode_;
}

void Helper::sendError (const std::string& what)
{
    std::fprintf (stderr, "helper %d: error: %s\n", static_cast<int> (getpid()), what.c_str());
    send (makeMsg (kMsgError, 0, 0, 0, 0, 0, 0, what.c_str()));
    exitCode_ = 1;
}

bool Helper::receiveHello()
{
    pollfd p { kSock, POLLIN, 0 };
    if (::poll (&p, 1, 8000) <= 0)
    {
        std::fprintf (stderr, "helper: no hello\n");
        return false;
    }
    Msg m;
    iovec io { &m, sizeof m };
    alignas (cmsghdr) char ctl[CMSG_SPACE (sizeof (int) * 4)];
    msghdr mh;
    std::memset (&mh, 0, sizeof mh);
    mh.msg_iov = &io;
    mh.msg_iovlen = 1;
    mh.msg_control = ctl;
    mh.msg_controllen = sizeof ctl;
    if (::recvmsg (kSock, &mh, MSG_CMSG_CLOEXEC) != static_cast<ssize_t> (sizeof m) || m.magic != kMsgMagic || m.type != kMsgHello)
    {
        std::fprintf (stderr, "helper: bad hello\n");
        return false;
    }
    int fds[4];
    int n = 0;
    for (cmsghdr* c = CMSG_FIRSTHDR (&mh); c; c = CMSG_NXTHDR (&mh, c))
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
        {
            n = static_cast<int> ((c->cmsg_len - CMSG_LEN (0)) / sizeof (int));
            if (n > 4)
                n = 4;
            std::memcpy (fds, CMSG_DATA (c), sizeof (int) * static_cast<size_t> (n));
        }
    if (n < 2 || m.a != kProtocolVersion)
    {
        sendError (n < 2 ? "hello without descriptors" : "protocol version mismatch");
        return false;
    }
    drmFd_ = fds[0];
    crtc_ = m.b;
    plane_ = m.c;
    flags_ = m.d;
    pipe_ = static_cast<int> (m.e & 0xffu);
    stride_ = static_cast<int> ((m.e >> 8) & 0xffu);
    if (stride_ < 1)
        stride_ = 2;
    periodMs_ = m.f > 0 ? m.f / 1000.0 : 16.67;
    void* mem = ::mmap (nullptr, sizeof (SharedBlock), PROT_READ | PROT_WRITE, MAP_SHARED, fds[1], 0);
    ::close (fds[1]);
    if (mem == MAP_FAILED)
    {
        sendError (std::string ("mmap of the shared block: ") + std::strerror (errno));
        return false;
    }
    block_ = static_cast<SharedBlock*> (mem);
    if (! blockValid (block_))
    {
        sendError ("the shared block is not valid");
        return false;
    }
    clock_ = std::make_unique<LinuxVblankClock> (drmFd_, pipe_);
    pacer_ = std::make_unique<FramePacer> (*clock_, periodMs_, stride_, (flags_ & kFlagVblank) != 0);
    __atomic_store_n (&block_->pace.stride, static_cast<uint32_t> (stride_), __ATOMIC_RELAXED);
    __atomic_store_n (&block_->pace.periodUs, static_cast<uint32_t> (periodMs_ * 1000.0 + 0.5), __ATOMIC_RELAXED);
    __atomic_store_n (&block_->pace.onGrid, (flags_ & kFlagVblank) ? 1u : 0u, __ATOMIC_RELAXED);
    return true;
}

void Helper::onShow (const Msg& m)
{
    const int w = static_cast<int> (m.a), h = static_cast<int> (m.b), px = static_cast<int> (m.c), py = static_cast<int> (m.d), rot = static_cast<int> (m.e);
    viewIndex_ = static_cast<int> (m.f);
    std::snprintf (viewName_, sizeof viewName_, "%.31s", m.text);
    const bool same = shown_ && w == w_ && h == h_ && px == panelX_ && py == panelY_ && rot == rot_;
    if (same)
        return;
    if (shown_)
        teardownSurface();
    w_ = w;
    h_ = h;
    panelX_ = px;
    panelY_ = py;
    rot_ = (rot == 0 || rot == 180 || rot == 270) ? rot : 90;
    const bool turned = rot_ == 90 || rot_ == 270;   // a portrait panel: the buffer is the canvas turned; a landscape one: as it is
    bw_ = turned ? h : w;
    bh_ = turned ? w : h;
    if (w < 2 || h < 2 || w > 2048 || h > 2048)
    {
        sendError ("region out of range");
        return;
    }
    std::string error;
    if (! createSurface (error))
    {
        sendError (error);
        return;
    }
    shown_ = true;
    dirty_ = false;
    send (makeMsg (kMsgShown, static_cast<uint32_t> (frames_)));
}

void Helper::setStride (int s)
{
    s = std::clamp (s, 1, 4);
    if (s == stride_ || ! clock_)
        return;
    stride_ = s;
    pacer_ = std::make_unique<FramePacer> (*clock_, periodMs_, stride_, (flags_ & kFlagVblank) != 0);
    __atomic_store_n (&block_->pace.stride, static_cast<uint32_t> (stride_), __ATOMIC_RELAXED);
}

void Helper::onHide()
{
    if (shown_)
        teardownSurface();
    dirty_ = false;
    gate_.release();
    send (makeMsg (kMsgHidden, static_cast<uint32_t> (frames_)));
}

bool Helper::drain()
{
    for (;;)
    {
        Msg m;
        const ssize_t n = ::recv (kSock, &m, sizeof m, MSG_DONTWAIT);
        if (n == 0)
        {
            endReason_ = "the socket closed: the plugin or the application went away";
            return false;
        }
        if (n < 0)
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        if (n != static_cast<ssize_t> (sizeof m) || m.magic != kMsgMagic)
        {
            sendError ("bad message from the plugin");
            return false;
        }
        switch (m.type)
        {
            case kMsgShow: onShow (m); break;
            case kMsgScene: dirty_ = true; break;
            case kMsgHide: onHide(); break;
            case kMsgStride: setStride (static_cast<int> (m.a)); break;
            case kMsgPageOk: gate_.onPageOk (m.a, static_cast<int> (m.b)); gpu::guardTrace ("helper", "page_ok_recv", static_cast<long> (m.a), static_cast<long> (m.b)); break;
            case kMsgQuit: endReason_ = "quit"; return false;
            default: break;
        }
        if (exitCode_ != 0)
            return false;
    }
}

void Helper::loop()
{
    while (! g_stop && exitCode_ == 0)
    {
#ifdef SYNTHYBOY_OVERLAY_BENCH
        if (shown_)
        {
            benchPoll();
            if (benchActive_)
                dirty_ = true;
        }
#endif
        // a scene waits for its slot of the pace grid: the thread sleeps (and reads messages) until the picture can be drawn just in time, then draws, waits for the vblank of the
        // slot (the pacer) and updates the plane at once
        // nothing to draw: the sleep is as long as the duties allow (gpu/guard_state.h LoopTimeout: 10 s at most while a picture is verified, 1 s only for debug files, the bench or a guard flag nobody waits for)
        bool needsPoll = (flags_ & kFlagDump) != 0 || (layerBlock_ != nullptr && guardWatcher_.fd() < 0);
#ifdef SYNTHYBOY_OVERLAY_BENCH
        needsPoll = true;
#endif
        double wait = LoopTimeout::idleWaitMs (nowMs(), lastVerifyMs_, shown_ && planeOn_ && curFb_ != 0 && ! dirty_, needsPoll);
        if (dirty_ && shown_ && ! gate_.blocks (viewIndex_))
        {
            wait = pacer_->msUntilSlot() - renderBudgetMs_ - 1.5;
            if (wait < 0.0)
                wait = 0.0;
            if (wait > 100.0)
                wait = 100.0;
            if (wait < 1.0)
                wait = 0.0;
        }
        pollfd p[2] = { { kSock, POLLIN, 0 }, { guardWatcher_.fd(), POLLIN, 0 } };   // (a negative fd is ignored by poll)
        const int rc = ::poll (p, 2, static_cast<int> (wait));
        if (rc < 0 && errno != EINTR)
            break;
        if (g_stop)
            break;
        const bool wasShown = shown_, wasDirty = dirty_;
        if (rc > 0 && (p[1].revents & POLLIN))
            guardWatcher_.drain();   // the guard flag is read just below, this very pass
        if (rc > 0 && (p[0].revents & (POLLIN | POLLHUP | POLLERR)))
            if (! drain())
                break;
        {
            // the counters: a timeout is idle unless it had a duty (a picture to draw, the check of a still picture that is due, the debug dump file)
            const bool verifyDue = wasShown && planeOn_ && curFb_ != 0 && ! wasDirty && nowMs() - lastVerifyMs_ >= LoopTimeout::kVerifyMs;
            wakes_.count (rc, rc != 0 || wasDirty || verifyDue || (flags_ & kFlagDump) != 0);
            if (block_)
            {
                __atomic_store_n (&block_->pace.loopWakes, wakes_.wakes, __ATOMIC_RELAXED);
                __atomic_store_n (&block_->pace.loopWakesIdle, wakes_.idle, __ATOMIC_RELAXED);
            }
        }
        if (rc == 0 && shown_ && ! dirty_ && (flags_ & kFlagDump) && ::access (mpckit::tmpFile ("overlay-gpu-dump").c_str(), F_OK) == 0)
            dirty_ = true;     // the debug file asks for the frame on disk: draw the same scene again (once a second at most, maybeDump)
        if (layerBlock_ && sb_lb_load_u32 (&layerBlock_->guard_plane_off, std::memory_order_acquire))
        {
            sb_lb_store_u32 (&layerBlock_->guard_plane_off, 0u, std::memory_order_release);
            gpu::guardTrace ("helper", "guard_flag_read");
            planeOn_ = false;
            curFb_ = 0;
            // the plane is off with the host's flip. It stays off until the plugin's page detector (made after this report) finds one of our views on the current host framebuffer (gpu/guard_state.h):
            // the helper re-presented about 35 ms later over a host screen (the Load dialog) before
            if (shown_)
            {
                const uint32_t ep = gate_.onGuard();
                send (makeMsg (kMsgGuard, ep));
                gpu::guardTrace ("helper", "guard_sent", static_cast<long> (ep));
            }
        }
        // a picture that stays (nothing changes, nothing is updated) is checked too, every LoopTimeout::kVerifyMs (10 s, g134: the loop sleeps that long at rest; the check after an update stays at once a second): another program may have taken the plane since the last update
        if (shown_ && planeOn_ && curFb_ != 0 && ! dirty_ && nowMs() - lastVerifyMs_ >= LoopTimeout::kVerifyMs && ! verifyPlane (curFb_))
            break;
        if (gate_.hidden && shown_ && ! gate_.blocks (viewIndex_))
        {
            dirty_ = true;     // the page is confirmed after a guard plane-off: our plane is off, the picture goes up again
            pacer_->presentNextImmediately();   // ... at once, not at the next stride boundary of the pace grid (g134); the picture after it keeps the grid
        }
        if (dirty_ && shown_ && ! gate_.blocks (viewIndex_))
        {
            if (pacer_->msUntilSlot() - renderBudgetMs_ - 1.5 >= 1.0)
                continue;      // not yet: sleep on
            const bool wasHeld = gate_.hidden;
            if (renderAndPresent())
            {
                if (wasHeld)
                    gpu::guardTrace ("helper", "first_present", viewIndex_);
                dirty_ = false;
                gate_.release();
            }
            else if (exitCode_ != 0)
                break;
            else
                ::usleep (5000);   // the scene could not be read this time (the writer was busy): again in 5 ms
        }
    }
}

void Helper::cleanupAll()
{
    guardWatcher_.stop();
    if (shown_ || planeOn_ || esurf_ != EGL_NO_SURFACE || gsurf_)
        teardownSurface();
    if (layerBlock_)
    {
        layer_block_unmap (layerBlock_);
        layerBlock_ = nullptr;
    }
    if (dpy_ != EGL_NO_DISPLAY)
    {
        api_.eglMakeCurrent (dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (ctx_ != EGL_NO_CONTEXT)
            api_.eglDestroyContext (dpy_, ctx_);
        api_.eglTerminate (dpy_);
        dpy_ = EGL_NO_DISPLAY;
    }
    if (gbm_)
        api_.gbm_device_destroy (gbm_);
    gbm_ = nullptr;
    if (gbmFd_ >= 0)
        ::close (gbmFd_);
    gbmFd_ = -1;
    if (drmFd_ >= 0)
        ::close (drmFd_);   // our copy only; the application keeps the file description
    drmFd_ = -1;
}
} // namespace gpuhelper

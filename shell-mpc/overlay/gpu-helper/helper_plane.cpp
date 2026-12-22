// SynthyBoy - the GPU helper of the MPC overlay: the overlay plane (legacy and atomic), the layer block, framebuffer imports and what the helper publishes about a picture.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "helper.h"

namespace gpuhelper
{
bool Helper::probeAtomicPlane()
{
    if (drmFd_ < 0 || plane_ == 0)
        return false;
    drm_mode_obj_get_properties g;
    std::memset (&g, 0, sizeof g);
    g.obj_id = plane_;
    g.obj_type = DRM_MODE_OBJECT_PLANE;
    if (ioctl (drmFd_, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &g) < 0 || g.count_props == 0 || g.count_props > 1024)
        return false;
    std::vector<uint32_t> ids (g.count_props, 0u);
    std::vector<uint64_t> vals (g.count_props, 0u);
    const uint32_t count = g.count_props;
    g.props_ptr = reinterpret_cast<uintptr_t> (ids.data());
    g.prop_values_ptr = reinterpret_cast<uintptr_t> (vals.data());
    if (ioctl (drmFd_, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &g) < 0 || g.count_props > count)
        return false;
    AtomicPlaneProps p;
    for (uint32_t i = 0; i < g.count_props; ++i)
    {
        drm_mode_get_property gp;
        std::memset (&gp, 0, sizeof gp);
        gp.prop_id = ids[i];
        if (ioctl (drmFd_, DRM_IOCTL_MODE_GETPROPERTY, &gp) < 0)
            continue;
        if      (std::strcmp (gp.name, "FB_ID") == 0)       p.fbId = ids[i];
        else if (std::strcmp (gp.name, "CRTC_ID") == 0)     p.crtcId = ids[i];
        else if (std::strcmp (gp.name, "CRTC_X") == 0)      p.crtcX = ids[i];
        else if (std::strcmp (gp.name, "CRTC_Y") == 0)      p.crtcY = ids[i];
        else if (std::strcmp (gp.name, "CRTC_W") == 0)      p.crtcW = ids[i];
        else if (std::strcmp (gp.name, "CRTC_H") == 0)      p.crtcH = ids[i];
        else if (std::strcmp (gp.name, "SRC_X") == 0)       p.srcX = ids[i];
        else if (std::strcmp (gp.name, "SRC_Y") == 0)       p.srcY = ids[i];
        else if (std::strcmp (gp.name, "SRC_W") == 0)       p.srcW = ids[i];
        else if (std::strcmp (gp.name, "SRC_H") == 0)       p.srcH = ids[i];
        else if (std::strcmp (gp.name, "IN_FENCE_FD") == 0) p.inFenceFd = ids[i];
    }
    if (! p.complete())
        return false;
    drm_mode_atomic testReq;
    std::memset (&testReq, 0, sizeof testReq);
    testReq.flags = DRM_MODE_ATOMIC_TEST_ONLY;
    if (ioctl (drmFd_, DRM_IOCTL_MODE_ATOMIC, &testReq) != 0)
        return false;
    atomicProps_ = p;
    return true;
}

void Helper::initFenceSync()
{
    fenceSync_ = false;
    if (::access (mpckit::tmpFile ("overlay-nofence").c_str(), F_OK) == 0)
        return;
    const char* ext = api_.eglQueryString (dpy_, EGL_EXTENSIONS);
    if (ext == nullptr || ! hasToken (ext, "EGL_ANDROID_native_fence_sync"))
        return;
    eglCreateSyncKHR_ = reinterpret_cast<EGLSyncKHR (*) (EGLDisplay, EGLenum, const EGLint*)> (api_.eglGetProcAddress ("eglCreateSyncKHR"));
    eglDestroySyncKHR_ = reinterpret_cast<EGLBoolean (*) (EGLDisplay, EGLSyncKHR)> (api_.eglGetProcAddress ("eglDestroySyncKHR"));
    eglDupNativeFenceFDANDROID_ = reinterpret_cast<EGLint (*) (EGLDisplay, EGLSyncKHR)> (api_.eglGetProcAddress ("eglDupNativeFenceFDANDROID"));
    if (! eglCreateSyncKHR_ || ! eglDestroySyncKHR_ || ! eglDupNativeFenceFDANDROID_)
        return;
    if (! probeAtomicPlane())
        return;
    fenceSync_ = true;
}

bool Helper::planeSetLegacy (uint32_t fb)
{
    drm_mode_set_plane s;
    std::memset (&s, 0, sizeof s);
    s.plane_id = plane_;
    s.crtc_id = crtc_;
    s.fb_id = fb;
    s.crtc_x = panelX_;
    s.crtc_y = panelY_;
    s.crtc_w = static_cast<uint32_t> (bw_);
    s.crtc_h = static_cast<uint32_t> (bh_);
    s.src_w = static_cast<uint32_t> (bw_) << 16;
    s.src_h = static_cast<uint32_t> (bh_) << 16;
    if (ioctl (drmFd_, DRM_IOCTL_MODE_SETPLANE, &s) < 0)
        return false;
    planeOn_ = true;
    return true;
}

bool Helper::planeSetAtomic (uint32_t fb, int fenceFd)
{
    uint32_t propIds[11] = {
        atomicProps_.fbId, atomicProps_.crtcId,
        atomicProps_.crtcX, atomicProps_.crtcY, atomicProps_.crtcW, atomicProps_.crtcH,
        atomicProps_.srcX, atomicProps_.srcY, atomicProps_.srcW, atomicProps_.srcH,
        atomicProps_.inFenceFd
    };
    uint64_t propVals[11] = {
        static_cast<uint64_t> (fb),
        static_cast<uint64_t> (crtc_),
        static_cast<uint64_t> (static_cast<int64_t> (panelX_)),
        static_cast<uint64_t> (static_cast<int64_t> (panelY_)),
        static_cast<uint64_t> (static_cast<uint32_t> (bw_)),
        static_cast<uint64_t> (static_cast<uint32_t> (bh_)),
        0ULL,
        0ULL,
        static_cast<uint64_t> (static_cast<uint32_t> (bw_)) << 16,
        static_cast<uint64_t> (static_cast<uint32_t> (bh_)) << 16,
        static_cast<uint64_t> (static_cast<int64_t> (fenceFd))
    };
    uint32_t objId = plane_;
    uint32_t countProps = fenceFd >= 0 ? 11u : 10u;
    drm_mode_atomic req;
    std::memset (&req, 0, sizeof req);
    req.flags = 0;
    req.count_objs = 1;
    req.objs_ptr = reinterpret_cast<uintptr_t> (&objId);
    req.count_props_ptr = reinterpret_cast<uintptr_t> (&countProps);
    req.props_ptr = reinterpret_cast<uintptr_t> (propIds);
    req.prop_values_ptr = reinterpret_cast<uintptr_t> (propVals);
    if (ioctl (drmFd_, DRM_IOCTL_MODE_ATOMIC, &req) < 0)
        return false;
    planeOn_ = true;
    return true;
}

bool Helper::planeSet (uint32_t fb, int fenceFd)
{
    if (fenceSync_)
        return planeSetAtomic (fb, fenceFd);
    return planeSetLegacy (fb);
}

void Helper::planeOff()
{
    curFb_ = 0;
    if (drmFd_ < 0)
        return;
    if (fenceSync_)
    {
        uint32_t propIds[2] = { atomicProps_.fbId, atomicProps_.crtcId };
        uint64_t propVals[2] = { 0ULL, 0ULL };
        uint32_t objId = plane_, countProps = 2u;
        drm_mode_atomic req;
        std::memset (&req, 0, sizeof req);
        req.flags = 0;
        req.count_objs = 1;
        req.objs_ptr = reinterpret_cast<uintptr_t> (&objId);
        req.count_props_ptr = reinterpret_cast<uintptr_t> (&countProps);
        req.props_ptr = reinterpret_cast<uintptr_t> (propIds);
        req.prop_values_ptr = reinterpret_cast<uintptr_t> (propVals);
        if (ioctl (drmFd_, DRM_IOCTL_MODE_ATOMIC, &req) == 0)
        {
            planeOn_ = false;
            return;
        }
    }
    drm_mode_set_plane s;
    std::memset (&s, 0, sizeof s);
    s.plane_id = plane_;
    ioctl (drmFd_, DRM_IOCTL_MODE_SETPLANE, &s);
    planeOn_ = false;
}

void Helper::ensureLayerBlock()
{
    if (layerBlock_ != nullptr)
        return;
    const double t = nowMs();
    if (t - lastLayerBlockProbeMs_ < 1000.0)
        return;
    lastLayerBlockProbeMs_ = t;
    layerBlock_ = layer_block_map (layer_block_path(), false);
    layer_block_recover_writer (layerBlock_);   // a helper killed in the middle of a publish left seq odd: close that write before the first publish
    if (layerBlock_ != nullptr)
        guardWatcher_.start (layerBlock_);   // the flag is waited for, not polled (wakes the loop through its eventfd)
}

LayerFields Helper::makePresentFields (uint32_t fb) const noexcept
{
    LayerFields f {};
    f.helper_pid = static_cast<int32_t> (getpid());
    f.plane_id = plane_;
    f.crtc_id = crtc_;
    f.fb_id = fb;
    f.crtc_x = panelX_;
    f.crtc_y = panelY_;
    f.crtc_w = static_cast<uint32_t> (bw_);
    f.crtc_h = static_cast<uint32_t> (bh_);
    f.src_x = 0u;
    f.src_y = 0u;
    f.src_w = static_cast<uint32_t> (bw_) << 16;
    f.src_h = static_cast<uint32_t> (bh_) << 16;
    f.enabled = 1u;
    f.page_id = viewIndex_;
    if (viewIndex_ >= 0 && viewIndex_ < layout::kNumViews)
    {
        f.expected_marker_l = layout::kViews[viewIndex_].markers[0].rgb;
        f.expected_marker_r = layout::kViews[viewIndex_].markers[1].rgb;
    }
    f.rotation = static_cast<uint32_t> (rot_);
    return f;
}

LayerFields Helper::makeHideFields() const noexcept
{
    LayerFields f {};
    f.helper_pid = static_cast<int32_t> (getpid());
    f.plane_id = plane_;
    f.crtc_id = 0u;
    f.fb_id = 0u;
    f.enabled = 0u;
    f.page_id = -1;
    f.expected_marker_l = 0u;
    f.expected_marker_r = 0u;
    f.rotation = static_cast<uint32_t> (rot_);
    return f;
}

void Helper::releaseSurfaceBo (void* p)
{
    if (p && gsurf_)
        api_.gbm_surface_release_buffer (gsurf_, static_cast<struct gbm_bo*> (p));
}

void Helper::hidePlane()
{
    curFb_ = 0;
    planeOff();
    if (prevBo_)
    {
        api_.gbm_surface_release_buffer (gsurf_, prevBo_);
        prevBo_ = nullptr;
    }
    ensureLayerBlock();
    if (layerBlock_)
    {
        const LayerFields lf = makeHideFields();
        layer_block_publish (layerBlock_, &lf);
    }
    planeOn_ = false;
}

uint32_t Helper::framebufferFor (struct gbm_bo* bo, std::string& error)
{
    const uint32_t key = api_.gbm_bo_get_handle (bo).u32;
    for (const Import& i : imports_)
        if (i.fb && i.key == key)
            return i.fb;
    int slot = -1;
    for (int i = 0; i < kMaxLedger; ++i)
        if (! imports_[i].fb && ! imports_[i].handle) { slot = i; break; }
    if (slot < 0)
    {
        error = "too many buffer objects";
        return 0;
    }
    const int dfd = api_.gbm_bo_get_fd (bo);
    if (dfd < 0)
    {
        error = "gbm_bo_get_fd failed";
        return 0;
    }
    drm_prime_handle ph;
    std::memset (&ph, 0, sizeof ph);
    ph.fd = dfd;
    const int rc = ioctl (drmFd_, DRM_IOCTL_PRIME_FD_TO_HANDLE, &ph);
    const int perr = errno;
    ::close (dfd);
    if (rc < 0)
    {
        error = std::string ("PRIME_FD_TO_HANDLE: ") + std::strerror (perr);
        return 0;
    }
    imports_[slot].key = key;
    imports_[slot].handle = ph.handle;
    ledgerSet (block_, slot, ph.handle, 0);
    drm_mode_fb_cmd2 f;
    std::memset (&f, 0, sizeof f);
    f.width = api_.gbm_bo_get_width (bo);
    f.height = api_.gbm_bo_get_height (bo);
    f.pixel_format = DRM_FORMAT_ARGB8888;
    f.handles[0] = ph.handle;
    f.pitches[0] = api_.gbm_bo_get_stride (bo);
    if (ioctl (drmFd_, DRM_IOCTL_MODE_ADDFB2, &f) < 0)
    {
        error = std::string ("ADDFB2: ") + std::strerror (errno);
        drm_gem_close gc;
        std::memset (&gc, 0, sizeof gc);
        gc.handle = ph.handle;
        ioctl (drmFd_, DRM_IOCTL_GEM_CLOSE, &gc);
        imports_[slot] = Import();
        ledgerSet (block_, slot, 0, 0);
        return 0;
    }
    imports_[slot].fb = f.fb_id;
    ledgerSet (block_, slot, ph.handle, f.fb_id);
    return f.fb_id;
}

void Helper::dropImports()
{
    for (int i = 0; i < kMaxLedger; ++i)
    {
        Import& im = imports_[i];
        if (im.fb)
        {
            uint32_t id = im.fb;
            ioctl (drmFd_, DRM_IOCTL_MODE_RMFB, &id);
        }
        if (im.handle)
        {
            drm_gem_close gc;
            std::memset (&gc, 0, sizeof gc);
            gc.handle = im.handle;
            ioctl (drmFd_, DRM_IOCTL_GEM_CLOSE, &gc);
        }
        if (im.fb || im.handle)
            ledgerSet (block_, i, 0, 0);
        im = Import();
    }
}

bool Helper::verifyPlane (uint32_t fb)
{
    lastVerifyMs_ = nowMs();
    drm_mode_get_plane p;
    std::memset (&p, 0, sizeof p);
    p.plane_id = plane_;
    if (ioctl (drmFd_, DRM_IOCTL_MODE_GETPLANE, &p) < 0)
    {
        sendError (std::string ("SETPLANE: GETPLANE of the plane after the update failed: ") + std::strerror (errno));
        return false;
    }
    if (p.crtc_id == 0 && p.fb_id == 0)
    {
        if (layerBlock_ && sb_lb_load_u32 (&layerBlock_->guard_plane_off, std::memory_order_acquire))
        {
            planeOn_ = false;
            curFb_ = 0;
            return true;
        }
        // switched off, not taken (a mode set of the application switches off every plane it does not name): the same framebuffer goes on again
        if (! planeSet (fb))
        {
            sendError (std::string ("SETPLANE: the plane was switched off and cannot be set again: ") + std::strerror (errno));
            return false;
        }
        ++planeRefreshes_;
        ++planeChecks_;
        return true;
    }
    if (p.crtc_id != crtc_ || p.fb_id != fb)
    {
        sendError ("SETPLANE: plane " + std::to_string (plane_) + " reports crtc " + std::to_string (p.crtc_id) + " fb " + std::to_string (p.fb_id) + ", not ours (taken by another program)");
        planeOn_ = false;   // not ours any more: the clean-up must not switch it off
        return false;
    }
    ++planeChecks_;
    return true;
}

void Helper::publishRender (double t0, double tGen, double tBuilt, double tSubmitted, double tFinished, double t1, const SceneData& s) noexcept
{
    RenderBlock& r = block_->render;
    auto us = [] (double ms) { return static_cast<uint32_t> (ms < 0.0 ? 0.0 : ms * 1000.0 + 0.5); };
    auto add = [] (uint32_t& f, uint32_t v) { __atomic_store_n (&f, f + v, __ATOMIC_RELAXED); };
    const uint32_t total = us (t1 - t0);
    add (r.totalUs, total);
    add (r.readUs, us (tGen - t0));
    add (r.buildUs, us (tBuilt - tGen));
    add (r.submitUs, us (tSubmitted - tBuilt));
    add (r.finishUs, us (tFinished - tSubmitted));
    add (r.tailUs, us (t1 - tFinished));
    add (r.ops, s.numOps);
    add (r.cachedOps, lastCached_);
    add (r.redrawn, lastRedrawn_);
    add (r.paintedPx, lastPaintedPx_);
    add (r.fullFrames, lastPaintedPx_ >= static_cast<uint32_t> (bw_ * bh_) ? 1u : 0u);
    add (r.verts, static_cast<uint32_t> (verts_.size()));
    add (r.draws, static_cast<uint32_t> (draws_.size()));
    const uint32_t b = std::min<uint32_t> (63u, total / 1000u);
    add (r.hist[b], 1u);
    add (r.count, 1u);
}

void Helper::publishPace() noexcept
{
    const PaceStats& ps = pacer_->stats();
    for (int i = 0; i < PaceStats::kVb; ++i)
        __atomic_store_n (&block_->pace.vb[i], ps.vb[i], __ATOMIC_RELAXED);
    for (int i = 0; i < PaceStats::kMs; ++i)
        __atomic_store_n (&block_->pace.ms[i], ps.ms[i], __ATOMIC_RELAXED);
    __atomic_store_n (&block_->pace.count, ps.count, __ATOMIC_RELAXED);
    __atomic_store_n (&block_->pace.planeChecks, planeChecks_, __ATOMIC_RELAXED);
    __atomic_store_n (&block_->pace.planeRefreshes, planeRefreshes_, __ATOMIC_RELAXED);
}
} // namespace gpuhelper

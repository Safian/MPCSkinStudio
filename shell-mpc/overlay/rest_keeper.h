// SynthyBoy - MPC overlay: coordinates static host-buffer baking while a page rests and smooth handoff back to the live overlay plane.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "drm_interfaces.h"
#include "geometry.h"
#include "gpu/scene.h"
#include "rest_bake.h"

namespace synthyboy_mpc { namespace overlay {

/** Owns the static-rest lifecycle for a scoped UI region:
    - Live: waits until the view's static transfer region is settled and confirmed presented on the GPU plane, copies the scanout plane pixels, verifies host page identity per buffer, bakes the
      composed region into host buffers, and stores the exact settled scene as a bridge for waking.
    - Resting: overlay plane may hide; samples front buffer integrity with a prime stride (plus immediate detection on front buffer flip) and guards original pixel lookup through IFrameSource.
    - Waking: submits the stored bridge scene first and keeps host buffers intact until presentation is explicitly acknowledged (or synchronous CPU scanout takes ownership), then restores only buffers
      whose page identity still holds and whose pixels were not already repainted by the host. */
class RestKeeper final : public IFrameSource
{
public:
    enum class Phase { Live, Resting, Waking };

    static constexpr int kMaxBuffers = 6;
    static constexpr size_t kProbeStride = 17;

    struct Target
    {
        bool eligible = false;
        bool settled = false;
        uint32_t key = 0;
        const char* waitReason = "no static plot";
        Rect panelPlane;
        Rect panelClip;
        Rect panelExcludes[8];
        int numExcludes = 0;
    };

    RestKeeper (IPlaneBackend& backend, IFrameSource& source) noexcept
        : backend_ (backend), source_ (source) {}

    Phase phase() const noexcept { return phase_; }
    bool live() const noexcept { return phase_ == Phase::Live; }
    bool resting() const noexcept { return phase_ == Phase::Resting; }
    bool waking() const noexcept { return phase_ == Phase::Waking; }

    bool hasBridgeScene() const noexcept { return hasBridgeScene_; }
    const gpu::SceneData& bridgeScene() const noexcept { return bridgeScene_; }
    uint32_t bridgeSeq() const noexcept { return bridgeSeq_; }
    void setBridgeSeq (uint32_t seq) noexcept { bridgeSeq_ = seq; }
    void saveBridgeScene (const gpu::SceneData& scene) noexcept { bridgeScene_ = scene; hasBridgeScene_ = true; }
    uint32_t settledKey() const noexcept { return restKey_; }

    unsigned long bakes() const noexcept { return bakes_; }
    unsigned long rebakes() const noexcept { return rebakes_; }
    unsigned long restores() const noexcept { return restores_; }
    unsigned long wakes() const noexcept { return wakes_; }
    unsigned long pageGones() const noexcept { return pageGones_; }
    unsigned long bakeFails() const noexcept { return bakeFails_; }
    unsigned long skippedBackBuffers() const noexcept { return skippedBackBuffers_; }
    const std::string& lastReason() const noexcept { return lastReason_; }
    size_t bakedBufferCount() const noexcept { return records_.size(); }

    /** Quick read-only check while Resting: false when the front buffer changed to an unbaked buffer or any sampled baked pixel no longer matches what we wrote. */
    bool peekFrontIntact()
    {
        if (phase_ != Phase::Resting)
            return true;
        int pw = 0, ph = 0;
        if (! source_.begin (pw, ph))
            return false;
        struct End { IFrameSource& s; ~End() { s.end(); } } endGuard { source_ };
        const uint64_t fid = source_.bufferId();
        const restbake::Record* rec = findRecord (fid);
        if (rec == nullptr || rec->empty())
        {
            lastFrontId_ = fid;
            return false;
        }
        const bool flipped = lastFrontId_ != fid;
        lastFrontId_ = fid;
        if (flipped)
        {
            // Verify the full set of sampled pixels when a different buffer lands on scanout.
            WritableFrame wf[kMaxBuffers];
            const int nw = source_.writableFrames (wf, kMaxBuffers);
            for (int i = 0; i < nw; ++i)
                if (wf[i].id == fid)
                {
                    const bool ok = restbake::mismatches (*rec, wf[i], kProbeStride, 0) == 0;
                    source_.endWritable();
                    return ok;
                }
            source_.endWritable();
            // Non-writable buffer on scanout: probe corners + center via IFrameSource::pixel.
            return probeReadOnly (*rec, 0);
        }
        probePhase_ = (probePhase_ + 1) % kProbeStride;
        WritableFrame wf[kMaxBuffers];
        const int nw = source_.writableFrames (wf, kMaxBuffers);
        for (int i = 0; i < nw; ++i)
            if (wf[i].id == fid)
            {
                const bool ok = restbake::mismatches (*rec, wf[i], kProbeStride, probePhase_) == 0;
                source_.endWritable();
                return ok;
            }
        source_.endWritable();
        return probeReadOnly (*rec, probePhase_);
    }

    /** Attempts to enter Resting from Live on the step after the target was first seen settled, once `planeShows` confirms the final frame's presentation on scanout. No timer: the two events decide. A bake that failed
        is not retried until the target changes or the plane shows a new frame in flight (`planeShows` false), so a failing bake never spins every step. */
    template <class VerifyFn>
    bool tryRest (double, const Target& target, bool planeShows, const gpu::SceneData& settledScene, VerifyFn&& verify)
    {
        if (phase_ != Phase::Live)
            return false;
        if (! target.eligible || ! target.settled)
        {
            settled_ = false;
            bakeFailed_ = false;
            lastReason_ = target.waitReason;
            return false;
        }
        if (! settled_ || target.key != restKey_)
        {
            settled_ = true;
            bakeFailed_ = false;
            restKey_ = target.key;
            return false;
        }
        if (! planeShows)
        {
            bakeFailed_ = false;
            lastReason_ = "awaiting GPU presentation";
            return false;
        }
        if (bakeFailed_)
            return false;
        if (! bakeAll (target, settledScene, std::forward<VerifyFn> (verify)))
        {
            bakeFailed_ = true;
            return false;
        }
        phase_ = Phase::Resting;
        ++bakes_;
        lastReason_ = "resting";
        return true;
    }

    /** Handles host repaint / buffer flip while Resting (after PageDetector verified the current frame).
        Returns true if Resting can continue (either still intact or safely re-baked into a writable verified buffer),
        or false if wake is needed (returns transitioned to Waking). */
    template <class VerifyFn>
    bool maintainResting (const Target& target, VerifyFn&& verify)
    {
        if (phase_ != Phase::Resting)
            return false;
        if (! target.eligible || ! target.settled || target.key != restKey_)
        {
            beginWake ("target changed");
            return false;
        }
        int pw = 0, ph = 0;
        if (! source_.begin (pw, ph))
        {
            beginWake ("frame unreadable");
            return false;
        }
        struct End
        {
            IFrameSource& s;
            ~End() { s.endWritable(); s.end(); }
        } endGuard { source_ };

        const uint64_t fid = source_.bufferId();
        WritableFrame wf[kMaxBuffers];
        const int nw = source_.writableFrames (wf, kMaxBuffers);
        int frontIdx = -1;
        for (int i = 0; i < nw; ++i)
            if (wf[i].id == fid && fid != 0)
            {
                frontIdx = i;
                break;
            }

        const restbake::Record* rec = findRecord (fid);
        if (rec != nullptr && frontIdx >= 0 && restbake::mismatches (*rec, wf[frontIdx], kProbeStride, probePhase_) == 0)
        {
            lastFrontId_ = fid;
            return true;
        }

        // Front buffer was repainted or flipped to an unbaked buffer: re-bake only if plane pixels match, buffer is writable, and page identity is verified.
        if (frontIdx < 0 || planePixels_.empty() || target.panelPlane.w != planeW_ || target.panelPlane.h != planeH_ || ! verify (wf[frontIdx]))
        {
            beginWake ("repaint or unwritable front");
            return false;
        }

        const restbake::PanelArea pa { planePixels_.data(), static_cast<uint32_t> (planeW_ * 4), 0xff000000u,
                                       target.panelPlane.x, target.panelPlane.y, planeW_, planeH_ };
        restbake::Record updated;
        if (restbake::bake (updated, wf[frontIdx].id, wf[frontIdx], pa, &target.panelClip, target.panelExcludes, target.numExcludes, rec) == 0)
        {
            beginWake ("rebake empty");
            return false;
        }
        upsertRecord (std::move (updated));
        lastFrontId_ = fid;
        ++rebakes_;
        lastReason_ = "rebaked";
        return true;
    }

    void beginWake (const char* why = "wake") noexcept
    {
        if (phase_ == Phase::Waking)
            return;
        phase_ = Phase::Waking;
        bridgeSeq_ = 0;
        ++wakes_;
        if (why != nullptr)
            lastReason_ = why;
    }

    /** Completes Waking -> Live once GPU presentation of bridgeSeq_ (or synchronous CPU scanout) is confirmed: safely restores original pixels on verified buffers. */
    template <class VerifyFn>
    void finishWake (VerifyFn&& verify)
    {
        if (phase_ != Phase::Waking)
            return;
        restoreAll (std::forward<VerifyFn> (verify));
        resetToLive ("live");
    }

    /** Leaves Resting / Waking immediately when page disappears, modal opens, overlay disables, or shuts down: never leaves stale baked pixels on verified page buffers, and never scribbles on foreign pages. */
    template <class VerifyFn>
    void pageGone (VerifyFn&& verify, const char* why = "page gone")
    {
        if (phase_ != Phase::Live)
        {
            restoreAll (std::forward<VerifyFn> (verify));
            ++pageGones_;
        }
        resetToLive (why);
    }

    void status (std::string& out) const
    {
        std::ostringstream o;
        const char* ph = phase_ == Phase::Live ? "live" : (phase_ == Phase::Resting ? "resting" : "waking");
        o << "rest_phase: " << ph
          << "\nrest_buffers: " << records_.size()
          << "\nrest_bakes: " << bakes_
          << "\nrest_rebakes: " << rebakes_
          << "\nrest_wakes: " << wakes_
          << "\nrest_restores: " << restores_
          << "\nrest_page_gones: " << pageGones_
          << "\nrest_bake_fails: " << bakeFails_
          << "\nrest_skipped_back_buffers: " << skippedBackBuffers_
          << "\nrest_bridge_seq: " << bridgeSeq_
          << "\nrest_reason: " << (lastReason_.empty() ? "none" : lastReason_) << "\n";
        out += o.str();
        source_.describe (out);
    }

    // ---- IFrameSource (returns pre-bake host pixels wherever our bake covered them) ----

    bool begin (int& panelW, int& panelH) override
    {
        curRec_ = nullptr;
        if (! source_.begin (panelW, panelH))
            return false;
        if (phase_ != Phase::Live)
            curRec_ = findRecord (source_.bufferId());
        return true;
    }

    bool pixel (int px, int py, uint32_t& rgb) noexcept override
    {
        if (curRec_ != nullptr && ! curRec_->empty() && restbake::pointInRect (px, py, curRec_->rect))
        {
            const uint32_t idx = static_cast<uint32_t> (py - curRec_->rect.y) * static_cast<uint32_t> (curRec_->rect.w)
                               + static_cast<uint32_t> (px - curRec_->rect.x);
            const auto it = std::lower_bound (curRec_->indices.begin(), curRec_->indices.end(), idx);
            if (it != curRec_->indices.end() && *it == idx)
            {
                const size_t pos = static_cast<size_t> (it - curRec_->indices.begin());
                rgb = curRec_->saved[pos] & 0x00ffffffu;
                return true;
            }
        }
        return source_.pixel (px, py, rgb);
    }

    void end() noexcept override
    {
        curRec_ = nullptr;
        source_.end();
    }

    void release() noexcept override
    {
        curRec_ = nullptr;
        records_.clear();
        planePixels_.clear();
        hasBridgeScene_ = false;
        bridgeSeq_ = 0;
        phase_ = Phase::Live;
        settled_ = false;
        source_.release();
    }

    std::string fatalError() const override { return source_.fatalError(); }
    uint64_t bufferId() const noexcept override { return source_.bufferId(); }
    int writableFrames (WritableFrame* out, int max) noexcept override { return source_.writableFrames (out, max); }
    void endWritable() noexcept override { source_.endWritable(); }
    void describe (std::string& out) const override { source_.describe (out); }

private:
    const restbake::Record* findRecord (uint64_t id) const noexcept
    {
        if (id == 0)
            return nullptr;
        for (const auto& r : records_)
            if (r.id == id)
                return &r;
        return nullptr;
    }

    void upsertRecord (restbake::Record&& rec)
    {
        for (auto& r : records_)
        {
            if (r.id == rec.id)
            {
                r = std::move (rec);
                return;
            }
        }
        if (records_.size() < static_cast<size_t> (kMaxBuffers))
            records_.push_back (std::move (rec));
    }

    bool probeReadOnly (const restbake::Record& rec, size_t phase) noexcept
    {
        if (rec.empty() || rec.rect.w <= 0)
            return true;
        const size_t n = rec.indices.size();
        const size_t step = std::max<size_t> (kProbeStride * 4u, 1u);
        for (size_t i = phase % step; i < n; i += step)
        {
            const uint32_t idx = rec.indices[i];
            const int px = rec.rect.x + static_cast<int> (idx % static_cast<uint32_t> (rec.rect.w));
            const int py = rec.rect.y + static_cast<int> (idx / static_cast<uint32_t> (rec.rect.w));
            uint32_t cur = 0;
            if (! source_.pixel (px, py, cur) || (cur & 0x00ffffffu) != (rec.baked[i] & 0x00ffffffu))
                return false;
        }
        return true;
    }

    template <class VerifyFn>
    bool bakeAll (const Target& target, const gpu::SceneData& settledScene, VerifyFn&& verify)
    {
        if (target.panelPlane.w <= 0 || target.panelPlane.h <= 0 || target.panelClip.w <= 0 || target.panelClip.h <= 0)
        {
            ++bakeFails_;
            lastReason_ = "invalid target geometry";
            return false;
        }
        int pw = 0, ph = 0;
        if (! backend_.copyPlanePicture (planePixels_, pw, ph))
        {
            ++bakeFails_;
            lastReason_ = "plane copy failed";
            return false;
        }
        if (pw != target.panelPlane.w || ph != target.panelPlane.h)
        {
            ++bakeFails_;
            lastReason_ = "plane size mismatch";
            return false;
        }
        int sw = 0, sh = 0;
        if (! source_.begin (sw, sh))
        {
            ++bakeFails_;
            lastReason_ = "host frame unreadable";
            return false;
        }
        struct End
        {
            IFrameSource& s;
            ~End() { s.endWritable(); s.end(); }
        } endGuard { source_ };

        const uint64_t frontId = source_.bufferId();
        WritableFrame wf[kMaxBuffers];
        const int nw = source_.writableFrames (wf, kMaxBuffers);
        int frontIdx = -1;
        for (int i = 0; i < nw; ++i)
            if (wf[i].id == frontId && frontId != 0)
            {
                frontIdx = i;
                break;
            }
        if (frontIdx < 0)
        {
            ++bakeFails_;
            lastReason_ = "host front buffer not writable";
            return false;
        }
        if (! verify (wf[frontIdx]))
        {
            ++bakeFails_;
            lastReason_ = "front page mismatch";
            return false;
        }

        const restbake::PanelArea pa { planePixels_.data(), static_cast<uint32_t> (pw * 4), 0xff000000u,
                                       target.panelPlane.x, target.panelPlane.y, pw, ph };
        records_.clear();
        restbake::Record frontRec;
        if (restbake::bake (frontRec, wf[frontIdx].id, wf[frontIdx], pa, &target.panelClip, target.panelExcludes, target.numExcludes) == 0)
        {
            ++bakeFails_;
            lastReason_ = "empty baked region";
            return false;
        }
        records_.push_back (std::move (frontRec));

        for (int i = 0; i < nw; ++i)
        {
            if (i == frontIdx || wf[i].id == 0 || findRecord (wf[i].id) != nullptr)
                continue;
            if (! verify (wf[i]))
            {
                ++skippedBackBuffers_;
                continue;
            }
            restbake::Record backRec;
            if (restbake::bake (backRec, wf[i].id, wf[i], pa, &target.panelClip, target.panelExcludes, target.numExcludes) > 0)
                upsertRecord (std::move (backRec));
        }

        planeW_ = pw;
        planeH_ = ph;
        lastFrontId_ = frontId;
        bridgeScene_ = settledScene;
        hasBridgeScene_ = true;
        bridgeSeq_ = 0;
        return true;
    }

    template <class VerifyFn>
    void restoreAll (VerifyFn&& verify)
    {
        if (records_.empty())
            return;
        int sw = 0, sh = 0;
        if (source_.begin (sw, sh))
        {
            WritableFrame wf[kMaxBuffers];
            const int nw = source_.writableFrames (wf, kMaxBuffers);
            for (auto& rec : records_)
            {
                if (rec.empty())
                    continue;
                for (int i = 0; i < nw; ++i)
                {
                    if (wf[i].id != rec.id)
                        continue;
                    if (verify (wf[i]))
                    {
                        if (restbake::restore (rec, wf[i]) > 0)
                            ++restores_;
                    }
                    break;
                }
                rec.clear();
            }
            source_.endWritable();
            source_.end();
        }
        records_.clear();
    }

    void resetToLive (const char* why) noexcept
    {
        curRec_ = nullptr;
        records_.clear();
        planePixels_.clear();
        hasBridgeScene_ = false;
        bridgeSeq_ = 0;
        settled_ = false;
        lastFrontId_ = 0;
        phase_ = Phase::Live;
        if (why != nullptr)
            lastReason_ = why;
    }

    IPlaneBackend& backend_;
    IFrameSource& source_;
    Phase phase_ = Phase::Live;
    bool settled_ = false;
    bool bakeFailed_ = false;   // the last bake of this settled target failed: no retry until the target changes or a new frame is in flight
    uint32_t restKey_ = 0;
    uint64_t lastFrontId_ = 0;
    size_t probePhase_ = 0;
    std::vector<restbake::Record> records_;
    const restbake::Record* curRec_ = nullptr;
    std::vector<uint32_t> planePixels_;
    int planeW_ = 0, planeH_ = 0;
    gpu::SceneData bridgeScene_ {};
    bool hasBridgeScene_ = false;
    uint32_t bridgeSeq_ = 0;
    unsigned long bakes_ = 0, rebakes_ = 0, wakes_ = 0, restores_ = 0, pageGones_ = 0, bakeFails_ = 0, skippedBackBuffers_ = 0;
    std::string lastReason_;
};

}} // namespace synthyboy_mpc::overlay

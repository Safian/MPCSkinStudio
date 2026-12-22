// SynthyBoy - the GPU helper of the MPC overlay: scene to draws, the cached layers, the glow and the picture's render and present.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "helper.h"

namespace gpuhelper
{
void Helper::transformRows (float rx[3], float ry[3]) const
{
    const float W = static_cast<float> (w_), H = static_cast<float> (h_);
    // the buffer pixel (bx, by) of the canvas pixel (x, y), memory row 0 = the top of the GL framebuffer: 90: (y, W - x); 270: (H - y, x); 0: (x, y); 180: (W - x, H - y)
    if (rot_ == 90)       { rx[0] = 0.0f; rx[1] = 2.0f / H; rx[2] = -1.0f; ry[0] = 2.0f / W; ry[1] = 0.0f; ry[2] = -1.0f; }
    else if (rot_ == 270) { rx[0] = 0.0f; rx[1] = -2.0f / H; rx[2] = 1.0f; ry[0] = -2.0f / W; ry[1] = 0.0f; ry[2] = 1.0f; }
    else if (rot_ == 0)   { rx[0] = 2.0f / W; rx[1] = 0.0f; rx[2] = -1.0f; ry[0] = 0.0f; ry[1] = -2.0f / H; ry[2] = 1.0f; }
    else                  { rx[0] = -2.0f / W; rx[1] = 0.0f; rx[2] = 1.0f; ry[0] = 0.0f; ry[1] = 2.0f / H; ry[2] = -1.0f; }
}

void Helper::setTransform()
{
    float rx[3], ry[3];
    transformRows (rx, ry);
    api_.glUniform3f (u_.rowX, rx[0], rx[1], rx[2]);
    api_.glUniform3f (u_.rowY, ry[0], ry[1], ry[2]);
}

void Helper::scissorBox (const ClipGeom& g, int box[4]) const
{
    float rx[3], ry[3];
    transformRows (rx, ry);
    float lox = 1.0e9f, hix = -1.0e9f, loy = 1.0e9f, hiy = -1.0e9f;
    const float xs[2] = { static_cast<float> (g.x0), static_cast<float> (g.x1) }, ys[2] = { static_cast<float> (g.y0), static_cast<float> (g.y1) };
    for (float x : xs)
        for (float y : ys)
        {
            const float px = ((rx[0] * x + rx[1] * y + rx[2]) * 0.5f + 0.5f) * static_cast<float> (bw_), py = ((ry[0] * x + ry[1] * y + ry[2]) * 0.5f + 0.5f) * static_cast<float> (bh_);
            lox = std::min (lox, px); hix = std::max (hix, px); loy = std::min (loy, py); hiy = std::max (hiy, py);
        }
    box[0] = std::max (0, static_cast<int> (std::floor (lox + 0.001f)));
    box[1] = std::max (0, static_cast<int> (std::floor (loy + 0.001f)));
    box[2] = std::min (bw_, static_cast<int> (std::ceil (hix - 0.001f))) - box[0];
    box[3] = std::min (bh_, static_cast<int> (std::ceil (hiy - 0.001f))) - box[1];
}

void Helper::applyScissor()
{
    const bool pic = curTarget_ < 0;
    const bool clipWant = clipOn_ && (pic || curTarget_ >= 2), frameWant = frameBoxOn_ && (pic || curTarget_ >= 2);
    if (! clipWant && ! frameWant)
    {
        api_.glDisable (GL_SCISSOR_TEST);
        return;
    }
    int x0 = 0, y0 = 0, x1 = bw_, y1 = bh_;
    if (clipWant)
    {
        x0 = std::max (x0, clipBox_[0]); y0 = std::max (y0, clipBox_[1]);
        x1 = std::min (x1, clipBox_[0] + std::max (0, clipBox_[2])); y1 = std::min (y1, clipBox_[1] + std::max (0, clipBox_[3]));
    }
    if (frameWant)
    {
        x0 = std::max (x0, frameBox_[0]); y0 = std::max (y0, frameBox_[1]);
        x1 = std::min (x1, frameBox_[0] + frameBox_[2]); y1 = std::min (y1, frameBox_[1] + frameBox_[3]);
    }
    api_.glEnable (GL_SCISSOR_TEST);
    api_.glScissor (x0, y0, std::max (0, x1 - x0), std::max (0, y1 - y0));
}

void Helper::premul (uint32_t rgba, float* c)
{
    const float a = static_cast<float> (rgba & 255u) / 255.0f;
    c[0] = static_cast<float> ((rgba >> 24) & 255u) / 255.0f * a;
    c[1] = static_cast<float> ((rgba >> 16) & 255u) / 255.0f * a;
    c[2] = static_cast<float> ((rgba >> 8) & 255u) / 255.0f * a;
    c[3] = a;
}

Draw& Helper::begin (int prim, int kind, uint32_t rgba, float half)
{
    draws_.emplace_back();
    Draw& d = draws_.back();
    d.prim = prim;
    d.kind = kind;
    d.first = static_cast<int> (verts_.size());
    d.half = half;
    premul (rgba, d.colour);
    return d;
}

void Helper::quad (float x0, float y0, float x1, float y1, float d0a, float d0b, float d1a, float d1b)
{
    // corners (x0,y0) (x1,y0) (x0,y1) (x1,y1); d0 runs from d0a (left) to d0b (right), d1 from d1a (top) to d1b (bottom)
    add (x0, y0, d0a, d1a); add (x1, y0, d0b, d1a); add (x0, y1, d0a, d1b);
    add (x1, y0, d0b, d1a); add (x1, y1, d0b, d1b); add (x0, y1, d0a, d1b);
}

void Helper::setPaintU (PaintU& u, const PaintState& p)
{
    u.mode = static_cast<float> (p.mode);
    u.a = p.a;
    u.inv = p.b != p.a ? 1.0f / (p.b - p.a) : 1.0f;
    for (int i = 0; i < 4; ++i)
        premul (p.c[i], u.c[i]);
}

Draw& Helper::beginDraw (int prim, int kind, uint32_t rgba, float half, bool paint)
{
    Draw& d = begin (prim, kind, rgba, half);
    d.soft = style_.soft;
    d.target = buildTarget_;
    d.tex = 0;
    if (paint)
        setPaintU (d.pt, paint_);
    d.prog = programFor (kind, paint && paint_.mode != 0);
    return d;
}

void Helper::resetBuildState (const SceneData& s)
{
    style_ = StyleState();
    paint_ = PaintState();
    setCurveOf (s, 0.0f, static_cast<float> (s.numDefault), 0.0f, static_cast<float> (s.w));
}

void Helper::setCurveOf (const SceneData& s, float firstF, float nF, float x0, float width)
{
    pts_.clear();
    int first = 0, n = 0;
    if (! curveSpan (firstF, nF, first, n))   // the floats come from shared memory: NaN, a huge value or a sum that overflows must not reach the index
        return;
    pts_.push_back ({ x0, s.y[first] });
    for (int i = 0; i < n; ++i)
        pts_.push_back ({ x0 + static_cast<float> (i) / static_cast<float> (n - 1) * (width - 1.0f) + 0.5f, s.y[first + i] });
    pts_.push_back ({ x0 + width, s.y[first + n - 1] });
}

void Helper::buildScene (const SceneData& s, const Plan* plan)
{
    verts_.clear();
    draws_.clear();
    pictureTarget_ = -1;
    buildTarget_ = -1;
    sceneFeedback_ = false;
    resetBuildState (s);
    buildOps (s, 0u, s.numOps, plan);
}

void Helper::buildOps (const SceneData& s, uint32_t k0, uint32_t k1, const Plan* plan)
{
    auto setCurve = [&] (float firstF, float nF, float x0, float width) { setCurveOf (s, firstF, nF, x0, width); };
    // the two rows of a band, continued the same way
    auto rowsOf = [&] (int first, int n, float x0, float width, std::vector<Pt>& out)
    {
        out.clear();
        out.push_back ({ x0, s.y[first] });
        for (int i = 0; i < n; ++i)
            out.push_back ({ x0 + static_cast<float> (i) / static_cast<float> (n - 1) * (width - 1.0f) + 0.5f, s.y[first + i] });
        out.push_back ({ x0 + width, s.y[first + n - 1] });
    };
    for (uint32_t k = k0; k < k1 && k < s.numOps && k < static_cast<uint32_t> (kMaxOps); ++k)
    {
        const SceneOp& o = s.ops[k];
        if (plan != nullptr && k < plan->inCell.size() && plan->inCell[k])
        {
            for (int l = 0; l < 2; ++l)
                if (plan->blitAt[l] == static_cast<int> (k))
                    addLayerBlit (l, plan->box[l]);
            continue;
        }
        switch (o.op)
        {
            case kOpCellBegin:
            case kOpCellEnd:
                style_ = StyleState();
                paint_ = PaintState();
                break;
            case kOpClip:
            {
                ClipGeom g;
                if (! clipGeom (o, g))
                    break;
                Draw d;
                d.type = 4;
                d.target = -1;
                if (g.on)
                    scissorBox (g, d.clipBox);
                draws_.push_back (d);
                break;
            }
            case kOpStyle: applyStyle (o, style_); break;
            case kOpPaint: applyPaint (o, paint_); break;
            case kOpClear:
            {
                Draw d;
                d.type = 1;
                d.target = buildTarget_;
                premul (o.rgba, d.colour);
                draws_.push_back (d);
                break;
            }
            case kOpRect:
                beginDraw (GL_TRIANGLES, 0, o.rgba, 0.0f, false);
                quad (o.f[0], o.f[1], o.f[2], o.f[3], 0, 0, 0, 0);
                end();
                break;
            case kOpVLine:
            {
                if (! coordOk (o.f[0]) || ! coordOk (o.f[1]) || ! coordOk (o.f[2]) || ! std::isfinite (o.f[3]) || o.f[3] <= 0.0f || o.f[3] > kMaxStroke)
                    break;
                const float half = o.f[3] * 0.5f, e = half + style_.soft * 0.5f + 1.0f;
                beginDraw (GL_TRIANGLES, 1, o.rgba, half, false);
                quad (o.f[0] - e, o.f[1], o.f[0] + e, o.f[2], -e, e, 0, 0);
                end();
                break;
            }
            case kOpDisc:
            {
                if (! coordOk (o.f[0]) || ! coordOk (o.f[1]) || ! std::isfinite (o.f[2]) || o.f[2] <= 0.0f || o.f[2] > kMaxRadius)
                    break;
                const float r = o.f[2], e = r + style_.soft * 0.5f + 1.0f;
                beginDraw (GL_TRIANGLES, 2, o.rgba, r, true);
                quad (o.f[0] - e, o.f[1] - e, o.f[0] + e, o.f[1] + e, -e, e, -e, e);
                end();
                break;
            }
            case kOpLine:
            {
                LineGeom g;
                if (! lineGeom (o, g))   // shared memory: validated, a bad op is skipped
                    break;
                const float dx = g.x1 - g.x0, dy = g.y1 - g.y0, l = std::sqrt (dx * dx + dy * dy), ux = dx / l, uy = dy / l, nx = -uy, ny = ux, e = g.half + style_.soft * 0.5f + 1.0f;
                const float cap = style_.round ? e : 0.0f;   // round caps: the quad reaches past the ends
                Draw& d = beginDraw (GL_TRIANGLES, 1, o.rgba, g.half, true);
                d.len = l;
                d.round = style_.round ? 1.0f : 0.0f;
                const float ax = g.x0 - ux * cap, ay = g.y0 - uy * cap, bx = g.x1 + ux * cap, by = g.y1 + uy * cap, ta = -cap, tb = l + cap;
                // d0 = signed distance from the axis, d1 = the position along it
                add (ax + nx * e, ay + ny * e, e, ta); add (ax - nx * e, ay - ny * e, -e, ta); add (bx + nx * e, by + ny * e, e, tb);
                add (bx + nx * e, by + ny * e, e, tb); add (ax - nx * e, ay - ny * e, -e, ta); add (bx - nx * e, by - ny * e, -e, tb);
                end();
                break;
            }
            case kOpArc:
            {
                ArcGeom g;
                if (! arcGeom (o, g))
                    break;
                const float e = g.r + g.half + style_.soft * 0.5f + 1.0f;
                Draw& d = beginDraw (GL_TRIANGLES, 4 + g.mode, o.rgba, g.half, true);
                d.arcR = g.r;
                d.arcU[0] = g.u0x; d.arcU[1] = g.u0y; d.arcU[2] = g.u1x; d.arcU[3] = g.u1y;
                d.arcE[0] = g.r * g.u0x; d.arcE[1] = g.r * g.u0y; d.arcE[2] = g.r * g.u1x; d.arcE[3] = g.r * g.u1y;
                d.arcA0 = g.a0;
                d.arcInv = g.sweep > 0.0f ? 1.0f / g.sweep : 0.0f;
                d.round = style_.round && g.mode != 2 ? 1.0f : 0.0f;
                quad (g.cx - e, g.cy - e, g.cx + e, g.cy + e, -e, e, -e, e);
                end();
                break;
            }
            case kOpFrame:
            {
                FrameGeom g;
                if (! frameGeom (o, g))
                    break;
                beginDraw (GL_TRIANGLES, 0, o.rgba, 0.0f, false);
                frameRects (g, [&] (int x0, int y0, int x1, int y1) { quad (static_cast<float> (x0), static_cast<float> (y0), static_cast<float> (x1), static_cast<float> (y1), 0, 0, 0, 0); });
                end();
                break;
            }
            case kOpRRect:
            {
                RRectGeom g;
                if (! rrectGeom (o, g))
                    break;
                const float e = style_.soft * 0.5f + 1.0f, hx = 0.5f * (g.x1 - g.x0), hy = 0.5f * (g.y1 - g.y0);
                Draw& d = beginDraw (GL_TRIANGLES, 8, o.rgba, 0.0f, true);
                d.rr[0] = hx - g.r; d.rr[1] = hy - g.r; d.rr[2] = g.r; d.rr[3] = g.width;
                quad (g.x0 - e, g.y0 - e, g.x1 + e, g.y1 + e, -hx - e, hx + e, -hy - e, hy + e);
                end();
                break;
            }
            case kOpBand:
            {
                BandGeom g;
                if (! bandGeom (o, g))
                    break;
                rowsOf (g.firstA, g.n, g.x0, g.width, bandA_);
                rowsOf (g.firstB, g.n, g.x0, g.width, bandB_);
                beginDraw (GL_TRIANGLES, 9, o.rgba, 0.0f, true);
                // four rows of vertices per column: the coverage ramps up over the first pixel, is flat inside, ramps down over the last (the exact coverage of the strip by a pixel row)
                auto profile = [] (const Pt& a, const Pt& b, float y[4], float cv[4])
                {
                    const float lo = std::min (a.y, b.y), hi = std::max (a.y, b.y), half = 0.5f * (hi - lo), c = 0.5f * (hi + lo), inner = std::fabs (half - 0.5f);
                    y[0] = c - half - 0.5f; y[1] = c - inner; y[2] = c + inner; y[3] = c + half + 0.5f;
                    cv[0] = 0.0f; cv[1] = cv[2] = std::min (1.0f, hi - lo); cv[3] = 0.0f;
                };
                for (size_t i = 0; i + 1 < bandA_.size(); ++i)
                {
                    float y0[4], c0[4], y1[4], c1[4];
                    profile (bandA_[i], bandB_[i], y0, c0);
                    profile (bandA_[i + 1], bandB_[i + 1], y1, c1);
                    const float xa = bandA_[i].x, xb = bandA_[i + 1].x;
                    for (int r = 0; r < 3; ++r)
                    {
                        add (xa, y0[r], c0[r]); add (xb, y1[r], c1[r]); add (xa, y0[r + 1], c0[r + 1]);
                        add (xb, y1[r], c1[r]); add (xb, y1[r + 1], c1[r + 1]); add (xa, y0[r + 1], c0[r + 1]);
                    }
                }
                end();
                break;
            }
            case kOpCurve:
                setCurve (o.f[0], o.f[1], o.f[2], o.f[3]);
                break;
            case kOpText:
            {
                TextGeom g;
                if (! textGeom (o, g))
                    break;
                const int n = std::min (g.length, static_cast<int> (s.numText) - g.offset);
                if (n <= 0)
                    break;
                namespace sd = synthyboy_mpc::overlay::sdf;
                Draw& d = beginDraw (GL_TRIANGLES, 7, o.rgba, 0.0f, true);
                d.tex = 0;
                d.textK = 2.0f * static_cast<float> (sd::kSpread) * g.size / static_cast<float> (sd::kEm);
                const float iw = 1.0f / static_cast<float> (sd::kAtlasW), ih = 1.0f / static_cast<float> (sd::kAtlasH * sd::kNumFaces);   // the faces are stacked in one texture
                sd::layout (s.text + g.offset, n, g.x, g.baseline, g.size, g.tracking, g.face, [&] (const sd::Quad& q)
                {
                    add (q.x0, q.y0, q.u0 * iw, q.v0 * ih); add (q.x1, q.y0, q.u1 * iw, q.v0 * ih); add (q.x0, q.y1, q.u0 * iw, q.v1 * ih);
                    add (q.x1, q.y0, q.u1 * iw, q.v0 * ih); add (q.x1, q.y1, q.u1 * iw, q.v1 * ih); add (q.x0, q.y1, q.u0 * iw, q.v1 * ih);
                });
                end();
                break;
            }
            case kOpFill:
            case kOpFillGradient:
                if (pts_.size() >= 2)
                {
                    const bool grad = o.op == kOpFillGradient;
                    Draw& d = beginDraw (GL_TRIANGLES, grad ? 3 : 0, o.rgba, 0.0f, ! grad);
                    float yA = 0.0f, inv = 0.0f;
                    if (grad)
                    {
                        premul (o.rgba2, d.colour2);
                        yA = o.f[1];
                        inv = o.f[2] != o.f[1] ? 1.0f / (o.f[2] - o.f[1]) : 0.0f;
                    }
                    const float b = o.f[0];
                    auto v = [&] (float x, float y) { add (x, y, grad ? (y - yA) * inv : 0.0f); };
                    for (size_t i = 0; i + 1 < pts_.size(); ++i)
                    {
                        const Pt a = pts_[i], c = pts_[i + 1];
                        const float da = a.y - b, dc = c.y - b;
                        if (da * dc >= 0.0f)
                        {
                            v (a.x, a.y); v (a.x, b); v (c.x, c.y);
                            v (a.x, b); v (c.x, c.y); v (c.x, b);
                        }
                        else
                        {
                            const float t = da / (da - dc), xm = a.x + t * (c.x - a.x);   // the curve crosses the baseline at xm
                            v (a.x, a.y); v (a.x, b); v (xm, b);
                            v (xm, b); v (c.x, c.y); v (c.x, b);
                        }
                    }
                    end();
                }
                break;
            case kOpStroke:
                if (pts_.size() >= 2 && std::isfinite (o.f[0]) && o.f[0] > 0.0f && o.f[0] <= kMaxStroke)
                {
                    const float half = o.f[0];
                    beginDraw (GL_TRIANGLE_STRIP, 1, o.rgba, half, true);
                    synthyboy_mpc::overlay::gpu::buildStrokeStrip (pts_, half, style_.soft, [&] (float x, float y, float d0, float d1) {
                        add (x, y, d0, d1);
                    });
                    end();
                }
                break;
            case kOpFeedback:
            {
                FeedbackGeom g;
                if (! feedbackGeom (o, g))
                    break;
                sceneFeedback_ = true;
                Draw& d = beginDraw (GL_TRIANGLES, 10, 0, 0.0f, false);
                d.tex = 3;
                d.colour[0] = d.colour[1] = d.colour[2] = d.colour[3] = g.gain;
                quad (g.x0, g.y0, g.x1, g.y1, 0, 0, 0, 0);
                end();
                break;
            }
            case kOpGlowBegin:
            {
                int div = 0;
                if (! glowBeginGeom (o, div) || buildTarget_ == 0)
                    break;
                Draw d;
                d.type = 2;
                d.divisor = div;
                d.target = 0;
                draws_.push_back (d);
                buildTarget_ = 0;
                glowDivisor_ = div;
                break;
            }
            case kOpGlowEnd:
            {
                GlowGeom g;
                if (buildTarget_ != 0 || ! glowEndGeom (o, g))
                {
                    buildTarget_ = pictureTarget_;
                    break;
                }
                buildTarget_ = pictureTarget_;
                const float W = static_cast<float> (s.w), H = static_cast<float> (s.h);
                const int gw = std::max (1, (bw_ + glowDivisor_ - 1) / glowDivisor_), gh = std::max (1, (bh_ + glowDivisor_ - 1) / glowDivisor_);
                // blur horizontally layer 0 -> 1, vertically 1 -> 0, then add layer 0 to the picture; each a full screen quad
                for (int pass = 0; pass < 3; ++pass)
                {
                    Draw& d = beginDraw (GL_TRIANGLES, pass == 0 ? 12 : (pass == 1 ? 13 : 10), 0, 0.0f, false);
                    d.target = pass == 0 ? 1 : (pass == 1 ? 0 : pictureTarget_);
                    d.tex = pass == 0 ? 1 : (pass == 1 ? 2 : 1);
                    d.texel[0] = g.blur / static_cast<float> (gw);
                    d.texel[1] = g.blur / static_cast<float> (gh);
                    if (pass == 2)
                    {
                        premul (o.rgba, d.colour);
                        for (int c = 0; c < 4; ++c)
                            d.colour[c] *= g.gain;
                        d.additive = true;
                    }
                    if (g.rect)   // the passes are as big as the rectangle (a little more for the blur to reach): the cost follows the area
                    {
                        const float m = pass == 2 ? 0.0f : 3.0f * static_cast<float> (glowDivisor_) * g.blur * 4.0f;
                        quad (std::max (0.0f, g.x0 - m), std::max (0.0f, g.y0 - m), std::min (W, g.x1 + m), std::min (H, g.y1 + m), 0, 0, 0, 0);
                    }
                    else
                        quad (0.0f, 0.0f, W, H, 0, 0, 0, 0);
                    end();
                }
                break;
            }
            default:
                break;
        }
    }
}

void Helper::setTexParams()
{
    api_.glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    api_.glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    api_.glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    api_.glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

GLuint Helper::makeTexture (int w, int h)
{
    GLuint t = 0;
    api_.glGenTextures (1, &t);
    api_.glBindTexture (GL_TEXTURE_2D, t);
    std::vector<uint8_t> zero (static_cast<size_t> (w) * static_cast<size_t> (h) * 4, 0);
    api_.glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero.data());
    setTexParams();
    curTex_ = -1;
    return t;
}

bool Helper::ensureGlow (int divisor)
{
    const int gw = std::max (1, (bw_ + divisor - 1) / divisor), gh = std::max (1, (bh_ + divisor - 1) / divisor);
    if (glowTex_[0] && gw == glowW_ && gh == glowH_)
        return true;
    dropGlow();
    for (int i = 0; i < 2; ++i)
    {
        glowTex_[i] = makeTexture (gw, gh);
        api_.glGenFramebuffers (1, &glowFbo_[i]);
        api_.glBindFramebuffer (GL_FRAMEBUFFER, glowFbo_[i]);
        api_.glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glowTex_[i], 0);
        if (api_.glCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            api_.glBindFramebuffer (GL_FRAMEBUFFER, 0);
            dropGlow();
            return false;
        }
    }
    api_.glBindFramebuffer (GL_FRAMEBUFFER, 0);
    glowW_ = gw;
    glowH_ = gh;
    buildTarget_ = -2;
    return true;
}

void Helper::dropGlow()
{
    for (int i = 0; i < 2; ++i)
    {
        if (glowFbo_[i]) api_.glDeleteFramebuffers (1, &glowFbo_[i]);
        if (glowTex_[i]) api_.glDeleteTextures (1, &glowTex_[i]);
        glowFbo_[i] = 0;
        glowTex_[i] = 0;
    }
    glowW_ = glowH_ = 0;
}

void Helper::bindTarget (int target)
{
    if (target == buildTarget_)
        return;
    buildTarget_ = target;
    curTarget_ = target;
    applyScissor();
    if (target < 0)
    {
        api_.glBindFramebuffer (GL_FRAMEBUFFER, 0);
        api_.glViewport (0, 0, bw_, bh_);
    }
    else if (target >= 2)   // a cached layer: the size of the picture
    {
        api_.glBindFramebuffer (GL_FRAMEBUFFER, layerFbo_[target - 2]);
        api_.glViewport (0, 0, bw_, bh_);
    }
    else
    {
        api_.glBindFramebuffer (GL_FRAMEBUFFER, glowFbo_[target]);
        api_.glViewport (0, 0, glowW_, glowH_);
    }
}

void Helper::applyUniforms (const Draw& d)
{
    if (d.prog != curProg_)
    {
        curProg_ = d.prog;
        api_.glUseProgram (prog_[curProg_]);
        u_ = locs_[curProg_];
        setTransform();
        haveLast_ = false;
    }
    const Draw& l = last_;
    const bool f = ! haveLast_;
    auto same4 = [] (const float* a, const float* b) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]; };
    const int want = d.tex;
    if (want != curTex_)
    {
        api_.glBindTexture (GL_TEXTURE_2D, want == 0 ? atlasTex_ : (want == 3 ? feedbackTex_ : (want >= 4 ? layerTex_[want - 4] : glowTex_[want - 1])));
        curTex_ = want;
    }
    if (f || d.additive != l.additive)
        api_.glBlendFunc (GL_ONE, d.additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    if (f || d.kind != l.kind) api_.glUniform1f (u_.kind, static_cast<float> (d.kind));
    if (f || ! same4 (d.colour, l.colour)) api_.glUniform4f (u_.c0, d.colour[0], d.colour[1], d.colour[2], d.colour[3]);
    if (d.kind == 3) api_.glUniform4f (u_.c1, d.colour2[0], d.colour2[1], d.colour2[2], d.colour2[3]);
    if (f || d.half != l.half) api_.glUniform1f (u_.half, d.half);
    if (f || d.soft != l.soft) api_.glUniform1f (u_.soft, d.soft);
    if (d.kind == 1)
    {
        api_.glUniform1f (u_.len, d.len);
        api_.glUniform4f (u_.a, d.arcA0, d.arcInv, d.round, 0.0f);
    }
    if (d.kind >= 4 && d.kind <= 6)
    {
        api_.glUniform1f (u_.r, d.arcR);
        api_.glUniform4f (u_.u, d.arcU[0], d.arcU[1], d.arcU[2], d.arcU[3]);
        api_.glUniform4f (u_.e, d.arcE[0], d.arcE[1], d.arcE[2], d.arcE[3]);
        api_.glUniform4f (u_.a, d.arcA0, d.arcInv, d.round, 0.0f);
    }
    if (d.kind == 7) api_.glUniform1f (u_.textK, d.textK);
    if (d.kind == 8) api_.glUniform4f (u_.rr, d.rr[0], d.rr[1], d.rr[2], d.rr[3]);
    if (d.kind >= 12) api_.glUniform2f (u_.texel, d.texel[0], d.texel[1]);
    const bool paintSame = ! f && std::memcmp (&d.pt, &l.pt, sizeof d.pt) == 0;
    if (! paintSame)
    {
        api_.glUniform3f (u_.pm, d.pt.mode, d.pt.a, d.pt.inv);
        if (d.pt.mode > 0.5f)
        {
            api_.glUniform4f (u_.p0, d.pt.c[0][0], d.pt.c[0][1], d.pt.c[0][2], d.pt.c[0][3]);
            api_.glUniform4f (u_.p1, d.pt.c[1][0], d.pt.c[1][1], d.pt.c[1][2], d.pt.c[1][3]);
            api_.glUniform4f (u_.p2, d.pt.c[2][0], d.pt.c[2][1], d.pt.c[2][2], d.pt.c[2][3]);
            api_.glUniform4f (u_.p3, d.pt.c[3][0], d.pt.c[3][1], d.pt.c[3][2], d.pt.c[3][3]);
        }
    }
    last_ = d;
    haveLast_ = true;
}

bool Helper::ensureLayer (int l)
{
    if (layerTex_[l] != 0 && layerW_ == bw_ && layerH_ == bh_)
        return true;
    if (layerW_ != bw_ || layerH_ != bh_)
        dropLayers();
    if (layerTex_[l] != 0)
        return true;
    layerTex_[l] = makeTexture (bw_, bh_);
    api_.glGenFramebuffers (1, &layerFbo_[l]);
    api_.glBindFramebuffer (GL_FRAMEBUFFER, layerFbo_[l]);
    api_.glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, layerTex_[l], 0);
    const bool ok = api_.glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    api_.glBindFramebuffer (GL_FRAMEBUFFER, 0);
    buildTarget_ = -2;
    curTex_ = -1;
    if (! ok)
    {
        dropLayers();
        return false;
    }
    layerW_ = bw_;
    layerH_ = bh_;
    cache_.forget (l);
    return true;
}

void Helper::dropLayers()
{
    for (int l = 0; l < 2; ++l)
    {
        if (layerFbo_[l]) api_.glDeleteFramebuffers (1, &layerFbo_[l]);
        if (layerTex_[l]) api_.glDeleteTextures (1, &layerTex_[l]);
        layerFbo_[l] = 0;
        layerTex_[l] = 0;
        cache_.forget (l);
    }
    layerW_ = layerH_ = 0;
}

void Helper::addLayerBlit (int l, const int box[4])
{
    Draw& d = beginDraw (GL_TRIANGLES, 10, 0, 0.0f, false);
    d.tex = 4 + l;
    d.target = -1;
    d.colour[0] = d.colour[1] = d.colour[2] = d.colour[3] = 1.0f;
    quad (static_cast<float> (box[0]), static_cast<float> (box[1]), static_cast<float> (box[2]), static_cast<float> (box[3]), 0, 0, 0, 0);
    end();
}

bool Helper::partialBoxes (std::vector<DamageRect>& out)
{
    liveBoxes_.clear();
    drawBox_.assign (draws_.size(), DrawBox {});   // empty boxes: never culled
    int clip[4] = {};
    for (size_t di = 0; di < draws_.size(); ++di)
    {
        const Draw& d = draws_[di];
        if (d.type == 4)
        {
            for (int i = 0; i < 4; ++i)
                clip[i] = d.clipBox[i];
            continue;
        }
        if (d.type != 0 || d.count <= 0)
            continue;
        float x0 = 1.0e9f, y0 = 1.0e9f, x1 = -1.0e9f, y1 = -1.0e9f;
        for (int i = d.first; i < d.first + d.count && i < static_cast<int> (verts_.size()); ++i)
        {
            x0 = std::min (x0, verts_[static_cast<size_t> (i)].x); x1 = std::max (x1, verts_[static_cast<size_t> (i)].x);
            y0 = std::min (y0, verts_[static_cast<size_t> (i)].y); y1 = std::max (y1, verts_[static_cast<size_t> (i)].y);
        }
        if (x1 >= x0 && y1 >= y0)
            drawBox_[di] = { x0, y0, x1, y1 };
        if (d.target >= 0)
            continue;                       // glow FBO passes composite onto the picture later; only picture draws bound the live damage
        if (d.kind == 10 && d.tex >= 4)
            continue;                       // a layer blit: drawn where the layer changed, not a live op
        if (x1 >= x0 && y1 >= y0)
            liveBoxes_.push_back ({ static_cast<int> (std::floor (x0)) - 2, static_cast<int> (std::floor (y0)) - 2, static_cast<int> (std::ceil (x1)) + 2, static_cast<int> (std::ceil (y1)) + 2 });
    }
    partialOk_ = ::access (mpckit::tmpFile ("overlay-nopartial").c_str(), F_OK) != 0;
    EGLint age = 0;
    if (! api_.eglQuerySurface (dpy_, esurf_, 0x313D /* EGL_BUFFER_AGE_EXT */, &age))
        age = 0;
    return partial_.plan (layerDamage_, liveBoxes_, clip, static_cast<int> (age), partialOk_, w_, h_, out);   // gpu/cell_cache.h (tested on the Mac)
}

bool Helper::renderLayers (const SceneData& s, const Plan& plan)
{
    lastRedrawn_ = 0;
    lastCached_ = 0;
    layerDamage_.clear();
    for (int l = 0; l < 2; ++l)
    {
        if (! plan.layer[l])
        {
            cache_.forget (l);
            continue;
        }
        if (! ensureLayer (l))
            return false;
        auto& keys = layerKeysScratch_;
        LayerCache::keysOf (plan, l, keys);
        auto& dmg = layerDamageScratch_;
        cache_.damage (l, keys, dmg);
        layerDamage_.insert (layerDamage_.end(), dmg.begin(), dmg.end());
        for (const DamageRect& r : dmg)
        {
            verts_.clear();
            draws_.clear();
            sceneFeedback_ = false;
            const int target = 2 + l;
            pictureTarget_ = target;            // the picture of a cell is the layer (its bloom is added into the layer)
            buildTarget_ = target;
            {
                ClipGeom g;
                g.x0 = r.x0; g.y0 = r.y0; g.x1 = r.x1; g.y1 = r.y1; g.on = true;
                scissorBox (g, frameBox_);
                frameBoxOn_ = true;
                Draw c;
                c.type = 4;
                c.target = target;
                draws_.push_back (c);
                Draw k;
                k.type = 1;
                k.target = target;
                draws_.push_back (k);
            }
            for (const CellRef& c : plan.cells)
                if (c.layer == l && c.x0 < r.x1 && r.x0 < c.x1 && c.y0 < r.y1 && r.y0 < c.y1)
                {
                    Draw resetClip;
                    resetClip.type = 4;
                    resetClip.target = target;
                    draws_.push_back (resetClip);
                    resetBuildState (s);
                    buildOps (s, static_cast<uint32_t> (c.begin) + 1u, static_cast<uint32_t> (c.end), nullptr);
                    ++lastRedrawn_;
                }
            runDraws();
            frameBoxOn_ = false;
        }
        cache_.commit (l, keys);
    }
    pictureTarget_ = -1;
    for (const CellRef& c : plan.cells)
        lastCached_ += static_cast<uint32_t> (c.end - c.begin - 1);
    api_.glDisable (GL_SCISSOR_TEST);
    buildTarget_ = -3;
    return true;
}

void Helper::runDraws (bool upload)
{
    if (upload)
    {
        api_.glBindBuffer (GL_ARRAY_BUFFER, vbo_);
        api_.glBufferData (GL_ARRAY_BUFFER, static_cast<GLsizeiptr> (verts_.size() * sizeof (Vtx)), verts_.data(), GL_DYNAMIC_DRAW);
    }
    setTransform();
    curTarget_ = -2;
    buildTarget_ = -3;      // unknown: the first draw binds its target
    curTex_ = -1;
    haveLast_ = false;
    curProg_ = -1;
    clipOn_ = false;
    applyScissor();
    bool glowActive = false;
    for (size_t di = 0; di < draws_.size(); ++di)
    {
        const Draw& d = draws_[di];
        if (d.type == 2)
        {
            glowActive = ensureGlow (d.divisor);
            if (glowActive)
            {
                api_.glClearColor (0.0f, 0.0f, 0.0f, 0.0f);
                bindTarget (1);          // both layers start empty: a blur limited to a rectangle reads the edges of the second one
                api_.glClear (GL_COLOR_BUFFER_BIT);
                bindTarget (0);
                api_.glClear (GL_COLOR_BUFFER_BIT);
            }
            continue;
        }
        if (d.type == 4)
        {
            bindTarget (d.target);
            clipOn_ = d.clipBox[2] > 0 && d.clipBox[3] > 0;
            for (int i = 0; i < 4; ++i)
                clipBox_[i] = d.clipBox[i];
            applyScissor();
            continue;
        }
        const bool glowPass = d.kind == 12 || d.kind == 13 || (d.kind == 10 && (d.tex == 1 || d.tex == 2));
        if ((d.target == 0 || d.target == 1 || glowPass) && ! glowActive)
            continue;                       // the glow layer could not be made: its ops and passes are not drawn
        if (cullBox_ != nullptr && d.type == 0 && d.target == -1 && ! glowPass && di < drawBox_.size() && drawBox_[di].outside (*cullBox_))
            continue;                       // a draw of the picture that lies wholly outside the box painted now: the scissor would discard all of it (same pixels, no draw call)
        bindTarget (d.target);
        if (d.type == 1)
        {
            api_.glClearColor (d.colour[0], d.colour[1], d.colour[2], d.colour[3]);
            api_.glClear (GL_COLOR_BUFFER_BIT);
            continue;
        }
        applyUniforms (d);
        api_.glDrawArrays (static_cast<GLenum> (d.prim), d.first, d.count);
        if (d.kind == 10 && (d.tex == 1 || d.tex == 2))
            glowActive = false;             // the last pass of a glow
    }
}

bool Helper::renderAndPresent()
{
    const double t0 = nowMs();
    noSlot_ = true;   // stride 1: the plane update follows the render at once
    SceneData& s = scene_;
    uint32_t seq = 0;
#ifdef SYNTHYBOY_OVERLAY_BENCH
    benchPoll();
    if (benchActive_)
    {
        benchScene (s);
        seq = static_cast<uint32_t> (frames_ * 2 + 2);
    }
    else
#endif
    {
        if (! readSceneForView (block_, s, seq, viewIndex_, w_, h_))
            return false;    // the writer or SHOW is still catching up
    }
    const double tGen = nowMs();
    const bool layerSplit = ::access (mpckit::tmpFile ("overlay-nolayersplit").c_str(), F_OK) != 0;
    if (! layerSplit)
        cache_.forgetAll();
    auto& plan = planScratch_;
    bool cached = layersOk_ && layerSplit && planCells (s, plan);
    if (cached && ! renderLayers (s, plan))
    {
        cached = false;           // the layers cannot be made: this scene is drawn whole, and the next ones too
        layersOk_ = false;
    }
    if (! cached)
        lastCached_ = lastRedrawn_ = 0;
    buildScene (s, cached ? &plan : nullptr);
    const double tBuilt = nowMs();   // the time from tGen to here: the layers that changed (drawn into their textures), the vertices of the rest
    auto& boxes = partialBoxesScratch_;
    boxes.clear();
    bool partial = false;
    if (cached)
        partial = partialBoxes (boxes);
    else
    {
        partial_.reset();
    }
    api_.glBindBuffer (GL_ARRAY_BUFFER, vbo_);
    api_.glBufferData (GL_ARRAY_BUFFER, static_cast<GLsizeiptr> (verts_.size() * sizeof (Vtx)), verts_.data(), GL_DYNAMIC_DRAW);
    lastPaintedPx_ = 0;
    if (partial)
    {
        if (! sceneFeedback_ && ! prevFeedback_)
            setDamageRegion (boxes);   // not with the afterglow: it copies the whole picture back (glCopyTexSubImage2D)
        for (const DamageRect& b : boxes)
        {
            ClipGeom g;
            g.x0 = b.x0; g.y0 = b.y0; g.x1 = b.x1; g.y1 = b.y1; g.on = true;
            scissorBox (g, frameBox_);
            frameBoxOn_ = true;
            lastPaintedPx_ += static_cast<uint32_t> (std::max (0, frameBox_[2]) * std::max (0, frameBox_[3]));
            cullBox_ = &b;
            runDraws (false);
        }
        cullBox_ = nullptr;
        frameBoxOn_ = false;
    }
    else
    {
        lastPaintedPx_ = static_cast<uint32_t> (bw_ * bh_);
        runDraws (false);
    }
    bindTarget (-1);
    if (sceneFeedback_ || prevFeedback_)
    {
        api_.glBindTexture (GL_TEXTURE_2D, feedbackTex_);
        curTex_ = 3;
        api_.glCopyTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, 0, 0, bw_, bh_);
    }
    prevFeedback_ = sceneFeedback_;
    const double tSubmitted = nowMs();
    if (! fenceSync_)
        api_.glFinish();    // the buffer must be finished before the display reads it
    const double tFinished = nowMs();
    probeBufferAge();
    maybeDump (s, seq);
    EGLSyncKHR sync = EGL_NO_SYNC_KHR;
    if (fenceSync_)
    {
        const EGLint attribs[] = { EGL_NONE };
        sync = eglCreateSyncKHR_ (dpy_, EGL_SYNC_NATIVE_FENCE_ANDROID, attribs);
        if (sync == EGL_NO_SYNC_KHR)
            api_.glFinish();
    }
    if (! api_.eglSwapBuffers (dpy_, esurf_))
    {
        if (sync != EGL_NO_SYNC_KHR)
            eglDestroySyncKHR_ (dpy_, sync);
        sendError ("eglSwapBuffers failed");
        return false;
    }
    ScopedFd fence;
    if (sync != EGL_NO_SYNC_KHR)
    {
        fence.reset (eglDupNativeFenceFDANDROID_ (dpy_, sync));
        eglDestroySyncKHR_ (dpy_, sync);
        sync = EGL_NO_SYNC_KHR;
        if (fence.fd < 0)
            api_.glFinish();
    }
    struct gbm_bo* bo = api_.gbm_surface_lock_front_buffer (gsurf_);
    if (! bo)
    {
        sendError ("gbm_surface_lock_front_buffer failed");
        return false;
    }
    std::string error;
    const uint32_t fb = framebufferFor (bo, error);
    if (! fb)
    {
        sendError (error);
        api_.gbm_surface_release_buffer (gsurf_, bo);
        return false;
    }
    const double t1 = nowMs();
    publishRender (t0, tGen, tBuilt, tSubmitted, tFinished, t1, s);
    if (! (stride_ == 1 && noSlot_))
        pacer_->waitSlot();     // the vblank of the next slot of the pace grid: the plane update follows at once (the intervals of the pictures are then even)

    // Publish page guard state (page_id, expected markers, fb, geometry) BEFORE planeSet(fb).
    // Rationale / Sequence analysis:
    // If published AFTER planeSet returns:
    //   SETPLANE displays the new page's buffer. A host commit landing immediately after SETPLANE
    //   but before layer_block_publish reads the host's new markers, compares them against the OLD
    //   page_id still in LayerBlock -> mismatch -> shim injects plane-off for our overlay plane!
    //   This produces a spurious visual blink right as the new page appears.
    // If published BEFORE planeSet:
    //   LayerBlock is updated with new page_id and markers under seqlock before SETPLANE.
    //   - Any host commit landing after SETPLANE sees new host markers matching new page_id -> no blink.
    //   - Any host commit landing between publish and SETPLANE sees old host markers against new
    //     page_id in LayerBlock -> mismatch -> shim injects plane-off. This turns off the OLD picture
    //     on screen, which is already stale and harmless (the new SETPLANE lands immediately after).
    // Hence publishing before SETPLANE produces the fewest blinks and eliminates spurious turn-offs.
    ensureLayerBlock();
    if (layerBlock_)
    {
        const LayerFields lf = makePresentFields (fb);
        layer_block_publish (layerBlock_, &lf);
    }

    bool fenceReadyAtCall = true;
    if (fence.fd >= 0)
    {
        pollfd pfd { fence.fd, POLLIN, 0 };
        fenceReadyAtCall = ::poll (&pfd, 1, 0) > 0;
    }
    const double tCall = nowMs();
    if (! planeSet (fb, fence.fd))
    {
        sendError (std::string ("SETPLANE: ") + std::strerror (errno));
        fence.reset();
        api_.gbm_surface_release_buffer (gsurf_, bo);
        return false;
    }
    fence.reset();
    const double t2 = nowMs();
    pacer_->done();
    curFb_ = fb;
    if (t2 - lastVerifyMs_ >= 1000.0 && ! verifyPlane (fb))      // the display says the plane shows our framebuffer on our CRTC (the plugin must not ask: a GETPLANE waits for the lock the update holds)
    {
        api_.gbm_surface_release_buffer (gsurf_, bo);
        return false;
    }
    publishPace();
    if (prevBo_)
        api_.gbm_surface_release_buffer (gsurf_, prevBo_);   // the previous picture is off the screen now (SETPLANE waited for the vblank)
    prevBo_ = bo;
    ++frames_;
    // statistics: a SETPLANE longer than 1.5 vblanks is late; the vblanks beyond the stride between two pictures of a run are skipped ones
    if (t2 - tCall > 1.5 * periodMs_)
        ++late_;
    {
        const PaceStats& ps = pacer_->stats();
        skipped_ = 0;
        for (int i = stride_ + 1; i < PaceStats::kVb; ++i)
            skipped_ += static_cast<unsigned long> (ps.vb[i]) * static_cast<unsigned long> (i - stride_);
    }
#ifdef SYNTHYBOY_OVERLAY_BENCH
    if (benchActive_ && benchTrace_.size() < 120 && nowMs() >= benchWindowStart_)
    {
        synthyboy_mpc::overlay::VblankStamp vs;
        clock_->last (vs);
        benchTrace_.push_back ({ t0, t1, tCall, t2, static_cast<double> (vs.seq) });
    }
    benchRecord (t1 - t0, t2 - tCall, benchLastFrameMs_ > 0.0 ? t2 - benchLastFrameMs_ : 0.0);
    if (benchActive_ && ! benchReported_ && nowMs() >= benchWindowStart_ && benchGen_.size() < 20000)
    {
        benchGen_.push_back (static_cast<float> (tGen - t0));
        benchBuild_.push_back (static_cast<float> (tBuilt - tGen));
        benchSubmit_.push_back (static_cast<float> (tSubmitted - tBuilt));
        benchFinish_.push_back (static_cast<float> (tFinished - tSubmitted));
    }
    benchLastFrameMs_ = t2;
#endif
    lastFrameMs_ = t2;
    if (fenceSync_)
    {
        if (! fenceReadyAtCall && t2 - tCall > 1.2 * periodMs_)
            renderBudgetMs_ = std::min (periodMs_ * static_cast<double> (stride_), std::max (renderBudgetMs_ + 2.0, t1 - t0 + 2.0));
        else
            renderBudgetMs_ = std::max (0.99 * renderBudgetMs_, t1 - t0);
    }
    else
        renderBudgetMs_ = std::max (0.9 * renderBudgetMs_, t1 - t0);
    send (makeMsg (kMsgFrame, static_cast<uint32_t> (frames_), seq, static_cast<uint32_t> ((t1 - t0) * 1000.0), static_cast<uint32_t> ((t2 - tCall) * 1000.0), static_cast<uint32_t> (skipped_),
                   static_cast<uint32_t> (late_)));
    return true;
}

void Helper::setDamageRegion (const std::vector<DamageRect>& boxes)
{
    if (! damageLooked_)
    {
        damageLooked_ = true;
        const char* ext = api_.eglQueryString (dpy_, 0x3055 /* EGL_EXTENSIONS */);
        if (ext != nullptr && hasToken (ext, "EGL_KHR_partial_update") && ::access (mpckit::tmpFile ("overlay-nodamage").c_str(), F_OK) != 0)
            eglSetDamageRegion_ = reinterpret_cast<EGLBoolean (*) (EGLDisplay, EGLSurface, EGLint*, EGLint)> (api_.eglGetProcAddress ("eglSetDamageRegionKHR"));
    }
    if (eglSetDamageRegion_ == nullptr)
        return;
    if (boxes.empty())
    {
        eglSetDamageRegion_ (dpy_, esurf_, nullptr, 0);
        return;
    }
    damageRects_.clear();
    for (const DamageRect& b : boxes)
    {
        ClipGeom g;
        g.x0 = b.x0; g.y0 = b.y0; g.x1 = b.x1; g.y1 = b.y1; g.on = true;
        int r[4] = {};
        scissorBox (g, r);
        if (r[2] > 0 && r[3] > 0)
            damageRects_.insert (damageRects_.end(), { r[0], r[1], r[2], r[3] });
    }
    if (! damageRects_.empty())
        eglSetDamageRegion_ (dpy_, esurf_, damageRects_.data(), static_cast<EGLint> (damageRects_.size() / 4));
}

void Helper::maybeDump (const SceneData& s, uint32_t seq)
{
    if (! (flags_ & kFlagDump))
        return;
    const double t = nowMs();
    if (t - lastDumpCheckMs_ < 1000.0)
        return;
    lastDumpCheckMs_ = t;
    if (::access (mpckit::tmpFile ("overlay-gpu-dump").c_str(), F_OK) != 0)
        return;
    const std::string rawFile = mpckit::tmpFile ("overlay-gpu-frame.raw"), txtFile = mpckit::tmpFile ("overlay-gpu-frame.txt");
    const std::string rawTmp = rawFile + ".tmp", txtTmp = txtFile + ".tmp";
    std::vector<uint8_t> px (static_cast<size_t> (bw_) * static_cast<size_t> (bh_) * 4);
    api_.glReadPixels (0, 0, bw_, bh_, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    if (FILE* f = std::fopen (rawTmp.c_str(), "wb"))
    {
        std::fwrite (px.data(), 1, px.size(), f);
        std::fclose (f);
        std::rename (rawTmp.c_str(), rawFile.c_str());
    }
    if (FILE* f = std::fopen (txtTmp.c_str(), "w"))
    {
        std::fprintf (f, "view %s\nkind %u\ncanvas %d %d\nbuffer %d %d\nrotation %d\nseq %u\nrows bottom-up (glReadPixels), RGBA premultiplied\n", viewName_, s.kind, s.w, s.h, bw_, bh_, rot_, seq);
        std::fclose (f);
        std::rename (txtTmp.c_str(), txtFile.c_str());
    }
}
} // namespace gpuhelper

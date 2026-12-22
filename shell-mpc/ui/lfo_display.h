// SynthyBoy - MPC plugin-drawn layer: the LFO DISPLAY. What the picture of an LFO in its display rectangle is made of, in the language of theme.h: a block with hairline grid, the shape of one cycle as one
// thin crisp line along the LFO's two colours over a faint area, the RISE and DELAY of the LFO as a faint lead-in in front of it, the loop point of an envelope type, and (the only thing that moves) one
// cursor per sounding voice: a vertical hairline and a dot on the shape at the position the voice is at. No light around lines, values or text. A RANDOM LFO has no cycle: the display shows the trace of
// its output over the last moments (the data is a ring the owner fills, oldest first) with a dot at the newest value.
// The data comes in a plain struct (Data); nothing here knows an engine. `draw` is the still part (two cached cells: the ground and the curve), `drawLive` what moves.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstring>

#include <optional>

#include "core.h"
#include "play_rows.h"

#include "native_apertures.h"

namespace synthyboy_mpc { namespace ui { namespace lfodisplay {

constexpr int kMaxCursors = 8, kMaxPoints = 2048;

/** A representative path of a random style at x 0 .. 1 (-1 .. 1): what the style looks like, a fixed picture (the same functions as the style glyphs of the picker, so the picture and the glyph agree). */
inline float restPath (int style, float t) noexcept
{
    const float tau = 6.2832f;
    switch (style)
    {
        case 0: return 0.62f * (0.6f * std::sin (tau * 1.3f * t + 0.5f) + 0.4f * std::sin (tau * 2.9f * t + 1.7f)) + 0.0f;
        case 1: { static const float lv[8] = { 0.3f, -0.7f, 0.6f, -0.2f, -0.8f, 0.5f, 0.1f, -0.5f }; return 0.8f * lv[std::min (7, static_cast<int> (t * 8.0f))]; }
        case 2: return 0.8f * std::sin (tau * 3.0f * t) * (0.5f + 0.5f * std::sin (tau * 0.7f * t));
        case 3: return 0.8f * std::sin (2.0f * tau * t);
        default: return 0.8f * (0.25f + 0.75f * t) * std::sin (tau * 4.0f * t);
    }
}

struct Data
{
    enum class Kind : uint8_t { None, Shape, Random } kind = Kind::None;
    // Shape: n values -1 .. 1 of the left lane over the time since the note started, in cycles (0 .. 1: the x axis of LfoDisplay::compute)
    const float* y = nullptr;
    int n = 0;
    // the lead-in in front of the cycle: the shares 0 .. 1 of a cycle's time that the DELAY and the RISE take (the owner computes them from the rate; the display only draws them, at most 30 % of the width)
    float delayShare = 0.0f, riseShare = 0.0f;
    int gridX = 0, gridY = 0;    // divisions of the cycle (vertical lines) and of the height (horizontal lines) of the grid of the shape editor (2 .. 32); gridX 0 = quarters, gridY 0 = no horizontal lines
    float loopX = -1.0f;         // x 0 .. 1 of the loop point of an envelope type, < 0 = none
    float phase = 0.0f;          // start phase 0 .. 1 (0 .. 360 degrees)
    bool envelope = false;       // the picture is the whole run of an envelope type (no repeat)
    int numCursors = 0;          // the voices: the position x 0 .. 1 over the cycle and the output y -1 .. 1 of each (newest first)
    float cx[kMaxCursors] = {}, cy[kMaxCursors] = {};
    // Random: the trace (oldest first, n values -1 .. 1) and the style name
    const float* trace = nullptr;
    int traceN = 0;
    bool traceHasSignal = false;    // even a flat trace can be actual signal
    bool traceMarkerCached = false; // keep the marker with a settled trace
    int style = -1;              // Random: the style 0 .. 4 (Perlin, S & H, sine interpolation, Lorenz, Rossler): while the trace is flat (nothing sounds) a dim representative path of the style is drawn instead of a bare line
    bool dim = false;            // the LFO does nothing (the picture stays, faint)
    Rect area;                   // optional explicit plot area below the header controls
    Rect aperture;               // a host-owned button inside the graph frame
    bool editing = false;        // the shape editor has the same ground and curve under its handles: no lead-in
};

inline uint32_t a (uint32_t rgb, int alpha) noexcept { return (rgb << 8) | static_cast<uint32_t> (std::min (255, std::max (0, alpha))); }

inline bool hasLeadStrip (const Data&) noexcept
{
    return false;
}
/** The compact view (the third of the Play page, playrows.h) is the one whose owner gave the plot area (Data::area, not empty). The buttons stand in the header band of the third above the display (playrows::headerBandRect), the plot area
    fills the display (playrows::compactPlotRect: the same for the oscillator wave, the envelope graph and the LFO curve). */
inline bool isCompact (const Rect&, const Data& d) noexcept { return ! d.editing && ! d.area.empty(); }
inline Rect stripRect (const Rect& r, const Data& d) noexcept
{
    if (! hasLeadStrip (d))
        return {};
    if (isCompact (r, d))
    {
        const Rect area = d.area;   // the strip is the top of the plot area: under the band, clear of the buttons
        return { area.x, area.y, area.w, 18 };
    }
    const Rect in = r.inset (8);
    return { in.x, in.y + 2, in.w, 18 };
}
/** The rectangle of the curve inside the block: the shape graph is one clean cycle. With delay or rise > 0 a small separate strip sits above the graph. The compact view: inside playrows::plotRect (below the header band), the
    strip at its top; the other views (the full page, the shape editor) as before. */
inline Rect plotRect (const Rect& r, const Data& d) noexcept
{
    if (isCompact (r, d))
    {
        const Rect area = d.area;
        const int stripH = hasLeadStrip (d) ? 24 : 0;
        return { area.x, area.y + stripH, area.w, std::max (0, area.h - stripH) };
    }
    const Rect in = r.inset (8);
    const int topPad = (hasLeadStrip (d) ? 24 : 6);
    return { in.x, in.y + topPad, in.w, std::max (0, in.h - topPad - 6) };
}
/** The row of the value v (-1 .. 1) in a plot rectangle. */
inline float rowOf (const Rect& plot, float v) noexcept
{
    const float mid = static_cast<float> (plot.y) + static_cast<float> (plot.h) * 0.5f, amp = static_cast<float> (plot.h) * 0.5f * 0.9f;
    return mid - std::clamp (v, -1.2f, 1.2f) * amp;
}
inline float colOf (const Rect& plot, float x) noexcept { return static_cast<float> (plot.x) + std::clamp (x, 0.0f, 1.0f) * static_cast<float> (std::max (1, plot.w - 1)); }

/** The level of detail (theme.h Detail): the reduced tier (the Key 61) draws no faint area under the curve, no lead-in, at most two cursors and half the points of the curve. */
inline bool rich() noexcept { return theme::detailLevel() == 1; }

/** The four stops of the line of an LFO: its two colours (the look's LFO gradient) in four equal steps. */
inline void stops (uint32_t out[4]) noexcept
{
    const theme::Look& T = theme::L();
    for (int i = 0; i < 4; ++i)
        out[i] = theme::mix (T.lfo[0], T.lfo[1], static_cast<float> (i) / 3.0f);
}

/** Which part of the picture draw () emits: both, the ground cell alone, or the data alone. A display whose data is hot (it changes every picture) keeps its ground cell where it is among the cells of the page and
    emits its data later, with the live parts (after every cell), so that the groups of the cell plan (overlay/gpu/cell_plan.h) are the same hot and settled: nothing else of the page is redrawn or moves. */
inline void drawTraceMarker (gpu::SceneBuilder& sb, const Rect& plot, const Data& d, uint32_t accent)
{
    const float x = static_cast<float> (plot.right() - 1), y = rowOf (plot, d.trace[d.traceN - 1]);
    sb.disc (x, y, 3.6f, a (accent, 255));
    sb.disc (x, y, 1.8f, a (0xffffff, 255));
}

enum class Part { All, Ground, Data };

/** The block, the grid, then the lead-in, the shape or the trace. `cached`: the data is one cached cell (drawn again only when it changes); false: it changes every picture (a handle being dragged). */
inline void draw (gpu::SceneBuilder& sb, const Rect& r, const Data& d, bool cached = true, Part part = Part::All)
{
    const theme::Look& T = theme::L();
    if (r.w < 60 || r.h < 40 || d.kind == Data::Kind::None)
        return;
    const Rect plot = plotRect (r, d);
    const float x0 = static_cast<float> (plot.x), x1 = static_cast<float> (plot.right() - 1), top = static_cast<float> (plot.y), bottom = static_cast<float> (plot.bottom());
    const float mid = 0.5f * (top + bottom);
    if (part != Part::Data)
    {
        Cell ground (sb, r);
        if (d.aperture.empty())
        {
            sb.paintY (static_cast<float> (r.y), static_cast<float> (r.bottom()), a (T.panel0, 255), a (T.panel0, 255), a (T.panel1, 255), a (T.panel1, 255));
            sb.rrect (static_cast<float> (r.x), static_cast<float> (r.y), static_cast<float> (r.right()), static_cast<float> (r.bottom()), T.rBlock, 0xffffffffu);
            sb.paintOff();
            sb.rrect (static_cast<float> (r.x), static_cast<float> (r.y), static_cast<float> (r.right()), static_cast<float> (r.bottom()), T.rBlock, a (T.keyline, 255), T.frame);
        }
        else
            outsideNativeCells (r, std::array<Rect, 1> { d.aperture }, [&] (Rect strip)
            {
                const gpu::ScopedClip clip (sb, strip.x, strip.y, strip.right(), strip.bottom());
                if (clip)
                {
                    Pen pen (sb, true);
                    drawNativeGraphFrame (pen, r);
                }
            });
        const uint32_t g0 = a (T.grid, 255), g1 = a (theme::mix (T.grid, T.keyline, 0.5f), 255);
        const int divX = d.gridX >= 2 ? d.gridX : 4;
        for (int k = 1; k < divX; ++k)   // the vertical lines of the time axis (the editor's snap columns)
        {
            const float gx = colOf (plot, static_cast<float> (k) / static_cast<float> (divX));
            sb.line (gx, top, gx, bottom, T.hair, g1);
        }
        for (int k = 1; d.gridY >= 2 && k < d.gridY; ++k)   // the horizontal lines at the heights the editor snaps to (the same rows as the points: rowOf)
        {
            const float gy = rowOf (plot, 2.0f * static_cast<float> (k) / static_cast<float> (d.gridY) - 1.0f);
            sb.line (x0, gy, x1, gy, T.hair, g1);
        }
        sb.line (x0, mid, x1, mid, T.hair, g0);
        sb.line (x0, top, x0, bottom, T.hair, g0);
        if (d.envelope && d.kind == Data::Kind::Shape)
            sb.line (x1, top, x1, bottom, T.hair, g0);
    }
    if (part == Part::Ground)
        return;
    std::optional<Cell> dataCell;
    if (cached)
        dataCell.emplace (sb, r);
    uint32_t st[4];
    stops (st);
    const int alpha = d.dim ? 70 : 255;
    float rows[kMaxPoints];
    if (d.kind == Data::Kind::Shape && d.y != nullptr && d.n >= 2)
    {
        if (! d.editing && (d.delayShare > 0.0f || d.riseShare > 0.0f) && rich())
        {
            // Option C: subtle translucent left-to-right fade-in envelope ramp inside the LFO plot area
            constexpr int kEnvPoints = 64;
            float envRows[kEnvPoints];
            for (int i = 0; i < kEnvPoints; ++i)
            {
                const float t = static_cast<float> (i) / static_cast<float> (kEnvPoints - 1);
                float env = 1.0f;
                if (t <= d.delayShare)
                    env = 0.0f;
                else if (d.riseShare > 0.0f && t < d.delayShare + d.riseShare)
                    env = (t - d.delayShare) / d.riseShare;
                envRows[i] = bottom - env * (bottom - top);
            }
            if (sb.curve (envRows, kEnvPoints, plot.x, plot.w) >= 0)
            {
                sb.fillGradient (bottom, top, bottom, a (st[1], d.dim ? 12 : 32), a (st[1], 0));
                sb.style (1.0f, false);
                sb.stroke (T.hair + 0.3f, a (st[1], d.dim ? 35 : 95));
                sb.paintOff();
            }
            const char* cap = d.delayShare > 0.0f ? "DELAY / FADE IN" : "FADE IN";
            const float capW = static_cast<float> (std::strlen (cap)) * (T.fSmall - 1.0f) * 0.62f;
            sb.text (std::max (x0 + 6.0f, x1 - 80.0f - capW), top + 13.0f, T.fSmall - 1.0f, cap, a (T.textDim, d.dim ? 70 : 150));
        }
        const int step = (rich() || d.editing) ? 1 : 2;   // never decimate in the editor; reduced tier drops every second point but keeps local extremes
        // Preserve both endpoints; decimate only the samples strictly between them.
        const int n = std::min (step == 1 ? d.n : 2 + (d.n - 1) / 2, kMaxPoints);
        if (step == 1)
        {
            for (int i = 0; i < n; ++i)
                rows[i] = std::min (bottom + 40.0f, std::max (top - 40.0f, rowOf (plot, d.y[std::min (d.n - 1, i)])));
        }
        else
        {
            auto isExtreme = [&] (int k) -> bool {
                if (k <= 0 || k >= d.n - 1) return false;
                const float prev = d.y[k - 1], cur = d.y[k], next = d.y[k + 1];
                return (cur > prev && cur > next) || (cur < prev && cur < next);
            };
            rows[0] = std::clamp (rowOf (plot, d.y[0]), top - 40.0f, bottom + 40.0f);
            rows[n - 1] = std::clamp (rowOf (plot, d.y[d.n - 1]), top - 40.0f, bottom + 40.0f);
            for (int i = 1; i < n - 1; ++i)
            {
                const int s1 = 2 * i - 1;
                const int s2 = std::min (d.n - 2, 2 * i);
                const bool ext1 = s1 > 0 && s1 < d.n - 1 && isExtreme (s1);
                const bool ext2 = s2 > 0 && s2 < d.n - 1 && isExtreme (s2);
                int srcIdx = s2;
                if (ext1 && ext2)
                    srcIdx = std::abs (d.y[s1]) >= std::abs (d.y[s2]) ? s1 : s2;
                else if (ext1)
                    srcIdx = s1;
                else if (ext2)
                    srcIdx = s2;
                rows[i] = std::min (bottom + 40.0f, std::max (top - 40.0f, rowOf (plot, d.y[srcIdx])));
            }
        }
        const int first = sb.curve (rows, n, plot.x, plot.w);
        if (first >= 0)
        {
            if (rich())
                sb.fillGradient (mid, top, mid, a (T.lfo[0], d.dim ? 25 : 60), a (T.lfo[0], 0));
            sb.paintX (x0, x1, a (st[0], alpha), a (st[1], alpha), a (st[2], alpha), a (st[3], alpha));
            sb.style (1.0f, false);
            sb.stroke (T.curve * 0.5f + 0.15f, 255);
            sb.paintOff();
        }
        // Start marker from phase (0 .. 1): moves across the clean shape cycle
        if (d.phase > 0.0f && d.phase <= 1.0f)
        {
            const float px = colOf (plot, d.phase);
            sb.line (px, top, px, bottom, 1.2f, a (T.q, 220));
            sb.disc (px, top + 4.0f, 3.2f, a (T.q, 255));
            sb.disc (px, top + 4.0f, 1.5f, 0xffffffffu);
        }
        if (d.loopX >= 0.0f)
        {
            const float lx = colOf (plot, d.loopX);
            sb.line (lx, top, lx, bottom, 1.2f, a (T.q, 255));
            sb.disc (lx, top + 4.0f, 3.0f, a (T.q, 255));
        }
    }
    else if (d.kind == Data::Kind::Random && d.trace != nullptr && d.traceN >= 2)
    {
        const int n = std::min (d.traceN, kMaxPoints);
        bool flat = true;
        for (int i = 0; i < n && flat; ++i)
            flat = std::fabs (d.trace[i]) < 1.0e-4f;
        const bool rest = flat && ! d.traceHasSignal && d.style >= 0 && d.style < 5;   // nothing sounds: the picture of the style, dim
        for (int i = 0; i < n; ++i)
            rows[i] = std::min (bottom + 40.0f, std::max (top - 40.0f, rowOf (plot, rest ? restPath (d.style, static_cast<float> (i) / static_cast<float> (n - 1)) : d.trace[i])));
        if (sb.curve (rows, n, plot.x, plot.w) >= 0)
        {
            if (rich())
                sb.fillGradient (mid, top, mid, a (T.lfo[0], d.dim ? 25 : 50), a (T.lfo[0], 0));
            const int ra = rest ? alpha * 45 / 100 : alpha;
            sb.paintX (x0, x1, a (st[0], ra), a (st[1], ra), a (st[2], ra), a (st[3], ra));
            sb.style (1.0f, false);
            sb.stroke (T.curve * 0.5f + 0.15f, 255);
            sb.paintOff();
        }
    }
    sb.style (1.0f, false);
    sb.paintOff();
    if (d.kind == Data::Kind::Random && d.traceMarkerCached && ! d.dim && d.trace != nullptr && d.traceN >= 2)
        drawTraceMarker (sb, plot, d, st[3]);
}

/** What moves: the cursors of the voices (a hairline over the plot and a dot on the shape), the dot at the newest value of a trace. */
inline void drawLive (gpu::SceneBuilder& sb, const Rect& r, const Data& d)
{
    const bool shapeCursors = d.kind == Data::Kind::Shape && d.numCursors > 0;
    const bool traceMarker = d.kind == Data::Kind::Random && ! d.traceMarkerCached && d.trace != nullptr && d.traceN >= 2;
    if (r.w < 60 || r.h < 40 || d.dim || (! shapeCursors && ! traceMarker))
        return;
    const Rect plot = plotRect (r, d);
    const float top = static_cast<float> (plot.y), bottom = static_cast<float> (plot.bottom());
    uint32_t st[4];
    stops (st);
    sb.style (1.0f, false);
    sb.paintOff();
    if (shapeCursors)
    {
        for (int i = std::min (d.numCursors, rich() ? kMaxCursors : 2) - 1; i >= 0; --i)   // the newest last: on top
        {
            if (d.cx[i] < 0.0f)
                continue;
            const float x = colOf (plot, d.cx[i]) + 0.5f, y = rowOf (plot, d.cy[i]);
            sb.line (x, top, x, bottom, 1.0f, a (0xffffff, i == 0 ? 110 : 55));
            sb.disc (x, y, i == 0 ? 3.6f : 2.6f, a (st[3], i == 0 ? 255 : 170));
            sb.disc (x, y, i == 0 ? 1.8f : 1.2f, a (0xffffff, 255));
        }
    }
    else
        drawTraceMarker (sb, plot, d, st[3]);
}

}}} // namespace synthyboy_mpc::ui::lfodisplay

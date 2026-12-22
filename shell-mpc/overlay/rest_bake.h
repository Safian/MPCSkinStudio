// SynthyBoy - MPC overlay: copying a static overlay picture into the host's primary buffers and taking it back cleanly.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "drm_interfaces.h"
#include "geometry.h"

namespace synthyboy_mpc { namespace overlay { namespace restbake {

/** A panel-space rectangle of premultiplied ARGB8888 pixels read back from the overlay plane. */
struct PanelArea
{
    const uint32_t* pixels = nullptr;
    uint32_t rowBytes = 0;
    uint32_t alphaMask = 0xff000000u;
    int x = 0, y = 0, w = 0, h = 0;

    bool usable() const noexcept
    {
        return pixels != nullptr && w > 0 && h > 0 && rowBytes >= static_cast<uint32_t> (w) * 4u && (rowBytes % 4u) == 0u;
    }

    Rect rect() const noexcept { return Rect { x, y, w, h }; }
};

/** Saved host pixels and the exact composed pixels written for one host framebuffer. */
struct Record
{
    uint64_t id = 0;
    Rect rect;
    std::vector<uint32_t> indices;   // linear index within `rect`: (py - rect.y) * rect.w + (px - rect.x)
    std::vector<uint32_t> saved;
    std::vector<uint32_t> baked;

    bool empty() const noexcept { return indices.empty(); }
    size_t size() const noexcept { return indices.size(); }

    void clear() noexcept
    {
        id = 0;
        rect = {};
        indices.clear();
        saved.clear();
        baked.clear();
    }
};

inline Rect intersectRect (const Rect& a, const Rect& b) noexcept
{
    const int x0 = std::max (a.x, b.x);
    const int y0 = std::max (a.y, b.y);
    const int x1 = std::min (a.x + a.w, b.x + b.w);
    const int y1 = std::min (a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0)
        return Rect {};
    return Rect { x0, y0, x1 - x0, y1 - y0 };
}

inline bool pointInRect (int x, int y, const Rect& r) noexcept
{
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/** Composes premultiplied ARGB8888 `fg` over opaque host `bg`, keeping the host's top byte. */
inline uint32_t compositePremul (uint32_t bg, uint32_t fg) noexcept
{
    const uint32_t a = fg >> 24;
    if (a == 0u)
        return bg;
    if (a == 255u)
        return (bg & 0xff000000u) | (fg & 0x00ffffffu);
    const uint32_t inv = 255u - a;
    auto ch = [inv] (uint32_t d, uint32_t s) noexcept -> uint32_t
    {
        const uint32_t v = s + (d * inv + 127u) / 255u;
        return v > 255u ? 255u : v;
    };
    const uint32_t r = ch ((bg >> 16) & 0xffu, (fg >> 16) & 0xffu);
    const uint32_t g = ch ((bg >> 8) & 0xffu, (fg >> 8) & 0xffu);
    const uint32_t b = ch (bg & 0xffu, fg & 0xffu);
    return (bg & 0xff000000u) | (r << 16) | (g << 8) | b;
}

/** Copies every non-transparent pixel of `plane` inside `host` (intersected with optional `clip`, excluding `excludes[0..numExcludes)`) into `host`, recording original and baked values in `rec`. */
inline size_t bake (Record& rec, uint64_t bufferId, const WritableFrame& host, const PanelArea& plane,
                    const Rect* clip = nullptr, const Rect* excludes = nullptr, int numExcludes = 0,
                    const Record* previous = nullptr)
{
    rec.clear();
    if (bufferId == 0 || ! host.usable() || ! plane.usable())
        return 0;

    Rect box = intersectRect (plane.rect(), Rect { 0, 0, host.w, host.h });
    if (clip != nullptr)
        box = intersectRect (box, *clip);
    if (box.w <= 0 || box.h <= 0)
        return 0;

    const size_t hostStridePx = host.strideBytes / 4u;
    const size_t planeStridePx = plane.rowBytes / 4u;
    const size_t area = static_cast<size_t> (box.w) * static_cast<size_t> (box.h);
    rec.id = bufferId;
    rec.rect = box;
    rec.indices.reserve (area);
    rec.saved.reserve (area);
    rec.baked.reserve (area);
    if (previous != nullptr && (previous->id != bufferId || !(previous->rect == box)))
        previous = nullptr;
    size_t old = 0;

    for (int py = box.y; py < box.y + box.h; ++py)
    {
        uint32_t* hRow = host.pixels + static_cast<size_t> (py) * hostStridePx;
        const uint32_t* pRow = plane.pixels + static_cast<size_t> (py - plane.y) * planeStridePx;
        for (int px = box.x; px < box.x + box.w; ++px)
        {
            bool excluded = false;
            for (int e = 0; e < numExcludes; ++e)
            {
                if (pointInRect (px, py, excludes[e]))
                {
                    excluded = true;
                    break;
                }
            }
            if (excluded)
                continue;

            const uint32_t fg = pRow[px - plane.x];
            if ((fg & plane.alphaMask) == 0u)
                continue;

            const uint32_t idx = static_cast<uint32_t> (py - box.y) * static_cast<uint32_t> (box.w) + static_cast<uint32_t> (px - box.x);
            uint32_t orig = hRow[px];
            if (previous != nullptr)
            {
                while (old < previous->size() && previous->indices[old] < idx)
                    ++old;
                if (old < previous->size() && previous->indices[old] == idx && orig == previous->baked[old])
                    orig = previous->saved[old];
            }
            const uint32_t comp = compositePremul (orig, fg);
            rec.indices.push_back (idx);
            rec.saved.push_back (orig);
            rec.baked.push_back (comp);
            hRow[px] = comp;
        }
    }

    if (rec.indices.empty())
        rec.clear();
    return rec.indices.size();
}

/** Counts pixels recorded in `rec` whose current host pixel no longer matches `baked`, stepping by `stride` starting at `phase`. */
inline size_t mismatches (const Record& rec, const WritableFrame& host, size_t stride = 1, size_t phase = 0) noexcept
{
    if (rec.empty() || ! host.usable() || rec.rect.w <= 0 || rec.rect.h <= 0)
        return 0;
    if (rec.rect.x < 0 || rec.rect.y < 0 || rec.rect.x + rec.rect.w > host.w || rec.rect.y + rec.rect.h > host.h)
        return rec.indices.size();

    const size_t step = stride == 0 ? 1 : stride;
    const size_t n = rec.indices.size();
    const size_t start = phase % step;
    const size_t hostStridePx = host.strideBytes / 4u;
    size_t diff = 0;

    for (size_t i = start; i < n; i += step)
    {
        const uint32_t idx = rec.indices[i];
        const int lx = static_cast<int> (idx % static_cast<uint32_t> (rec.rect.w));
        const int ly = static_cast<int> (idx / static_cast<uint32_t> (rec.rect.w));
        const uint32_t cur = host.pixels[static_cast<size_t> (rec.rect.y + ly) * hostStridePx + static_cast<size_t> (rec.rect.x + lx)];
        if ((cur & 0x00ffffffu) != (rec.baked[i] & 0x00ffffffu))
            ++diff;
    }
    return diff;
}

/** Restores original host pixels for every pixel in `rec` where the host still holds the baked RGB (never clobbering newer host draws). */
inline size_t restore (Record& rec, const WritableFrame& host) noexcept
{
    if (rec.empty() || ! host.usable() || rec.rect.w <= 0 || rec.rect.h <= 0)
    {
        rec.clear();
        return 0;
    }
    if (rec.rect.x < 0 || rec.rect.y < 0 || rec.rect.x + rec.rect.w > host.w || rec.rect.y + rec.rect.h > host.h)
    {
        rec.clear();
        return 0;
    }

    const size_t hostStridePx = host.strideBytes / 4u;
    const size_t n = rec.indices.size();
    size_t restored = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const uint32_t idx = rec.indices[i];
        const int lx = static_cast<int> (idx % static_cast<uint32_t> (rec.rect.w));
        const int ly = static_cast<int> (idx / static_cast<uint32_t> (rec.rect.w));
        uint32_t& dst = host.pixels[static_cast<size_t> (rec.rect.y + ly) * hostStridePx + static_cast<size_t> (rec.rect.x + lx)];
        if ((dst & 0x00ffffffu) == (rec.baked[i] & 0x00ffffffu))
        {
            dst = rec.saved[i];
            ++restored;
        }
    }
    rec.clear();
    return restored;
}

}}} // namespace synthyboy_mpc::overlay::restbake

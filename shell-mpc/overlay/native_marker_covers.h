// Small opaque patches for the host's marker/instance pixels in native pages.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstring>

#ifdef SYNTHYBOY_BACKGROUNDS_MANIFEST_H
#include SYNTHYBOY_BACKGROUNDS_MANIFEST_H
#else
#include "backgrounds_manifest.h"
#endif
#include "../ui/theme.h"
#include "gpu/scene.h"
#include "overlay_layout.h"

namespace synthyboy_mpc { namespace overlay {

inline void drawNativeMarkerCovers (gpu::SceneBuilder& sb, const char* name) noexcept
{
    const layout::View* view = nullptr;
    for (const layout::View& candidate : layout::kViews)
        if (std::strcmp (candidate.name, name) == 0)
        {
            view = &candidate;
            break;
        }
    if (view == nullptr)
        return;
    const layout::Rect spots[3] = { view->markers[0].rect, view->instance, view->markers[1].rect };
    for (const layout::Rect& r : spots)
    {
        const float left = static_cast<float> (r.x - 1), right = static_cast<float> (r.x + r.w + 1);
        const float top = static_cast<float> (r.y - 1), bottom = static_cast<float> (r.y + r.h + 1);
        sb.cellBegin (left, top, right, bottom);
        sb.rect (left, top, right, bottom, gpu::rgba8FromRgb (ui::theme::kNativeCanvas, 255));
        sb.cellEnd();
    }
    // Every sentinel lies in the flat canvas strip above the page content (tab y 2, 99_backgrounds.py), so the canvas colour hides it completely.
    if (const BackgroundTab* bg = backgroundOf (name))
    {
        const float x = static_cast<float> (bg->sentinelX), y = static_cast<float> (layout::kTabOriginY + bg->sentinelY);
        sb.cellBegin (x, y, x + 5.0f, y + 5.0f);
        sb.rect (x, y, x + 5.0f, y + 5.0f, gpu::rgba8FromRgb (ui::theme::kNativeCanvas, 255));
        sb.cellEnd();
    }
}

}} // namespace synthyboy_mpc::overlay

// SynthyBoy - XL commit shim: the layer block mapping, plane properties, discovery of the display and the test framebuffer of the takeover.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Part of the single translation unit xl-commit-shim.c (included there, after the shared state); not compiled on its own.

static void ensure_layer_block_mapped(bool create) {
    if (g_layer_block != NULL) return;
    LayerBlock *b = layer_block_map(layer_block_path(), create);
    if (b) {
        if (!layer_block_valid(b)) {
            layer_block_unmap(b);
            return;
        }
        g_layer_block = b;
        g_layer_block_owned = true;
    }
}

// Plane property lookup & caching (no allocation on subsequent uses)
static void query_plane_props(int fd, uint32_t plane_id, PlanePropIds *out_props, bool log_props) {
    if (!out_props) return;
    memset(out_props, 0, sizeof(*out_props));

    if (!real_drmModeObjectGetProperties || !real_drmModeGetProperty ||
        !real_drmModeFreeProperty || !real_drmModeFreeObjectProperties) {
        return;
    }

    drmModeObjectPropertiesPtr props = real_drmModeObjectGetProperties(fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (!props) return;

    char msg[256];
    int pos = log_props ? snprintf(msg, sizeof(msg), "[PROPS] Plane %u props:", plane_id) : 0;

    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = real_drmModeGetProperty(fd, props->props[i]);
        if (p) {
            if (strcmp(p->name, "FB_ID") == 0) out_props->fb_id = p->prop_id;
            else if (strcmp(p->name, "CRTC_ID") == 0) out_props->crtc_id = p->prop_id;
            else if (strcmp(p->name, "CRTC_X") == 0) out_props->crtc_x = p->prop_id;
            else if (strcmp(p->name, "CRTC_Y") == 0) out_props->crtc_y = p->prop_id;
            else if (strcmp(p->name, "CRTC_W") == 0) out_props->crtc_w = p->prop_id;
            else if (strcmp(p->name, "CRTC_H") == 0) out_props->crtc_h = p->prop_id;
            else if (strcmp(p->name, "SRC_X") == 0) out_props->src_x = p->prop_id;
            else if (strcmp(p->name, "SRC_Y") == 0) out_props->src_y = p->prop_id;
            else if (strcmp(p->name, "SRC_W") == 0) out_props->src_w = p->prop_id;
            else if (strcmp(p->name, "SRC_H") == 0) out_props->src_h = p->prop_id;
            else if (strcmp(p->name, "type") == 0) {
                out_props->type_id = p->prop_id;
                if (props->prop_values) {
                    out_props->type_val = props->prop_values[i];
                    out_props->has_type = true;
                }
            }
            if (log_props && pos < (int)sizeof(msg) - 24) {
                pos += snprintf(msg + pos, sizeof(msg) - pos, " %s=%u", p->name, p->prop_id); SB_CLAMP_POS(pos, msg);
            }
            real_drmModeFreeProperty(p);
        }
    }
    out_props->resolved = (out_props->fb_id != 0 && out_props->crtc_id != 0);
    real_drmModeFreeObjectProperties(props);

    if (log_props) {
        ring_enqueue_msg(msg);
    }
}

static const PlanePropIds *get_plane_props(int fd, uint32_t plane_id) {
    for (uint32_t i = 0; i < g_plane_cache_count; i++) {
        if (g_plane_cache[i].plane_id == plane_id) {
            return &g_plane_cache[i].props;
        }
    }
    PlanePropIds props;
    query_plane_props(fd, plane_id, &props, true);
    if (g_plane_cache_count < MAX_CACHED_PLANES) {
        g_plane_cache[g_plane_cache_count].plane_id = plane_id;
        g_plane_cache[g_plane_cache_count].props = props;
        return &g_plane_cache[g_plane_cache_count++].props;
    }
    // Cache full: reuse last slot so commit path never allocates
    g_plane_cache[MAX_CACHED_PLANES - 1].plane_id = plane_id;
    g_plane_cache[MAX_CACHED_PLANES - 1].props = props;
    return &g_plane_cache[MAX_CACHED_PLANES - 1].props;
}

// Runtime discovery: CRTC and primary plane from the host's frame commit, panel size from CRTC,
// and first free overlay plane via drmModeGetPlaneResources (no FB, matching possible_crtcs, type overlay).
static void discover_display_once(int fd, const ShimPropItem *host_items, uint32_t host_item_count, bool need_overlay_plane) {
    if (!g_disc.discovered) {
        g_disc.discovered = true;

        uint32_t unique_objs[8];
        uint32_t num_unique = 0;
        if (host_items) {
            for (uint32_t i = 0; i < host_item_count && num_unique < 8; i++) {
                uint32_t oid = host_items[i].object_id;
                bool seen = false;
                for (uint32_t j = 0; j < num_unique; j++) {
                    if (unique_objs[j] == oid) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    unique_objs[num_unique++] = oid;
                }
            }
        }

        // 1. Inspect host request items to find primary plane and CRTC
        uint32_t req_w = 0, req_h = 0;
        for (uint32_t i = 0; i < num_unique; i++) {
            uint32_t oid = unique_objs[i];
            const PlanePropIds *pp = get_plane_props(fd, oid);
            if (!pp || !pp->resolved) continue;

            if (g_disc.primary_plane_id == 0) {
                g_disc.primary_plane_id = oid;
            }
            for (uint32_t k = 0; k < host_item_count; k++) {
                if (host_items[k].object_id != oid) continue;
                if (pp->crtc_id && host_items[k].property_id == pp->crtc_id && host_items[k].value != 0) {
                    g_disc.primary_plane_id = oid;
                    g_disc.crtc_id = (uint32_t)host_items[k].value;
                } else if (pp->crtc_w && host_items[k].property_id == pp->crtc_w && host_items[k].value != 0) {
                    if (req_w == 0) req_w = (uint32_t)host_items[k].value;
                } else if (pp->crtc_h && host_items[k].property_id == pp->crtc_h && host_items[k].value != 0) {
                    if (req_h == 0) req_h = (uint32_t)host_items[k].value;
                }
            }
        }

        // 2. Query DRM resources for CRTC index and panel mode size (and CRTC fallback if request lacked CRTC_ID)
        if (real_drmModeGetResources && real_drmModeFreeResources) {
            drmModeResPtr res = real_drmModeGetResources(fd);
            if (res) {
                if (g_disc.crtc_id != 0) {
                    for (int i = 0; i < res->count_crtcs; i++) {
                        if (res->crtcs[i] == g_disc.crtc_id) {
                            g_disc.crtc_index = i;
                            break;
                        }
                    }
                } else if (real_drmModeGetCrtc && real_drmModeFreeCrtc) {
                    for (int i = 0; i < res->count_crtcs; i++) {
                        drmModeCrtcPtr c = real_drmModeGetCrtc(fd, res->crtcs[i]);
                        if (c) {
                            if (c->mode_valid && (c->width > 0 || c->mode.hdisplay > 0)) {
                                g_disc.crtc_id = c->crtc_id;
                                g_disc.crtc_index = i;
                                g_disc.panel_w = c->width ? c->width : c->mode.hdisplay;
                                g_disc.panel_h = c->height ? c->height : c->mode.vdisplay;
                                real_drmModeFreeCrtc(c);
                                break;
                            }
                            real_drmModeFreeCrtc(c);
                        }
                    }
                }
                real_drmModeFreeResources(res);
            }
        }

        if (g_disc.crtc_id != 0 && (g_disc.panel_w == 0 || g_disc.panel_h == 0) &&
            real_drmModeGetCrtc && real_drmModeFreeCrtc) {
            drmModeCrtcPtr c = real_drmModeGetCrtc(fd, g_disc.crtc_id);
            if (c) {
                if (c->width > 0 && c->height > 0) {
                    g_disc.panel_w = c->width;
                    g_disc.panel_h = c->height;
                } else if (c->mode_valid) {
                    g_disc.panel_w = c->mode.hdisplay;
                    g_disc.panel_h = c->mode.vdisplay;
                }
                real_drmModeFreeCrtc(c);
            }
        }
        if (g_disc.panel_w == 0) g_disc.panel_w = req_w;
        if (g_disc.panel_h == 0) g_disc.panel_h = req_h;
    }

    // 3. Discover first free overlay plane for Stage 2 / Stage 3 test rectangle
    if (need_overlay_plane && !g_disc.overlay_searched) {
        g_disc.overlay_searched = true;
        if (g_disc.crtc_index >= 0 && real_drmModeGetPlaneResources && real_drmModeFreePlaneResources &&
            real_drmModeGetPlane && real_drmModeFreePlane) {
            drmModePlaneResPtr pres = real_drmModeGetPlaneResources(fd);
            if (pres) {
                for (uint32_t i = 0; i < pres->count_planes; i++) {
                    uint32_t pid = pres->planes[i];
                    if (pid == g_disc.primary_plane_id) continue;
                    drmModePlanePtr pl = real_drmModeGetPlane(fd, pid);
                    if (!pl) continue;
                    bool free_and_possible = (pl->fb_id == 0 && pl->crtc_id == 0 &&
                                              (pl->possible_crtcs & (1u << g_disc.crtc_index)) != 0);
                    real_drmModeFreePlane(pl);
                    if (!free_and_possible) continue;

                    const PlanePropIds *pp = get_plane_props(fd, pid);
                    if (pp && pp->resolved && (!pp->has_type || pp->type_val == DRM_PLANE_TYPE_OVERLAY)) {
                        g_disc.overlay_plane_id = pid;
                        break;
                    }
                }
                real_drmModeFreePlaneResources(pres);
            }
        }

        char msg[160];
        snprintf(msg, sizeof(msg),
                 "[DISCOVERY] crtc=%u (idx=%d) panel=%ux%u primary_plane=%u overlay_plane=%u",
                 g_disc.crtc_id, g_disc.crtc_index, g_disc.panel_w, g_disc.panel_h,
                 g_disc.primary_plane_id, g_disc.overlay_plane_id);
        ring_enqueue_msg(msg);
    }
}

static void compute_test_rect(uint32_t panel_w, uint32_t panel_h,
                              uint32_t *out_x, uint32_t *out_y,
                              uint32_t *out_w, uint32_t *out_h) {
    if (panel_w == 0) panel_w = 800;
    if (panel_h == 0) panel_h = 1280;
    uint32_t w = (panel_w >= 800) ? 400 : (panel_w / 2);
    uint32_t h = (panel_h >= 600) ? 300 : (panel_h / 2);
    if (w < 64) w = (panel_w >= 64) ? 64 : panel_w;
    if (h < 64) h = (panel_h >= 64) ? 64 : panel_h;
    *out_w = w;
    *out_h = h;
    *out_x = (panel_w - w) / 2;
    *out_y = (panel_h >= 1200) ? 200 : ((panel_h - h) / 2);
}

#define COLOR_WHITE   0x00FFFFFF
#define COLOR_MID_RED 0x00C03030

static void fill_test_pattern(void *map_addr, uint32_t width, uint32_t height, uint32_t pitch) {
    if (!map_addr) return;
    for (uint32_t y = 0; y < height; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)map_addr + y * pitch);
        for (uint32_t x = 0; x < width; x++) {
            if (x < 16 || x >= width - 16 || y < 16 || y >= height - 16) {
                row[x] = COLOR_WHITE;
            } else {
                int diag_y = (int)((x * height) / width);
                int diff = (int)y - diag_y;
                if (diff < 0) diff = -diff;
                row[x] = (diff <= 8) ? COLOR_WHITE : COLOR_MID_RED;
            }
        }
    }
}

static void ensure_test_fb(int fd, uint32_t w, uint32_t h) {
    if (g_test_fb_id != 0) return;
    if (!real_drmIoctl || !real_drmModeAddFB2 || w == 0 || h == 0) return;

    struct drm_mode_create_dumb create;
    memset(&create, 0, sizeof(create));
    create.width = w;
    create.height = h;
    create.bpp = 32;
    create.flags = 0;

    int rc = real_drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create);
    if (rc != 0 || create.handle == 0) return;

    struct drm_mode_map_dumb map_req;
    memset(&map_req, 0, sizeof(map_req));
    map_req.handle = create.handle;
    rc = real_drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map_req);
    if (rc == 0) {
        void *addr = shim_mmap(NULL, create.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map_req.offset);
        if (addr && addr != MAP_FAILED) {
            fill_test_pattern(addr, create.width, create.height, create.pitch);
            shim_munmap(addr, create.size);
        }
    }

    uint32_t bo_handles[4] = { create.handle, 0, 0, 0 };
    uint32_t pitches[4] = { create.pitch, 0, 0, 0 };
    uint32_t offsets[4] = { 0, 0, 0, 0 };
    uint32_t fb_id = 0;
    rc = real_drmModeAddFB2(fd, w, h, DRM_FORMAT_XRGB8888,
                            bo_handles, pitches, offsets, &fb_id, 0);
    if (rc == 0 && fb_id != 0) {
        g_test_fb_id = fb_id;
        g_test_dumb_handle = create.handle;
        g_test_dumb_size = create.size;
        g_test_fb_w = w;
        g_test_fb_h = h;
        char msg[128];
        snprintf(msg, sizeof(msg), "[STAGE2] Created dumb FB %ux%u id=%u handle=%u pitch=%u",
                 w, h, fb_id, create.handle, create.pitch);
        ring_enqueue_msg(msg);
    }
}

static void destroy_test_fb(int fd) {
    if (g_test_fb_id != 0) {
        if (real_drmModeRmFB) {
            real_drmModeRmFB(fd, g_test_fb_id);
        }
        if (g_test_dumb_handle != 0 && real_drmIoctl) {
            struct drm_mode_destroy_dumb destroy;
            memset(&destroy, 0, sizeof(destroy));
            destroy.handle = g_test_dumb_handle;
            real_drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
        }
        char msg[128];
        snprintf(msg, sizeof(msg), "[STAGE3] Freed test FB id=%u dumb handle=%u",
                 g_test_fb_id, g_test_dumb_handle);
        ring_enqueue_msg(msg);
        g_test_fb_id = 0;
        g_test_dumb_handle = 0;
        g_test_dumb_size = 0;
        g_test_fb_w = 0;
        g_test_fb_h = 0;
    }
}

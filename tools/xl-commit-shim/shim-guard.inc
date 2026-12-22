// SynthyBoy - XL commit shim: the guard's reading side: the cache of mapped host framebuffers and the pixel read behind the view markers.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Part of the single translation unit xl-commit-shim.c (included there, after the shared state); not compiled on its own.

// Host Framebuffer cache (dumb buffers mapped once per host FB id, dropped on RmFB)
typedef struct {
    uint32_t fb_id;
    uint32_t handle;
    void *map_addr;
    size_t map_size;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t format;
} HostFbCache;

#define MAX_HOST_FB_CACHE 16
static HostFbCache g_host_fbs[MAX_HOST_FB_CACHE];

static void evict_host_fb(uint32_t fb_id) {
    if (fb_id == 0) return;
    for (int i = 0; i < MAX_HOST_FB_CACHE; i++) {
        if (g_host_fbs[i].fb_id == fb_id) {
            if (g_host_fbs[i].map_addr && g_host_fbs[i].map_addr != MAP_FAILED) {
                shim_munmap(g_host_fbs[i].map_addr, g_host_fbs[i].map_size);
            }
            memset(&g_host_fbs[i], 0, sizeof(HostFbCache));
        }
    }
}

static __attribute__((unused)) void clear_all_host_fbs(void) {
    for (int i = 0; i < MAX_HOST_FB_CACHE; i++) {
        if (g_host_fbs[i].fb_id != 0) {
            if (g_host_fbs[i].map_addr && g_host_fbs[i].map_addr != MAP_FAILED) {
                shim_munmap(g_host_fbs[i].map_addr, g_host_fbs[i].map_size);
            }
            memset(&g_host_fbs[i], 0, sizeof(HostFbCache));
        }
    }
}

static const HostFbCache *get_or_map_host_fb(int fd, uint32_t fb_id) {
    if (fb_id == 0) return NULL;
    for (int i = 0; i < MAX_HOST_FB_CACHE; i++) {
        if (g_host_fbs[i].fb_id == fb_id && g_host_fbs[i].map_addr != NULL) {
            return &g_host_fbs[i];
        }
    }

    uint32_t handle = 0;
    uint32_t width = 0, height = 0, pitch = 0, format = 0;

    if (real_drmModeGetFB2 && real_drmModeFreeFB2) {
        drmModeFB2Ptr fb2 = real_drmModeGetFB2(fd, fb_id);
        if (fb2) {
            handle = fb2->handles[0];
            pitch = fb2->pitches[0];
            width = fb2->width;
            height = fb2->height;
            format = fb2->pixel_format;
            real_drmModeFreeFB2(fb2);
        }
    }
    if (handle == 0 && real_drmModeGetFB && real_drmModeFreeFB) {
        drmModeFBPtr fb = real_drmModeGetFB(fd, fb_id);
        if (fb) {
            handle = fb->handle;
            pitch = fb->pitch;
            width = fb->width;
            height = fb->height;
            format = DRM_FORMAT_XRGB8888;
            real_drmModeFreeFB(fb);
        }
    }

    if (handle == 0 || width == 0 || height == 0 || pitch == 0 || !real_drmIoctl) {
        return NULL;
    }

    struct drm_mode_map_dumb map_req;
    memset(&map_req, 0, sizeof(map_req));
    map_req.handle = handle;
    int rc = real_drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map_req);
    if (rc != 0) {
        return NULL;
    }

    size_t map_size = (size_t)pitch * height;
    void *addr = shim_mmap(NULL, map_size, PROT_READ, MAP_SHARED, fd, map_req.offset);
    if (!addr || addr == MAP_FAILED) {
        return NULL;
    }

    int slot = -1;
    for (int i = 0; i < MAX_HOST_FB_CACHE; i++) {
        if (g_host_fbs[i].fb_id == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        slot = 0;
        if (g_host_fbs[0].map_addr && g_host_fbs[0].map_addr != MAP_FAILED) {
            shim_munmap(g_host_fbs[0].map_addr, g_host_fbs[0].map_size);
        }
        memset(&g_host_fbs[0], 0, sizeof(HostFbCache));
    }

    g_host_fbs[slot].fb_id = fb_id;
    g_host_fbs[slot].handle = handle;
    g_host_fbs[slot].map_addr = addr;
    g_host_fbs[slot].map_size = map_size;
    g_host_fbs[slot].width = width;
    g_host_fbs[slot].height = height;
    g_host_fbs[slot].pitch = pitch;
    g_host_fbs[slot].format = format;

    return &g_host_fbs[slot];
}

// Marker reading & coordinate translation
static inline void ui_to_panel(int rotation, int x, int y, int panel_w, int panel_h, int *px, int *py) {
    int r = (rotation == 0 || rotation == 90 || rotation == 180 || rotation == 270) ? rotation : 90;
    switch (r) {
        case 0:   *px = x; *py = y; break;
        case 180: *px = panel_w - 1 - x; *py = panel_h - 1 - y; break;
        case 270: *px = panel_w - 1 - y; *py = x; break;
        default:  *px = y; *py = panel_h - 1 - x; break;
    }
}

static inline bool read_host_fb_pixel(const HostFbCache *fb, int px, int py, uint32_t *out_rgb) {
    if (!fb || !fb->map_addr || px < 0 || (uint32_t)px >= fb->width || py < 0 || (uint32_t)py >= fb->height) {
        return false;
    }
    size_t offset = (size_t)py * fb->pitch + (size_t)px * 4;
    if (offset + 4 > fb->map_size) {
        return false;
    }
    uint32_t raw = *(const uint32_t *)((const uint8_t *)fb->map_addr + offset);
    *out_rgb = raw & 0x00ffffffu;
    return true;
}

#include "view_markers.h"

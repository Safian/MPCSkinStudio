// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
/* pgrab DEV PLANE_ID : read-only; prints "plane fb crtc x y w h" to stderr and "W H PITCH FOURCC MODIFIER\n" + raw pixels of the fb on the plane to stdout. */
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/dma-buf.h>
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    int fd = open(argv[1], O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("open"); return 1; }
    struct drm_mode_get_plane gp = {0};
    gp.plane_id = (uint32_t)atoi(argv[2]);
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANE, &gp)) { perror("GETPLANE"); return 1; }
    fprintf(stderr, "plane %u fb %u crtc %u\n", gp.plane_id, gp.fb_id, gp.crtc_id);
    if (!gp.fb_id) { fprintf(stderr, "plane has no fb\n"); return 3; }
    struct drm_mode_fb_cmd2 f = {0};
    f.fb_id = gp.fb_id;
    if (ioctl(fd, DRM_IOCTL_MODE_GETFB2, &f)) { perror("GETFB2"); return 1; }
    fprintf(stderr, "fb %u %ux%u fmt %.4s pitch %u mod %llx\n", f.fb_id, f.width, f.height, (char *)&f.pixel_format, f.pitches[0], (unsigned long long)f.modifier[0]);
    struct drm_prime_handle p = {.handle = f.handles[0], .flags = DRM_CLOEXEC};
    if (ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p)) { perror("PRIME"); return 1; }
    size_t len = (size_t)f.pitches[0] * f.height + f.offsets[0];
    uint8_t *px = mmap(NULL, len, PROT_READ, MAP_SHARED, p.fd, 0);
    if (px == MAP_FAILED) { perror("mmap"); return 1; }
    struct dma_buf_sync s = {.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
    ioctl(p.fd, DMA_BUF_IOCTL_SYNC, &s);
    printf("%u %u %u %.4s %llx\n", f.width, f.height, f.pitches[0], (char *)&f.pixel_format, (unsigned long long)f.modifier[0]);
    fwrite(px + f.offsets[0], 1, (size_t)f.pitches[0] * f.height, stdout);
    s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(p.fd, DMA_BUF_IOCTL_SYNC, &s);
    return 0;
}

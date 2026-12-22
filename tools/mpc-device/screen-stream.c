// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
/* Read two DRM planes, preserving the raw frame format used by the photo grabbers.
 * Stream Zstandard frames with device timestamps. Display state is read-only. */
#define _POSIX_C_SOURCE 200809L
#include <drm.h>
#include <drm_mode.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <inttypes.h>
#include <linux/dma-buf.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <zstd.h>

#define MAX_PLANE (8u * 1024u * 1024u)
#define HEADER_SIZE 80u
#define NS_PER_SECOND UINT64_C(1000000000)
#define FRAME_SLOTS 2u

static uint64_t now_ns(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * NS_PER_SECOND + (uint64_t)time.tv_nsec;
}

static int read_plane(int fd, uint32_t id, struct drm_mode_get_plane *plane)
{
    *plane = (struct drm_mode_get_plane){.plane_id = id};
    return ioctl(fd, DRM_IOCTL_MODE_GETPLANE, plane);
}

static int open_display(const char *device, unsigned primary, unsigned overlay)
{
    if (strcmp(device, "auto"))
        return open(device, O_RDWR | O_CLOEXEC);

    glob_t cards = {0};
    int fd = -1;
    if (!glob("/dev/dri/card*", 0, NULL, &cards)) {
        for (size_t i = 0; i < cards.gl_pathc; ++i) {
            fd = open(cards.gl_pathv[i], O_RDWR | O_CLOEXEC);
            if (fd < 0)
                continue;
            struct drm_mode_get_plane host, top;
            if (!read_plane(fd, primary, &host) && host.fb_id &&
                !read_plane(fd, overlay, &top))
                break;
            close(fd);
            fd = -1;
        }
    }
    globfree(&cards);
    if (fd < 0)
        errno = ENODEV;
    return fd;
}

static size_t read_pixels(int fd, uint32_t fb_id, char *out)
{
    struct drm_mode_fb_cmd2 fb = {.fb_id = fb_id};
    if (ioctl(fd, DRM_IOCTL_MODE_GETFB2, &fb) || !fb.handles[0])
        return 0;
    const int rgb = fb.pixel_format == DRM_FORMAT_XRGB8888 || fb.pixel_format == DRM_FORMAT_ARGB8888;
    const int linear = fb.modifier[0] == DRM_FORMAT_MOD_LINEAR;
    struct drm_prime_handle prime = {.handle = fb.handles[0], .flags = DRM_CLOEXEC};
    const int exported = rgb && linear && !fb.handles[1] &&
                         ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime) == 0;
    for (size_t i = 0; i < 4; ++i) {
        if (fb.handles[i]) {
            struct drm_gem_close gem = {.handle = fb.handles[i]};
            ioctl(fd, DRM_IOCTL_GEM_CLOSE, &gem);
            for (size_t j = i + 1; j < 4; ++j)
                if (fb.handles[j] == gem.handle)
                    fb.handles[j] = 0;
        }
    }
    if (!exported)
        return 0;
    const uint64_t bytes = (uint64_t)fb.pitches[0] * fb.height;
    const uint64_t map_size = bytes + fb.offsets[0];
    const int header = snprintf(out, HEADER_SIZE, "%u %u %u %.4s %" PRIx64 "\n",
                                fb.width, fb.height, fb.pitches[0],
                                (const char *)&fb.pixel_format, (uint64_t)fb.modifier[0]);
    size_t written = 0;
    if (header > 0 && (unsigned)header < HEADER_SIZE && bytes > 0 &&
        bytes <= MAX_PLANE - HEADER_SIZE && map_size <= MAX_PLANE &&
        (uint64_t)fb.width * 4 <= fb.pitches[0]) {
        const char *map = mmap(NULL, (size_t)map_size, PROT_READ, MAP_SHARED, prime.fd, 0);
        if (map != MAP_FAILED) {
            struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
            if (ioctl(prime.fd, DMA_BUF_IOCTL_SYNC, &sync) == 0) {
                memcpy(out + header, map + fb.offsets[0], (size_t)bytes);
                sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                ioctl(prime.fd, DMA_BUF_IOCTL_SYNC, &sync);
                written = (size_t)header + (size_t)bytes;
            }
            munmap((void *)map, (size_t)map_size);
        }
    }
    close(prime.fd);
    return written;
}

static int capture_planes(int fd, unsigned primary, unsigned overlay, char *raw,
                          size_t *host_size, size_t *overlay_size, unsigned *overlay_fb)
{
    struct drm_mode_get_plane host, top, check_host;
    if (read_plane(fd, primary, &host) || !host.fb_id)
        return -1;
    *host_size = read_pixels(fd, host.fb_id, raw);
    if (!*host_size || read_plane(fd, overlay, &top))
        return -1;
    *overlay_size = top.fb_id ? read_pixels(fd, top.fb_id, raw + *host_size) : 0;
    if (top.fb_id && !*overlay_size)
        return -1;
    // The exported overlay buffer is sampled immediately after selecting the current plane.
    // Recheck the primary so a page flip cannot mix the old host image with the new overlay.
    if (read_plane(fd, primary, &check_host) || host.fb_id != check_host.fb_id)
        return -1;
    *overlay_fb = top.fb_id;
    return 0;
}

struct frame {
    char *raw;
    size_t host_size, overlay_size;
    unsigned overlay_fb;
    uint64_t captured;
};

struct encoder {
    struct frame frames[FRAME_SLOTS];
    sem_t free_frames, ready_frames;
    atomic_int failed;
    char *previous_host;
    void *output;
    size_t max_compressed;
    ZSTD_CCtx *compressor;
};

static void await_frame(sem_t *slots)
{
    while (sem_wait(slots) && errno == EINTR) {}
}

static void *send_frames(void *data)
{
    struct encoder *encoder = data;
    size_t previous_size = 0;
    for (unsigned index = 0;; index = (index + 1) % FRAME_SLOTS) {
        await_frame(&encoder->ready_frames);
        const struct frame *frame = &encoder->frames[index];
        const int same_host = frame->host_size == previous_size &&
                              !memcmp(encoder->previous_host, frame->raw, frame->host_size);
        const size_t sent_host = same_host ? 0 : frame->host_size;
        const size_t size = ZSTD_compressCCtx(encoder->compressor, encoder->output,
                                             encoder->max_compressed,
                                             frame->raw + frame->host_size - sent_host,
                                             sent_host + frame->overlay_size, -4);
        if (ZSTD_isError(size)) {
            fprintf(stderr, "Zstandard: %s\n", ZSTD_getErrorName(size));
            break;
        }
        if (!same_host) {
            memcpy(encoder->previous_host, frame->raw, frame->host_size);
            previous_size = frame->host_size;
        }
        if (printf("%zu %zu %u -1 %" PRIu64 "\n", size, sent_host, frame->overlay_fb, frame->captured) < 0 ||
            fwrite(encoder->output, 1, size, stdout) != size || fflush(stdout))
            break;
        sem_post(&encoder->free_frames);
    }
    atomic_store(&encoder->failed, 1);
    sem_post(&encoder->free_frames);
    return NULL;
}

static void collect_frames(int fd, unsigned primary, unsigned overlay, unsigned fps, struct encoder *encoder)
{
    const uint64_t period = NS_PER_SECOND / fps;
    uint64_t deadline = now_ns();
    unsigned index = 0;
    for (;;) {
        const struct timespec start = {(time_t)(deadline / NS_PER_SECOND), (long)(deadline % NS_PER_SECOND)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &start, NULL) == EINTR) {}
        await_frame(&encoder->free_frames);
        if (atomic_load(&encoder->failed))
            return;

        struct frame *frame = &encoder->frames[index];
        deadline += period;
        const uint64_t retry_until = deadline > period / 2 ? deadline - period / 2 : deadline;
        int status;
        do {
            frame->captured = now_ns();
            status = capture_planes(fd, primary, overlay, frame->raw, &frame->host_size,
                                    &frame->overlay_size, &frame->overlay_fb);
            if (status) {
                const struct timespec retry = {0, 1000000};
                nanosleep(&retry, NULL);
            }
        } while (status && now_ns() < retry_until);
        if (status) {
            sem_post(&encoder->free_frames);
        } else {
            sem_post(&encoder->ready_frames);
            index = (index + 1) % FRAME_SLOTS;
        }
        const uint64_t after = now_ns();
        if (after > deadline)
            deadline = after;
    }
}

static int stream(int fd, unsigned primary, unsigned overlay, unsigned fps)
{
    const size_t max_raw = 2 * MAX_PLANE;
    struct encoder encoder = {.max_compressed = ZSTD_compressBound(max_raw)};
    atomic_init(&encoder.failed, 0);
    encoder.previous_host = malloc(MAX_PLANE);
    encoder.output = malloc(encoder.max_compressed);
    encoder.compressor = ZSTD_createCCtx();
    int buffers_ready = encoder.previous_host && encoder.output && encoder.compressor;
    for (unsigned i = 0; i < FRAME_SLOTS; ++i) {
        encoder.frames[i].raw = malloc(max_raw);
        buffers_ready = buffers_ready && encoder.frames[i].raw;
    }
    if (!buffers_ready) {
        fprintf(stderr, "Unable to allocate capture buffers\n");
    } else if (sem_init(&encoder.free_frames, 0, FRAME_SLOTS)) {
        perror("capture slots");
    } else {
        if (sem_init(&encoder.ready_frames, 0, 0)) {
            perror("ready frames");
        } else {
            pthread_t sender;
            const int error = pthread_create(&sender, NULL, send_frames, &encoder);
            if (error) {
                fprintf(stderr, "Unable to start capture sender: %s\n", strerror(error));
            } else {
                collect_frames(fd, primary, overlay, fps, &encoder);
                pthread_join(sender, NULL);
            }
            sem_destroy(&encoder.ready_frames);
        }
        sem_destroy(&encoder.free_frames);
    }
    ZSTD_freeCCtx(encoder.compressor);
    free(encoder.output);
    free(encoder.previous_host);
    for (unsigned i = 0; i < FRAME_SLOTS; ++i)
        free(encoder.frames[i].raw);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "Usage: screen-stream DEVICE|auto PRIMARY OVERLAY FPS\n");
        return 2;
    }
    unsigned primary = 0, overlay = 0, fps = 0;
    char extra;
    if (sscanf(argv[2], "%u%c", &primary, &extra) != 1 ||
        sscanf(argv[3], "%u%c", &overlay, &extra) != 1 ||
        sscanf(argv[4], "%u%c", &fps, &extra) != 1 || !primary || !overlay || !fps || fps > 60)
        return 2;
    const int fd = open_display(argv[1], primary, overlay);
    if (fd < 0) {
        perror(argv[1]);
        return 1;
    }
    const int result = stream(fd, primary, overlay, fps);
    close(fd);
    return result;
}

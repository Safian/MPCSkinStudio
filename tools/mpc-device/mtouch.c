// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
/* mtouch: inject touches into the MPC touchscreen evdev node (multitouch protocol B, slot 0).
 * usage: mtouch info | tap X Y [holdms] | drag X1 Y1 X2 Y2 [ms]   (X,Y = upright 1280x800 UI pixels) */
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int fd; static struct input_absinfo ax, ay; static int tid = 100;
static void ev(int t, int c, int v) { struct input_event e; memset(&e, 0, sizeof e); e.type = t; e.code = c; e.value = v; if (write(fd, &e, sizeof e) != sizeof e) perror("write"); }
/* upright (X,Y) in 1280x800 -> panel (sx,sy) in 800x1280: sx = Y, sy = 1279 - X */
static void pos(int X, int Y) {
    int sx = Y, sy = 1279 - X;
    int px = ax.minimum + (long)sx * (ax.maximum - ax.minimum) / 799;
    int py = ay.minimum + (long)sy * (ay.maximum - ay.minimum) / 1279;
    ev(EV_ABS, ABS_MT_POSITION_X, px); ev(EV_ABS, ABS_MT_POSITION_Y, py); ev(EV_ABS, ABS_X, px); ev(EV_ABS, ABS_Y, py);
}
static void down(int X, int Y) { ev(EV_ABS, ABS_MT_SLOT, 0); ev(EV_ABS, ABS_MT_TRACKING_ID, tid++); pos(X, Y); ev(EV_KEY, BTN_TOUCH, 1); ev(EV_SYN, SYN_REPORT, 0); }
static void move(int X, int Y) { ev(EV_ABS, ABS_MT_SLOT, 0); pos(X, Y); ev(EV_SYN, SYN_REPORT, 0); }
static void up(void) { ev(EV_ABS, ABS_MT_SLOT, 0); ev(EV_ABS, ABS_MT_TRACKING_ID, -1); ev(EV_KEY, BTN_TOUCH, 0); ev(EV_SYN, SYN_REPORT, 0); }
int main(int argc, char **argv) {
    fd = open("/dev/input/event0", O_RDWR); if (fd < 0) { perror("event0"); return 1; }
    ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax); ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
    if (argc > 1 && !strcmp(argv[1], "info")) { printf("x %d..%d y %d..%d\n", ax.minimum, ax.maximum, ay.minimum, ay.maximum); return 0; }
    if (argc >= 4 && !strcmp(argv[1], "tap")) { down(atoi(argv[2]), atoi(argv[3])); usleep((argc > 4 ? atoi(argv[4]) : 90) * 1000); up(); return 0; }
    if (argc >= 6 && !strcmp(argv[1], "drag")) {
        int x1 = atoi(argv[2]), y1 = atoi(argv[3]), x2 = atoi(argv[4]), y2 = atoi(argv[5]), ms = argc > 6 ? atoi(argv[6]) : 400, n = 20;
        down(x1, y1); for (int i = 1; i <= n; i++) { usleep(ms * 1000 / n); move(x1 + (x2 - x1) * i / n, y1 + (y2 - y1) * i / n); } usleep(60000); up(); return 0; }
    fprintf(stderr, "usage\n"); return 2;
}

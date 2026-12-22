#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cuts the standby fixture (standby_fixtures.bin) out of raw grabs of the MPC XL's primary plane.

Source grabs (CAPTURED DATA, XL, build 487b7e98, native Play skin):
  idle-return.raw            the Play page awake
  one-minute-rest-host.raw   the same page after the host's one-minute dim (blurred, not darkened)
  idle-prefs.raw, idle-sidebar.raw, idle-list.raw, chorus-root.host.raw, fx-open.host.raw   other host pictures (must not fit)
A grab is the text header "800 1280 3200 XR24 0\\n" and 800 x 1280 BGRX pixels of the panel. The XL shows the UI rotated by 270 degrees:
panel x = 799 - ui y, panel y = ui x.

Three patches per grab, 30 x 30 UI pixels around the Play view's left marker, right marker and instance picture AS THAT BUILD HAD THEM (6 x 6 px at
screen x 33 / 1241 / 45, y 134; today's layout has them at y 111); 12 px of ground on every side.

File format: for each patch: 1 byte name length, the name ("<grab>/<left|right|instance>"), four little-endian uint16 (ui x, ui y, w, h), then w * h * 3 bytes R G B, rows top to bottom.

Usage: make_standby_fixtures.py <folder with the grabs> <out.bin>
"""
import struct
import sys

GRABS = ["idle-return.raw", "one-minute-rest-host.raw", "idle-prefs.raw", "idle-sidebar.raw", "idle-list.raw", "chorus-root.host.raw", "fx-open.host.raw"]
NAMES = {"idle-return.raw": "awake", "one-minute-rest-host.raw": "dimmed", "idle-prefs.raw": "prefs", "idle-sidebar.raw": "sidebar", "idle-list.raw": "list",
         "chorus-root.host.raw": "chorus", "fx-open.host.raw": "fx"}
MARGIN = 12
RECTS = {"left": (33, 134, 6, 6), "right": (1241, 134, 6, 6), "instance": (45, 134, 6, 6)}


def main():
    src, out = sys.argv[1], sys.argv[2]
    with open(out, "wb") as o:
        for g in GRABS:
            raw = open(f"{src}/{g}", "rb").read()
            head, body = raw.split(b"\n", 1)
            w, h, pitch, fmt, _ = head.split()
            assert (int(w), int(h), int(pitch), fmt) == (800, 1280, 3200, b"XR24"), head
            for part, (x, y, rw, rh) in RECTS.items():
                x0, y0, pw, ph = x - MARGIN, y - MARGIN, rw + 2 * MARGIN, rh + 2 * MARGIN
                name = f"{NAMES[g]}/{part}".encode()
                o.write(bytes([len(name)]) + name + struct.pack("<4H", x0, y0, pw, ph))
                for uy in range(y0, y0 + ph):
                    for ux in range(x0, x0 + pw):
                        px, py = 799 - uy, ux
                        b, gr, r = body[py * 3200 + px * 4: py * 3200 + px * 4 + 3]
                        o.write(bytes([r, gr, b]))


if __name__ == "__main__":
    main()

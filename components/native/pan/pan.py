# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native MPC PAN dial: the bipolar face of the shared dial in components/native/level/level.py.

Level owns every dial builder (rects, templates, text style, strips); this is the bipolar entry point, so PAN and LEVEL cannot drift apart.
"""
from components.native.level.level import compact_side_dial_definition


def compact_pan_definition(template=None, skins_dir=None):
    return compact_side_dial_definition(template, skins_dir, bipolar=True)


__all__ = [
    "compact_pan_definition",
]

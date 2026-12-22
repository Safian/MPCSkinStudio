#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: skin_reference.py NAME -- print the device photo file of a screen name.

The Studio can lay a real MPC XL screen photo over the preview. The photos are the
reference's own `docs/screens/*.jpg` (1280x800 captures of the pinned revision);
SYNTHYBOY_SCREEN_LIBRARY may name another folder with the same file names.
"""
import base64
import io
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HOST_TOP = 110       # host header height above the plugin artboard on an MPC XL
ARTBOARD = (1280, 628)
# Screen name -> photo file stem. Numbered screens share the photo of the first one (their title differs).
PHOTOS = {'play': 'play', 'macros': 'macros', 'osc a': ('osc_a', 'osc'), 'osc b': ('osc_b', 'osc'), 'osc c': ('osc_c', 'osc'), 'osc d': ('osc_d', 'osc'),
          'noise': 'noise', 'env 1': 'env', 'lfo 1': 'lfo', 'rnd 1': 'rnd', 'fx': 'fx', 'mix': 'mixer',
          'filter 1': 'filter', 'note': 'note', 'velo': 'velo', 'mod': 'mod', 'master': 'master',
          'tuning': 'tuning', 'voice': 'voice'}

# Numbered or lettered screens whose own photo does not exist share the base photo (the title differs).
FALLBACKS = ((r'osc [a-d]', 'osc a'), (r'env [2-6]', 'env 1'), (r'lfo (?:[2-9]|10)', 'lfo 1'), (r'rnd [2-4]', 'rnd 1'), (r'filter 2', 'filter 1'))


def library():
    configured = os.environ.get('SYNTHYBOY_SCREEN_LIBRARY')
    root = Path(configured) if configured else ROOT / 'docs' / 'screens'
    return root if root.is_dir() else None


def find(name):
    root = library()
    key = re.sub(r'\s+', ' ', name.strip().lower())
    stems = PHOTOS.get(key) or next((PHOTOS[base] for pattern, base in FALLBACKS if re.fullmatch(pattern, key)), None)
    if root is None or stems is None:
        return None
    for stem in ((stems,) if isinstance(stems, str) else stems):
        for suffix in ('.jpg', '.png'):
            if (root / (stem + suffix)).is_file():
                return root / (stem + suffix)
    return None


def available():
    return sorted(name for name in PHOTOS if find(name) is not None)


def image(name):
    """The plugin artboard region of the device photo as PNG, or None."""
    from PIL import Image
    path = find(name)
    if path is None:
        return None
    with Image.open(path) as photo:
        crop = photo.convert('RGB').crop((0, HOST_TOP, ARTBOARD[0], HOST_TOP + ARTBOARD[1]))
    buffer = io.BytesIO()
    crop.save(buffer, 'PNG')
    return {'name': name, 'width': ARTBOARD[0], 'height': ARTBOARD[1], 'pngBase64': base64.b64encode(buffer.getvalue()).decode('ascii')}


if __name__ == '__main__':
    print(find(' '.join(sys.argv[1:])) or 'none')

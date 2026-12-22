#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: calibrate_device_state.py URL [--out device_state.json] [--screen NAME ...] [--passes 2]

Find, for every screen that has a device photo, the gate-parameter steps whose
preview matches the photo best. It renders the running web Studio (see
web/capture_screen.py) and runs coordinate ascent over the page's gate
parameters, minimizing the mean absolute pixel difference to the photo. The
result, `device_state.json`, is a table of preview defaults: the view state of
the captured photos, not a claim about the plugin. Needs Playwright, Pillow,
numpy and the local photo library (skin_reference.py).
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent / 'web'))
import skin_reference  # noqa: E402
from capture_screen import Shooter  # noqa: E402

BLOCK = 8
MAX_STEPS = 12   # parameters with more steps are probed at a few representative steps only


def coarse(image, block=BLOCK):
    """Mean colour of every block x block cell: view-state differences are large, small layout drift is not."""
    height, width = image.shape[0] // block * block, image.shape[1] // block * block
    return image[:height, :width].reshape(height // block, block, width // block, block, 3).mean(axis=(1, 3))


def photo_array(name):
    from PIL import Image
    path = skin_reference.find(name)
    if path is None:
        return None
    with Image.open(path) as photo:
        top = skin_reference.HOST_TOP
        return coarse(np.asarray(photo.convert('RGB').crop((0, top, skin_reference.ARTBOARD[0], top + skin_reference.ARTBOARD[1])), dtype=np.float32))


def candidates(steps):
    if steps <= MAX_STEPS:
        return list(range(steps))
    return sorted({0, 1, 2, steps // 2, steps - 1})


def value_of(step, steps):
    return step / (steps - 1) if steps > 1 else 0.0


def calibrate(shooter, name, photo, passes):
    gates = shooter.gates(name)
    steps = {int(p): int(s) for p, s in gates}
    chosen = {}

    def score(state):
        values = {str(p): value_of(s, steps[p]) for p, s in state.items()}
        image = coarse(np.asarray(shooter.shoot(name, values), dtype=np.float32))
        return float(np.abs(image - photo).mean())

    best = score(chosen)
    for _ in range(passes):
        changed = False
        for parameter in sorted(steps):
            current = chosen.get(parameter)
            for step in candidates(steps[parameter]):
                if step == current:
                    continue
                trial = {**chosen, parameter: step}
                value = score(trial)
                if value < best - 1e-4:
                    best, chosen, current, changed = value, trial, step, True
        if not changed:
            break
    return chosen, steps, best


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('url')
    parser.add_argument('--out', type=Path, default=Path(__file__).resolve().parents[2] / 'app' / 'assets' / 'device_state.json')
    parser.add_argument('--screen', action='append')
    parser.add_argument('--passes', type=int, default=2)
    args = parser.parse_args()
    table = json.loads(args.out.read_text()) if args.out.is_file() else {}
    shooter = Shooter(args.url)
    names = shooter.page.evaluate("[...document.getElementById('screen').options].map(o => o.textContent)")
    for name in names:
        if args.screen and name not in args.screen:
            continue
        photo = photo_array(name)
        if photo is None:
            continue
        chosen, steps, error = calibrate(shooter, name, photo, args.passes)
        table[name] = {str(p): {'step': s, 'steps': steps[p]} for p, s in sorted(chosen.items())}
        args.out.write_text(json.dumps(table, indent=1, sort_keys=True) + '\n')
        print(f'{name}: {len(chosen)} of {len(steps)} gate parameters set, mean error {error:.2f}', file=sys.stderr)
    shooter.close()


if __name__ == '__main__':
    main()

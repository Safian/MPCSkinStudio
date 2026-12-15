# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Render the existing C++ scene components using their CPU fallback."""
import base64
from io import BytesIO
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

from PIL import Image
from skin_json import ROOT
import skin_document as document
import skin_palette

KINDS = ('osc', 'lfo', 'env', 'filter')
VIEW_KINDS = {'oscui': 'osc', 'lfoui': 'lfo', 'envui': 'env', 'filterui': 'filter'}


def renderer():
    name = 'synthyboy_skin_preview' + ('.exe' if os.name == 'nt' else '')
    configured = os.environ.get('SYNTHYBOY_GPU_PREVIEW')
    if configured:
        path = Path(configured).resolve()
        if path.is_file():
            return path
    for build in ('build-studio', 'build-dev', 'build', 'build-shell'):
        for sub in ('', 'Release', 'Debug'):
            path = ROOT / build / 'util/skine_editor' / sub / name
            if path.is_file():
                return path
    raise ValueError('Build synthyboy_skin_preview or configure SYNTHYBOY_GPU_PREVIEW')


def options(tab):
    layout = json.loads((ROOT / 'shell-mpc/overlay/overlay_layout.json').read_text(encoding='utf8'))
    matching = [VIEW_KINDS[v['kind']] for v in layout['views'] if v['tab'] == tab and v['kind'] in VIEW_KINDS]
    return {'kinds': list(KINDS), 'preferred': matching[0] if matching else None}


def regions(tab):
    layout=json.loads((ROOT/'shell-mpc/overlay/overlay_layout.json').read_text(encoding='utf8'))
    result=[]
    for view in layout['views']:
        kind=VIEW_KINDS.get(view['kind'])
        if view['tab']!=tab or not kind or (kind=='osc' and view['index']>4) or (kind=='lfo' and view['index']>10) or (kind=='filter' and view['index']>2):
            continue
        try:
            proc=subprocess.run([str(renderer()),'--geometry',kind],capture_output=True,timeout=5,check=True)
            rect=json.loads(proc.stdout)
            if len(rect)!=4 or any(type(n) is not int for n in rect) or min(rect[2:])<=0:
                continue
        except (OSError,ValueError,subprocess.SubprocessError):
            continue
        result.append({'id':view['name'],'kind':kind,'rect':rect})
    return result


def render(args):
    kind = args['kind']
    w, h = args.get('width', 640), args.get('height', 260)
    value, look = args.get('value', 0.5), args.get('look', 1)
    if kind not in KINDS or type(w) is not int or type(h) is not int or not 120 <= w <= 1280 or not 100 <= h <= 800:
        raise ValueError('Invalid preview dimensions or graph kind')
    if type(value) not in (int, float) or not math.isfinite(value) or not 0 <= value <= 1 or type(look) is not int or not 1 <= look <= 3:
        raise ValueError('Invalid preview state')
    source = args.get('source')
    revision = document.revision(source) if source else None
    if source and args.get('revision') != revision:
        raise ValueError('Stale preview document')
    palette = skin_palette.load(Path(source)) if source else skin_palette.reference()
    with tempfile.TemporaryDirectory() as tmp:
        colours = Path(tmp) / 'colors.json'
        colours.write_text(json.dumps(palette), encoding='utf8')
        result = subprocess.run([str(renderer()), kind, str(w), str(h), str(value), str(colours),
                                 str(ROOT / 'components/sizes.json'), str(look)],
                                capture_output=True, timeout=15, check=False)
    if result.returncode or len(result.stdout) != w * h * 4:
        raise ValueError('Native preview failed: ' + result.stderr.decode('utf8', errors='replace')[:500])
    if source and document.revision(source) != revision:
        raise ValueError('Document changed during preview')
    # CPU backend is premultiplied ARGB; CLI emits premultiplied RGBA bytes.
    image = Image.frombytes('RGBa', (w, h), result.stdout).convert('RGBA')
    buffer = BytesIO()
    image.save(buffer, format='PNG')
    return {'kind': kind, 'width': w, 'height': h, 'revision': revision,
            'fidelity': 'production-scene-cpu-fixture', 'view':args.get('view'), 'pngBase64': base64.b64encode(buffer.getvalue()).decode('ascii')}

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Render the existing C++ scene components using their CPU fallback."""
import base64
from io import BytesIO
import json
import math
import os
import re
from pathlib import Path
import subprocess
import tempfile

from PIL import Image
from skin_json import ROOT
import skin_document as document
import skin_palette

KINDS = ('osc', 'noise', 'lfo', 'env', 'filter', 'fx-eq', 'fx-compressor', 'fx-delay', 'fx-distortion', 'fx-reverb',
         'fx-chorus', 'fx-flanger', 'fx-phaser', 'fx-hyperdim', 'fx-utility', 'fx-bode', 'fx-convolve')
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
            path = ROOT / build / 'native/preview' / sub / name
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
        if view['kind']=='play' and tab=='Play':
            # the compact views of the Play page: the oscillator, envelope and LFO displays of its three thirds (shell-mpc/ui/play_rows.h displayRect)
            for part,kind in (('play-osc','osc'),('play-env','env'),('play-lfo','lfo')):
                try:
                    rect=json.loads(subprocess.run([str(renderer()),'--geometry',part],capture_output=True,timeout=5,check=True).stdout)
                except (OSError,ValueError,subprocess.SubprocessError):
                    continue
                result.append({'id':view['name']+'-'+kind,'kind':kind,'rect':rect})
            continue
        if view['kind']=='fx' and tab=='FX':
            # the display aperture of the effect panel; the effect it draws is the selected one of the chain (the first one that is on, in chain order: skin_document.fx_state)
            try:
                rect=json.loads(subprocess.run([str(renderer()),'--geometry','fx-distortion'],capture_output=True,timeout=5,check=True).stdout)
            except (OSError,ValueError,subprocess.SubprocessError):
                continue
            result.append({'id':view['name'],'kind':'fx-'+document.fx_state()['selected_kind'],'rect':rect})
            continue
        kind=VIEW_KINDS.get(view['kind'])
        if kind=='osc' and view['index']==5:
            kind='noise'
        if re.sub(r' 1$','',tab)!=re.sub(r' 1$','',view['tab']) or not kind or (kind=='env' and view['index']>6) or (kind=='osc' and view['index']>4) or (kind=='lfo' and view['index']>10) or (kind=='filter' and view['index']>2):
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


def engine_state(kind, screen):
    """The engine values the fixture of `screen` draws (docs/params.json keys -> plain values) and the instance it shows: the photo preset on a screen that has a device photo, else None (illustration)."""
    if screen and kind == 'fx-distortion' and screen.strip().lower() == 'fx':
        return {'instance': 1, 'params': document.photo_preset()}
    if not screen or kind not in ('osc', 'noise', 'lfo', 'env', 'filter'):
        return None
    import skin_reference
    if skin_reference.find(screen) is None:
        return None
    if kind == 'noise' or screen.strip().lower() == 'play':   # the Play page starts on Osc A / Env 1 / LFO 1 (shell-mpc/play_params.h selectors)
        return {'instance': 1, 'params': document.photo_preset()}
    match = re.fullmatch(r'(?:osc|env|lfo|filter) ([a-d]|\d+)', screen.strip().lower())
    if not match:
        return None
    number = match.group(1)
    return {'instance': 'abcd'.index(number) + 1 if number in 'abcd' else int(number), 'params': document.photo_preset()}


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
        command = [str(renderer()), kind, str(w), str(h), str(value), str(colours), str(ROOT / 'components/sizes.json'), str(look)]
        state = engine_state(kind, args.get('screen'))
        if state:
            # gpu_preview.cpp EngineState: "@instance N" and one "engine.key plain" line per value
            lines = [f"@instance {state['instance']}"] + [f'{key} {float(number)!r}' for key, number in state['params'].items() if isinstance(number, (int, float))]
            (Path(tmp) / 'state.txt').write_text('\n'.join(lines) + '\n', encoding='utf8')
            command.append(str(Path(tmp) / 'state.txt'))
        result = subprocess.run(command,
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

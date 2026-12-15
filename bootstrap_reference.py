#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Materialize the editor's exact public SynthyBoy reference without moving editor files."""

import argparse
import io
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parent
CACHE = ROOT / '.reference'
PATHS = ('components', 'skin', 'schemas', 'docs', 'scripts', 'tools', 'shell-mpc', 'core',
         'mpc-package/version.xml', 'NOTICE', 'THIRD_PARTY.md')


def git(checkout, *args):
    return subprocess.check_output(['git', '-C', str(checkout), *args])


def prepare_preview_api(reference):
    header = reference / 'shell-mpc/overlay/env_ui.h'
    source = header.read_text(encoding='utf-8')
    accessor = '    ui::Rect previewFullGraphRect() { layoutFull(); return geo_.graph; }'
    if accessor in source:
        return
    constructor = '    EnvUi() { setCanvas (kCanvasW, kCanvasH); configure (1); }'
    if source.count(constructor) != 1:
        raise ValueError('Update the envelope preview adapter for this reference')
    header.write_text(source.replace(constructor, constructor + '\n' + accessor, 1), encoding='utf-8')


def prepare_button_font_layout(reference):
    # The reference's fixed-width buttons were sized with Pillow's BASIC layout.
    # Pillow otherwise selects RAQM when the host happens to ship FriBidi.
    button = reference / 'components/native/button/button.py'
    source = button.read_text(encoding='utf-8')
    original = 'return ImageFont.truetype(str(FONT_FILE), size)'
    portable = 'return ImageFont.truetype(str(FONT_FILE), size, layout_engine=ImageFont.Layout.BASIC)'
    if portable in source:
        return
    if source.count(original) != 1:
        raise ValueError('Update the button font layout adapter for this reference')
    button.write_text(source.replace(original, portable, 1), encoding='utf-8')


def prepare_bundled_parameter_cache(reference):
    # The published desktop app ships probe results generated from this exact reference.
    host_params = reference / 'components/native/host_params/host_params.py'
    source = host_params.read_text(encoding='utf-8')
    guard = '    if os.environ.get("SYNTHYBOY_STUDIO_BUNDLED") == "1":'
    if guard in source:
        return
    cache_line = '    cache = Path(tempfile.gettempdir()) / f"synthyboy-host-params-{key.hexdigest()[:32]}.json"'
    probe_line = '    values = _compile_values(expressions)'
    if source.count(cache_line) != 1 or source.count(probe_line) != 1:
        raise ValueError('Update the bundled host parameter adapter for this reference')
    source = source.replace('import json\n', 'import json\nimport os\n', 1)
    source = source.replace(cache_line, cache_line + '\n' + guard + '''
        saved = ROOT / "util/skine_editor/runtime-cache" / cache.name
        try:
            return dict(zip(expressions, json.loads(saved.read_text(encoding="utf-8")), strict=True))
        except (OSError, ValueError) as error:
            raise RuntimeError(f"Missing or invalid bundled host parameter cache: {saved.name}") from error''', 1)
    host_params.write_text(source, encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--checkout', type=Path, help='Use a local Git checkout holding the pinned commit')
    args = parser.parse_args()
    url, revision = (ROOT / 'reference.lock').read_text(encoding='ascii').splitlines()
    stamp = CACHE / 'revision'
    if stamp.is_file() and stamp.read_text().strip() == revision and all((ROOT / path).exists() for path in PATHS):
        prepare_preview_api(ROOT)
        prepare_button_font_layout(ROOT)
        prepare_bundled_parameter_cache(ROOT)
        print(f'SynthyBoy reference already prepared at {revision[:12]}')
        return
    if any((ROOT / path).exists() for path in PATHS):
        parser.error('reference paths already exist; use a clean checkout when changing the reference lock')
    CACHE.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=CACHE) as temporary:
        workspace = Path(temporary)
        checkout = args.checkout or workspace / 'source'
        if args.checkout is None:
            checkout.mkdir()
            git(checkout, 'init', '--quiet')
            git(checkout, 'fetch', '--quiet', '--depth=1', url, revision)
        actual = git(checkout, 'rev-parse', '--verify', f'{revision}^{{commit}}').decode().strip()
        if actual != revision:
            parser.error('the reference commit does not match reference.lock')
        archive = git(checkout, 'archive', '--format=tar', revision, *PATHS)
        staged = workspace / 'files'
        staged.mkdir()
        with tarfile.open(fileobj=io.BytesIO(archive)) as bundle:
            for member in bundle:
                relative = Path(member.name)
                if relative.is_absolute() or '..' in relative.parts:
                    parser.error(f'invalid reference path: {member.name}')
                if not member.isfile():
                    # No source code or assets depend on compatibility symlinks.
                    continue
                target = staged / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                with bundle.extractfile(member) as source, target.open('wb') as output:
                    shutil.copyfileobj(source, output)
        prepare_preview_api(staged)
        prepare_button_font_layout(staged)
        prepare_bundled_parameter_cache(staged)
        for path in PATHS:
            target = ROOT / path
            target.parent.mkdir(exist_ok=True, parents=True)
            (staged / path).rename(target)
    stamp.write_text(revision + '\n', encoding='ascii')
    print(f'Prepared public SynthyBoy reference {revision[:12]}')


if __name__ == '__main__':
    main()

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


def prepare_win32_headers(reference):
    header = reference / 'core/engine/dsp/helper_thread.h'
    source = header.read_text(encoding='utf-8')
    if '#include <windows.h>' in source:
        return
    anchor = ' #include <dispatch/dispatch.h>\n#else\n #error "WakeSignal'
    win32 = (' #include <dispatch/dispatch.h>\n#elif defined(_WIN32)\n'
             ' #ifndef NOMINMAX\n  #define NOMINMAX\n #endif\n'
             ' #ifndef WIN32_LEAN_AND_MEAN\n  #define WIN32_LEAN_AND_MEAN\n #endif\n'
             ' #include <windows.h>\n#else\n #error "WakeSignal')
    if source.count(anchor) != 1:
        raise ValueError('Update the Win32 semaphore header adapter for this reference')
    header.write_text(source.replace(anchor, win32, 1), encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--checkout', type=Path, help='Use a local Git checkout holding the pinned commit')
    args = parser.parse_args()
    url, revision = (ROOT / 'reference.lock').read_text(encoding='ascii').splitlines()
    stamp = CACHE / 'revision'
    if stamp.is_file() and stamp.read_text().strip() == revision and all((ROOT / path).exists() for path in PATHS):
        prepare_preview_api(ROOT)
        prepare_win32_headers(ROOT)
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
        prepare_win32_headers(staged)
        for path in PATHS:
            target = ROOT / path
            target.parent.mkdir(exist_ok=True, parents=True)
            (staged / path).rename(target)
    stamp.write_text(revision + '\n', encoding='ascii')
    print(f'Prepared public SynthyBoy reference {revision[:12]}')


if __name__ == '__main__':
    main()

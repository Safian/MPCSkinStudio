#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify a native release archive after extraction into a fresh directory."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import zipfile


def verify_folder(root):
    runtime = next(root.rglob('studio-runtime'))
    windows = sys.platform == 'win32'
    executable = (next((runtime.parents[1] / 'MacOS').iterdir()) if sys.platform == 'darwin'
                  else runtime.parent / ('synthyboy_skin_studio.exe' if windows else 'synthyboy_skin_studio'))
    renderer = runtime / ('synthyboy_skin_preview.exe' if windows else 'synthyboy_skin_preview')
    python = runtime / 'python' / ('python.exe' if windows else 'bin/python3')
    bridge = runtime / 'repo/util/skine_editor/skin_bridge.py'
    env = {key: value for key, value in os.environ.items() if not key.startswith(('PYTHON', 'SYNTHYBOY_'))}
    env.update(PYTHONNOUSERSITE='1', PYTHONUTF8='1', SYNTHYBOY_STUDIO_BUNDLED='1', SYNTHYBOY_GPU_PREVIEW=str(renderer))
    subprocess.run([python, '-c', 'import PIL,numpy,jsonschema'], check=True, timeout=30, cwd=root, env=env)
    request = {'protocolVersion': 1, 'id': 1, 'method': 'renderGpuPreview', 'args': {'kind': 'env', 'width': 160, 'height': 120}}
    reply = subprocess.run([python, bridge], check=True, text=True, input=json.dumps(request) + '\n',
                           capture_output=True, timeout=40, cwd=root, env=env)
    result = json.loads(reply.stdout)
    if result.get('status') != 'ok' or not result.get('result', {}).get('pngBase64'):
        raise RuntimeError(f'Bundled renderer response: {result.get("error", "missing image")}')
    with subprocess.Popen([executable], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=root, env=env) as app:
        try:
            output, _ = app.communicate(timeout=6)
            raise RuntimeError(f'App exited during startup ({app.returncode}): {output.decode(errors="replace")}')
        except subprocess.TimeoutExpired:
            app.terminate()
            try:
                app.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                app.kill()
                app.communicate()
    print('Bundled Python, native preview and desktop startup passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('distribution', type=Path)
    args = parser.parse_args()
    platform = {'darwin': 'macos', 'win32': 'windows', 'linux': 'linux'}[sys.platform]
    extension = '.tar.gz' if platform == 'linux' else '.zip'
    archive, = args.distribution.glob(f'*-{platform}{extension}')
    digest = archive.with_name(archive.name + '.sha256').read_text(encoding='ascii').split()[0]
    with archive.open('rb') as source:
        if hashlib.file_digest(source, 'sha256').hexdigest() != digest:
            raise RuntimeError(f'Checksum mismatch for {archive.name}')
    with tempfile.TemporaryDirectory(prefix='studio-smoke-') as temporary:
        root = Path(temporary)
        if platform == 'macos':
            subprocess.run(['ditto', '-x', '-k', archive, root], check=True, timeout=120)
        elif platform == 'linux':
            with tarfile.open(archive, 'r:gz') as bundle:
                bundle.extractall(root, filter='data')
        else:
            with zipfile.ZipFile(archive) as bundle:
                bundle.extractall(root)
        verify_folder(root)


if __name__ == '__main__':
    main()

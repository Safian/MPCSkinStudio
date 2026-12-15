#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and bundle desktop Studio with a target-native portable CPython."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

APP=Path(__file__).resolve().parent
ROOT=APP.parents[2]
PLATFORM={'darwin':'macos','win32':'windows','linux':'linux'}[sys.platform]
EXE='synthyboy_skin_preview'+('.exe' if PLATFORM=='windows' else '')


def command(args, **kwargs):
    subprocess.run([str(a) for a in args],check=True,**kwargs)


def bridge(python,repo,method,args,env):
    request={'protocolVersion':1,'id':1,'method':method,'args':args}
    result=subprocess.run([str(python),str(repo/'util/skine_editor/skin_bridge.py')],
        input=json.dumps(request)+'\n',text=True,capture_output=True,env=env,check=True)
    response=json.loads(result.stdout)
    if response['status']!='ok':
        raise RuntimeError(response.get('error','Bridge failed'))
    return response['result']


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime',type=Path,required=True,help='Relocatable target-native CPython distribution with project dependencies installed')
    parser.add_argument('--renderer',type=Path,required=True)
    parser.add_argument('--flutter',default='flutter')
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--offline',action='store_true')
    args=parser.parse_args()
    flutter=shutil.which(args.flutter)
    if not flutter:
        parser.error('Flutter SDK not found; pass --flutter /path/to/flutter')
    output=args.output.resolve()
    runtime=args.runtime.resolve()
    if output.exists() or not args.renderer.is_file() or not runtime.is_dir():
        raise ValueError('Require a new output path, built renderer and portable Python folder')
    if runtime in (Path('/').resolve(),Path('/usr').resolve(),Path('/opt').resolve()):
        raise ValueError('Supply a portable Python distribution, not the system root')
    python=runtime/('python.exe' if PLATFORM=='windows' else 'bin/python3')
    if not python.is_file():raise ValueError('Missing portable interpreter')
    command([python,'-c','import PIL,numpy,jsonschema'])
    command([sys.executable,APP/'bootstrap.py','--flutter',flutter,*(['--offline'] if args.offline else [])])
    command([flutter,'build',PLATFORM,'--release'],cwd=APP)
    if PLATFORM=='macos':
        built=next((APP/'build/macos/Build/Products/Release').glob('*.app'))
    elif PLATFORM=='windows':
        built=APP/'build/windows/x64/runner/Release'
    else:
        built=APP/'build/linux/x64/release/bundle'
    output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent,prefix='.studio-release-') as tmp:
        temp=Path(tmp)
        bundle=temp/'Studio'
        shutil.copytree(built,bundle/built.name if PLATFORM=='macos' else bundle,symlinks=True)
        dest=bundle/built.name/'Contents/Resources/studio-runtime' if PLATFORM=='macos' else bundle/'studio-runtime'
        dest.mkdir(parents=True)
        repo=dest/'repo'
        repo.mkdir()
        for name in ('components','skin','schemas','docs','scripts','tools','shell-mpc','core'):
            shutil.copytree(ROOT/name,repo/name,ignore=shutil.ignore_patterns('__pycache__','*.pyc','.git','.hw-local'))
        studio=repo/'util/skine_editor'
        studio.mkdir(parents=True)
        for file in (ROOT/'util/skine_editor').glob('*.py'):
            shutil.copyfile(file,studio/file.name)
        for name in ('LICENSE','NOTICE','THIRD_PARTY.md','reference.lock'):
            shutil.copyfile(ROOT/name,repo/name)
        shutil.copytree(runtime,dest/'python',symlinks=True)
        shutil.copy2(args.renderer,dest/EXE)
        packaged=dest/'python'/('python.exe' if PLATFORM=='windows' else 'bin/python3')
        cache=temp/'probe-cache';cache.mkdir()
        env={**os.environ,'TMPDIR':str(cache),'TEMP':str(cache),'TMP':str(cache),'PYTHONNOUSERSITE':'1','PYTHONDONTWRITEBYTECODE':'1','SYNTHYBOY_GPU_PREVIEW':str(dest/EXE)}
        env.pop('SYNTHYBOY_STUDIO_BUNDLED',None)
        # Warm release-only probe cache using the authoritative native code.
        info=bridge(packaged,repo,'inspect',{'source':str(repo/'skin')},env)
        validation=bridge(packaged,repo,'validate',{'source':str(repo/'skin')},env)
        if any(d['severity']=='error' for d in validation['diagnostics']):raise ValueError('Reference validation failed')
        # The first render compiles host probes. The packaged bridge only uses their saved results.
        command([packaged,studio/'render_palette.py',repo/'skin',temp/'palette',info['revision']],
                env=env,timeout=600)
        saved=studio/'runtime-cache';saved.mkdir()
        for file in cache.glob('synthyboy-host-params-*.json'):shutil.copyfile(file,saved/file.name)
        runtime_probe=temp/'bundled-probe'
        runtime_probe.mkdir()
        env.update(TMPDIR=str(runtime_probe),TEMP=str(runtime_probe),TMP=str(runtime_probe),
                   SYNTHYBOY_STUDIO_BUNDLED='1')
        bridge(packaged,repo,'catalogue',{},env)
        bridge(packaged,repo,'validate',{'source':str(repo/'skin')},env)
        bridge(packaged,repo,'renderPalette',{'source':str(repo/'skin'),'output':str(temp/'palette-check'),'revision':info['revision']},env)
        bridge(packaged,repo,'renderGpuPreview',{'kind':'osc','width':160,'height':120},env)
        output.mkdir()
        if PLATFORM=='macos':
            archive=output/'SynthyBoy-Skin-Studio-macos.zip'
            command(['ditto','-c','-k','--sequesterRsrc','--keepParent',bundle/built.name,archive])
        elif PLATFORM=='windows':
            archive=Path(shutil.make_archive(str(output/'SynthyBoy-Skin-Studio-windows'),'zip',root_dir=bundle))
        else:
            archive=Path(shutil.make_archive(str(output/'SynthyBoy-Skin-Studio-linux'),'gztar',root_dir=bundle))
        (output/(archive.name+'.sha256')).write_text(hashlib.sha256(archive.read_bytes()).hexdigest()+'  '+archive.name+'\n')
        print(archive)


if __name__=='__main__':main()

#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Pack and verify the SynthyBoy reference ZIP used by the build tools."""
import argparse, hashlib, json, pathlib, zipfile, re, shutil, tempfile, unicodedata
from pathlib import Path, PurePosixPath
from PIL import Image
from io import BytesIO
from skin_json import Obj, loads, dumps
from skin_layout import compile_layout
MAX_TOTAL = 64*1024*1024
MAX_FILES = 2048
def sha(b): return hashlib.sha256(b).hexdigest()
VISUAL_KEYS={'colour','backgroundColour','outlineColour','textColour','fillColour','lineColour','foregroundColour','gradientColour','selectedColour','unselectedColour','valueColour'}
def structure(v):
    if isinstance(v,Obj): return Obj((k,structure(x)) for k,x in v if k not in VISUAL_KEYS)
    if isinstance(v,list): return [structure(x) for x in v]
    if isinstance(v,str):
        # Content-addressed native artwork changes name when its pixels change.
        return re.sub(r'^(native_(?:kbd(?:_bg)?|action)_)[0-9a-f]{20}(\.png)$',r'\1<artwork>\2',v)
    return v
def contract(files):
    h=hashlib.sha256()
    for n,b in sorted(files.items()):
        if n.startswith('Plugin Skins/') and n.endswith('.json'):
            # Exact parameter bindings, geometry, component order, images, actions, Q-Links.
            data=loads(b.decode("utf-8"))
            if not n.endswith('/Q-Links.json'):data=structure(data)
            h.update(n.encode()+b'\0'+dumps(data).encode('utf-8')+b'\0')
    return h.hexdigest()
def files_at(root):
    files={}
    if (root/'Plugin Skins'/'colors.json').exists():
        raise ValueError('Editor palette is not materialized; regenerate native artwork before packaging')
    if (root/'Plugin Skins').is_symlink() or not (root/'Plugin Skins').is_dir():
        raise ValueError('missing or unsafe Plugin Skins')
    for p in sorted((root/'Plugin Skins').rglob('*')):
        if p.is_symlink():raise ValueError(f'symlink: {p}')
        if p.is_file():
            if p.suffix.lower() not in ('.png','.json','.jpg','.jpeg'):raise ValueError(f'unsupported file {p}')
            files[p.relative_to(root).as_posix()]=p.read_bytes()
    if (root/'colors.json').is_symlink():raise ValueError('unsafe palette')
    files['colors.json']=(root/'colors.json').read_bytes()
    if (root/'preview.png').is_file():files['preview.png']=(root/'preview.png').read_bytes()
    return files
def palette_version(data):
    palette = json.loads(data)["colors"]
    if not isinstance(palette, dict) or not palette:
        raise ValueError("Invalid palette")
    if any(not isinstance(v, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", v) for v in palette.values()):
        raise ValueError("Invalid palette color")
    return 2 if "theme.graph.bg0" in palette else 1


def verify_picture(name, data):
    expected = "PNG" if pathlib.Path(name).suffix.lower() == ".png" else "JPEG"
    try:
        with Image.open(BytesIO(data)) as im:
            if im.format != expected or im.width * im.height > Image.MAX_IMAGE_PIXELS:
                raise ValueError("unexpected format or decoded pixel budget")
            im.verify()
    except (OSError, ValueError, Image.DecompressionBombError) as exc:
        raise ValueError(f"Invalid archive image {name}: {exc}") from exc

def read_archive(zpath):
    if Path(zpath).stat().st_size > MAX_TOTAL:
        raise ValueError('compressed archive exceeds limit')
    with zipfile.ZipFile(zpath) as z:
        infos=z.infolist();names=[i.filename for i in infos]
        if len(infos)>MAX_FILES or len(names)!=len({unicodedata.normalize("NFC", n).casefold() for n in names}) or sum(i.file_size for i in infos)>MAX_TOTAL:raise ValueError('archive limits or duplicate names')
        for i in infos:
            p=PurePosixPath(i.filename)
            if p.is_absolute() or p.as_posix()!=i.filename or '..' in p.parts or any(':' in part or part.endswith(('.', ' ')) for part in p.parts) or '\\' in i.filename or i.is_dir() or (i.external_attr>>16)&0o170000==0o120000:raise ValueError('unsafe archive member')
        # Reject file/directory collisions and names that cannot be safely
        # materialized on Windows (all desktop platforms share the format).
        folded = {unicodedata.normalize("NFC", n).casefold() for n in names}
        for name in names:
            path = PurePosixPath(name)
            for part in path.parts:
                if re.fullmatch(r"(?i:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\..*)?", part):
                    raise ValueError("reserved archive path")
            if any(unicodedata.normalize("NFC", parent.as_posix()).casefold() in folded
                   for parent in path.parents if parent.as_posix() != "."):
                raise ValueError("archive file/directory collision")
        files={i.filename:z.read(i) for i in infos}
    if 'manifest.json' not in files or 'colors.json' not in files:
        raise ValueError('missing manifest or palette')
    m=dict(loads(files.pop('manifest.json').decode('utf-8')))
    m['files'] = dict(m['files'])
    if m['formatVersion']!=2 or m['plugin']!='SynthyBoy' or m['paletteVersion'] not in (1,2):raise ValueError('unsupported format')
    if set(m['files'])!=set(files) or any(sha(b)!=m['files'][n] for n,b in files.items()):raise ValueError('checksum mismatch')
    if m['paletteVersion'] != palette_version(files['colors.json']):raise ValueError('palette version mismatch')
    if m['listContainer'] not in ('popup','panel'):raise ValueError('invalid list mode')
    if contract(files)!=m['uiContractSha256']:raise ValueError('UI contract mismatch')
    for n in ('colors.json','Plugin Skins/TUI.json','Plugin Skins/Q-Links.json'):
        if n not in files:raise ValueError(f'missing {n}')
    for n,b in files.items():
        if n == 'colors.json':
            continue
        if n == 'preview.png':
            verify_picture(n, b)
            continue
        if not n.startswith('Plugin Skins/') or pathlib.Path(n).suffix.lower() not in ('.json','.png','.jpg','.jpeg'):
            raise ValueError(f'unexpected {n}')
        if pathlib.Path(n).suffix.lower() in ('.png','.jpg','.jpeg'):
            verify_picture(n, b)
    return m, files
def verify(zpath):
    return read_archive(zpath)[0]
def pack(a):
    root = Path(a.root)
    if getattr(a, "layout", None):
        with tempfile.TemporaryDirectory() as temp:
            stage = Path(temp)
            compile_layout(Path(a.layout), stage / "Plugin Skins")
            shutil.copyfile(root / "colors.json", stage / "colors.json")
            if (root / "preview.png").is_file():
                shutil.copyfile(root / "preview.png", stage / "preview.png")
            files = files_at(stage)
    else:
        files = files_at(root)
    m=dict(formatVersion=2,plugin='SynthyBoy',paletteVersion=palette_version(files['colors.json']),id=a.id,name=a.name,version='0.1.0',sourceCommit=a.commit,listContainer=getattr(a, 'list_container', 'popup'),uiContractSha256=contract(files),files={n:sha(b) for n,b in files.items()})
    if a.reference and verify(a.reference)['uiContractSha256']!=m['uiContractSha256']:raise ValueError('functional UI contract differs from base')
    output = Path(a.output)
    if output.exists() or output.is_symlink():
        raise ValueError("Output already exists")
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        candidate = Path(temp) / "candidate.zip"
        with zipfile.ZipFile(candidate,'x',zipfile.ZIP_DEFLATED,compresslevel=9) as z:
            for n,b in sorted({**files,'manifest.json':json.dumps(m,indent=2).encode()}.items()):
                info=zipfile.ZipInfo(n,(1980,1,1,0,0,0));info.compress_type=zipfile.ZIP_DEFLATED;z.writestr(info,b)
        verify(candidate)
        dest = output.open("xb")
        try:
            with dest, candidate.open("rb") as src:
                shutil.copyfileobj(src, dest)
        except BaseException:
            output.unlink(missing_ok=True)
            raise
    print(output, m['uiContractSha256'],len(files),'files')
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    manifest = verify(parser.parse_args().archive)
    manifest.pop("files")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()

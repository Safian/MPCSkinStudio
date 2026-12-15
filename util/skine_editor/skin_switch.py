#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""SynthyBoy .skin pack/verify utility. Pack, inspect and switch skins in a stopped plugin installation."""
import argparse, hashlib, json, pathlib, zipfile, re, os, shutil, tempfile, unicodedata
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
        candidate = Path(temp) / "candidate.skin"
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
def atomic_json(path, data):
    fd, name = tempfile.mkstemp(prefix=".settings-", dir=path.parent)
    try:
        with os.fdopen(fd, "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(name, path)
    finally:
        if os.path.exists(name): os.unlink(name)

def skin_filename(name):
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9 _.-]{0,100}\.skin", name) or ".." in name:
        raise ValueError("invalid skin filename")
    return name

def installed(root):
    root = Path(root).resolve(strict=True)
    for p in (root/"Plugin Skins", root/"Content", root/"Skins", root/"VST"):
        if p.is_symlink() or not p.is_dir(): raise ValueError(f"missing or unsafe plugin directory: {p}")
    for p in (root/"Content/colors.json", root/"Content/sizes.json"):
        if p.is_symlink() or not p.is_file(): raise ValueError(f"missing or unsafe configuration: {p}")
    return root

def active_info(root):
    version = palette_version((root/"Content/colors.json").read_bytes())
    mode = json.loads((root/"Content/sizes.json").read_text())["sizes"]["list.container"]
    return mode, contract(files_at_active(root)), version

def files_at_active(root):
    files = {}
    for p in (root/"Plugin Skins").rglob("*"):
        if p.is_symlink(): raise ValueError(f"unsafe installed asset: {p}")
        if p.is_file(): files[p.relative_to(root).as_posix()] = p.read_bytes()
    return files

def list_skins(root):
    root = installed(root)
    try:
        settings = json.loads((root/"Skins/settings.json").read_text())
        active = skin_filename(settings["activeSkin"]) if settings["version"] == 1 else "Neon.skin"
    except (OSError, ValueError, KeyError, TypeError): active = "Neon.skin"
    mode, fingerprint, version = active_info(root)
    result = []
    for p in sorted((root/"Skins").glob("*.skin")):
        try:
            if p.is_symlink(): raise ValueError("symlink")
            m = verify(p)
            compatible = m['paletteVersion'] == version and m["uiContractSha256"] == fingerprint and m["listContainer"] == mode
            result.append(dict(filename=p.name,name=m["name"],active=p.name==active,compatible=compatible))
        except (ValueError, OSError, KeyError, TypeError, zipfile.BadZipFile) as e:
            result.append(dict(filename=p.name,compatible=False,error=str(e)))
    return result

def check_palette(files, root):
    old = json.loads((root/"Content/colors.json").read_text())
    new = json.loads(files["colors.json"])
    required = set(old["colors"])
    if any(not isinstance(new["colors"].get(k),str) or not re.fullmatch(r"#[0-9a-fA-F]{6}",new["colors"][k]) for k in required):
        raise ValueError("invalid or incomplete installed palette")
    # Look bindings, controls and opacity metadata are not colour values.
    if {k:v for k,v in old.items() if k!="colors"} != {k:v for k,v in new.items() if k!="colors"}:
        raise ValueError("palette metadata differs from installed runtime contract")

def rollback(root, txn):
    # Backups are authoritative if present. Do not delete a live target until its backup exists.
    for target, backup in ((root/"Plugin Skins",txn/"previous-skin"),(root/"Content/colors.json",txn/"previous-colors.json")):
        if backup.exists():
            if target.is_dir(): shutil.rmtree(target)
            elif target.exists(): target.unlink()
            os.replace(backup,target)
    settings = root/"Skins/settings.json"
    old = txn/"previous-settings.json"
    if old.exists(): os.replace(old,settings)
    elif (txn/"settings-was-absent").exists() and settings.exists(): settings.unlink()
    shutil.rmtree(txn)

def check_activation(root, archive):
    mode, fingerprint, version = active_info(root)
    m,files = read_archive(archive)
    if m['paletteVersion'] != version or m["uiContractSha256"] != fingerprint or m["listContainer"] != mode: raise ValueError("skin incompatible with the installed functional UI")
    check_palette(files,root)
    # The detector protocol is not theme artwork.
    for n,b in files_at_active(root).items():
        if any(word in Path(n).name for word in ("marker","sentinel","instance_")) and n.endswith(".png"):
            if files.get(n)!=b: raise ValueError(f"protocol image changed: {n}")
    return m,files


def install_archive(root, archive, stopped):
    if stopped is not True:
        raise ValueError("Close the plugin / stop MPC before installation")
    root=installed(root)
    archive=Path(archive)
    if archive.is_symlink() or not archive.is_file():
        raise ValueError("Unsafe archive source")
    name=skin_filename(archive.name)
    check_activation(root,archive)
    dest=root/"Skins"/name
    if dest.is_symlink():
        raise ValueError("Unsafe destination archive")
    if dest.exists():
        if dest.read_bytes()!=archive.read_bytes():
            raise ValueError("A different archive already uses that filename")
    else:
        # Exclusive creation, never overwrite another skin.
        data = archive.read_bytes()
        stream = dest.open("xb")
        try:
            with stream:
                stream.write(data)
        except OSError:
            dest.unlink(missing_ok=True)
            raise
    return switch(root,name,True)


def switch(root, name, stopped):
    if not stopped: raise ValueError("stop MPC/close plugin first; pass --stopped only after doing so")
    root = installed(root)
    name = skin_filename(name)
    archive = root/"Skins"/name
    if archive.is_symlink(): raise ValueError("symlink archive")
    m,files = check_activation(root,archive)
    settings = root/"Skins/settings.json"
    if settings.is_symlink(): raise ValueError("symlink settings")
    txn = root/"Skins/.switch-transaction"
    txn.mkdir() # exclusive: interrupted switch requires explicit recovery
    try:
        stage = txn/"new-skin"
        stage.mkdir()
        for n,b in files.items():
            if n.startswith("Plugin Skins/"):
                dest=stage/Path(n).relative_to("Plugin Skins")
                dest.parent.mkdir(parents=True,exist_ok=True)
                dest.write_bytes(b)
        (txn/"new-colors.json").write_bytes(files["colors.json"])
        if settings.exists(): shutil.copyfile(settings,txn/"previous-settings.json")
        else: (txn/"settings-was-absent").touch()
        os.replace(root/"Plugin Skins",txn/"previous-skin")
        os.replace(stage,root/"Plugin Skins")
        os.replace(root/"Content/colors.json",txn/"previous-colors.json")
        os.replace(txn/"new-colors.json",root/"Content/colors.json")
        atomic_json(settings,{"version":1,"activeSkin":name})
        # Once committed, cleanup is not part of rollback.
        (txn/"committed").touch()
    except BaseException:
        rollback(root,txn)
        raise
    shutil.rmtree(txn)
    return name

def recover(root,stopped):
    if not stopped: raise ValueError("stop MPC/close plugin first")
    root=Path(root).resolve(strict=True)
    for d in ("Skins","Content"):
        if (root/d).is_symlink() or not (root/d).is_dir(): raise ValueError(f"invalid {d} directory")
    txn=root/"Skins/.switch-transaction"
    if txn.is_symlink() or not txn.is_dir(): raise ValueError("no pending transaction")
    if (txn/"committed").exists(): shutil.rmtree(txn)
    else: rollback(root,txn)

def main():
    p=argparse.ArgumentParser();sub=p.add_subparsers(dest='cmd',required=True)
    b=sub.add_parser('pack');b.add_argument('root');b.add_argument('output');b.add_argument('--id',required=True);b.add_argument('--name',required=True);b.add_argument('--commit',required=True);b.add_argument('--reference');b.add_argument('--layout',help='compile native or modular source before packaging');b.add_argument('--list-container',choices=('popup','panel'),default='popup')
    v=sub.add_parser('verify');v.add_argument('archive')
    l=sub.add_parser("list");l.add_argument("plugin")
    w=sub.add_parser("switch");w.add_argument("plugin");w.add_argument("skin");w.add_argument("--stopped",action="store_true")
    r=sub.add_parser("recover");r.add_argument("plugin");r.add_argument("--stopped",action="store_true")
    a=p.parse_args()
    if a.cmd=='pack':pack(a)
    elif a.cmd=="verify":
        m=verify(a.archive);m.pop("files");print(json.dumps(m,indent=2))
    elif a.cmd=="list": print(json.dumps(list_skins(a.plugin),indent=2))
    elif a.cmd=="switch": print("Selected:",switch(a.plugin,a.skin,a.stopped))
    elif a.cmd=="recover": recover(a.plugin,a.stopped)
if __name__=='__main__':main()

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Stage generated PNG replacements in existing, referenced asset slots."""
import base64
from io import BytesIO
from pathlib import Path

from PIL import Image

import skin_document as doc
from skin_generic import editable_report
from skin_layout import copy_resources, publish


def draft(source, output, revision, replacements):
    root = Path(source)
    report = editable_report(root)
    if report['revision'] != revision:
        raise ValueError('Stale artwork source')
    if not isinstance(replacements, list) or not 1 <= len(replacements) <= 8:
        raise ValueError('Select 1–8 PNG assets')
    if sum(len(r.get('png','')) for r in replacements if isinstance(r,dict) and isinstance(r.get('png'),str)) > 64 * 1024 * 1024:
        raise ValueError('Artwork batch exceeds size budget')
    allowed = {a['path'] for a in report['assets'] if a['available'] and Path(a['path']).suffix.lower() == '.png'}
    prefix = Path('resources') if report['format'] == 'modular' else Path()
    seen = set()
    changes = []
    def generate(stage):
        copy_resources(root, stage)
        if doc.revision(stage) != revision:
            raise ValueError('Source changed during staging')
        for item in replacements:
            if not isinstance(item, dict) or set(item) != {'path','png'} or not isinstance(item['path'],str) or not isinstance(item['png'],str):
                raise ValueError('Invalid artwork replacement')
            name = item['path']
            if name not in allowed or name in seen:
                raise ValueError('Unknown or duplicate PNG slot')
            seen.add(name)
            if len(item['png']) > 24 * 1024 * 1024:
                raise ValueError('Encoded image exceeds budget')
            raw = base64.b64decode(item['png'], validate=True)
            target = stage / prefix / name
            with Image.open(target) as original, Image.open(BytesIO(raw)) as candidate:
                if original.format != 'PNG' or candidate.format != 'PNG' or any(
                    im.width * im.height > 16000000 or getattr(im, 'n_frames', 1) != 1 for im in (original,candidate)):
                    raise ValueError('Expected bounded static PNG images')
                # Preserve the slot dimensions and original transparency mask.
                result = candidate.convert('RGBA').resize(original.size, Image.Resampling.LANCZOS)
                result.putalpha(original.convert('RGBA').getchannel('A'))
                result.save(target, format='PNG')
                changes.append({'path':name,'width':original.width,'height':original.height})
        editable_report(stage)
        if doc.revision(root) != revision:
            raise ValueError('Source changed during artwork staging')
    try:
        publish(output, generate, root)
    except Image.DecompressionBombError as exc:
        raise ValueError('Image exceeds decoded pixel budget') from exc
    return {'output':str(output),'revision':doc.revision(output),'baseRevision':revision,
            'assets':changes,'diagnostics':report['diagnostics'],'installable':False}


# Supported native TUI image references are PNG (reference schema).
RASTER_FORMATS = {'.png':'PNG'}


def repair_plan(source, include_existing=False):
    """Discover missing references and proposed sizes using the native projection."""
    root = Path(source)
    report = editable_report(root, allow_missing=True)
    missing = {a['path']:[] for a in report['assets'] if include_existing or not a['available']}
    if not missing:
        return {'revision':report['revision'],'slots':[]}
    if not include_existing and len(missing)>64:
        raise ValueError('Repair exceeds the 64-slot budget; supply some original assets first')
    allowed = doc.validator.BUILTINS | {d['id'] for d in report['definitions']}
    def record(data, rect, role, page, control=None):
        for node in doc.validator.walk(data):
            if not isinstance(node,dict):
                continue
            for key in doc.validator.IMAGE_KEYS & node.keys():
                name = node[key]
                if not isinstance(name,str) or name not in missing:
                    continue
                w,h = map(round,rect[2:])
                # Filmstrips and rotation/meter/thumb artwork carry state or
                # geometry contracts not recoverable from a static rectangle.
                static = role in ('screen background','definition background','Image') and key == 'image' and node.get('imageType')!='FilmStrip'
                static |= role == 'Button' and key in ('onImage','offImage')
                missing[name].append({'page':page,'control':control,'role':role,'field':key,
                    'width':w,'height':h,'automatic':bool(static and w>0 and h>0),
                    'frames':node.get('numFrames') if key=='filmStrip' or node.get('imageType')=='FilmStrip' else None})
    for page in report['screens']:
        view = doc.project(root,page['tab'],page['screen'],True,_allowed=allowed)
        record(view['background'],view['rect'],'screen background',page['name'])
        for node in view['nodes']:
            record(node['data'],node['rect'],node['type'],page['name'],node['name'])
            record(node['definitionBackground'],node['rect'],'definition background',page['name'],node['name'])
    slots = []
    for name, usages in sorted(missing.items()):
        sizes = {(u['width'],u['height']) for u in usages}
        automatic = bool(usages and all(u['automatic'] for u in usages) and len(sizes)==1
                         and Path(name).suffix.lower() in RASTER_FORMATS)
        w,h = next(iter(sizes)) if automatic else (None,None)
        automatic = automatic and max(w,h)<=doc.validator.PICTURE_MAX_PX and w*h <= 16000000
        slots.append({'path':name,'width':w if automatic else None,'height':h if automatic else None,
                      'automatic':automatic,'usages':usages,'raster':Path(name).suffix.lower() in RASTER_FORMATS})
    if doc.revision(root) != report['revision']:
        raise ValueError('Source changed during repair planning')
    if include_existing:
        assets=root/('resources' if report['format']=='modular' else '')
        for slot in slots:
            path=assets/slot['path']
            slot['available']=path.is_file()
            if slot['available']:
                with Image.open(path) as picture:
                    slot['width'],slot['height']=picture.size
            counts={u['frames'] for u in slot['usages'] if type(u['frames']) is int}
            slot['frames']=next(iter(counts)) if len(counts)==1 else None
    return {'revision':report['revision'],'slots':slots}


def repair(source, output, revision, replacements):
    """Repair all missing references atomically, without touching existing artwork."""
    root = Path(source)
    report = editable_report(root, allow_missing=True)
    if report['revision'] != revision:
        raise ValueError('Stale repair source')
    plan = repair_plan(root)
    if plan['revision']!=revision:
        raise ValueError('Source changed during repair planning')
    slots = {s['path']:s for s in plan['slots']}
    if not slots or not isinstance(replacements,list) or len(replacements)!=len(slots) or len(slots)>64:
        raise ValueError('Repair requires exactly all missing slots (maximum 64)')
    if sum(len(r.get('png','')) for r in replacements if isinstance(r,dict) and isinstance(r.get('png'),str)) > 64*1024*1024:
        raise ValueError('Repair batch exceeds size budget')
    prefix = Path('resources') if report['format']=='modular' else Path()
    changes = []
    seen = set()
    def generate(stage):
        copy_resources(root,stage)
        if doc.revision(stage)!=revision:
            raise ValueError('Source changed during repair staging')
        for item in replacements:
            if not isinstance(item,dict) or set(item)!={'path','png','width','height','manual'}:
                raise ValueError('Invalid repair fields')
            name,w,h = item['path'],item['width'],item['height']
            if not isinstance(name,str) or name not in slots or name in seen or type(w) is not int or type(h) is not int or min(w,h)<1 or max(w,h)>doc.validator.PICTURE_MAX_PX or w*h>16000000 or type(item['manual']) is not bool:
                raise ValueError('Invalid or duplicate missing asset')
            seen.add(name)
            slot = slots[name]
            if not slot['raster'] or (not item['manual'] and (not slot['automatic'] or (w,h)!=(slot['width'],slot['height']))):
                raise ValueError('Automatic repair requires a supported static slot with a declared size')
            for use in slot['usages']:
                frames = use['frames']
                if type(frames) is int and (h%frames or h>(doc.validator.KNOB_STRIP_PROVEN_PX if use['role']=='Knob' else doc.validator.OTHER_STRIP_MAX_PX)):
                    raise ValueError('Manual filmstrip has invalid frame geometry or exceeds documented size limits')
            if not isinstance(item['png'],str) or len(item['png'])>24*1024*1024:
                raise ValueError('Invalid encoded repair image')
            target = stage/prefix/name
            if target.exists():
                raise ValueError('Repair cannot overwrite an existing asset')
            with Image.open(BytesIO(base64.b64decode(item['png'],validate=True))) as image:
                if image.format!='PNG' or image.width*image.height>16000000 or getattr(image,'n_frames',1)!=1:
                    raise ValueError('Expected bounded static PNG')
                if item['manual'] and image.size!=(w,h):
                    raise ValueError('Manual artwork size must match the submitted dimensions')
                result = image.convert('RGBA').resize((w,h),Image.Resampling.LANCZOS)
                if any(u['role']=='Button' for u in slot['usages']) and result.getchannel('A').getextrema()[1]==0:
                    raise ValueError('Button artwork needs a nontransparent touch area')
                target.parent.mkdir(parents=True,exist_ok=True)
                result.save(target,format='PNG')
            changes.append({'path':name,'width':w,'height':h,'manual':item['manual']})
        editable_report(stage)
        if doc.revision(root)!=revision:
            raise ValueError('Source changed during repair')
    try:
        publish(output,generate,root)
    except Image.DecompressionBombError as exc:
        raise ValueError('Image exceeds decoded pixel budget') from exc
    return {'output':str(output),'revision':doc.revision(output),'baseRevision':revision,
            'assets':changes,'assetRoot':str(Path(output)/prefix),'installable':False}


def assemble_strip(source, revision, path, frames):
    """Build a vertical strip from explicit ordered frames matching the slot."""
    root=Path(source)
    plan=repair_plan(root,include_existing=True)
    if plan['revision']!=revision:
        raise ValueError('Stale filmstrip source')
    slot=next((s for s in plan['slots'] if s['path']==path and s['available']),None)
    if not slot or type(slot['frames']) is not int or not isinstance(frames,list) or len(frames)!=slot['frames'] or not 1<=len(frames)<=1024:
        raise ValueError('Supply exactly the declared ordered frames')
    w,h=slot['width'],slot['height']
    if h%len(frames) or w*h>16000000 or max(w,h)>doc.validator.PICTURE_MAX_PX or h>doc.validator.OTHER_STRIP_MAX_PX and any(u['role']!='Knob' for u in slot['usages']):
        raise ValueError('Invalid target filmstrip geometry')
    if any(not isinstance(f,str) for f in frames) or sum(map(len,frames))>64*1024*1024:
        raise ValueError('Filmstrip input exceeds budget')
    strip=Image.new('RGBA',(w,h))
    for i,raw in enumerate(frames):
        with Image.open(BytesIO(base64.b64decode(raw,validate=True))) as frame:
            if frame.format!='PNG' or frame.width*frame.height>16000000 or getattr(frame,'n_frames',1)!=1:
                raise ValueError('Expected bounded static PNG frame')
            strip.paste(frame.convert('RGBA').resize((w,h//len(frames)),Image.Resampling.LANCZOS),(0,i*(h//len(frames))))
    if doc.revision(root)!=revision:
        raise ValueError('Source changed during strip assembly')
    buf=BytesIO()
    strip.save(buf,format='PNG')
    return {'pngBase64':base64.b64encode(buf.getvalue()).decode(),'revision':revision,'width':w,'height':h}

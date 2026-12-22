# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Data-only GPU region catalogue and explicitly configured loopback renderer."""
import base64
import http.client
from io import BytesIO
import json
import math
from pathlib import Path
from urllib.parse import urlsplit

from PIL import Image
import skin_document as doc

MANIFEST = 'studio-gpu.json'
MAX_PNG = 8*1024*1024


def check_png(image,size):
    if image.format!='PNG' or image.size!=tuple(size) or getattr(image,'n_frames',1)!=1:
        raise ValueError('GPU frame must be a static PNG at the declared region dimensions')


def png(data, size):
    if len(data)>MAX_PNG:
        raise ValueError('GPU frame exceeds byte budget')
    try:
        with Image.open(BytesIO(data)) as image:
            check_png(image,size)
            image.load()
    except (OSError,Image.DecompressionBombError) as exc:
        raise ValueError('Invalid GPU PNG') from exc
    return data


def safe_frame(root, value, size, *, header_only=False):
    if not isinstance(value,str) or not value or Path(value).is_absolute() or '\\' in value or ':' in value or '..' in Path(value).parts or Path(value).suffix.lower()!='.png':
        raise ValueError('Unsafe GPU frame path')
    path = root/value
    if not path.is_file() or path.is_symlink() or not path.resolve().is_relative_to(root.resolve()) or path.stat().st_size>MAX_PNG:
        raise ValueError('Missing or oversized GPU frame')
    if header_only:
        try:
            with Image.open(path) as image:
                check_png(image,size)
        except (OSError,Image.DecompressionBombError) as exc:
            raise ValueError('Invalid GPU PNG header') from exc
        return None
    return png(path.read_bytes(),size)


def values(value, parameters):
    if not isinstance(value,dict) or set(value)!={str(p) for p in parameters} or any(
        type(v) not in (int,float) or not math.isfinite(v) or not 0<=v<=1 for v in value.values()):
        raise ValueError('GPU values must be normalized and match declared parameter IDs')
    return value


def valid_size(size):
    return (isinstance(size,list) and len(size)==2 and
            all(type(n) is int and n>0 for n in size) and size[0]*size[1]<=16000000)


def valid_rect(rect):
    return (isinstance(rect,list) and len(rect)==4 and
            all(type(n) is int and n>=0 for n in rect[:2]) and valid_size(rect[2:]))


def contains(outer, inner):
    return (inner[0]>=outer[0] and inner[1]>=outer[1] and
            inner[0]+inner[2]<=outer[0]+outer[2] and inner[1]+inner[3]<=outer[1]+outer[3])


def permitted_rect(view, rect):
    """Only the plugin's explicitly declared runtime placement capability grants editing."""
    placement=view.get('placement')
    if placement is None:
        raise ValueError('GPU region is fixed by the plugin runtime')
    if not valid_rect(rect) or not contains(placement['bounds'],rect):
        raise ValueError('GPU rectangle exceeds declared placement bounds')
    if any(n<m for n,m in zip(rect[2:],placement['minSize'])):
        raise ValueError('GPU rectangle is smaller than its declared minimum')
    if rect[:2]!=view['rect'][:2] and not placement['move']:
        raise ValueError('Plugin runtime does not permit GPU movement')
    if rect[2:]!=view['rect'][2:] and not placement['resize']:
        raise ValueError('Plugin runtime does not permit GPU resizing')


def catalogue(root, screens, parameters):
    path = root/MANIFEST
    if not path.exists():
        return []
    if path.is_symlink() or not path.is_file() or path.stat().st_size>1024*1024:
        raise ValueError('Invalid GPU manifest')
    def unique(pairs):
        result = {}
        for key,value in pairs:
            if key in result:
                raise ValueError('Duplicate GPU manifest field')
            result[key] = value
        return result
    data = json.loads(path.read_text(encoding='utf8'),object_pairs_hook=unique)
    if not isinstance(data,dict) or set(data)!={'version','views'} or type(data['version']) is not int or data['version']!=1 or not isinstance(data['views'],list) or len(data['views'])>64:
        raise ValueError('Expected GPU manifest version 1 with up to 64 views')
    known = {r['index'] for r in parameters}
    seen = set()
    result = []
    sample_count = 0
    for view in data['views']:
        if not isinstance(view,dict) or not {'id','screen','rect','parameters','frames'} <= set(view) or set(view)-{'id','screen','rect','parameters','frames','placement','sampleSize'}:
            raise ValueError('Invalid GPU view fields')
        ident,screen,rect,params,frames = (view[k] for k in ('id','screen','rect','parameters','frames'))
        if not isinstance(ident,str) or not 1<=len(ident)<=128 or ident in seen or not isinstance(screen,str) or sum(s['name']==screen for s in screens)!=1:
            raise ValueError('GPU view ID or screen identity is invalid')
        seen.add(ident)
        if not valid_rect(rect):
            raise ValueError('Invalid GPU rectangle')
        page = next(s for s in screens if s['name']==screen)
        _,_,aw,ah = page['rect']
        if rect[0]+rect[2]>aw or rect[1]+rect[3]>ah:
            raise ValueError('GPU region exceeds native artboard')
        if 'placement' in view:
            placement=view['placement']
            if (not isinstance(placement,dict) or set(placement)!={'mode','move','resize','bounds','minSize'}
                    or placement['mode']!='runtime-manifest'
                    or type(placement['move']) is not bool or type(placement['resize']) is not bool
                    or not (placement['move'] or placement['resize'])
                    or not valid_rect(placement['bounds']) or not contains([0,0,aw,ah],placement['bounds'])
                    or not valid_size(placement['minSize'])):
                raise ValueError('Invalid GPU runtime placement capability')
            permitted_rect(view,rect)
        sample_size=view.get('sampleSize',rect[2:])
        if not valid_size(sample_size) or ('sampleSize' in view and not view.get('placement',{}).get('resize')):
            raise ValueError('Invalid GPU captured sample dimensions')
        if not isinstance(params,list) or len(params)>64 or any(type(p) is not int or p not in known for p in params) or len(set(params))!=len(params):
            raise ValueError('GPU view references unknown parameter IDs')
        if not isinstance(frames,list) or len(frames)>64:
            raise ValueError('Invalid GPU sample list')
        sample_count += len(frames)
        if sample_count>128:
            raise ValueError('GPU catalogue exceeds sample budget')
        samples = set()
        for frame in frames:
            if not isinstance(frame,dict) or set(frame)!={'values','image'}:
                raise ValueError('Invalid GPU sample')
            state = values(frame['values'],params)
            key = tuple(state[str(p)] for p in params)
            if key in samples:
                raise ValueError('Duplicate GPU sample state')
            samples.add(key)
            safe_frame(root,frame['image'],sample_size,header_only=True)
        result.append(view)
    return result


def local_render(endpoint, payload, size):
    if not isinstance(endpoint,str):
        raise ValueError('Explicit loopback renderer endpoint required')
    url = urlsplit(endpoint)
    if (url.scheme!='http' or url.hostname not in ('127.0.0.1','::1') or url.username is not None
            or url.password is not None or url.query or url.fragment or not url.port or not url.path.startswith('/')):
        raise ValueError('Use an explicit HTTP loopback IP, port and render path')
    conn = http.client.HTTPConnection(url.hostname,url.port,timeout=10)
    try:
        conn.request('POST',url.path,body=json.dumps(payload).encode(),headers={'Content-Type':'application/json','Accept':'image/png'})
        response = conn.getresponse()
        if response.status!=200 or response.getheader('Content-Type','').split(';')[0].strip().lower()!='image/png':
            raise ValueError('Local GPU renderer did not return a PNG (HTTP 200)')
        return png(response.read(MAX_PNG+1),size)
    except (OSError,http.client.HTTPException) as exc:
        raise ValueError('Local GPU renderer connection failed') from exc
    finally:
        conn.close()


def render(args):
    from skin_generic import editable_report
    root = Path(args['source'])
    report = editable_report(root)
    if report['revision']!=args['revision']:
        raise ValueError('Stale GPU document')
    view = next((v for v in report.get('gpu',[]) if v['id']==args['view'] and v['screen']==args['screen']),None)
    if view is None:
        raise ValueError('Unknown GPU view')
    _,_,w,h = view['rect']
    state = values(args['values'],view['parameters'])
    endpoint = args.get('endpoint')
    if endpoint:
        payload={'version':1,'view':view['id'],'screen':view['screen'],'width':w,'height':h,'values':state}
        if 'placement' in view:
            # The plugin explicitly opted in to receiving the actual native rectangle.
            payload['rect']=view['rect']
        raw = local_render(endpoint,payload,(w,h))
        fidelity = 'external-renderer-output'
    else:
        if not view['frames']:
            raise ValueError('No captured samples; configure a trusted local renderer')
        frame = min(view['frames'],key=lambda f:sum((state[k]-f['values'][k])**2 for k in state))
        assets = root/('resources' if report['format']=='modular' else '')
        sample_size=view.get('sampleSize',[w,h])
        raw = safe_frame(assets,frame['image'],sample_size)
        fidelity = 'external-captured-sample'
        if sample_size!=[w,h]:
            with Image.open(BytesIO(raw)) as sample:
                buf=BytesIO()
                sample.convert('RGBA').resize((w,h),Image.Resampling.LANCZOS).save(buf,format='PNG')
                raw=png(buf.getvalue(),(w,h))
            fidelity='external-scaled-captured-sample'
    if doc.revision(root)!=report['revision']:
        raise ValueError('GPU source changed during render')
    return {'revision':report['revision'],'view':view['id'],'width':w,'height':h,
            'pngBase64':base64.b64encode(raw).decode('ascii'),'fidelity':fidelity}


def import_catalogue(source, output, revision, directory):
    from skin_generic import checked_root, editable_report
    from skin_layout import copy_resources, publish
    report = editable_report(source)
    if report['revision']!=revision:
        raise ValueError('Stale GPU import source')
    root = Path(source)
    supplied = checked_root(directory)
    if not (supplied/MANIFEST).is_file():
        raise ValueError('Select a folder containing studio-gpu.json')
    views = catalogue(supplied,report['screens'],report['parameters'])
    if not views:
        raise ValueError('No GPU views to import')
    prefix = Path('resources') if report['format']=='modular' else Path()
    def generate(stage):
        copy_resources(root,stage)
        if doc.revision(stage)!=revision:
            raise ValueError('Source changed during GPU import')
        target = stage/prefix
        for view in views:
            for frame in view['frames']:
                name = frame['image']
                raw = safe_frame(supplied,name,view.get('sampleSize',view['rect'][2:]))
                dest = target/name
                if dest.exists() and dest.read_bytes()!=raw:
                    raise ValueError('GPU frame collides with existing resource')
                dest.parent.mkdir(parents=True,exist_ok=True)
                dest.write_bytes(raw)
        (target/MANIFEST).write_text(json.dumps({'version':1,'views':views},ensure_ascii=False,indent=2)+'\n',encoding='utf8')
        checked = editable_report(stage)
        if checked['gpu']!=views or doc.revision(root)!=revision:
            raise ValueError('GPU import validation failed')
    publish(output,generate,root)
    return {'output':str(output),'revision':doc.revision(output),'baseRevision':revision,'installable':False}


def edit_placement(source, output, revision, view_id, screen, rect):
    """Publish an undoable, data-only placement edit without touching native controls."""
    from skin_generic import editable_report
    from skin_layout import copy_resources, publish
    root=Path(source)
    report=editable_report(root)
    if report['revision']!=revision:
        raise ValueError('Stale GPU placement source')
    views=report['gpu']
    view=next((v for v in views if v['id']==view_id and v['screen']==screen),None)
    if view is None:
        raise ValueError('Unknown GPU view')
    permitted_rect(view,rect)
    if view['rect']==rect:
        raise ValueError('GPU rectangle is unchanged')
    # Captures are immutable; remember their original dimensions after resizing.
    if view['frames'] and rect[2:]!=view['rect'][2:]:
        view.setdefault('sampleSize',view['rect'][2:])
    view['rect']=rect
    prefix=Path('resources') if report['format']=='modular' else Path()
    def generate(stage):
        copy_resources(root,stage)
        if doc.revision(stage)!=revision:
            raise ValueError('Source changed during GPU placement edit')
        (stage/prefix/MANIFEST).write_text(json.dumps({'version':1,'views':views},ensure_ascii=False,indent=2)+'\n',encoding='utf8')
        checked=editable_report(stage)
        if checked['gpu']!=views or doc.revision(root)!=revision:
            raise ValueError('GPU placement validation failed')
    publish(output,generate,root)
    return {'output':str(output),'revision':doc.revision(output),'baseRevision':revision,'installable':False}

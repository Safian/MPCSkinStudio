# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Create native/modular screens; front dashboards require a navigation gate."""
import copy
import re
from pathlib import Path
import tempfile

from skin_json import get, read, write
from skin_layout import NATIVE, screen_paths, copy_resources, compile_layout, publish, check_complete, split
import skin_document as doc


def navigation_gate(root):
    # The plugin may own navigation; do not guess positional remaps.
    with tempfile.TemporaryDirectory() as temp:
        native_source = root
        if doc.layout_format(root, True) == 'modular':
            native_source = Path(temp)/'native'
            compile_layout(root,native_source)
        findings = doc.validator.Findings()
        page = doc.validator.load_skin_tui(native_source/NATIVE[0],findings,require_listed_definitions=False)['pageData']
        if findings.errors or any(
            (isinstance(v,str) and re.search(r'PageIndex |TabLimited/',v)) or
            (isinstance(v,dict) and v.get('actions'))
            for v in doc.validator.walk(page)):
            raise ValueError('Page restructuring is unsafe for positional handles or actions; append instead')


def create(source, output, revision, screens, validate, generic=False, front=False):
    root = Path(source)
    if doc.revision(root) != revision:
        raise ValueError('Stale document revision')
    if front and (not generic or not isinstance(screens,list) or len(screens) != 1):
        raise ValueError('Front placement supports one generic dashboard only')
    if not isinstance(screens, list) or not 1 <= len(screens) <= 8:
        raise ValueError('Expected 1–8 new screens')
    factory = {(v['tab'], v['screen'], v['index']) for v in doc.instance_factory(root, generic)['variants']}
    originals = list(doc.screen_documents(root, generic))
    if not originals:
        raise ValueError('A complete source layout is required')
    positions = {(t, s) for t, s, _ in originals}
    if front:
        navigation_gate(root)
        if sorted({t for t,_ in positions}) != list(range(max(t for t,_ in positions)+1)):
            raise ValueError('Front placement requires contiguous tab positions; append instead')
    names = {get(t, 'tabName').casefold() for _, _, t in originals}
    if generic:
        from skin_generic import editable_report
        imported = editable_report(root)
        if front and any(d['code'] in {'qlink.coverage','screen.sparse'} for d in imported['diagnostics']):
            raise ValueError('Front placement requires complete positions and Q-Link coverage')
        host = {p['index'] for p in imported['parameters']}
    else:
        host = {p['index'] for p in doc.parameters()}
    base_tab, base_screen, _ = originals[0]
    _, _, prototype, _, qsource, qprototype = doc.selected(root, base_tab, base_screen, generic)
    if generic and qsource is not None and qprototype is None:
        raise ValueError('Missing Q-Link prototype row')
    _, _, width, height = doc.project(root, base_tab, base_screen, generic)['rect']
    rules = (set(), set()) if generic else doc.owner_rules()
    allowed = doc.generic_allowed(root) if generic else None
    result = []
    report = {}

    def generate(stage):
        copy_resources(root, stage)
        if doc.revision(stage) != revision:
            raise ValueError('Source changed during staging')
        native = doc.layout_format(stage, generic) == 'native'
        if native:
            tui = read(stage / NATIVE[0])
            qdoc = read(stage / NATIVE[1]) if (stage / NATIVE[1]).is_file() else None
            if qdoc is None and generic:
                page, rows = get(tui, 'pageData'), []
            else:
                page, qmap = check_complete(tui, qdoc)
                rows = get(qmap, 'map')
            tabs = get(page, 'tabs')
        for spec in screens:
            if not isinstance(spec, dict) or set(spec) != {'name', 'tab', 'placements', 'qlinks'}:
                raise ValueError('Invalid new screen fields')
            name, tab = spec['name'], spec['tab']
            if not isinstance(name, str) or not 1 <= len(name.strip()) <= 64 or any(ord(c) < 32 for c in name) or name != name.strip() or name.casefold() in names:
                raise ValueError('Screen name must be unique and nonempty')
            latest = max(t for t, _ in positions)
            if type(tab) is not int or tab < 0 or tab > latest + 1 or (tab <= latest and not any(t == tab for t, _ in positions)):
                raise ValueError('Use an existing tab or append the next tab')
            if tab > 98:
                raise ValueError('Tab index exceeds compiler limit')
            screen = max((s for t, s in positions if t == tab), default=-1) + 1
            if screen > 7:
                raise ValueError('This tab already has eight screens')
            t, q = copy.deepcopy(prototype), copy.deepcopy(qprototype)
            doc.replace(t, 'tabName', name)
            cd = get(t, 'componentDefinition')
            doc.replace(cd, 'actions', [])
            doc.replace(t, 'qlinkBoundsData', [])
            # Preserve only the canonical list panel infrastructure, if present.
            entries = get(cd, 'componentsData')
            panel = [] if generic else [e for e in entries if get(get(e, 'componentData'), 'type') == 'nativeListPanel']
            entries[:] = []
            placements = spec['placements']
            if not isinstance(placements, list) or len(placements) > 64:
                raise ValueError('Expected at most 64 placements')
            for placement in placements:
                if not isinstance(placement, dict) or set(placement) != {'template', 'rect'}:
                    raise ValueError('Invalid placement')
                ref = placement['template']
                if not isinstance(ref, dict) or set(ref) != {'tab', 'screen', 'index'} or any(type(v) is not int for v in ref.values()) or (ref['tab'], ref['screen'], ref['index']) not in factory:
                    raise ValueError('Unknown factory variant')
                _, _, origin, _, _, _ = doc.selected(root, ref['tab'], ref['screen'], generic)
                original = get(get(origin, 'componentDefinition'), 'componentsData')[ref['index']]
                if not doc.can_clone(original, rules, allowed):
                    raise ValueError('Protected factory variant')
                entry = doc.unique_instance(original, entries)
                rect = placement['rect']
                if not isinstance(rect, list) or len(rect) != 4 or any(type(v) is not int for v in rect) or min(rect[2:]) <= 0:
                    raise ValueError('Invalid placement rectangle')
                x, y, w, h = rect
                if x < 0 or y < 0 or x + w > width or y + h > height:
                    raise ValueError('Placement exceeds the native artboard')
                doc.replace(get(entry, 'bounds'), 'bounds', ' '.join(map(str, rect)))
                entries.append(entry)
            entries.extend(panel)
            links = get(q, 'Q-Links') if q is not None else []
            for key, _ in links[:]:
                doc.replace(links, key, -1)
            assignments = spec['qlinks']
            if not isinstance(assignments, list) or len(assignments) > len(links):
                raise ValueError('Invalid Q-Link assignments')
            slots = set()
            for item in assignments:
                if not isinstance(item, dict) or set(item) != {'slot', 'parameter'}:
                    raise ValueError('Invalid Q-Link assignment')
                slot, parameter = item['slot'], item['parameter']
                if type(slot) is not int or not 1 <= slot <= len(links) or slot in slots or type(parameter) is not int or (parameter != -1 and parameter not in host):
                    raise ValueError('Invalid Q-Link assignment')
                slots.add(slot)
                doc.replace(links, f'Q-Link {slot}', parameter)
            if native:
                doc.replace(t, 'fnKeyIndex', tab)
                doc.replace(t, 'fnKeySubIndex', screen)
                if q is not None:
                    doc.replace(q, 'Tab', tab + 1)
                    doc.replace(q, 'SubTab', screen + 1)
                # Insert after the preceding positions; never reorder an
                # existing occurrence or change its function-key identity.
                ti = next((i for i, old in enumerate(tabs)
                           if (get(old, 'fnKeyIndex'), get(old, 'fnKeySubIndex')) > (tab, screen)), len(tabs))
                qi = next((i for i, old in enumerate(rows)
                           if (get(old, 'Tab'), get(old, 'SubTab')) > (tab + 1, screen + 1)), len(rows))
                tabs.insert(ti, t)
                if q is not None:
                    rows.insert(qi, q)
            else:
                paths = list(screen_paths(stage))
                if tab == latest + 1:
                    # Lexical append even for noncanonical imported filenames.
                    existing = sorted(p.name for p in stage.iterdir() if p.name.startswith('tab'))
                    folder = stage / f'tab{tab+1:02d}'
                    if existing and folder.name <= existing[-1]:
                        folder = stage / (existing[-1] + '~')
                    folder.mkdir()
                else:
                    folder = next(p.parent for ti, _, p in paths if ti == tab)
                existing = sorted(p.name for ti, _, p in paths if ti == tab)
                filename = f'screen{screen+1:02d}.json'
                if existing and filename <= existing[-1]:
                    filename = existing[-1][:-5] + '~.json'
                write(folder / filename, {'tui': t, 'qlinks': q})
            positions.add((tab, screen))
            names.add(name.casefold())
            result.append({'tab': tab, 'screen': screen, 'name': name})
        if front:
            last = result[0]['tab']
            if last != max(t for t,_,_ in originals)+1 or result[0]['screen'] != 0:
                raise ValueError('Front dashboard must start as a new tab')
            if native:
                for item in tabs:
                    old = get(item,'fnKeyIndex')
                    doc.replace(item,'fnKeyIndex',0 if old == last else old+1)
                tabs.remove(t)
                tabs.insert(0,t)
                for item in rows:
                    old = get(item,'Tab')
                    doc.replace(item,'Tab',1 if old == last+1 else old+1)
                if q is not None:
                    rows.remove(q)
                    rows.insert(0,q)
            else:
                folders = list(dict.fromkeys(p.parent for _,_,p in screen_paths(stage)))
                if len(folders) != last+1:
                    raise ValueError('Unexpected modular tab folders')
                ordered = [folders[-1],*folders[:-1]]
                with tempfile.TemporaryDirectory(dir=stage,prefix='.reindex-') as tmp:
                    stash = Path(tmp)
                    for index, folder in enumerate(ordered):
                        folder.rename(stash/f'tab{index+1:02d}')
                    for folder in stash.iterdir():
                        folder.rename(stage/folder.name)
            result[0]['tab'] = 0
        if native:
            write(stage / NATIVE[0], tui)
            if qdoc is not None:
                write(stage / NATIVE[1], qdoc)
        else:
            actual = [(ti, si, get(get(read(p), 'tui'), 'tabName')) for ti, si, p in screen_paths(stage)]
            expected = [(ti + int(front), si, get(t, 'tabName')) for ti, si, t in originals] + [(s['tab'], s['screen'], s['name']) for s in result]
            if sorted(actual) != sorted(expected):
                raise ValueError('Modular append would reindex screens')
        with tempfile.TemporaryDirectory() as temp:
            compiled = stage
            if not native:
                compiled = Path(temp) / 'native'
                compile_layout(stage, compiled)
            report.update(validate(compiled))
        if any(d['severity'] == 'error' for d in report['diagnostics']):
            raise ValueError('New screen validation failed: ' + '; '.join(d['message'] for d in report['diagnostics'] if d['severity'] == 'error')[:1500])
        if doc.revision(root) != revision:
            raise ValueError('Source changed during screen creation')
    publish(output, generate, root)
    return {'output': str(output), 'revision': doc.revision(output), 'baseRevision': revision,
            'screens': result, 'diagnostics': report['diagnostics'], 'installable': False}


def dashboard(source, output, revision, name, templates, validate, front=False):
    """Pack selected existing controls; retain dimensions and native bindings."""
    root = Path(source)
    if type(front) is not bool:
        raise ValueError('Invalid dashboard position flag')
    if doc.revision(root) != revision:
        raise ValueError('Stale dashboard source')
    if not isinstance(templates, list) or not 1 <= len(templates) <= 64:
        raise ValueError('Select 1–64 controls')
    factory = {(v['tab'],v['screen'],v['index']):v for v in doc.instance_factory(root, True)['variants']}
    first = next(doc.screen_documents(root, True))
    _, _, width, height = doc.project(root, first[0], first[1], True)['rect']
    margin = 12
    x = y = margin
    row_height = 0
    placements = []
    seen = set()
    for ref in templates:
        if not isinstance(ref, dict) or set(ref) != {'tab','screen','index'} or any(type(v) is not int for v in ref.values()):
            raise ValueError('Invalid template')
        key = (ref['tab'],ref['screen'],ref['index'])
        if key in seen or key not in factory:
            raise ValueError('Unknown or duplicate template')
        seen.add(key)
        w,h = map(int, factory[key]['rect'][2:])
        if x+w+margin > width:
            x,y,row_height = margin,y+row_height+margin,0
        if x+w+margin > width or y+h+margin > height:
            raise ValueError('Selected controls do not fit; reduce the selection')
        placements.append({'template':ref,'rect':[x,y,w,h]})
        x += w+margin
        row_height = max(h,row_height)
    tab = max(t for t,_,_ in doc.screen_documents(root, True))+1
    return create(root, output, revision, [{'name':name,'tab':tab,'placements':placements,'qlinks':[]}], validate, generic=True, front=front)


def restructure(source, output, revision, operation):
    """Reorder a foreign native layout and its Q-Link rows as one transaction."""
    from skin_generic import editable_report
    from skin_foreign_gpu import MANIFEST
    import json
    root = Path(source)
    report = editable_report(root)
    if report['revision'] != revision:
        raise ValueError('Stale screen revision')
    if any(d['code'] in {'qlink.coverage','screen.sparse'} for d in report['diagnostics']):
        raise ValueError('Page restructuring requires contiguous positions and complete Q-Link rows')
    navigation_gate(root)
    if not isinstance(operation,dict) or operation.get('op') not in {'renameScreen','removeScreen','moveScreen','moveTab','removeTab','moveInstance'}:
        raise ValueError('Unsupported page edit')
    op = operation['op']
    ti,si = operation.get('tab'),operation.get('screen')
    if type(ti) is not int or type(si) is not int or min(ti,si)<0:
        raise ValueError('Invalid source position')
    result = []
    def generate(stage):
        with tempfile.TemporaryDirectory() as tmp:
            native = Path(tmp)/'native'
            modular = report['format']=='modular'
            if modular:
                compile_layout(root,native)
            else:
                native.mkdir()
                copy_resources(root,native)
            if doc.revision(root)!=revision:
                raise ValueError('Source changed during staging')
            tui=read(native/NATIVE[0])
            qdoc=read(native/NATIVE[1]) if (native/NATIVE[1]).is_file() else None
            tabs=get(get(tui,'pageData'),'tabs')
            qrows=get(get(qdoc,'Screen Mode Q-Links'),'map') if qdoc is not None else []
            mapping={(get(q,'Tab')-1,get(q,'SubTab')-1):q for q in qrows}
            groups=[]
            for tab in sorted({get(t,'fnKeyIndex') for t in tabs}):
                groups.append([(t,mapping.get((tab,get(t,'fnKeySubIndex')))) for t in sorted(
                    (t for t in tabs if get(t,'fnKeyIndex')==tab),key=lambda t:get(t,'fnKeySubIndex'))])
            if ti>=len(groups) or si>=len(groups[ti]):
                raise ValueError('Unknown screen')
            selected=groups[ti][si]
            old_name=get(selected[0],'tabName')
            removed=[]
            if op=='renameScreen':
                name=operation.get('name')
                if not isinstance(name,str) or not 1<=len(name.strip())<=64 or name!=name.strip() or any(ord(c)<32 for c in name) or any(
                    get(t,'tabName').casefold()==name.casefold() and t is not selected[0] for group in groups for t,_ in group):
                    raise ValueError('Screen name must be unique and nonempty')
                doc.replace(selected[0],'tabName',name)
            elif op=='removeScreen':
                removed=[old_name]
                groups[ti].pop(si)
            elif op=='removeTab':
                removed=[get(t,'tabName') for t,_ in groups.pop(ti)]
            elif op=='moveTab':
                target=operation.get('targetTab')
                if type(target) is not int or not 0<=target<len(groups):
                    raise ValueError('Invalid target tab')
                groups.insert(target,groups.pop(ti))
            elif op in {'moveScreen','moveInstance'}:
                target,sub=operation.get('targetTab'),operation.get('targetScreen')
                if type(target) is not int or type(sub) is not int or not 0<=target<len(groups) or not 0<=sub<len(groups[target]):
                    raise ValueError('Invalid target screen')
                dest=groups[target][sub]
                if op=='moveScreen':
                    if target!=ti and len(groups[target])>=8:
                        raise ValueError('Target tab is full')
                    groups[ti].pop(si)
                    groups[target].insert(sub,selected)
                else:
                    if selected is dest:
                        raise ValueError('Choose another screen')
                    entries=get(get(selected[0],'componentDefinition'),'componentsData')
                    index=operation.get('index')
                    if type(index) is not int or not 0<=index<len(entries) or not doc.can_clone(entries[index],(set(),set()),doc.generic_allowed(root)):
                        raise ValueError('Protected or unknown instance')
                    dest_entries=get(get(dest[0],'componentDefinition'),'componentsData')
                    entry=entries[index]
                    if any(get(get(item,'componentData'),'name')==get(get(entry,'componentData'),'name') for item in dest_entries):
                        entry=doc.unique_instance(entry,dest_entries)
                    dest_entries.append(entry)
                    entries.pop(index)
                    selected=dest
            groups=[g for g in groups if g]
            if not groups:
                raise ValueError('Keep at least one screen')
            tabs[:]=[]
            qrows[:]=[]
            for tindex,group in enumerate(groups):
                for sindex,(t,q) in enumerate(group):
                    doc.replace(t,'fnKeyIndex',tindex)
                    doc.replace(t,'fnKeySubIndex',sindex)
                    tabs.append(t)
                    if q is not None:
                        doc.replace(q,'Tab',tindex+1)
                        doc.replace(q,'SubTab',sindex+1)
                        qrows.append(q)
                    if t is selected[0]:
                        result.append({'tab':tindex,'screen':sindex,'name':get(t,'tabName')})
            write(native/NATIVE[0],tui)
            if qdoc is not None: write(native/NATIVE[1],qdoc)
            manifest=native/MANIFEST
            if manifest.is_file():
                data=json.loads(manifest.read_text())
                data['views']=[v for v in data['views'] if v['screen'] not in removed]
                if op=='renameScreen':
                    for view in data['views']:
                        if view['screen']==old_name: view['screen']=get(selected[0],'tabName')
                manifest.write_text(json.dumps(data,indent=2)+'\n')
            editable_report(native)
            if modular:
                converted=Path(tmp)/'modular'
                split(native,converted)
                copy_resources(converted,stage)
            else:
                copy_resources(native,stage)
            if doc.revision(root)!=revision:
                raise ValueError('Source changed during page editing')
    publish(output,generate,root)
    return {'output':str(output),'revision':doc.revision(output),'screens':result,'installable':False}

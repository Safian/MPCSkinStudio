# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Plugin-independent import inspection and observed parameter inventory."""
from pathlib import Path
import tempfile
import json
import unicodedata

import skin_document as document
from skin_layout import compile_layout
from reference_archive import MAX_FILES, MAX_TOTAL
import validate_synthyboy_skin as validator
from jsonschema.validators import extend


# Draft 7 normally accepts 1.0 as an integer. SDK versions and frame counts
# are integer tokens. Keep this rule local to the generic import fallback.
_SdkValidator = extend(validator.Draft7Validator, type_checker=(
    validator.Draft7Validator.TYPE_CHECKER.redefine('integer', lambda _, value: type(value) is int)))


def _sdk_layout_valid(tui, reference):
    """Extend only the widget payloads used by SDK-generated layouts.

    Check the entire document again, including imported definitions. Never
    change the imported JSON or bypass unrelated reference schema failures.
    """
    defs = reference['definitions'].copy()
    handle = {'$ref': '#/definitions/handle'}

    def payload(version, **fields):
        properties = {'version': {'type': 'integer', 'const': version},
                      'handleName': {'allOf': [handle, {'minLength': 1}]}, **fields}
        return {'type': 'object', 'properties': properties,
                'required': list(properties), 'additionalProperties': False}

    legacy = payload(1)
    defs['dataSlider'] = {'anyOf': [defs['dataSlider'], legacy]}
    defs['dataKnob'] = {'anyOf': [
        defs['dataKnob'], legacy,
        payload(2, knobType={'const': 'FilmStrip'},
                filmStrip={'allOf': [{'$ref': '#/definitions/imagePath'}, {'minLength': 1}]},
                numFrames={'type': 'integer', 'minimum': 1}, invert={'type': 'boolean'}),
        payload(5, knobType={'enum': ['GenericLegacy', 'GenericNoLabel']},
                polarity={'enum': ['UniPolar', 'BiPolar']},
                dragOrientation=defs['dataKnobFilmStrip']['properties']['dragOrientation']),
    ]}
    return _SdkValidator({**reference, 'definitions': defs}).is_valid(tui)


def checked_root(source):
    root = Path(source)
    if root.name == 'TUI.json' and root.is_file() and not root.is_symlink():
        root = root.parent
    if root.is_symlink() or not root.is_dir():
        raise ValueError('Select a skin directory or TUI.json')
    names = set()
    total = 0
    count = 0
    for path in root.rglob('*'):
        if path.is_symlink():
            raise ValueError('Symlink in source')
        key = unicodedata.normalize('NFC', path.relative_to(root).as_posix()).casefold()
        if key in names:
            raise ValueError('Ambiguous case-folded source path')
        names.add(key)
        if len(names) > MAX_FILES:
            raise ValueError('Source entry count exceeds limit')
        if path.is_file():
            count += 1
            total += path.stat().st_size
            if total > MAX_TOTAL or count > MAX_FILES:
                raise ValueError('Source resource budget exceeded')
        elif not path.is_dir():
            raise ValueError('Unsupported source entry')
    return root


def observed_parameters(page, qrows, program):
    """Only exact parameter references, never fabricated names or ranges."""
    rows = {}
    def add(index, origin):
        if type(index) is int and index >= 0:
            row = rows.setdefault(index, {'index':index, 'name':f'Parameter {index}',
                'symbol':f'Parameter {index}', 'block':'Observed', 'metadata':None, 'occurrences':[]})
            if origin not in row['occurrences']:
                row['occurrences'].append(origin)
    def handle(value, origin):
        if isinstance(value, str):
            _, operand = validator._split_modifiers(value)
            add(document.direct_parameter(operand), origin)
    def scan(block, origin):
        for node in validator.walk(block):
            if not isinstance(node, dict):
                continue
            for key, value in node.items():
                if key == 'handleName' or key.endswith('Handle'):
                    handle(value, origin)
                elif key == 'additionalInvalidatingHandles' and isinstance(value, list):
                    for gate in value:
                        handle(gate, origin)
            mapping = node.get('handle remapping')
            if isinstance(mapping, dict) and isinstance(mapping.get('map'), list):
                for remap in mapping['map']:
                    if isinstance(remap, dict):
                        handle(remap.get('value'), origin)
    for tab in page.get('tabs', []):
        if not isinstance(tab, dict):
            continue
        origin = {'tab':tab.get('fnKeyIndex'), 'screen':tab.get('fnKeySubIndex'), 'page':tab.get('tabName')}
        definition = tab.get('componentDefinition')
        if isinstance(definition, dict):
            scan(definition.get('actions'), origin)
            for index, entry in enumerate(definition.get('componentsData', [])):
                if isinstance(entry, dict):
                    cd = entry.get('componentData', {})
                    scan(entry, {**origin,'index':index,'control':cd.get('name'),'type':cd.get('type')})
    for row in page.get('componentDefinitions', {}).get('localComponentDefinitions', []):
        if isinstance(row, dict):
            scan(row.get('value'), {'definition':row.get('key')})
    for row in qrows:
        if isinstance(row, dict) and isinstance(row.get('Q-Links'), dict):
            for slot, index in row['Q-Links'].items():
                add(index, {'tab':row.get('Tab', 0)-1, 'screen':row.get('SubTab', 0)-1, 'slot':slot})
    for slot, index in program.items():
        add(index, {'mode':'program','slot':slot})
    return sorted(rows.values(), key=lambda r:r['index'])


def inspect_native(root):
    diagnostics = []
    def issue(code, severity, path, message):
        diagnostics.append({'code':code, 'severity':severity, 'path':path, 'message':message})

    findings = validator.Findings()
    sources = {}
    tui = validator.load_skin_tui(root / 'TUI.json', findings, sources=sources,
                                  require_listed_definitions=False)
    for path, msg in findings.errors:
        issue('source.import', 'error', path, msg)
    page = tui.get('pageData') if isinstance(tui, dict) else None
    if not isinstance(page, dict) or not isinstance(page.get('tabs'), list):
        issue('source.structure', 'error', '$.pageData', 'Expected pageData with tabs')
        page = {}
    info = page.get('info')
    description = info.get('type') if isinstance(info, dict) else None
    if description not in ('CompleteDescription', 'PartialDescription'):
        issue('source.description', 'warning', '$.pageData.info', 'Unknown description type')
    screens = []
    positions = set()
    for index, tab in enumerate(page.get('tabs', [])):
        where = f'$.pageData.tabs[{index}]'
        if not isinstance(tab, dict):
            issue('screen.structure', 'error', where, 'Expected tab object')
            continue
        kind = tab.get('version')
        name, ti, si = tab.get('tabName'), tab.get('fnKeyIndex'), tab.get('fnKeySubIndex')
        if not isinstance(name, str) or not name or any(type(n) is not int or n < 0 for n in (ti, si)):
            issue('screen.position', 'error', where, 'Missing or invalid name/position')
            continue
        if (ti, si) in positions:
            issue('screen.duplicate', 'error', where, 'Duplicate native screen position')
        positions.add((ti, si))
        root_type = 'inline' if kind == 1 else 'named' if kind in (2, 3) else 'unknown'
        screens.append({'name':name,'tab':ti,'screen':si,'version':kind,'rootType':root_type,'rect':list(document.native_artboard(tab))})
        if root_type == 'inline' and not isinstance(tab.get('componentDefinition'), dict):
            issue('screen.root', 'error', where, 'Inline screen lacks its component definition')
        if root_type != 'inline':
            issue('screen.unsupported', 'warning', where, 'Named/unknown root is inspection-only')
    if not screens:
        issue('screen.empty', 'error', '$.pageData.tabs', 'No inspectable screens')
    elif positions:
        groups = sorted({t for t, _ in positions})
        if groups != list(range(len(groups))) or any(
                sorted(s for t, s in positions if t == group) != list(range(sum(t == group for t, _ in positions)))
                for group in groups):
            issue('screen.sparse', 'warning', '$.pageData.tabs', 'Sparse positions; modular compilation can reindex them')
    if description == 'PartialDescription':
        issue('source.partial', 'warning', '$.pageData.info', 'Repeated layout expansion is not verified')

    defs = page.get('componentDefinitions', {})
    rows = defs.get('localComponentDefinitions', []) if isinstance(defs, dict) else []
    keys = set()
    if not isinstance(defs, dict) or 'localComponentDefinitions' not in defs or not isinstance(rows, list):
        issue('definition.structure', 'error', '$.pageData.componentDefinitions', 'Missing definition list')
    else:
        for row in rows:
            key = row.get('key') if isinstance(row, dict) else None
            if not isinstance(key, str) or not key or key in keys:
                issue('definition.identity', 'error', '$.pageData.componentDefinitions', 'Missing or duplicate definition key')
                continue
            keys.add(key)
    for tab in page.get('tabs', []):
        if isinstance(tab, dict) and tab.get('version') in (2, 3):
            name = tab.get('componentName')
            if not isinstance(name, str) or name not in keys:
                issue('definition.missing', 'error', '$.pageData.tabs', 'Named screen root is not resolved')

    assets = set()
    for node in validator.walk(page):
        if isinstance(node, dict):
            for key in validator.IMAGE_KEYS & node.keys():
                value = node[key]
                if isinstance(value, str) and value:
                    assets.add(value)
    asset_rows = []
    for name in sorted(assets):
        path = root / name
        safe = not Path(name).is_absolute() and '\\' not in name and ':' not in name and '..' not in Path(name).parts
        present = safe and path.is_file() and not path.is_symlink()
        asset_rows.append({'path':name,'available':present})
        if not present:
            issue('asset.missing' if safe else 'asset.path', 'error', name, 'Missing or unsafe image reference')

    # Existing schema describes the currently proven subset; a mismatch is not
    # a universal SDK rejection. Report it separately from structural findings.
    schema = validator.Findings()
    reference = validator.schema_errors(validator.TUI_SCHEMA, tui, schema)
    tui_errors = len(schema.errors)
    supported_tui = not tui_errors or _sdk_layout_valid(tui, reference)
    qpath = root / 'Q-Links.json'
    q_present = qpath.is_file()
    qrows = []
    program = {}
    if q_present:
        qfind = validator.Findings()
        q = validator.load_skin_json(qpath, qfind)
        for path, msg in qfind.errors:
            issue('qlink.source', 'error', path, msg)
        validator.schema_errors(validator.QLINKS_SCHEMA, q, schema)
        if isinstance(q, dict) and isinstance(q.get("Program Mode Q-Links"),dict):
            program = q["Program Mode Q-Links"]
        qrows = q['Screen Mode Q-Links'].get('map') if isinstance(q, dict) and isinstance(q.get('Screen Mode Q-Links'), dict) else None
        if isinstance(qrows, list):
            seen = set()
            for row in qrows:
                if not isinstance(row, dict) or any(type(row.get(k)) is not int or row[k] < 1 for k in ('Tab','SubTab')):
                    issue('qlink.position', 'error', '$.Screen Mode Q-Links.map', 'Invalid Q-Link row position')
                    continue
                pos = (row['Tab']-1, row['SubTab']-1)
                if pos in seen:
                    issue('qlink.duplicate', 'error', '$.Screen Mode Q-Links.map', 'Duplicate Q-Link row')
                seen.add(pos)
            if description == 'CompleteDescription' and seen != positions:
                issue('qlink.coverage', 'warning', '$.Screen Mode Q-Links.map', 'Q-Link rows do not match all screen positions')
        else:
            issue('qlink.structure', 'error', '$.Screen Mode Q-Links.map', 'Missing Q-Link map')
    else:
        issue('qlink.missing', 'warning', 'Q-Links.json', 'No Q-Link file; Q-Link editing unavailable')
    # Q-Link validation never uses the TUI exceptions.
    supported = supported_tui and len(schema.errors) == tui_errors
    return {'adapter':'generic', 'description':description, 'screens':screens,
            'definitions':[{'id':k,'source':sources.get(k)} for k in sorted(keys)],
            'assets':asset_rows,'qlinksPresent':q_present,
            'parameters':observed_parameters(page, qrows if isinstance(qrows, list) else [], program) if supported and not any(d['severity']=='error' for d in diagnostics) else [],
            'genericSchema': 'valid' if supported else 'unverified',
            'referenceSchema':{'status':'unverified' if schema.errors else 'valid',
                               'scope':'TUI and Q-Links' if q_present else 'TUI only',
                               'diagnostics':[{'path':p,'message':m} for p,m in schema.errors]},
            'diagnostics':diagnostics,'availability':'readOnly','installable':False,
            'structure':'invalid' if any(d['severity']=='error' for d in diagnostics) else 'unverified'}


def inspect(source):
    root = checked_root(source)
    revision = document.revision(root)
    native, modular = (root / 'TUI.json').is_file(), (root / 'layout.json').is_file()
    if native == modular:
        raise ValueError('Ambiguous or absent layout')
    if native:
        result = inspect_native(root)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            compiled = Path(tmp) / 'native'
            compile_layout(root, compiled)
            result = inspect_native(compiled)
    metadata = root / ('resources' if modular else '') / CATALOGUE_FILE
    if metadata.exists():
        try:
            declared = declared_parameters(metadata)
            observed = {r['index']:r for r in result['parameters']}
            for index, row in declared.items():
                if index in observed:
                    row['occurrences'] = observed[index]['occurrences']
                observed[index] = row
            result['parameters'] = sorted(observed.values(), key=lambda r:r['index'])
        except (ValueError,OSError) as exc:
            result['diagnostics'].append({'code':'parameter.metadata','severity':'error','path':CATALOGUE_FILE,'message':str(exc)})
            result['structure'] = 'invalid'
    from skin_foreign_gpu import catalogue
    try:
        result['gpu'] = catalogue(root / ('resources' if modular else ''),result['screens'],result['parameters'])
    except (ValueError,OSError) as exc:
        result['gpu'] = []
        result['diagnostics'].append({'code':'gpu.manifest','severity':'warning','path':'studio-gpu.json','message':str(exc)})
    if document.revision(root) != revision:
        raise ValueError('Source changed during inspection')
    return {**result, 'format':'native' if native else 'modular', 'revision':revision}


def editable_report(source, allow_missing=False):
    report = inspect(source)
    errors = [d for d in report['diagnostics'] if d['severity'] == 'error' and not (allow_missing and d['code'] == 'asset.missing')]
    if (errors or report['description'] != 'CompleteDescription'
            or any(s['rootType'] != 'inline' for s in report['screens'])
            or report['genericSchema'] != 'valid'):
        raise ValueError('Generic editing requires a complete inline layout matching the supported schema; inspect read-only instead')
    return {**report, 'availability':'repairOnly' if allow_missing and report['structure']=='invalid' else 'draftOnly'}


CATALOGUE_FILE = 'studio-parameters.json'


def declared_parameters(path):
    """User-supplied metadata; not proof of plugin runtime capabilities."""
    if not path.is_file() or path.is_symlink() or path.stat().st_size > 2 * 1024 * 1024:
        raise ValueError('Missing or oversized parameter metadata')
    data = json.loads(path.read_text(encoding='utf-8'))
    if not isinstance(data, dict) or set(data) != {'parameters'} or not isinstance(data['parameters'], list) or len(data['parameters']) > 20000:
        raise ValueError('Expected a parameters list with explicit indices and names')
    result = {}
    for item in data['parameters']:
        if not isinstance(item, dict) or not {'index','name'} <= set(item) or set(item) - {'index','name','group'}:
            raise ValueError('Expected index, name and optional group')
        index, name, group = item['index'], item['name'], item.get('group','Declared')
        if type(index) is not int or index < 0 or index in result or not isinstance(name,str) or not 1 <= len(name.strip()) <= 256 or not isinstance(group,str) or not 1 <= len(group.strip()) <= 128:
            raise ValueError('Invalid or duplicate declared parameter')
        result[index] = {'index':index,'name':name,'symbol':f'Parameter {index}','block':group,
                         'metadata':{'source':CATALOGUE_FILE,'status':'userDeclared'},'occurrences':[]}
    return result


def import_catalogue(source, output, revision, metadata):
    from skin_layout import copy_resources, publish
    root = Path(source)
    report = editable_report(root)
    if report['revision'] != revision:
        raise ValueError('Stale catalogue source')
    declared = declared_parameters(Path(metadata))
    def generate(stage):
        copy_resources(root, stage)
        if document.revision(stage) != revision:
            raise ValueError('Source changed during staging')
        target = stage / ('resources' if report['format']=='modular' else '') / CATALOGUE_FILE
        target.write_text(json.dumps({'parameters':[{'index':r['index'],'name':r['name'],'group':r['block']}
                         for r in declared.values()]}, ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
        editable_report(stage)
        if document.revision(root) != revision:
            raise ValueError('Source changed during catalogue import')
    publish(output, generate, root)
    return {'output':str(output),'revision':document.revision(output),'baseRevision':revision,
            'diagnostics':report['diagnostics'],'installable':False}

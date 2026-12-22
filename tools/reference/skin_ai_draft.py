# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bounded AI proposals reuse the same revisioned editor, never raw writes."""
import math
from pathlib import Path
import shutil
import tempfile

import skin_document as document
from skin_layout import compile_layout, copy_resources, publish


FIELDS = {
    'setBounds': {'index', 'rect'}, 'setBinding': {'index', 'alias', 'parameter'},
    'setLabelText': {'index', 'text'}, 'setLabelColour': {'index', 'role'},
    'setQLink': {'slot', 'parameter'}, 'setQLinkDirection': {'direction'},
    'setPaletteRole': {'role', 'value'}, 'setPalettePreset': {'preset'},
    'insertInstance': {'template', 'rect'}, 'duplicateInstance': {'index', 'rect'},
    'removeInstance': {'index'}, 'reorderInstance': {'index', 'target'},
}
STRUCTURAL = {'insertInstance', 'duplicateInstance', 'removeInstance', 'reorderInstance'}


def pixel_rect(rect):
    if not isinstance(rect, list) or len(rect) != 4 or any(
        type(value) is not int and (type(value) is not float or not math.isfinite(value))
        for value in rect
    ):
        raise ValueError('Expected four finite numbers for an AI draft rectangle')
    pixels = [round(value) for value in rect]
    if min(pixels[2:]) <= 0:
        raise ValueError('AI draft rectangle must be at least one pixel wide and high after rounding')
    return pixels


def normalize_screen_placements(screens):
    if not isinstance(screens, list):
        return screens
    normalized = []
    for screen in screens:
        if not isinstance(screen, dict) or not isinstance(screen.get('placements'), list):
            normalized.append(screen)
            continue
        placements = [
            {**placement, 'rect': pixel_rect(placement['rect'])}
            if isinstance(placement, dict) and 'rect' in placement else placement
            for placement in screen['placements']
        ]
        normalized.append({**screen, 'placements': placements})
    return normalized


def proposal(source, output, revision, batches, validate, generic=False, preserve_functions=False):
    root = Path(source)
    if document.revision(root) != revision:
        raise ValueError('Stale AI proposal revision')
    limit = 64 if generic and preserve_functions else 8
    if not isinstance(batches, list) or not 1 <= len(batches) <= limit:
        raise ValueError(f'Expected 1–{limit} screen batches')
    variants = {(v['tab'], v['screen'], v['index']) for v in document.instance_factory(root, generic)['variants']}
    total = 0
    seen = set()
    for batch in batches:
        if not isinstance(batch, dict) or set(batch) != {'tab', 'screen', 'edits'}:
            raise ValueError('Invalid screen batch fields')
        key = (batch['tab'], batch['screen'])
        if any(type(v) is not int or v < 0 for v in key) or key in seen:
            raise ValueError('Invalid or repeated screen batch')
        seen.add(key)
        edits = batch['edits']
        if not isinstance(edits, list) or not edits:
            raise ValueError('Expected edits')
        total += len(edits)
        gpu_seen=set()
        for edit in edits:
            if not isinstance(edit, dict) or not isinstance(edit.get('op'), str):
                raise ValueError('Invalid edit')
            op = edit['op']
            if preserve_functions and op not in {'setBounds','setLabelText','setLabelColourValue','setBackgroundColour','setGpuBounds'}:
                raise ValueError('Visual refactor must preserve functional bindings and controls')
            fields = {**FIELDS, 'setLabelColourValue':{'index','colour'}, 'setBackgroundColour':{'colour'},
                      'setDirectBinding':{'index','parameter'}, 'setGpuBounds':{'view','rect'}} if generic else FIELDS
            if op not in fields or set(edit) != fields[op] | {'op'}:
                raise ValueError('Unsupported AI edit or fields')
            if op=='setGpuBounds':
                if not isinstance(edit['view'],str) or edit['view'] in gpu_seen:
                    raise ValueError('Invalid or repeated GPU edit')
                gpu_seen.add(edit['view'])
            if op in STRUCTURAL and (len(edits) != 1 or batch is not batches[-1]):
                raise ValueError('One structural edit is allowed as the final batch')
            if op == 'insertInstance':
                ref = edit['template']
                if not isinstance(ref, dict) or set(ref) != {'tab', 'screen', 'index'} or any(type(v) is not int for v in ref.values()) or (ref['tab'], ref['screen'], ref['index']) not in variants:
                    raise ValueError('Unknown factory variant')
    if total > (2048 if generic and preserve_functions else 64):
        raise ValueError('Too many AI edits')
    batches = [{**batch, 'edits': [
        {**edit, 'rect': pixel_rect(edit['rect'])} if 'rect' in edit else edit
        for edit in batch['edits']
    ]} for batch in batches]
    report = {}

    def generate(stage):
        with tempfile.TemporaryDirectory() as temp:
            current, rev = root, revision
            for i, batch in enumerate(batches):
                native_edits=[e for e in batch['edits'] if e['op']!='setGpuBounds']
                gpu_edits=[e for e in batch['edits'] if e['op']=='setGpuBounds']
                if native_edits:
                    target = Path(temp) / f'{i}-native'
                    result = document.apply_edits(current, target, rev, batch['tab'], batch['screen'], native_edits, generic=generic)
                    if current != root:
                        shutil.rmtree(current)
                    current, rev = target, result['revision']
                if gpu_edits:
                    from skin_generic import editable_report
                    from skin_foreign_gpu import edit_placement
                    page=next((s for s in editable_report(current)['screens']
                        if (s['tab'],s['screen'])==(batch['tab'],batch['screen'])),None)
                    if page is None:
                        raise ValueError('Unknown GPU screen')
                    for j,edit in enumerate(gpu_edits):
                        target=Path(temp)/f'{i}-gpu-{j}'
                        result=edit_placement(current,target,rev,edit['view'],page['name'],edit['rect'])
                        if current!=root:
                            shutil.rmtree(current)
                        current,rev=target,result['revision']
            native = current
            if document.layout_format(current, generic) == 'modular':
                native = Path(temp) / 'compiled'
                compile_layout(current, native)
            report.update(validate(native))
            if any(d['severity'] == 'error' for d in report['diagnostics']):
                raise ValueError('AI draft failed validation: ' + '; '.join(d['message'] for d in report['diagnostics'] if d['severity'] == 'error')[:1500])
            if document.revision(root) != revision:
                raise ValueError('Source changed during AI draft')
            copy_resources(current, stage)
    publish(output, generate, root)
    return {'output': str(output), 'revision': document.revision(output),
            'baseRevision': revision, 'diagnostics': report['diagnostics'], 'installable': False,
            'batches': batches}

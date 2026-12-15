# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Advisory geometric review, never a device compatibility assertion."""
import skin_document as doc
from pathlib import Path

def audit(source, expected, tab, screen, generic=False):
    root=Path(source)
    view=doc.project(root,tab,screen,generic)
    if view['revision']!=expected:
        raise ValueError('Stale audit source')
    x,y,w,h=view['rect']
    findings=[]
    def warn(code,node,message):
        findings.append({'severity':'warning','code':code,'path':node['id'],'message':message})
    def overlaps(a,b):
        return min(a[0]+a[2],b[0]+b[2])>max(a[0],b[0]) and min(a[1]+a[3],b[1]+b[3])>max(a[1],b[1])
    editable=[n for n in view['nodes'] if n.get('editable')]
    for node in editable:
        a,b,c,d=node['rect']
        if a<x or b<y or a+c>x+w or b+d>y+h:
            warn('bounds',node,f"{node['name']} extends beyond the artboard")
        if node['type'] in ('Knob','Slider','Button') and min(c,d)<24:
            warn('touch',node,f"{node['name']} has a small touch area; review on target hardware")
    # Compare only direct editable interactive primitives, not decorative layers
    # or conditionally visible alternate controls.
    controls=[n for n in editable if n['type'] in ('Knob','Slider','Button') and not n.get('previewGates')]
    # Bound quadratic diagnostics for untrusted imported layouts.
    if len(controls)>1024:
        warn('audit-limit',controls[0],'Overlap review limited to the first 1024 direct controls')
    for i,node in enumerate(controls[:1024]):
        for other in controls[i+1:1024]:
            if len(findings)>=512:
                break
            if overlaps(node['rect'],other['rect']):
                warn('overlap',node,f"{node['name']} overlaps {other['name']}")
    if generic:
        from skin_generic import editable_report
        regions=[v for v in editable_report(root).get('gpu',[]) if v['screen']==view['name']]
    else:
        from skin_gpu_preview import regions as fixtures
        regions=fixtures(view['name'])
    for node in controls[:1024]:
        for region in regions:
            if overlaps(node['rect'],region['rect']):
                warn('gpu-overlap',node,f"{node['name']} intersects GPU region {region['id']}")
    for i,region in enumerate(regions):
        for other in regions[i+1:]:
            if overlaps(region['rect'],other['rect']):
                warn('gpu-region-overlap',region,f"GPU region {region['id']} overlaps {other['id']}")
    if doc.revision(root)!=expected:
        raise ValueError('Source changed during audit')
    return {'revision':expected,'diagnostics':findings,'installable':False}

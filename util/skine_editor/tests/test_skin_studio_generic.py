# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generic import cannot inherit SynthyBoy parameter or layout assumptions."""
import base64
import copy
from io import BytesIO
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import threading
from PIL import Image
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'util/skine_editor'))
import skin_bridge as bridge
import skin_document as document
import skin_layout as layout


class GenericTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def fixture(self, version=1, description='CompleteDescription'):
        tab = {'version':version,'tabName':'Foreign control','fnKeyIndex':0,'fnKeySubIndex':0,
               'qlinkBoundsData':[]}
        definition = {'version':2,'actions':[],'backgroundData':{'version':1,
            'focussed':{'version':1,'colour':'ff000000','image':''},
            'unfocussed':{'version':1,'colour':'ff000000','image':''}},
            'ignoreMousePresses':False,'disableCoarseDataWheel':False,'componentsData':[]}
        if version == 1:
            tab['componentDefinition'] = definition
        else:
            tab.update(componentName='foreignRoot', initialSize='0 0 1280 628', scale=1)
        data = {'pageData':{'version':1,'componentDefinitions':{'version':2,'importFiles':['other.json'],
            'localComponentDefinitions':[]},'replacementStrings':[],
            'info':{'version':1,'type':description},'tabs':[tab]}}
        if description == 'PartialDescription':
            data['pageData']['info']['offset'] = 16
        (self.root/'TUI.json').write_text(json.dumps(data))
        (self.root/'other.json').write_text(json.dumps({'componentDefinitions':{'version':2,'importFiles':[],
            'localComponentDefinitions':[{'key':'foreignRoot','value':definition}]}}))
        return data

    def test_generic_missing_q_and_imports(self):
        self.fixture()
        (self.root/'defs_unused.json').write_text('{}')
        rev = document.revision(self.root)
        with patch.object(document, 'parameters', side_effect=AssertionError('Product parameter map used')), \
             patch.object(document, 'owner_rules', side_effect=AssertionError('Product ownership used')):
            result = bridge.dispatch('inspectGeneric', {'source':str(self.root/'TUI.json')})
        self.assertEqual(result['adapter'], 'generic')
        self.assertFalse(result['installable'])
        self.assertEqual(result['availability'], 'readOnly')
        self.assertFalse(result['qlinksPresent'])
        self.assertEqual(result['definitions'], [{'id':'foreignRoot','source':'other.json'}])
        self.assertEqual({d['code'] for d in result['diagnostics']}, {'qlink.missing'})
        self.assertEqual(document.revision(self.root), rev)

    def test_named_partial_and_missing_dependency(self):
        self.fixture(3, 'PartialDescription')
        result = bridge.dispatch('inspectGeneric', {'source':str(self.root)})
        self.assertEqual(result['screens'][0]['rootType'], 'named')
        self.assertEqual(result['availability'], 'readOnly')
        self.assertIn('source.partial', {d['code'] for d in result['diagnostics']})
        (self.root/'other.json').unlink()
        result = bridge.dispatch('inspectGeneric', {'source':str(self.root)})
        self.assertEqual(result['structure'], 'invalid')
        self.assertIn('definition.missing', {d['code'] for d in result['diagnostics']})

    def test_missing_asset_and_symlink(self):
        data = self.fixture()
        data['pageData']['tabs'][0]['componentDefinition']['backgroundData']['focussed']['image'] = 'missing.png'
        (self.root/'TUI.json').write_text(json.dumps(data))
        result = bridge.dispatch('inspectGeneric', {'source':str(self.root)})
        self.assertIn('asset.missing', {d['code'] for d in result['diagnostics']})
        (self.root/'link.json').symlink_to(self.root/'TUI.json')
        with self.assertRaisesRegex(ValueError, 'Symlink'):
            bridge.dispatch('inspectGeneric', {'source':str(self.root)})

    def test_factory_modular_inspection(self):
        modular = self.root/'modular'
        layout.split(ROOT/'skin', modular)
        native = bridge.dispatch('inspectGeneric', {'source':str(ROOT/'skin')})
        result = bridge.dispatch('inspectGeneric', {'source':str(modular)})
        self.assertEqual(result['screens'], native['screens'])
        self.assertEqual(result['assets'], native['assets'])
        self.assertEqual(result['referenceSchema']['status'], 'valid')
        self.assertFalse(result['installable'])
        with patch.object(document, 'parameters', side_effect=AssertionError('Product map used')), \
             patch.object(document, 'owner_rules', side_effect=AssertionError('Product ownership used')):
            projection = document.project(modular,0,0,generic=True)
            node = next(n for n in projection['nodes'] if n['editable'])
            rect = [int(v) for v in node['localRect']]
            rect[0] += 1
            edited = self.root/'edited-modular'
            document.apply_edits(modular,edited,projection['revision'],0,0,
                [{'op':'setBounds','index':node['topIndex'],'rect':rect}],generic=True)
            compiled = self.root/'compiled'
            document.export_document(edited,compiled,document.revision(edited),'native',generic=True)
            self.assertEqual((compiled/'Q-Links.json').read_bytes(),(ROOT/'skin'/'Q-Links.json').read_bytes())
            restored = document.project(compiled,0,0,generic=True)
            self.assertEqual(next(n['localRect'] for n in restored['nodes'] if n['id'] == node['id']),rect)

    def test_generic_edit_without_q_or_product_metadata(self):
        source = self.root/'foreign'
        source.mkdir()
        original = self.root
        self.root = source
        data = self.fixture()
        self.root = original
        entry = {'version':2,'componentData':{'version':1,'name':'Foreign label','type':'Label',
                 'data':{'version':1,'textStyle':{'version':1,'font':{'version':1,'name':'Roboto','style':'Regular','height':24},
                 'colour':'ffffffff','justification':'horizontallyCentred verticallyCentred','case':'Original'},
                 'type':'Text','handleName':'Data','text':'Original'}},
                 'handle remapping':{'version':1,'map':[{'key':'Data','value':'Parameter 1003'}]},
                 'bounds':{'version':1,'acceptsHWFocus':'No','showWhenDataModelInvalid':'Show','whenVisible':'Always',
                 'boundsType':'Absolute','bounds':'20 30 150 50'}}
        data['pageData']['tabs'][0]['componentDefinition']['componentsData'].append(entry)
        (source/'TUI.json').write_text(json.dumps(data))
        rev = document.revision(source)
        with patch.object(document, 'parameters', side_effect=AssertionError('Product map used')), \
             patch.object(document, 'owner_rules', side_effect=AssertionError('Product ownership used')):
            report = bridge.dispatch('inspectGeneric', {'source':str(source)})
            self.assertEqual(report['referenceSchema']['status'], 'valid', report['referenceSchema'])
            opened = bridge.dispatch('openGeneric', {'source':str(source)})
            self.assertEqual(opened['availability'], 'draftOnly')
            projection = document.project(source,0,0,generic=True)
            self.assertEqual(projection['palette'], {})
            self.assertIsNone(projection['qlinks'])
            self.assertTrue(projection['nodes'][0]['bindings'][0]['editable'])
            self.assertEqual(opened['parameters'][0]['index'],1003)
            out = self.root/'edited'
            document.apply_edits(source,out,rev,0,0,[{'op':'setBounds','index':0,'rect':[25,35,150,50]},
                {'op':'setLabelText','index':0,'text':'New text'},
                {'op':'setLabelColourValue','index':0,'colour':'ffaabbcc'},
                {'op':'setBackgroundColour','colour':'ff123456'}],generic=True)
            self.assertEqual(document.revision(source), rev)
            updated = document.project(out,0,0,generic=True)
            self.assertEqual(updated['nodes'][0]['rect'], [25,35,150,50])
            self.assertEqual(updated['nodes'][0]['data']['text'], 'New text')
            self.assertEqual(updated['nodes'][0]['data']['textStyle']['colour'], 'ffaabbcc')
            self.assertEqual(updated['background']['focussed']['colour'], 'ff123456')
            self.assertEqual(updated['nodes'][0]['bindings'][0]['value'], 'Parameter 1003')
            with self.assertRaisesRegex(ValueError,'Unknown host parameter'):
                document.apply_edits(source,self.root/'rejected',rev,0,0,[{'op':'setBinding','index':0,'alias':'Data','parameter':0}],generic=True)
            copy = self.root/'copy'
            document.export_document(out,copy,document.revision(out),'native',generic=True)
            self.assertEqual((copy/'TUI.json').read_bytes(),(out/'TUI.json').read_bytes())
            self.assertFalse((copy/'Q-Links.json').exists())
            created = self.root/'new-screen'
            result = bridge.dispatch('createScreens', {'source':str(out),'output':str(created),
                'revision':document.revision(out),'adapter':'generic','screens':[{'name':'Dashboard draft','tab':1,
                    'placements':[{'template':{'tab':0,'screen':0,'index':0},'rect':[10,10,150,50]}],'qlinks':[]}]})
            self.assertFalse(result['installable'])
            self.assertEqual(document.project(created,1,0,generic=True)['nodes'][0]['bindings'][0]['value'], 'Parameter 1003')
            self.assertFalse((created/'Q-Links.json').exists())


    def test_dashboard_rebinding_refactor_and_artwork(self):
        source = self.root/'foreign'
        source.mkdir()
        original_root = self.root
        self.root = source
        data = self.fixture()
        self.root = original_root
        entry = {'version':2,'componentData':{'version':1,'name':'Foreign label','type':'Label',
                 'data':{'version':1,'textStyle':{'version':1,'font':{'version':1,'name':'Roboto','style':'Regular','height':24},
                 'colour':'ffffffff','justification':'horizontallyCentred verticallyCentred','case':'Original'},
                 'type':'Text','handleName':'Data','text':'Original'}},
                 'handle remapping':{'version':1,'map':[{'key':'Data','value':'Parameter 1003'}]},
                 'bounds':{'version':1,'acceptsHWFocus':'No','showWhenDataModelInvalid':'Show','whenVisible':'Always',
                 'boundsType':'Absolute','bounds':'20 30 150 50'}}
        tab = data['pageData']['tabs'][0]
        tab['componentDefinition']['componentsData'].append(entry)
        tab['componentDefinition']['backgroundData']['focussed']['image'] = 'panel.png'
        second = copy.deepcopy(tab)
        second.update(tabName='Second',fnKeyIndex=1)
        e = second['componentDefinition']['componentsData'][0]
        e['handle remapping']['map'][0]['value'] = 'Parameter 2007'
        e['componentData']['data']['handleName'] = 'Parameter 2007'
        data['pageData']['tabs'].append(second)
        (source/'TUI.json').write_text(json.dumps(data))
        q = json.loads((ROOT/'skin'/'Q-Links.json').read_text())
        qrow = q['Screen Mode Q-Links']['map'][0]
        qrow['Q-Links'] = {key:1003 for key in qrow['Q-Links']}
        q['Screen Mode Q-Links']['map'] = [qrow,dict(copy.deepcopy(qrow),Tab=2)]
        q['Program Mode Q-Links'] = {key:2007 for key in q['Program Mode Q-Links']}
        (source/'Q-Links.json').write_text(json.dumps(q))
        Image.new('RGBA',(20,10),(10,20,30,123)).save(source/'panel.png')
        rev = document.revision(source)
        def call(method, **args):
            return bridge.dispatch(method,{'adapter':'generic','source':str(source),**args})
        with patch.object(document,'parameters',side_effect=AssertionError('Product map used')), \
             patch.object(document,'owner_rules',side_effect=AssertionError('Product ownership used')):
            reg = call('aiRegistry')
            self.assertEqual([r['index'] for r in reg['parameters']],[1003,2007])
            self.assertEqual(reg['gpu'],[])
            self.assertEqual(len(reg['factory']['variants']),2)
            dest = self.root/'dashboard'
            call('createDashboard',output=str(dest),revision=rev,name='Dashboard',templates=[
                {'tab':0,'screen':0,'index':0},{'tab':1,'screen':0,'index':0}])
            first = self.root/'first'
            call('createDashboard',output=str(first),revision=rev,name='First dashboard',front=True,
                 templates=[{'tab':0,'screen':0,'index':0}])
            new_report = bridge.dispatch('openGeneric',{'source':str(first)})
            self.assertEqual([(r['tab'],r['name']) for r in new_report['screens']],
                [(0,'First dashboard'),(1,'Foreign control'),(2,'Second')])
            self.assertEqual(document.project(first,1,0,True)['qlinks']['Q-Links']['Q-Link 1'],1003)
            modular = self.root/'modular-front-source'
            layout.split(source,modular)
            modular_first = self.root/'modular-first'
            bridge.dispatch('createDashboard',{'adapter':'generic','source':str(modular),'output':str(modular_first),
                'revision':document.revision(modular),'name':'First dashboard','front':True,
                'templates':[{'tab':0,'screen':0,'index':0}]})
            self.assertEqual(document.project(modular_first,0,0,True)['name'],'First dashboard')
            self.assertEqual(document.project(modular_first,1,0,True)['name'],'Foreign control')
            unsafe = self.root/'unsafe'
            document.export_document(source,unsafe,rev,'source',True)
            unsafe_data = copy.deepcopy(data)
            unsafe_data['pageData']['tabs'][0]['componentDefinition']['componentsData'][0]['handle remapping']['map'][0]['value'] = 'PageIndex 0, 0'
            (unsafe/'TUI.json').write_text(json.dumps(unsafe_data))
            with self.assertRaisesRegex(ValueError,'unsafe for positional'):
                bridge.dispatch('createDashboard',{'adapter':'generic','source':str(unsafe),'output':str(self.root/'bad-front'),
                    'revision':document.revision(unsafe),'name':'Unsafe','front':True,
                    'templates':[{'tab':0,'screen':0,'index':0}]})
            view = document.project(dest,2,0,True)
            self.assertEqual(len(view['nodes']),2)
            self.assertEqual(view['nodes'][0]['bindings'][0]['value'],'Parameter 1003')
            edited = self.root/'binding'
            call('applyEdits',output=str(edited),revision=rev,tab=0,screen=0,edits=[
                {'op':'setBinding','index':0,'alias':'Data','parameter':2007},
                {'op':'setQLink','slot':1,'parameter':2007}])
            view = document.project(edited,0,0,True)
            self.assertEqual(view['nodes'][0]['bindings'][0]['value'],'Parameter 2007')
            self.assertEqual(view['qlinks']['Q-Links']['Q-Link 1'],2007)
            direct = self.root/'direct'
            call('applyEdits',output=str(direct),revision=rev,tab=1,screen=0,edits=[
                {'op':'setDirectBinding','index':0,'parameter':1003}])
            self.assertEqual(document.project(direct,1,0,True)['nodes'][0]['handle'],'Parameter 1003')
            draft = self.root/'refactor'
            call('aiDraft',output=str(draft),revision=rev,catalogueDigest=reg['digest'],batches=[
                {'tab':0,'screen':0,'edits':[{'op':'setBounds','index':0,'rect':[30,40,150,50]}]},
                {'tab':1,'screen':0,'edits':[{'op':'setBackgroundColour','colour':'ff123456'}]}])
            self.assertEqual(document.project(draft,0,0,True)['nodes'][0]['rect'],[30,40,150,50])
            self.assertEqual(document.project(draft,1,0,True)['background']['focussed']['colour'],'ff123456')
            buf = BytesIO()
            Image.new('RGBA',(32,32),(111,222,33,255)).save(buf,format='PNG')
            replacements = [{'path':'panel.png','png':base64.b64encode(buf.getvalue()).decode()}]
            art = self.root/'artwork'
            result = call('artworkDraft',output=str(art),revision=rev,replacements=replacements)
            self.assertEqual(result['catalogueDigest'],reg['digest'])
            with Image.open(art/'panel.png') as image:
                self.assertEqual(image.size,(20,10))
                self.assertEqual(image.getpixel((0,0)),(111,222,33,123))
            self.assertEqual((art/'TUI.json').read_bytes(),(source/'TUI.json').read_bytes())
            with self.assertRaisesRegex(ValueError,'Unknown'):
                call('artworkDraft',output=str(self.root/'bad-art'),revision=rev,replacements=[dict(replacements[0],path='../bad.png')])
            self.assertFalse((self.root/'bad-art').exists())
            with self.assertRaisesRegex(ValueError,'preserve functional'):
                call('aiDraft',output=str(self.root/'bad-refactor'),revision=rev,catalogueDigest=reg['digest'],
                    preserveFunctions=True,batches=[{'tab':0,'screen':0,'edits':[{'op':'removeInstance','index':0}]}])
            metadata = self.root/'parameters.json'
            metadata.write_text(json.dumps({'parameters':[{'index':1003,'name':'Cutoff','group':'Filter'},
                {'index':3001,'name':'Hidden function','group':'Extra'}]}))
            catalogued = self.root/'catalogued'
            call('importParameterCatalogue',output=str(catalogued),revision=rev,metadata=str(metadata))
            declared = bridge.dispatch('openGeneric',{'source':str(catalogued)})['parameters']
            self.assertEqual([r['index'] for r in declared],[1003,2007,3001])
            self.assertEqual(declared[0]['name'],'Cutoff')
            self.assertEqual(declared[2]['metadata']['status'],'userDeclared')
            self.assertTrue(document.project(catalogued,0,0,True)['functionCoverage'])
            self.assertEqual(document.revision(source),rev)

    def test_whole_tui_visual_refactor(self):
        source = self.root/'whole'
        source.mkdir()
        original = self.root
        self.root = source
        data = self.fixture()
        self.root = original
        first = data['pageData']['tabs'][0]
        data['pageData']['tabs'] = [dict(copy.deepcopy(first), tabName=f'Page {i+1}', fnKeyIndex=i) for i in range(9)]
        (source/'TUI.json').write_text(json.dumps(data))
        rev = document.revision(source)
        args = {'source':str(source),'adapter':'generic'}
        with patch.object(document,'parameters',side_effect=AssertionError('Product map used')):
            ctx = bridge.dispatch('aiContext',{**args,'query':'style','full':True,'start':{'tab':0,'screen':0}})
            tail = bridge.dispatch('aiContext',{**args,'query':'style','full':True,'start':{'tab':8,'screen':0}})
            self.assertEqual(len(ctx['refactorScreens']),8)
            self.assertEqual(len(tail['refactorScreens']),1)
            self.assertEqual(ctx['digest'],tail['digest'])
            out = self.root/'whole-draft'
            bridge.dispatch('aiDraft',{**args,'output':str(out),'revision':rev,'catalogueDigest':ctx['digest'],
                'preserveFunctions':True,'batches':[{'tab':i,'screen':0,'edits':[
                    {'op':'setBackgroundColour','colour':'ff334455'}]} for i in range(9)]})
            self.assertEqual(document.project(out,8,0,True)['background']['focussed']['colour'],'ff334455')
            self.assertEqual(document.revision(source),rev)

    def test_missing_artwork_repair(self):
        source = self.root/'foreign'
        source.mkdir()
        original = self.root
        self.root = source
        data = self.fixture()
        self.root = original
        definition = data['pageData']['tabs'][0]['componentDefinition']
        definition['backgroundData']['focussed']['image'] = 'new-panel.png'
        definition['backgroundData']['unfocussed']['image'] = 'existing.png'
        Image.new('RGBA',(10,10),(1,2,3,255)).save(source/'existing.png')
        (source/'TUI.json').write_text(json.dumps(data))
        rev = document.revision(source)
        args = {'source':str(source),'adapter':'generic'}
        plan = bridge.dispatch('repairArtworkPlan',args)
        self.assertEqual(plan['revision'],rev)
        self.assertEqual(len(plan['slots']),1)
        slot = plan['slots'][0]
        self.assertTrue(slot['automatic'])
        self.assertEqual((slot['width'],slot['height']),(1280,628))
        buf = BytesIO()
        Image.new('RGBA',(20,10),(100,120,140,255)).save(buf,format='PNG')
        replacement = {'path':slot['path'],'png':base64.b64encode(buf.getvalue()).decode(),
            'width':slot['width'],'height':slot['height'],'manual':False}
        out = self.root/'repaired'
        bridge.dispatch('repairArtwork',{**args,'output':str(out),'revision':rev,'replacements':[replacement]})
        self.assertEqual(document.revision(source),rev)
        self.assertFalse((source/'new-panel.png').exists())
        self.assertEqual((out/'TUI.json').read_bytes(),(source/'TUI.json').read_bytes())
        self.assertEqual((out/'existing.png').read_bytes(),(source/'existing.png').read_bytes())
        with Image.open(out/'new-panel.png') as image:
            self.assertEqual(image.size,(1280,628))
        self.assertEqual(bridge.dispatch('openGeneric',{'source':str(out)})['availability'],'draftOnly')
        with self.assertRaises(ValueError):
            bridge.dispatch('repairArtwork',{**args,'output':str(self.root/'bad'),'revision':rev,
                'replacements':[dict(replacement,path='existing.png')]})
        self.assertFalse((self.root/'bad').exists())

    def test_modular_filmstrip_repair_requires_original(self):
        source = self.root/'foreign'
        source.mkdir()
        original = self.root
        self.root = source
        data = self.fixture()
        self.root = original
        definition = data['pageData']['tabs'][0]['componentDefinition']
        definition['componentsData'] = [{
            'version':2,'componentData':{'version':1,'name':'State strip','type':'Image',
                'data':{'version':2,'imageType':'FilmStrip','colour':'ffffffff','image':'strip.png',
                        'numFrames':3,'handleName':'Parameter 99'}},
            'handle remapping':{'version':1,'map':[]},
            'bounds':{'version':1,'acceptsHWFocus':'No','showWhenDataModelInvalid':'Show','whenVisible':'Always',
                      'boundsType':'Absolute','bounds':'20 30 40 20'}}]
        (source/'TUI.json').write_text(json.dumps(data))
        q=json.loads((ROOT/'skin'/'Q-Links.json').read_text())
        q['Screen Mode Q-Links']['map']=q['Screen Mode Q-Links']['map'][:1]
        (source/'Q-Links.json').write_text(json.dumps(q))
        modular=self.root/'modular'
        layout.split(source,modular)
        args={'source':str(modular),'adapter':'generic'}
        plan=bridge.dispatch('repairArtworkPlan',args)
        slot=plan['slots'][0]
        self.assertFalse(slot['automatic'])
        self.assertEqual(slot['usages'][0]['frames'],3)
        buf=BytesIO()
        Image.new('RGBA',(40,60),'blue').save(buf,format='PNG')
        replacement={'path':'strip.png','png':base64.b64encode(buf.getvalue()).decode(),'width':40,'height':60,'manual':True}
        out=self.root/'repaired'
        with self.assertRaises(ValueError):
            bridge.dispatch('repairArtwork',{**args,'output':str(out),'revision':plan['revision'],'replacements':[dict(replacement,manual=False)]})
        self.assertFalse(out.exists())
        bridge.dispatch('repairArtwork',{**args,'output':str(out),'revision':plan['revision'],'replacements':[replacement]})
        self.assertTrue((out/'resources'/'strip.png').is_file())
        self.assertFalse((modular/'resources'/'strip.png').exists())
        self.assertEqual(bridge.dispatch('openGeneric',{'source':str(out)})['availability'],'draftOnly')
        catalogue=bridge.dispatch('assetCatalogue',{'adapter':'generic','source':str(out)})
        self.assertEqual(catalogue['slots'][0]['frames'],3)
        frames=[]
        for colour in ('red','green','blue'):
            buf=BytesIO()
            Image.new('RGBA',(40,20),colour).save(buf,format='PNG')
            frames.append(base64.b64encode(buf.getvalue()).decode())
        strip=bridge.dispatch('assembleFilmstrip',{'adapter':'generic','source':str(out),
            'revision':catalogue['revision'],'path':'strip.png','frames':frames})
        image=Image.open(BytesIO(base64.b64decode(strip['pngBase64'])))
        self.assertEqual(image.size,(40,60))
        self.assertEqual(image.getpixel((0,40)),(0,0,255,255))

    def test_restructure_pages_and_audit(self):
        source=self.root/'foreign'
        source.mkdir()
        original=self.root
        self.root=source
        data=self.fixture()
        self.root=original
        tabs=data['pageData']['tabs']
        second=copy.deepcopy(tabs[0])
        second.update(tabName='Second',fnKeyIndex=1)
        tabs.append(second)
        (source/'TUI.json').write_text(json.dumps(data))
        rev=document.revision(source)
        def change(src,out,op):
            return bridge.dispatch('restructurePages',{'adapter':'generic','source':str(src),
                'output':str(out),'revision':document.revision(src),'operation':op})
        one=self.root/'renamed'
        change(source,one,{'op':'renameScreen','tab':1,'screen':0,'name':'Lead'})
        two=self.root/'moved'
        change(one,two,{'op':'moveTab','tab':1,'screen':0,'targetTab':0})
        report=bridge.dispatch('openGeneric',{'source':str(two)})
        self.assertEqual([s['name'] for s in report['screens']],['Lead','Foreign control'])
        three=self.root/'removed'
        change(two,three,{'op':'removeTab','tab':1,'screen':0})
        report=bridge.dispatch('openGeneric',{'source':str(three)})
        self.assertEqual(len(report['screens']),1)
        audit=bridge.dispatch('auditLayout',{'adapter':'generic','source':str(three),
            'revision':report['revision'],'tab':0,'screen':0})
        self.assertEqual(audit['diagnostics'],[])
        self.assertEqual(document.revision(source),rev)

    def test_runtime_gpu_placement_is_revisioned_and_capability_bounded(self):
        source=self.root/'source'
        source.mkdir()
        original=self.root
        self.root=source
        self.fixture()
        self.root=original
        (source/'studio-parameters.json').write_text(json.dumps({'parameters':[{'index':1234,'name':'Cutoff'}]}))
        q=json.loads((ROOT/'skin'/'Q-Links.json').read_text())
        q['Screen Mode Q-Links']['map']=q['Screen Mode Q-Links']['map'][:1]
        (source/'Q-Links.json').write_text(json.dumps(q))
        Image.new('RGBA',(40,20),'red').save(source/'frame.png')
        base={'screen':'Foreign control','rect':[10,20,40,20],'parameters':[1234],
              'frames':[{'values':{'1234':0},'image':'frame.png'}]}
        movable={**base,'id':'movable','placement':{'mode':'runtime-manifest','move':True,'resize':True,
                    'bounds':[0,0,200,200],'minSize':[20,20]}}
        fixed={**base,'id':'fixed'}
        move_only={**base,'id':'move-only','placement':{**movable['placement'],'resize':False}}
        resize_only={**base,'id':'resize-only','placement':{**movable['placement'],'move':False}}
        (source/'studio-gpu.json').write_text(json.dumps({'version':1,'views':[movable,fixed,move_only,resize_only]}))
        modular=self.root/'modular'
        layout.split(source,modular)
        for root in (source,modular):
            rev=document.revision(root)
            def args(ident,rect,output,revision=rev):
                return {'source':str(root),'output':str(output),'revision':revision,'adapter':'generic',
                        'view':ident,'screen':'Foreign control','rect':rect}
            forbidden=[('fixed',[20,20,40,20],'fixed'),
                       ('move-only',[10,20,80,40],'resizing'),
                       ('resize-only',[20,20,40,20],'movement'),
                       ('movable',[190,20,40,20],'bounds'),
                       ('movable',[10,20,10,20],'minimum')]
            for ident,rect,message in forbidden:
                bad=self.root/'bad'
                with self.assertRaisesRegex(ValueError,message):
                    bridge.dispatch('editGpuPlacement',args(ident,rect,bad))
                self.assertFalse(bad.exists())
            with self.assertRaisesRegex(ValueError,'Stale'):
                bridge.dispatch('editGpuPlacement',args('movable',[20,30,80,40],self.root/'stale','old'))
            output=self.root/('edited-'+root.name)
            bridge.dispatch('editGpuPlacement',args('movable',[20,30,80,40],output))
            info=bridge.dispatch('openGeneric',{'source':str(output)})
            self.assertEqual(info['gpu'][0]['rect'],[20,30,80,40])
            self.assertEqual(info['gpu'][0]['sampleSize'],[40,20])
            self.assertEqual(info['gpu'][1:], [fixed,move_only,resize_only])
            audit=bridge.dispatch('auditLayout',{'adapter':'generic','source':str(output),
                'revision':info['revision'],'tab':0,'screen':0})
            self.assertIn('gpu-region-overlap',{d['code'] for d in audit['diagnostics']})
            self.assertEqual(document.revision(root),rev)
            resource=Path('resources') if root==modular else Path()
            self.assertEqual((output/resource/'frame.png').read_bytes(),(root/resource/'frame.png').read_bytes())
            render={'source':str(output),'revision':info['revision'],'adapter':'generic','view':'movable',
                    'screen':'Foreign control','values':{'1234':0}}
            result=bridge.dispatch('renderGpuPreview',render)
            self.assertEqual(result['fidelity'],'external-scaled-captured-sample')
            with Image.open(BytesIO(base64.b64decode(result['pngBase64']))) as image:
                self.assertEqual(image.size,(80,40))
            with patch('skin_foreign_gpu.local_render',return_value=b'fixture') as local:
                bridge.dispatch('renderGpuPreview',{**render,'endpoint':'http://127.0.0.1:8765/render'})
                self.assertEqual(local.call_args.args[1]['rect'],[20,30,80,40])
                self.assertEqual(local.call_args.args[2],(80,40))
            exported=self.root/('exported-'+root.name)
            bridge.dispatch('exportDocument',{'source':str(output),'output':str(exported),
                'revision':info['revision'],'format':'native','adapter':'generic'})
            self.assertEqual(json.loads((exported/'studio-gpu.json').read_text())['views'][0]['rect'],[20,30,80,40])
            draft=self.root/('draft-'+root.name)
            digest=bridge.dispatch('aiRegistry',{'adapter':'generic','source':str(root)})['digest']
            proposal={'adapter':'generic','source':str(root),'revision':rev,'output':str(draft),
                      'catalogueDigest':digest,'preserveFunctions':True}
            batches=[{'tab':0,'screen':0,'edits':[{'op':'setGpuBounds','view':'fixed','rect':[20,30,80,40]}]}]
            with self.assertRaisesRegex(ValueError,'fixed'):
                bridge.dispatch('aiDraft',{**proposal,'batches':batches})
            self.assertFalse(draft.exists())
            batches[0]['edits'][0]['view']='movable'
            bridge.dispatch('aiDraft',{**proposal,'batches':batches})
            self.assertEqual(bridge.dispatch('openGeneric',{'source':str(draft)})['gpu'][0]['rect'],[20,30,80,40])
            self.assertEqual(document.revision(root),rev)

    def test_foreign_gpu_capture_and_live_adapter(self):
        source = self.root/'foreign'
        source.mkdir()
        original = self.root
        self.root = source
        self.fixture()
        self.root = original
        (source/'studio-parameters.json').write_text(json.dumps({'parameters':[{'index':1234,'name':'Cutoff'}]}))
        supplied = self.root/'gpu'
        supplied.mkdir()
        size = (40,20)
        for name,color in [('low.png','red'),('high.png','blue')]:
            Image.new('RGBA',size,color).save(supplied/name)
        manifest = {'version':1,'views':[{'id':'filter','screen':'Foreign control','rect':[10,20,*size],
            'parameters':[1234],'frames':[{'values':{'1234':0},'image':'low.png'},
                                          {'values':{'1234':1},'image':'high.png'}]}]}
        (supplied/'studio-gpu.json').write_text(json.dumps(manifest))
        rev = document.revision(source)
        out = self.root/'integrated'
        bridge.dispatch('importGpuCatalogue',{'adapter':'generic','source':str(source),'output':str(out),
            'revision':rev,'directory':str(supplied)})
        self.assertEqual(document.revision(source),rev)
        args = {'source':str(out),'revision':document.revision(out),'adapter':'generic','view':'filter',
            'screen':'Foreign control','values':{'1234':0.8}}
        with patch.object(document,'parameters',side_effect=AssertionError('Product parameter map used')):
            info = bridge.dispatch('openGeneric',{'source':str(out)})
            self.assertEqual(info['gpu'],manifest['views'])
            result = bridge.dispatch('renderGpuPreview',args)
            self.assertEqual(result['fidelity'],'external-captured-sample')
            self.assertEqual(base64.b64decode(result['pngBase64']),(supplied/'high.png').read_bytes())
            self.assertEqual(bridge.dispatch('aiRegistry',{'adapter':'generic','source':str(out)})['gpu'][0]['id'],'filter')
            received = []
            raw = (supplied/'low.png').read_bytes()
            class Handler(BaseHTTPRequestHandler):
                def do_POST(self):
                    received.append(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
                    self.send_response(200)
                    self.send_header('Content-Type','image/png')
                    self.end_headers()
                    self.wfile.write(raw)
                def log_message(self,*args):
                    pass
            server = ThreadingHTTPServer(('127.0.0.1',0),Handler)
            thread = threading.Thread(target=server.serve_forever,daemon=True)
            thread.start()
            try:
                live = bridge.dispatch('renderGpuPreview',{**args,'endpoint':f'http://127.0.0.1:{server.server_port}/render'})
                self.assertEqual(live['fidelity'],'external-renderer-output')
                self.assertEqual(received,[{'version':1,'view':'filter','screen':'Foreign control','width':40,'height':20,'values':{'1234':0.8}}])
            finally:
                server.shutdown()
                server.server_close()
                thread.join()
            with self.assertRaisesRegex(ValueError,'loopback'):
                bridge.dispatch('renderGpuPreview',{**args,'endpoint':'http://example.com:80/render'})
            with self.assertRaisesRegex(ValueError,'normalized'):
                bridge.dispatch('renderGpuPreview',{**args,'values':{'999':0.5}})
            with self.assertRaisesRegex(ValueError,'Stale'):
                bridge.dispatch('renderGpuPreview',{**args,'revision':'old'})


if __name__ == '__main__':
    unittest.main()

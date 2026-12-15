# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capability projections must come from the existing project sources."""
import json
from pathlib import Path
import sys
import unittest
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'util/skine_editor'))
import skin_bridge as bridge
import skin_document as document
import skin_layout as layout


class AiContextTests(unittest.TestCase):
    def test_registry_canonical(self):
        registry = bridge.dispatch('aiRegistry', {})
        layout = json.loads((ROOT / 'shell-mpc/overlay/overlay_layout.json').read_text())
        self.assertEqual([r['id'] for r in registry['gpu']], ['gpu:' + v['name'] for v in layout['views']])
        self.assertEqual([r['region'] for r in registry['gpu']], [v['region'] for v in layout['views']])
        self.assertTrue(all(r['placement'] == 'fixed' for r in registry['gpu']))
        self.assertEqual({r['id'] for r in registry['native']},
                         {'native:' + r['id'] for r in bridge.catalogue()})
        self.assertEqual(registry['digest'], bridge.dispatch('aiRegistry', {})['digest'])

    def test_bounded_context_and_opt_in_document(self):
        base = bridge.dispatch('aiContext', {'query': 'filter oscillator LFO envelope'})
        self.assertEqual(base['variants'], [])
        result = bridge.dispatch('aiContext', {'query': 'filter oscillator LFO envelope', 'source': str(ROOT / 'skin')})
        self.assertTrue(result['variants'])
        self.assertLessEqual(len(result['parameters']), 30)
        self.assertLessEqual(len(result['variants']), 15)
        self.assertLess(len(json.dumps(result)), 65000)
        self.assertNotIn(str(ROOT), json.dumps(result))
        self.assertTrue(any('ui/AGENTS.md' in r['source'] for r in result['sections']))

    def test_draft_native_and_modular(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            modular = root / 'modular'
            layout.split(ROOT / 'skin', modular)
            for i, source in enumerate([ROOT / 'skin', modular]):
                projection = document.project(source, 0, 0)
                revision = projection['revision']
                node = next(n for n in projection['nodes'] if n['editable'])
                rect = [int(v) for v in node['localRect']]
                rect[0] += 1
                output = root / f'draft-{i}'
                args = {'source': str(source), 'output': str(output), 'revision': revision,
                        'catalogueDigest': bridge.dispatch('aiRegistry', {'source':str(source)})['digest'],
                        'batches': [{'tab': 0, 'screen': 0, 'edits': [
                            {'op': 'setBounds', 'index': node['topIndex'], 'rect': rect}]}]}
                result = bridge.dispatch('aiDraft', args)
                self.assertFalse(result['installable'])
                self.assertNotEqual(result['revision'], revision)
                self.assertEqual(document.revision(source), revision)
                self.assertEqual(document.project(output, 0, 0)['nodes'][0]['localRect'], rect)
                self.assertEqual(document.layout_format(source), document.layout_format(output))

    def test_invalid_draft_is_not_published(self):
        source = ROOT / 'skin'
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / 'draft'
            args = {'source': str(source), 'output': str(output), 'revision': document.revision(source),
                    'catalogueDigest': bridge.dispatch('aiRegistry', {'source':str(source)})['digest'],
                    'batches': [{'tab': 0, 'screen': 0, 'edits': [{'op': 'importPalette', 'path': 'untrusted.json'}]}]}
            with self.assertRaises(ValueError):
                bridge.dispatch('aiDraft', args)
            self.assertFalse(output.exists())
            args['batches'][0]['edits'] = [{'op':'setBounds','index':0,'rect':[1,1,10,10]}]
            args['batches'][0]['tab'] = 1
            with self.assertRaises(ValueError):
                bridge.dispatch('aiDraft', args)
            self.assertFalse(output.exists())
            args['revision'] = 'stale'
            with self.assertRaisesRegex(ValueError, 'Stale'):
                bridge.dispatch('aiDraft', args)

    def test_create_screens_native_and_modular(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            modular = root / 'modular'
            layout.split(ROOT / 'skin', modular)
            for i, source in enumerate([ROOT / 'skin', modular]):
                original = bridge.inspect(source)
                variant = document.instance_factory(source)['variants'][0]
                template = {k: variant[k] for k in ('tab', 'screen', 'index')}
                target_tab = max(s['tab'] for s in original['screens']) + 1
                output = root / f'new-{i}'
                args = {'source': str(source), 'output': str(output), 'revision': original['revision'],
                        'catalogueDigest': bridge.dispatch('aiRegistry', {'source':str(source)})['digest'],
                        'screens': [{'name':'New native controls','tab':target_tab,
                                     'placements':[{'template':template,'rect':[30,40,int(variant['rect'][2]),int(variant['rect'][3])]}],
                                     'qlinks':[{'slot':1,'parameter':0}]},
                                    {'name':'Blank page','tab':target_tab,'placements':[],'qlinks':[]},
                                    {'name':'Extra Play','tab':0,'placements':[],'qlinks':[]}]}
                result = bridge.dispatch('aiNewScreens', args)
                self.assertFalse(result['installable'])
                self.assertEqual(document.revision(source), original['revision'])
                after = bridge.inspect(output)
                before_rows = {(s['tab'],s['screen'],s['name']) for s in original['screens']}
                after_rows = {(s['tab'],s['screen'],s['name']) for s in after['screens']}
                self.assertTrue(before_rows <= after_rows)
                self.assertEqual(len(after_rows) - len(before_rows), 3)
                self.assertEqual([(s['tab'],s['screen']) for s in after['screens']],
                                 sorted((s['tab'],s['screen']) for s in after['screens']))
                projection = document.project(output, target_tab, 0)
                self.assertTrue(any(n['editable'] for n in projection['nodes']))
                self.assertEqual(projection['qlinks']['Q-Links']['Q-Link 1'], 0)
                self.assertEqual(projection['qlinks']['Q-Links']['Q-Link 2'], -1)
                self.assertEqual(document.layout_format(output), document.layout_format(source))
                args['output'] = str(root / f'rejected-{i}')
                args['screens'][0]['name'] = original['screens'][0]['name']
                with self.assertRaises(ValueError):
                    bridge.dispatch('aiNewScreens', args)
                self.assertFalse(Path(args['output']).exists())
                args['screens'][0]['name'] = 'Unique'
                args['screens'][0]['placements'][0]['rect'] = [-1, 0, 20, 20]
                with self.assertRaisesRegex(ValueError, 'artboard'):
                    bridge.dispatch('aiNewScreens', args)


if __name__ == '__main__':
    unittest.main()

# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native SDK control drafts keep their bindings and Q-Link assignments."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import skin_document as document
import skin_generic as generic
import skin_kit


class GenericSdkTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / 'input'
        skin_kit.new_skin(self.source, layout=(1,))
        self.tui = self.source / 'TUI.json'
        self.qpath = self.source / 'Q-Links.json'
        self.art = self.source / 'panel.png'
        Image.new('RGBA', (24, 16), (90, 75, 120, 255)).save(self.art)
        self.data = json.loads(self.tui.read_text())
        self.page = self.data['pageData']
        self.screen = self.page['tabs'][0]['componentDefinition']
        self.entries = self.screen['componentsData']
        for index, (name, kind, rect) in enumerate((
            ('Cutoff', 'Slider', '23 45 278 107'),
            ('Resonance', 'Knob', '321 45 278 107'),
            ('Artwork', 'Image', '0 0 24 16'),
        )):
            image = kind == 'Image'
            payload = ({'version': 1, 'colour': 'ffffffff', 'image': self.art.name}
                       if image else {'version': 1, 'handleName': 'Data'})
            self.entries.append({
                'version': 2,
                'componentData': {'version': 1, 'type': kind, 'name': name, 'data': payload},
                'handle remapping': {'version': 1, 'map': [] if image else [
                    {'key': 'Data', 'value': f'Parameter {index}'}]},
                'bounds': {'version': 1, 'acceptsHWFocus': 'No', 'showWhenDataModelInvalid': 'Show',
                           'whenVisible': 'Always', 'boundsType': 'Absolute', 'bounds': rect},
            })
        self.tui.write_text(json.dumps(self.data))
        self.q = json.loads(self.qpath.read_text())
        self.slots = self.q['Screen Mode Q-Links']['map'][0]['Q-Links']
        self.slots.update({'Q-Link 1': 1, 'Q-Link 2': 0})
        self.qpath.write_text(json.dumps(self.q, indent=3) + '\n')

    def test_move_export_preserves_original_slots_and_art(self):
        report = generic.editable_report(self.source)
        self.assertEqual(report['availability'], 'draftOnly')
        self.assertFalse(report['installable'])
        self.assertEqual(report['referenceSchema']['status'], 'unverified')
        self.assertEqual([p['index'] for p in report['parameters']], [0, 1])
        edited, exported = self.root / 'edited', self.root / 'exported'
        original_q, original_art = self.qpath.read_bytes(), self.art.read_bytes()
        result = document.apply_edits(self.source, edited, report['revision'], 0, 0,
            [{'op': 'setBounds', 'index': 0, 'rect': [31, 45, 278, 107]}], generic=True)
        document.export_document(edited, exported, result['revision'], 'native', generic=True)
        self.assertEqual(document.revision(self.source), report['revision'])
        self.entries[0]['bounds']['bounds'] = '31 45 278 107'
        self.assertEqual(json.loads((exported / 'TUI.json').read_text()), self.data)
        self.assertEqual((exported / 'Q-Links.json').read_bytes(), original_q)
        self.assertEqual((exported / self.art.name).read_bytes(), original_art)
        restored = document.project(exported, 0, 0, generic=True)
        self.assertEqual(restored['nodes'][0]['localRect'], [31, 45, 278, 107])

    def test_sdk_knobs_inside_definition_and_local_visibility(self):
        knob = self.entries[1]['componentData']
        self.page['componentDefinitions']['localComponentDefinitions'].append(
            {'key': 'FilterKnob', 'value': {**self.screen, 'componentsData': [self.entries[1]]}})
        self.screen['componentsData'] = [self.entries[0]]
        self.entries[0]['bounds'].update(version=2, additionalInvalidatingHandles=[
            'IndexedEnabling/2/3/Local/3/layer'])
        for payload in (
            {'version': 2, 'knobType': 'FilmStrip', 'filmStrip': self.art.name,
             'numFrames': 1, 'invert': False, 'handleName': 'Data'},
            {'version': 5, 'knobType': 'GenericLegacy', 'polarity': 'BiPolar',
             'dragOrientation': 'Vertical', 'handleName': 'Data'},
        ):
            with self.subTest(payload=payload):
                knob['data'] = payload
                self.tui.write_text(json.dumps(self.data))
                projection = document.project(self.source, 0, 0, generic=True)
                self.assertEqual(projection['nodes'][0]['previewGates'][0]['local'], 'Local/3/layer')
                self.assertEqual([row['index'] for row in projection['functionCoverage']], [0])

    def test_unrelated_failures_stay_read_only(self):
        knob = self.entries[1]['componentData']
        for payload in ({'version': 1.0, 'handleName': 'Data'},
                        {'version': 1, 'handleName': 'Data', 'unknown': True},
                        {'version': 1, 'handleName': ''},
                        {'version': 2, 'knobType': 'FilmStrip', 'filmStrip': self.art.name,
                         'numFrames': 2.0, 'invert': False, 'handleName': 'Data'}):
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                knob['data'] = payload
                self.tui.write_text(json.dumps(self.data))
                generic.editable_report(self.source)
        knob['data'] = {'version': 1, 'handleName': 'Data'}
        self.tui.write_text(json.dumps(self.data))
        del self.slots['Q-Link 16']
        self.qpath.write_text(json.dumps(self.q))
        with self.assertRaises(ValueError):
            generic.editable_report(self.source)

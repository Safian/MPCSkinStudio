# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Native grouping must survive the schema, host visibility and detach."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import skin_document as doc
import skin_kit
import validate_synthyboy_skin as validator


class NativeGroupTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.skin = self.root / 'input'
        skin_kit.new_skin(self.skin, layout=(1,))
        path = self.skin / 'TUI.json'
        tui = json.loads(path.read_text())
        self.entries = self.controls(tui)
        for i, handle in enumerate(('H1', 'Parameter 8')):
            entry, = doc.plain(skin_kit.sdk_entries('button-toggle', [20 + i * 140, 50, 120, 56], set(), f'Button {i}'))
            entry['componentData']['data']['handleName'] = handle
            entry['handle remapping']['map'] = [{'key': 'H1', 'value': 'Parameter 4'}] if i == 0 else []
            self.entries.append(entry)
        path.write_text(json.dumps(tui))

    @staticmethod
    def controls(tui):
        return tui['pageData']['tabs'][0]['componentDefinition']['componentsData']

    def group(self, name):
        out = self.root / 'grouped'
        doc.apply_edits(self.skin, out, doc.revision(self.skin), 0, 0,
                        [{'op': 'groupToComponent', 'name': name, 'index': 0, 'indices': [0, 1]}])
        return out

    def test_group_and_detach_preserve_direct_and_mapped_bindings(self):
        grouped = self.group('FilterPair')
        data = json.loads((grouped / 'TUI.json').read_text())
        findings = validator.Findings()
        validator.schema_errors(validator.TUI_SCHEMA, data, findings)
        self.assertFalse(findings.errors, findings.errors)
        self.assertEqual(validator.find_missing_data_remaps(data['pageData']), [])
        instance, = self.controls(data)
        self.assertEqual(instance['componentData']['data'], {'version': 1, 'handleName': 'Data'})
        self.assertEqual(instance['bounds']['showWhenDataModelInvalid'], 'Show')
        self.assertEqual(instance['bounds']['bounds'], '20 50 260 56')
        self.assertEqual(instance['handle remapping']['map'], [
            {'key': 'H2', 'value': 'Parameter 4'}, {'key': 'H3', 'value': 'Parameter 8'}])
        detached = self.root / 'detached'
        doc.apply_edits(grouped, detached, doc.revision(grouped), 0, 0, [{'op': 'detachInstance', 'index': 0}])
        restored = self.controls(json.loads((detached / 'TUI.json').read_text()))
        self.assertEqual(len(restored), 2)
        for before, after in zip(self.entries, restored):
            self.assertEqual(after['componentData']['data'], before['componentData']['data'])
            self.assertEqual(after['handle remapping'], before['handle remapping'])
            self.assertEqual(after['bounds'], before['bounds'])
        self.assertEqual((detached / 'Q-Links.json').read_bytes(), (self.skin / 'Q-Links.json').read_bytes())

    def test_reserved_names_rejected_without_publishing(self):
        for name in ('Button', 'sliderWithFocus', 'PanelMarker'):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'reserved'):
                self.group(name)
            self.assertFalse((self.root / 'grouped').exists())

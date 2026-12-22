# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""MPC base elements and the UI tab's SDK insertion path."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import skin_document as doc
import skin_kit as kit
from skin_json import dumps


class SkinKitTests(unittest.TestCase):
    def test_catalogue_templates_create_native_entries(self):
        items = [item for group in kit.catalogue()["groups"] for item in group["items"]]
        self.assertTrue(items)
        for item in items:
            with self.subTest(widget=item["id"]):
                width, height = item["size"]
                entries = json.loads(dumps(kit.sdk_entries(
                    item["template"]["sdk"], [37, 61, width, height], set())))
                self.assertEqual(len(entries), item["radio"])
                for step, entry in enumerate(entries):
                    self.assertEqual(entry["componentData"]["type"], item["type"])
                    self.assertEqual(entry["bounds"]["additionalInvalidatingHandles"], [])
                    self.assertEqual(entry["bounds"]["bounds"],
                                     f"{37 + step * (width + 8)} 61 {width} {height}")
                    self.assertNotIn("$textStyle", str(entry["componentData"]["data"]))

    def test_xy_handles_and_unbound_path(self):
        for widget, aliases in (("xypad", ["X", "Y"]), ("path", [])):
            with self.subTest(widget=widget):
                entry, = json.loads(dumps(kit.sdk_entries(widget, [0, 0, 100, 100], set())))
                self.assertEqual(entry["handle remapping"]["map"],
                                 [{"key": key, "value": "Parameter 0"} for key in aliases])

    def test_invalid_rectangles(self):
        for rect in ([1, 2, 3], [True, 2, 3, 4], [1, 2, 3.0, 4], [1, 2, 0, 4], [1, 2, 3, -1]):
            with self.subTest(rect=rect), self.assertRaises(ValueError):
                kit.sdk_entries("button-radio", rect, set())

    def test_insert_radio_on_selected_subscreen(self):
        with tempfile.TemporaryDirectory() as folder:
            source, output = Path(folder) / "new", Path(folder) / "edited"
            kit.new_skin(source, layout=(1, 2))
            before = doc.revision(source)
            edit = {"op": "insertInstance", "template": {"sdk": "button-radio"},
                    "name": "Mode", "rect": [32, 54, 100, 42]}
            doc.apply_edits(source, output, before, 1, 1, [edit])
            self.assertEqual(doc.revision(source), before)
            self.assertEqual((source / "Q-Links.json").read_bytes(), (output / "Q-Links.json").read_bytes())
            tabs = json.loads((output / "TUI.json").read_text(encoding="utf-8"))["pageData"]["tabs"]
            screens = [tab["componentDefinition"]["componentsData"] for tab in tabs]
            self.assertEqual([len(screen) for screen in screens], [0, 0, 4])
            components = [entry["componentData"] for entry in screens[2]]
            self.assertEqual([c["name"] for c in components], ["Mode", "Mode 2", "Mode 3", "Mode 4"])
            self.assertEqual([c["data"]["buttonId"] for c in components], [0, 1, 2, 3])
            self.assertEqual([entry["bounds"]["bounds"] for entry in screens[2]],
                             ["32 54 100 42", "140 54 100 42", "248 54 100 42", "356 54 100 42"])

    def test_unknown_sdk_template_does_not_publish(self):
        with tempfile.TemporaryDirectory() as folder:
            source, output = Path(folder) / "new", Path(folder) / "edited"
            kit.new_skin(source)
            before = doc.revision(source)
            edit = {"op": "insertInstance", "template": {"sdk": "missing"}, "rect": [0, 0, 40, 40]}
            with self.assertRaisesRegex(ValueError, "Unknown base element"):
                doc.apply_edits(source, output, before, 0, 0, [edit])
            self.assertFalse(output.exists())
            self.assertEqual(doc.revision(source), before)

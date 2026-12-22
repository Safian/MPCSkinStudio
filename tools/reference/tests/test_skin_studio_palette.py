# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Focused palette role and draft packaging tests."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/reference"))
import skin_document as doc
import skin_palette as palette
import reference_archive


class PaletteTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_preset_import_and_export(self):
        base = palette.preset("reference")
        if "studio" in palette.presets():
            palette.apply(self.root, [{"op":"setPalettePreset", "preset":"studio"}])
            self.assertEqual(palette.load(self.root)["colors"], palette.preset("studio")["colors"])
        incoming = self.root / "incoming.json"
        changed = json.loads(json.dumps(base))
        changed["colors"]["text.caption"] = "#123456"
        changed["colors"]["custom.role"] = "#abcdef"
        incoming.write_text(json.dumps(changed), encoding="utf-8")
        palette.apply(self.root, [{"op":"importPalette","path":str(incoming)}])
        self.assertEqual(palette.load(self.root)["colors"]["custom.role"], "#abcdef")
        self.assertEqual(palette.load(self.root)["colors"]["text.caption"], "#123456")
        output = self.root / "export.json"
        palette.export(self.root, output)
        self.assertEqual(json.loads(output.read_text()), palette.load(self.root))
        with self.assertRaises(FileExistsError):
            palette.export(self.root, output)

    def test_invalid_import_and_ambiguous_preview(self):
        base = palette.preset("reference")["colors"]
        groups = {}
        for role, value in base.items():
            groups.setdefault(value.lower(), []).append(role)
        shared, roles = next((value, roles) for value, roles in groups.items() if len(roles) > 1)
        color = "#123456" if shared != "#123456" else "#abcdef"
        palette.apply(self.root, [{"op":"setPaletteRole","role":roles[0],"value":color}])
        info = palette.info(self.root)
        self.assertIn(shared[1:], info["ambiguous"])
        self.assertNotIn(shared[1:], info["mapping"])
        before = palette.path_for(self.root).read_bytes()
        invalid = self.root / "invalid.json"
        invalid.write_text('{"version":1,"colors":{}}', encoding="utf-8")
        with self.assertRaises(ValueError):
            palette.apply(self.root, [{"op":"importPalette","path":str(invalid)}])
        self.assertEqual(palette.path_for(self.root).read_bytes(), before)

    def test_draft_cannot_be_packaged_as_materialized_artwork(self):
        skin = self.root / "Plugin Skins"
        skin.mkdir()
        (skin / "colors.json").write_text("{}", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "not materialized"):
            reference_archive.files_at(self.root)


if __name__ == "__main__":
    unittest.main()

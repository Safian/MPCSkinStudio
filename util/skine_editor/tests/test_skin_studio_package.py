# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Desktop archive workflow and release staging against a factory snapshot."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "util/skine_editor"))
import skin_document as doc
import skin_layout as layout
import skin_package as package
import skin_switch as switch


class PackageTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / "source"
        self.source.mkdir()
        layout.copy_resources(ROOT / "skin", self.source)

    def test_reference_import_reexport_stage(self):
        archive = self.root / "neon.skin"
        report = package.export_archive(self.source, archive, doc.revision(self.source), "Neon", "neon")
        self.assertTrue(report["referenceCompatible"])
        self.assertFalse(report["installable"])
        inspected = package.inspect_archive(archive)
        self.assertTrue(inspected["referenceCompatible"])
        self.assertEqual(inspected["manifestVersion"] if "manifestVersion" in inspected else inspected["formatVersion"], 2)
        original_manifest, original_files = switch.read_archive(archive)
        mod = self.root / "modular"
        imported = package.import_archive(archive, mod, "modular")
        self.assertEqual(imported["format"], "modular")
        self.assertTrue((mod / "resources" / package.ORIGIN).is_file())
        self.assertEqual(doc.skin_palette.info(mod)["mapping"], {})
        clone = self.root / "copy.skin"
        package.export_archive(mod, clone, imported["revision"], "Copy", "copy")
        new_manifest, new_files = switch.read_archive(clone)
        self.assertEqual(original_manifest["uiContractSha256"], new_manifest["uiContractSha256"])
        self.assertEqual(original_files, new_files)
        native = self.root / "native"
        package.import_archive(clone, native, "native")
        self.assertEqual((native / "TUI.json").read_bytes(), original_files["Plugin Skins/TUI.json"])
        staged = self.root / "stage"
        package.stage_reference_archive(clone, staged)
        self.assertTrue((staged / "Plugin Skins" / "TUI.json").is_file())
        self.assertFalse(list(staged.rglob("*.skin")))
        self.assertEqual((staged / "colors.json").read_bytes(), original_files["colors.json"])
        bad = self.root / "broken.skin"
        bad.write_bytes(b"not a zip")
        rows = package.scan_archives(self.root)
        self.assertEqual(sum(row["integrityVerified"] for row in rows), 2)
        self.assertFalse(next(row for row in rows if row["path"] == str(bad))["integrityVerified"])

    def test_install_archive_requires_stop_and_preserves_existing(self):
        archive=self.root/'theme.skin'
        package.export_archive(self.source,archive,doc.revision(self.source),'Theme','theme')
        plugin=self.root/'plugin'
        package.stage_reference_archive(archive,plugin)
        (plugin/'Content').mkdir()
        (plugin/'colors.json').rename(plugin/'Content/colors.json')
        (plugin/'Content/sizes.json').write_bytes((ROOT/'components/sizes.json').read_bytes())
        (plugin/'VST').mkdir()
        (plugin/'Skins').mkdir()
        with self.assertRaisesRegex(ValueError,'stop MPC'):
            switch.install_archive(plugin,archive,False)
        self.assertFalse((plugin/'Skins/theme.skin').exists())
        switch.install_archive(plugin,archive,True)
        self.assertEqual((plugin/'Skins/theme.skin').read_bytes(),archive.read_bytes())
        self.assertFalse((plugin/'Skins/.switch-transaction').exists())

    def test_palette_draft_stale_and_overwrite_rejected(self):
        rev = doc.revision(self.source)
        draft = self.root / "draft"
        doc.apply_edits(self.source, draft, rev, 0, 0, [
            {"op":"setPaletteRole","role":"text.caption","value":"#123456"}])
        output = self.root / "draft.skin"
        with self.assertRaisesRegex(ValueError, "draft"):
            package.export_archive(draft, output, doc.revision(draft), "Draft", "draft")
        self.assertFalse(output.exists())
        with self.assertRaisesRegex(ValueError, "Stale"):
            package.export_archive(self.source, output, "wrong", "Draft", "draft")
        self.assertFalse(output.exists())

    def test_incompatible_layout_is_desktop_only(self):
        changed = self.root / "changed"
        doc.apply_edits(self.source, changed, doc.revision(self.source), 0, 0, [
            {"op":"setQLink", "slot":1, "parameter":0}])
        archive = self.root / "changed.skin"
        report = package.export_archive(changed, archive, doc.revision(changed), "Changed", "changed")
        self.assertFalse(report["referenceCompatible"])
        with self.assertRaises(ValueError):
            package.stage_reference_archive(archive, self.root / "rejected")
        self.assertFalse((self.root / "rejected").exists())

    def test_archive_rejects_platform_invalid_names(self):
        archive = self.root / "invalid.skin"
        with zipfile.ZipFile(archive, "w") as file:
            file.writestr("Plugin Skins/CON.png", b"")
        with self.assertRaisesRegex(ValueError, "reserved archive path"):
            switch.read_archive(archive)


if __name__ == "__main__":
    unittest.main()

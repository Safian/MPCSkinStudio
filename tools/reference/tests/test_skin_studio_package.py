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
sys.path.insert(0, str(ROOT / "tools/reference"))
import skin_document as doc
import skin_layout as layout
import skin_package as package
import skin_projects as projects
import reference_archive as switch


class PackageTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / "source"
        self.source.mkdir()
        layout.copy_resources(ROOT / "skin", self.source)

    def test_project_folder_export_preserves_original_and_siblings(self):
        plugin = self.root / "plugin"
        original = plugin / "Data/Plugin Skins"
        original.mkdir(parents=True)
        (original / "TUI.json").write_bytes(b"old")
        (plugin / "plugin.json").write_bytes(b"metadata")
        output = self.root / "export"
        result = projects.export_folder(self.source, output, plugin, "Data/Plugin Skins")
        self.assertEqual(result["kind"], "plugin")
        self.assertEqual((output / "plugin.json").read_bytes(), b"metadata")
        self.assertEqual((output / "Data/Plugin Skins/TUI.json").read_bytes(), (self.source / "TUI.json").read_bytes())
        self.assertEqual((original / "TUI.json").read_bytes(), b"old")
        plain = self.root / "plain"
        self.assertEqual(projects.export_folder(self.source, plain, original)["kind"], "skin")
        self.assertEqual((plain / "TUI.json").read_bytes(), (self.source / "TUI.json").read_bytes())

    def test_project_folder_rejects_bad_metadata_and_recursive_output(self):
        plugin = self.root / "plugin"
        (plugin / "skin").mkdir(parents=True)
        (plugin / "skin/TUI.json").write_bytes(b"old")
        other = self.root / "other"
        other.mkdir()
        (other / "TUI.json").write_bytes(b"keep")
        output = self.root / "export"
        for path in ("../other", str(other), "missing", ".", "C:/other", "skin/../other"):
            with self.subTest(path=path), self.assertRaises(ValueError):
                projects.export_folder(self.source, output, plugin, path)
            self.assertFalse(output.exists())
            self.assertEqual((other / "TUI.json").read_bytes(), b"keep")
        with self.assertRaises(ValueError):
            projects.export_folder(self.source, plugin / "export", plugin, "skin")
        self.assertFalse((plugin / "export").exists())

    def test_reference_import_reexport_stage(self):
        archive = self.root / "neon.zip"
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
        clone = self.root / "copy.zip"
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
        self.assertFalse(list(staged.rglob("*.zip")))
        self.assertEqual((staged / "colors.json").read_bytes(), original_files["colors.json"])
        bad = self.root / "broken.zip"
        bad.write_bytes(b"not a zip")
        rows = package.scan_archives(self.root)
        self.assertEqual(sum(row["integrityVerified"] for row in rows), 2)
        self.assertFalse(next(row for row in rows if row["path"] == str(bad))["integrityVerified"])

    def test_palette_draft_stale_and_overwrite_rejected(self):
        rev = doc.revision(self.source)
        draft = self.root / "draft"
        doc.apply_edits(self.source, draft, rev, 0, 0, [
            {"op":"setPaletteRole","role":"text.caption","value":"#123456"}])
        output = self.root / "draft.zip"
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
        archive = self.root / "changed.zip"
        report = package.export_archive(changed, archive, doc.revision(changed), "Changed", "changed")
        self.assertFalse(report["referenceCompatible"])
        with self.assertRaises(ValueError):
            package.stage_reference_archive(archive, self.root / "rejected")
        self.assertFalse((self.root / "rejected").exists())

    def test_archive_rejects_platform_invalid_names(self):
        archive = self.root / "invalid.zip"
        with zipfile.ZipFile(archive, "w") as file:
            file.writestr("Plugin Skins/CON.png", b"")
        with self.assertRaisesRegex(ValueError, "reserved archive path"):
            switch.read_archive(archive)


if __name__ == "__main__":
    unittest.main()

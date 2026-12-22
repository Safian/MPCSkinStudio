# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Import the portable, plugin-neutral ZIP made by the standalone editor."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import skin_kit
import skin_projects


class PortablePackageTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.store = self.root / "projects"
        skin = self.root / "original"
        skin_kit.new_skin(skin)
        self.members = {"Plugin Skins/" + p.name: p.read_bytes() for p in skin.iterdir()}
        self.manifest = {
            "format": "MPCSkinStudio", "formatVersion": 1, "installable": False,
            "name": "First setup", "id": "first-setup",
            "files": {k: hashlib.sha256(v).hexdigest() for k, v in self.members.items()},
        }

    def write_zip(self):
        target = self.root / "renamed.zip"
        with zipfile.ZipFile(target, "w") as archive:
            for name, data in self.members.items():
                archive.writestr(name, data)
            archive.writestr("studio-manifest.json", json.dumps(self.manifest))
        return target

    def test_package_title_and_files_survive_import(self):
        record = skin_projects.import_skin(self.write_zip(), self.store)
        self.assertEqual(record["name"], "First setup")
        for path, data in self.members.items():
            self.assertEqual((Path(record["path"]) / Path(path).name).read_bytes(), data)

    def test_changed_qlinks_are_refused_before_publish(self):
        self.members["Plugin Skins/Q-Links.json"] += b" "
        with self.assertRaisesRegex(ValueError, "differ from the manifest"):
            skin_projects.import_skin(self.write_zip(), self.store)
        self.assertEqual(skin_projects.list_projects(self.store), [])

    def test_undeclared_file_cannot_change_import_root(self):
        self.members["TUI.json"] = b"{}"
        with self.assertRaisesRegex(ValueError, "differ from the manifest"):
            skin_projects.import_skin(self.write_zip(), self.store)
        self.assertEqual(skin_projects.list_projects(self.store), [])

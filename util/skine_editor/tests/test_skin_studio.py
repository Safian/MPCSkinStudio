# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline integration regressions for the shared Skin Studio tools."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[3]
TOOLS = ROOT / "util/skine_editor"
sys.path.insert(0, str(TOOLS))
import skin_json as sj
import skin_layout as layout
import skin_switch as switch
import skin_bridge as bridge


class StudioTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_factory_roundtrip(self):
        source = ROOT / "skin"
        mod, out = self.root / "mod", self.root / "native"
        layout.split(source, mod)
        layout.compile_layout(mod, out)
        for name in layout.NATIVE:
            self.assertEqual(sj.dumps(sj.read(source / name)), sj.dumps(sj.read(out / name)), name)
        for path in source.rglob("*"):
            if path.is_file() and path.name not in layout.NATIVE:
                self.assertEqual(path.read_bytes(), (out / path.relative_to(source)).read_bytes())
        self.assertEqual(bridge.inspect(source)["screens"],
                         [{k: v for k, v in screen.items() if k != "source"}
                          for screen in bridge.inspect(mod)["screens"]])

    def test_lossless_numbers_duplicates(self):
        text = '{"componentData":{"data":{"version":2,"version":1,"v":1.00e-2,"n":-0}}}'
        self.assertEqual(sj.formatter.strip(text), sj.formatter.strip(sj.dumps(sj.loads(text))))
        with self.assertRaises(ValueError):
            sj.loads('{"tui":{},"tui":{}}')
        with self.assertRaises(ValueError):
            sj.loads('{"v":NaN}')

    def test_sparse(self):
        source = self.root / "mod"
        layout.split(ROOT / "skin", source)
        for folder in source.glob("tab*"):
            if folder.name not in ("tab01", "tab03"):
                shutil.rmtree(folder)
        out = self.root / "out"
        layout.compile_layout(source, out)
        screens = bridge.inspect(out)["screens"]
        self.assertEqual({s["tab"] for s in screens}, {0, 1})
        with self.assertRaises(ValueError):
            layout.compile_layout(source, out)
        with self.assertRaises(ValueError):
            layout.compile_layout(source, source / "nested")

    def test_native_passthrough(self):
        out = self.root / "out"
        layout.compile_layout(ROOT / "skin", out, "native")
        for name in layout.NATIVE:
            self.assertEqual((ROOT / "skin" / name).read_bytes(), (out / name).read_bytes())

    def test_package(self):
        root = self.root / "source"
        root.mkdir()
        shutil.copyfile(ROOT / "components/colors.json", root / "colors.json")
        archive = self.root / "theme.skin"
        args = argparse.Namespace(root=root, layout=ROOT / "skin", output=archive,
                                  id="test", name="Test", commit="test", reference=None)
        switch.pack(args)
        self.assertEqual(switch.verify(archive)["formatVersion"], 2)
        with self.assertRaises(ValueError):
            switch.pack(args)
        tampered = self.root / "bad.skin"
        with zipfile.ZipFile(archive) as old, zipfile.ZipFile(tampered, "w") as new:
            for name in old.namelist():
                new.writestr(name, b"{}" if name == "colors.json" else old.read(name))
        with self.assertRaises(ValueError):
            switch.verify(tampered)

    def test_fingerprint_preserves_order(self):
        name = "Plugin Skins/TUI.json"
        a = {name: b'{"componentData":{"data":{"version":2,"version":1}}}'}
        b = {name: b'{"componentData":{"data":{"version":1,"version":2}}}'}
        self.assertNotEqual(switch.contract(a), switch.contract(b))

    def test_protocol(self):
        result = subprocess.run([sys.executable, str(TOOLS / "skin_bridge.py")],
                                input='{"protocolVersion":99,"id":1,"method":"capabilities"}\n'
                                      '{"protocolVersion":1,"id":2,"method":"catalogue"}\n',
                                text=True, capture_output=True, check=True)
        bad, good = map(json.loads, result.stdout.splitlines())
        self.assertEqual(bad["status"], "error")
        self.assertEqual(good["status"], "ok")
        self.assertEqual(good["result"][0]["id"], "label")
        self.assertGreater(len(good["result"]), 1)

    def test_switch_transaction_and_rollback(self):
        import validate_synthyboy_skin as validator
        root = self.root / "plugin"
        for name in ("Plugin Skins", "Content", "Skins", "VST"):
            (root / name).mkdir(parents=True)
        for name in layout.NATIVE:
            (root / "Plugin Skins" / name).write_text("{}", encoding="utf-8")
        palette = {"colors": {"theme.graph.bg0": "#010203", "surface.canvas": "#010203"}}
        colors = root / "Content/colors.json"
        colors.write_text(json.dumps(palette), encoding="utf-8")
        sizes = root / "Content/sizes.json"
        sizes.write_text('{"sizes":{"list.container":"popup"}}', encoding="utf-8")
        original = colors.read_bytes()
        palette["colors"]["theme.graph.bg0"] = "#040506"
        (root / "colors.json").write_text(json.dumps(palette), encoding="utf-8")
        archive = root / "Skins/test.skin"
        switch.pack(argparse.Namespace(root=root, output=archive, id="test",
                                       name="Test", commit="test", reference=None))
        # Stub only the hardware-specific skin validator. Test the actual filesystem
        # transaction independently of whether this minimal fixture is an MPC layout.
        with patch.object(validator, "check_skin_schema", return_value=validator.Findings()):
            with patch.object(switch, "atomic_json", side_effect=OSError("simulated failure")):
                with self.assertRaises(OSError):
                    switch.switch(root, archive.name, True)
            self.assertEqual(colors.read_bytes(), original)
            self.assertFalse((root / "Skins/.switch-transaction").exists())
            self.assertEqual(switch.switch(root, archive.name, True), archive.name)
        self.assertEqual(json.loads(colors.read_text()), palette)
        self.assertEqual(sizes.read_text(), '{"sizes":{"list.container":"popup"}}')

    def test_stop_required(self):
        with self.assertRaises(ValueError):
            switch.switch(self.root, "test.skin", False)


if __name__ == "__main__":
    unittest.main()

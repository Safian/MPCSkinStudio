# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Document bridge regression coverage against the real factory skin."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "util/skine_editor"))
import skin_bridge as bridge
import skin_document as doc
import skin_layout as layout


class DocumentTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "factory"
        self.source.mkdir()
        layout.copy_resources(ROOT / "skin", self.source)

    def test_parameters(self):
        rows = doc.resolve_parameters({})
        self.assertEqual([row["index"] for row in rows], list(range(len(rows))))
        self.assertEqual(rows[0]["symbol"], "master.volume")
        self.assertEqual(rows[0]["metadata"]["unit"], "dB")
        self.assertEqual(doc.resolve_parameters({"indices": [0, 1]}), rows[:2])
        with self.assertRaises(ValueError):
            doc.resolve_parameters({"indices": [-1]})

    def test_all_screen_projections(self):
        result = bridge.inspect(self.source)
        for s in result["screens"]:
            p = doc.project(self.source, s["tab"], s["screen"])
            self.assertEqual(p["revision"], result["revision"])
            self.assertEqual(len({n["id"] for n in p["nodes"]}), len(p["nodes"]))
            self.assertTrue(p["nodes"])
        self.assertFalse(any(n["editable"] for n in doc.project(self.source, 1, 0)["nodes"]))

    def test_native_edit_and_stale_revision(self):
        p = doc.project(self.source, 0, 0)
        node = next(n for n in p["nodes"] if n["editable"])
        rect = [int(v) for v in node["rect"]]
        rect[0] += 1
        edit = {"op": "setBounds", "index": node["topIndex"], "rect": rect}
        out = self.root / "edited"
        result = doc.apply_edits(self.source, out, p["revision"], 0, 0, [edit])
        self.assertNotEqual(result["revision"], p["revision"])
        self.assertEqual(doc.project(out, 0, 0)["nodes"][0]["rect"], rect)
        self.assertEqual(doc.revision(self.source), p["revision"])
        self.assertEqual((out / "Q-Links.json").read_bytes(), (self.source / "Q-Links.json").read_bytes())
        with self.assertRaises(ValueError):
            doc.apply_edits(out, self.root / "stale", p["revision"], 0, 0, [edit])
        self.assertFalse((self.root / "stale").exists())

    def test_modular_edit_and_q_links(self):
        source = self.root / "mod"
        layout.split(self.source, source)
        p = doc.project(source, 0, 0)
        out = self.root / "changed"
        result = doc.apply_edits(source, out, p["revision"], 0, 0, [
            {"op": "setBounds", "index": 0, "rect": [63, 10, 288, 56]},
            {"op": "setQLink", "slot": 1, "parameter": 0},
        ])
        changed = doc.project(out, 0, 0)
        self.assertEqual(changed["revision"], result["revision"])
        self.assertEqual(changed["nodes"][0]["rect"], [63, 10, 288, 56])
        self.assertEqual(changed["qlinks"]["Q-Links"]["Q-Link 1"], 0)
        compiled = self.root / "compiled"
        layout.compile_layout(out, compiled)
        self.assertEqual(doc.project(compiled, 0, 0)["qlinks"]["Q-Links"]["Q-Link 1"], 0)
        # Q-Link-only changes are persisted in the same modular screen file.
        only = self.root / "q-only"
        doc.apply_edits(source, only, p["revision"], 0, 0, [{"op": "setQLink", "slot": 2, "parameter": 1}])
        self.assertEqual(doc.project(only, 0, 0)["qlinks"]["Q-Links"]["Q-Link 2"], 1)

    def test_generated_edit_rejected_atomically(self):
        rev = doc.revision(self.source)
        out = self.root / "rejected"
        with self.assertRaises(ValueError):
            doc.apply_edits(self.source, out, rev, 1, 0, [
                {"op": "setQLink", "slot": 1, "parameter": 0},
                {"op": "setBounds", "index": 0, "rect": [1, 1, 10, 10]},
            ])
        self.assertFalse(out.exists())
        self.assertEqual(doc.revision(self.source), rev)

    def test_noop_preserves_bytes(self):
        p = doc.project(self.source, 0, 0)
        result = doc.apply_edits(self.source, self.root / "copy", p["revision"], 0, 0, [
            {"op": "setBounds", "index": 0, "rect": [int(v) for v in p["nodes"][0]["rect"]]},
            {"op": "setQLink", "slot": 1, "parameter": p["qlinks"]["Q-Links"]["Q-Link 1"]},
        ])
        self.assertEqual(result["revision"], p["revision"])

    def test_export_preserves_source_and_compiles_native(self):
        modular = self.root / "mod"
        layout.split(self.source, modular)
        revision = doc.revision(modular)
        copied = self.root / "saved"
        result = doc.export_document(modular, copied, revision, "source")
        self.assertEqual(result["format"], "modular")
        self.assertEqual(result["revision"], revision)
        native = self.root / "native"
        result = doc.export_document(modular, native, revision, "native")
        self.assertEqual(result["format"], "native")
        self.assertEqual(bridge.inspect(native)["screens"],
                         bridge.inspect(self.source)["screens"])
        with self.assertRaises(ValueError):
            doc.export_document(modular, copied, revision, "source")
        with self.assertRaises(ValueError):
            doc.export_document(modular, self.root / "stale", "wrong", "source")
        self.assertFalse((self.root / "stale").exists())

    def test_structural_edits_native_and_modular(self):
        modular = self.root / "mod"
        layout.split(self.source, modular)
        for source in (self.source, modular):
            with self.subTest(source=source.name):
                p = doc.project(source, 0, 0)
                n = next(n for n in p["nodes"] if n["editable"])
                index = n["topIndex"]
                raw = [int(x) for x in n["localRect"]]
                raw[0] += 8
                clone = self.root / (source.name + "-clone")
                result = doc.apply_edits(source, clone, p["revision"], 0, 0, [
                    {"op": "duplicateInstance", "index": index, "rect": raw}])
                projected = doc.project(clone, 0, 0)
                copy = next(x for x in projected["nodes"] if x["id"] == f"root/{index+1}")
                self.assertEqual(copy["type"], n["type"])
                self.assertEqual(copy["handle"], n["handle"])
                self.assertNotEqual(copy["name"], n["name"])
                self.assertEqual(copy["localRect"], raw)
                reorder = self.root / (source.name + "-reorder")
                doc.apply_edits(clone, reorder, result["revision"], 0, 0, [
                    {"op": "reorderInstance", "index": index+1, "target": index}])
                reordered = doc.project(reorder, 0, 0)
                self.assertEqual(next(x for x in reordered["nodes"] if x["id"] == f"root/{index}")["name"], copy["name"])
                deleted = self.root / (source.name + "-removed")
                doc.apply_edits(reorder, deleted, reordered["revision"], 0, 0, [
                    {"op": "removeInstance", "index": index}])
                restored = doc.project(deleted, 0, 0)
                self.assertEqual(restored["nodes"], p["nodes"])
                self.assertEqual(doc.revision(source), p["revision"])

    def test_structural_edits_protect_protocol(self):
        p = doc.project(self.source, 0, 0)
        editable = next(n for n in p["nodes"] if n["editable"])
        locked = next(n for n in p["nodes"] if n["id"] == f"root/{n['topIndex']}" and not n["editable"])
        operations = [
            [{"op": "removeInstance", "index": locked["topIndex"]}],
            [{"op": "duplicateInstance", "index": locked["topIndex"], "rect": [0,0,10,10]}],
            [{"op": "reorderInstance", "index": editable["topIndex"], "target": locked["topIndex"]}],
            [{"op": "removeInstance", "index": editable["topIndex"]},
             {"op": "setBounds", "index": editable["topIndex"], "rect": [0,0,10,10]}],
        ]
        for batch in operations:
            out = self.root / "rejected-structural"
            with self.assertRaises(ValueError):
                doc.apply_edits(self.source, out, p["revision"], 0, 0, batch)
            self.assertFalse(out.exists())

    def test_multi_bounds_commit_is_atomic(self):
        p = doc.project(self.source, 0, 0)
        nodes = [n for n in p["nodes"] if n["editable"]][:3]
        edits = []
        for n in nodes:
            rect = [int(x) for x in n["localRect"]]
            rect[0] += 8
            edits.append({"op": "setBounds", "index": n["topIndex"], "rect": rect})
        out = self.root / "multi"
        doc.apply_edits(self.source, out, p["revision"], 0, 0, edits)
        projected = doc.project(out, 0, 0)
        for edit in edits:
            node = next(n for n in projected["nodes"] if n["id"] == f"root/{edit['index']}")
            self.assertEqual(node["localRect"], edit["rect"])
        self.assertEqual(doc.revision(self.source), p["revision"])

    def test_factory_cross_page_native_and_modular(self):
        modular = self.root / "mod"
        layout.split(self.source, modular)
        for source in (self.source, modular):
            with self.subTest(source=source.name):
                factory = doc.instance_factory(source)
                variant = next(v for v in factory["variants"] if v["tab"] != 0)
                output = self.root / (source.name + "-factory")
                req = {"op": "insertInstance", "template": {key: variant[key] for key in ("tab", "screen", "index")},
                       "rect": [20, 30, 40, 50]}
                doc.apply_edits(source, output, factory["revision"], 0, 0, [req])
                p = doc.project(output, 0, 0)
                added = next(n for n in p["nodes"] if n["type"] == variant["type"] and n["localRect"] == req["rect"])
                self.assertTrue(added["editable"])
                self.assertEqual(doc.revision(source), factory["revision"])
                with self.assertRaises(ValueError):
                    doc.apply_edits(source, self.root / (source.name + "-generated"), factory["revision"], 1, 0, [req])

    def test_inspector_binding_and_label(self):
        p = doc.project(self.source, 0, 0)
        node = next(n for n in p["nodes"] if n["editable"] and any(b["editable"] for b in n["bindings"]))
        binding = next(b for b in node["bindings"] if b["editable"])
        old = int(binding["value"].split()[-1])
        rows = doc.parameters()
        target = next(row["index"] for row in rows if row["block"] == rows[old]["block"] and row["index"] != old)
        out = self.root / "binding"
        doc.apply_edits(self.source, out, p["revision"], 0, 0, [{"op":"setBinding", "index":node["topIndex"], "alias":binding["alias"], "parameter":target}])
        changed = next(n for n in doc.project(out, 0, 0)["nodes"] if n["id"] == node["id"])
        self.assertEqual(next(b for b in changed["bindings"] if b["alias"] == binding["alias"])["value"], f"Parameter {target}")
        different = next(row["index"] for row in rows if row["block"] != rows[old]["block"])
        with self.assertRaises(ValueError):
            doc.apply_edits(self.source, self.root / "invalid", p["revision"], 0, 0,
                            [{"op":"setBinding", "index":node["topIndex"], "alias":binding["alias"], "parameter":different}])
        found = None
        rules = doc.owner_rules()
        for ti, si, tab in doc.screen_documents(self.source):
            for index, entry in enumerate(doc.get(doc.get(tab, "componentDefinition"), "componentsData")):
                cd = doc.plain(doc.get(entry, "componentData"))
                if doc.can_edit(tab, entry, rules) and cd["type"] == "Label" and cd["data"].get("type") == "Text":
                    found = ti, si, index
                    break
            if found:
                break
        self.assertIsNotNone(found)
        ti, si, index = found
        label = self.root / "label"
        doc.apply_edits(self.source, label, p["revision"], ti, si, [
            {"op":"setLabelText", "index":index, "text":"Studio Test"},
            {"op":"setLabelColour", "index":index, "role":"text.caption"}])
        n = next(n for n in doc.project(label, ti, si)["nodes"] if n["id"] == f"root/{index}")
        self.assertEqual(n["data"]["text"], "Studio Test")
        self.assertEqual(n["data"]["textStyle"]["colour"], doc.style.argb("text.caption"))

    def test_palette_and_qlink_native_modular_roundtrip(self):
        modular = self.root / "mod-palette"
        layout.split(self.source, modular)
        for source in (self.source, modular):
            with self.subTest(source=source.name):
                before = doc.project(source, 0, 0)
                output = self.root / (source.name + "-palette")
                roles = before["palette"]["roles"]
                role = next(k for k, v in roles.items() if v != "#123456")
                direction = next(d for d in before["qlinkDirections"] if d != before["qlinks"]["Bank Direction"])
                result = doc.apply_edits(source, output, before["revision"], 0, 0, [
                    {"op":"setPaletteRole", "role":role, "value":"#123456"},
                    {"op":"setQLink", "slot":1, "parameter":-1},
                    {"op":"setQLinkDirection", "direction":direction},
                ])
                after = doc.project(output, 0, 0)
                self.assertEqual(after["palette"]["roles"][role], "#123456")
                self.assertEqual(after["qlinks"]["Q-Links"]["Q-Link 1"], -1)
                self.assertEqual(after["qlinks"]["Bank Direction"], direction)
                self.assertEqual(after["nodes"], before["nodes"])
                self.assertEqual(doc.revision(source), before["revision"])
                exported = self.root / (source.name + "-colors.json")
                response = bridge.respond({"protocolVersion":1,"id":1,"method":"exportPalette",
                    "args":{"source":str(output),"output":str(exported),"revision":result["revision"]}})
                self.assertEqual(response["status"], "ok")
                self.assertEqual(json.loads(exported.read_text())["colors"][role], "#123456")
                invalid = self.root / (source.name + "-invalid")
                with self.assertRaises(ValueError):
                    doc.apply_edits(source, invalid, before["revision"], 0, 0,
                        [{"op":"setPaletteRole","role":role,"value":"invalid"}])
                self.assertFalse(invalid.exists())

    def test_preview_gate_projection(self):
        self.assertEqual(doc.preview_gate("IndexedEnabling/1/2/Parameter 22"),
                         {"parameter":22,"min":1,"max":1,"steps":2})
        self.assertEqual(doc.preview_gate("RangedEnabling/2/4/8/Parameter 7"),
                         {"parameter":7,"min":2,"max":4,"steps":8})
        self.assertIsNone(doc.preview_gate("IndexedEnabling/2/2/Parameter 22"))
        self.assertIsNone(doc.preview_gate("NonZero/Parameter 22"))
        self.assertEqual(doc.direct_parameter("Parameter 42"), 42)
        self.assertIsNone(doc.direct_parameter("ResetOnGestureEnd/Parameter 42"))

    def test_bridge_methods(self):
        for method, args in [("resolveParameters", {"indices": [0]}),
                             ("renderProjection", {"source": str(self.source), "tab": 0, "screen": 0})]:
            response = bridge.respond({"protocolVersion": 1, "id": method, "method": method, "args": args})
            self.assertEqual(response["status"], "ok")
            json.dumps(response, allow_nan=False)


if __name__ == "__main__":
    unittest.main()

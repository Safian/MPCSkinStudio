#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Render a reference-based document palette using the existing native generators."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import sys
import tempfile

from skin_json import ROOT
import skin_document as document
from skin_layout import compile_layout, copy_resources, publish
import skin_palette
import reference_archive
from components import style


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def functional_files(native):
    return {"Plugin Skins/" + p.relative_to(native).as_posix(): p.read_bytes()
            for p in native.rglob("*.json") if p.name != "colors.json"}


def protocol_picture(path):
    return any(word in path.name for word in ("marker", "sentinel", "instance_"))


def render(source, output, expected):
    """Publish native layout and companion colors.json; never alter the source."""
    source = Path(source)
    if document.revision(source) != expected:
        raise ValueError("Stale palette revision")
    palette = skin_palette.load(source)
    palette_info = skin_palette.info(source)
    mapping = palette_info["mapping"]
    reference = skin_palette.preset("reference")["colors"]
    # The reference artwork is the only reliable baseline for legacy native
    # colour literals. Do not silently tint an already converted/custom skin.
    reference_native = ROOT / "skin"

    def generate(stage):
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            native = temp / "native"
            compile_layout(source, native)
            if document.revision(source) != expected:
                raise ValueError("Document changed during palette rendering")
            embedded = native / "colors.json"
            if embedded.exists():
                embedded.unlink()
            before = functional_files(native)
            for picture in native.rglob("*.png"):
                original = reference_native / picture.relative_to(native)
                if not original.is_file() or picture.read_bytes() != original.read_bytes():
                    raise ValueError("Custom or already-themed artwork requires a separate baseline")
            protected = {p.relative_to(native): p.read_bytes() for p in native.rglob("*.png")
                         if protocol_picture(p)}
            # Use the canonical style loader against an isolated copy of its
            # input files; the actual recipes and their code are unchanged.
            isolated = temp / "style"
            (isolated / "components").mkdir(parents=True)
            shutil.copyfile(ROOT / "components/sizes.json", isolated / "components/sizes.json")
            import json
            (isolated / "components/colors.json").write_text(json.dumps(palette), encoding="utf-8")
            shutil.copytree(ROOT / "shell-mpc/overlay/fonts", isolated / "shell-mpc/overlay/fonts")
            previous_dir = style.DIRECTORY
            style.DIRECTORY = isolated / "components"
            style.set_color_variant(None)
            try:
                # Share the established JSON recolour helper, not another
                # independent colour-field traversal or component renderer.
                theme = load_module("studio_theme_builder", ROOT / "scripts/build-studio-skin.py")
                sync = load_module("studio_palette_sync", ROOT / "scripts/sync-skin-from-components.py")
                for path in native.glob("*.json"):
                    if path.name != "Q-Links.json":
                        theme.recolour_json(path, sync.FORMAT, mapping)
                generated = temp / "generated"
                generated.mkdir()
                code, out, err = sync.run(native, False, generated)
                if code:
                    raise ValueError(err or out)
                for path in native.glob("*.json"):
                    if path.name != "Q-Links.json":
                        theme.recolour_json(path, sync.FORMAT, {}, hold_colour=reference["text.icon"][1:])
                from components.native.meter import meter
                from components.native.fader import fader
                meter.write_meter_assets(native)
                for height in (style.size("mixer_strip.fader.height_source"), style.size("mixer_strip.fader.height_bus")):
                    meter.write_stereo_meter_assets(native, height)
                fader.write_fader_assets(native)
                for name, data in protected.items():
                    (native / name).write_bytes(data)
                # Legacy artwork remains unchanged; this is a generated-artwork
                # render, not a claim of pixel parity for hand-kept artwork.
                findings = document.validator.Findings()
                page = document.validator.load_skin_tui(native / "TUI.json", findings)["pageData"]
                if findings.errors:
                    raise ValueError(str(findings.errors[0]))
                _, unused = document.validator.find_unreachable(page, native)
                for name in unused:
                    if Path(name) not in protected:
                        (native / name).unlink()
                if reference_archive.contract(before) != reference_archive.contract(functional_files(native)):
                    raise ValueError("Palette rendering would change the functional UI contract")
                findings = document.validator.check_skin_schema(native)
                if findings.errors:
                    raise ValueError("Rendered layout failed validation")
                produced = {p.name for p in generated.rglob("*.png")}
                produced.update(meter.METER_ASSETS)
                produced.update(p.name for p in native.glob("mixer_meter_*.png"))
                produced.add(fader.FADER_CAP_ASSET)
                legacy = sorted(p.relative_to(native).as_posix() for p in native.rglob("*.png")
                                if p.name not in produced and not protocol_picture(p))
                skin_dir = stage / "Plugin Skins"
                skin_dir.mkdir()
                copy_resources(native, skin_dir)
                (stage / "colors.json").write_text(json.dumps(palette, indent=2) + "\n", encoding="utf-8")
                report = {"fidelity": "generated-artwork-only", "functionalContractPreserved": True,
                          "installable": False, "legacyImages": legacy,
                          "ambiguousReferenceColours": palette_info["ambiguous"],
                          "schemaWarnings": [{"message": message, "count": count, "path": location}
                                             for message, (count, location) in findings.warnings.items()]}
                (stage / "render-report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
            finally:
                style.DIRECTORY = previous_dir
                style.set_color_variant(None)
    publish(output, generate, source)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source")
    parser.add_argument("output")
    parser.add_argument("revision")
    args = parser.parse_args()
    render(args.source, args.output, args.revision)


if __name__ == "__main__":
    main()

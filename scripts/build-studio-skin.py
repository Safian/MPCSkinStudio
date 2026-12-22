#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build verified skin archives from the current reference layout and palette variants."""
import argparse
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tools/reference"))
VARIANTS = {name: name.title() for name in
            json.loads((ROOT / "components/colors.json").read_text(encoding="utf-8"))["variants"]}


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    result = importlib.util.module_from_spec(spec)
    sys.modules[name] = result
    spec.loader.exec_module(result)
    return result


def recolour_json(path, parser, mapping, *, hold_colour=None):
    # The formatter preserves duplicate version keys; touch only colour-valued fields.
    tree = parser.loads(path.read_text(), preserve_numbers=True)
    def walk(node):
        if isinstance(node, parser.Obj):
            for i, (key, value) in enumerate(node):
                if key == "peakHoldColour" and hold_colour is not None:
                    node[i] = (key, value[:2] + hold_colour)
                elif isinstance(value, str) and key.lower().endswith("colour") and re.fullmatch(r"[0-9a-fA-F]{8}", value):
                    replacement = mapping.get(value[2:].lower())
                    if replacement is not None:
                        node[i] = (key, value[:2] + replacement)
                else:
                    walk(value)
        elif isinstance(node, list):
            for item in node:
                walk(item)
    walk(tree)
    out = []
    parser.dump(tree, 0, out)
    path.write_text("".join(out) + "\n")


def recolour_legacy_artwork(path, mapping):
    """Retint unregistered, hand-kept artwork while preserving geometry and alpha."""
    from PIL import Image
    import numpy as np
    with Image.open(path) as source:
        rgba = np.array(source.convert("RGBA"))
    rgb = rgba[..., :3]
    pixels, indices = np.unique(rgb.reshape(-1, 3), axis=0, return_inverse=True)
    old = np.array([bytes.fromhex(key) for key in mapping], dtype="S3").view(np.uint8).reshape(-1, 3).astype(np.int32)
    new = np.array([bytes.fromhex(value) for value in mapping.values()], dtype="S3").view(np.uint8).reshape(-1, 3).astype(np.int32)
    # Preserve black/white glyphs and fine neutral antialiasing; colour only
    # through the reference palette, using the closest token and its residual.
    for start in range(0, len(pixels), 2048):
        block = pixels[start:start + 2048].astype(np.int32)
        nearest = np.argmin(((block[:, None, :] - old[None, :, :]) ** 2).sum(axis=2), axis=1)
        pixels[start:start + len(block)] = np.clip(block + new[nearest] - old[nearest], 0, 255)
    rgba[..., :3] = pixels[indices].reshape(rgb.shape)
    Image.fromarray(rgba, "RGBA").save(path)


def build_skin(output, variant):
    from types import SimpleNamespace
    from components import style
    import reference_archive
    import skin_package
    import skin_palette

    reference = style.color_document()["colors"].copy()
    style.set_color_variant(variant)
    palette = style.color_document()
    skin_palette.validate(palette)
    mapping = {}
    # Native tokens take precedence where the reference shares a colour across roles.
    for key in sorted(reference, key=lambda key: not key.startswith("theme.")):
        old, new = reference[key], palette["colors"][key]
        if old != new:
            mapping[old[1:]] = new[1:]
    sync = module("studio_skin_sync", ROOT / "scripts/sync-skin-from-components.py")
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / variant
        native = stage / "Plugin Skins"
        shutil.copytree(ROOT / "skin", native, ignore=shutil.ignore_patterns(".DS_Store"))
        if mapping:
            for path in native.glob("*.json"):
                if path.name != "Q-Links.json":
                    recolour_json(path, sync.FORMAT, mapping)
        generated = Path(tmp) / "generated"
        generated.mkdir()
        code, stdout, stderr = sync.run(native, False, generated)
        if code:
            raise RuntimeError(stderr or stdout)
        print(f"{variant}: {stdout.strip()}", flush=True)
        # The same generator cache checks whether anything remains unresolved,
        # including hand-placed instances that the write pass cannot repair.
        code, stdout, stderr = sync.run(native, True, generated)
        if code:
            raise RuntimeError(stderr + stdout)
        # Peak-hold ink is not yet excluded by the shared package contract.
        # Retain the reference ink instead of weakening that contract.
        if mapping:
            for path in native.glob("*.json"):
                if path.name != "Q-Links.json":
                    recolour_json(path, sync.FORMAT, {}, hold_colour=reference["text.icon"][1:])
            from components.native.meter import meter
            from components.native.fader import fader
            meter.write_meter_assets(native)
            for height in (style.size("mixer_strip.fader.height_source"), style.size("mixer_strip.fader.height_bus")):
                meter.write_stereo_meter_assets(native, height)
            fader.write_fader_assets(native)
            produced = {path.name for path in generated.rglob("*.png")}
            produce_again = set(meter.METER_ASSETS) | {path.name for path in native.glob("mixer_meter_*.png")} | {fader.FADER_CAP_ASSET}
            legacy_mapping = {value[1:]: value[1:] for value in reference.values()}
            legacy_mapping.update(mapping)
            for path in native.glob("*.png"):
                if path.name not in produced | produce_again and not any(word in path.name for word in ("marker", "sentinel", "instance_")):
                    recolour_legacy_artwork(path, legacy_mapping)
        # The hardware page detector reads these exact pixels; they are not theme art.
        for path in (ROOT / "skin").glob("*.png"):
            if any(word in path.name for word in ("marker", "sentinel", "instance_")):
                shutil.copyfile(path, native / path.name)
        import validate_synthyboy_skin as validator
        findings = validator.Findings()
        page = validator.load_skin_tui(native / "TUI.json", findings)["pageData"]
        if findings.errors:
            raise ValueError(str(findings.errors[0]))
        _, unused = validator.find_unreachable(page, native)
        for name in unused:
            (native / name).unlink()
        if unused:
            print(f"{variant}: removed {len(unused)} unreferenced staged pictures", flush=True)
        (stage / "colors.json").write_text(json.dumps(palette, indent=2) + "\n")
        mode, warnings = skin_package.checked_native(native)
        themed = reference_archive.files_at(stage)
        status = skin_package.reference_status(themed, mode)
        if not status["referenceCompatible"]:
            raise ValueError("; ".join(status["compatibilityIssues"]))
        if themed["Plugin Skins/Q-Links.json"] != (ROOT / "skin/Q-Links.json").read_bytes():
            raise ValueError("Q-Link map bytes changed")
        print(f"{variant}: schema valid, {len(warnings)} warning categories, reference compatible", flush=True)
        commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
        output.parent.mkdir(parents=True, exist_ok=True)
        reference_archive.pack(SimpleNamespace(root=stage, output=output, id=variant, name=VARIANTS[variant],
                                         commit=commit, reference=None, list_container=mode))


def build_all(output):
    from skin_layout import publish
    import reference_archive

    def generate(stage):
        # Each variant has its own process: imported recipe constants and
        # generator caches are palette-specific.
        paths = [stage / f"{name}.zip" for name in VARIANTS.values()]
        for name, path in zip(VARIANTS, paths):
            subprocess.run([sys.executable, str(Path(__file__).resolve()), str(path),
                            "--variant", name], check=True)
        manifests = [reference_archive.verify(path) for path in paths]
        if any(manifest[key] != manifests[0][key] for manifest in manifests[1:]
               for key in ("uiContractSha256", "listContainer", "sourceCommit", "paletteVersion")):
            raise ValueError("Skin archives have different reference contracts")
    publish(output, generate, ROOT / "skin")
    print(f"Verified skin archives: {output}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="archive path or a new output directory with --all")
    variants = parser.add_mutually_exclusive_group()
    variants.add_argument("--variant", choices=VARIANTS, default="studio")
    variants.add_argument("--all", action="store_true", help="publish all archives together")
    args = parser.parse_args()
    output = args.output.absolute()
    if output.exists() or output.is_symlink():
        parser.error("output already exists")
    if args.all:
        build_all(output)
    else:
        if output.suffix.lower() != ".zip":
            parser.error("output must have a .zip extension")
        build_skin(output, args.variant)


if __name__ == "__main__":
    main()

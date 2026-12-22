# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Desktop .zip import/export; a package is never active MPC state."""
import base64
import json
from pathlib import Path
from types import SimpleNamespace
import shutil
import tempfile
import re

from skin_json import ROOT
import skin_document as document
import skin_palette
import reference_archive
from skin_layout import compile_layout, split, copy_resources, publish

ORIGIN = skin_palette.PACKAGE_ORIGIN


def native_files(native):
    return {"Plugin Skins/" + p.relative_to(native).as_posix(): p.read_bytes()
            for p in native.rglob("*") if p.is_file() and p.name not in ("colors.json", ORIGIN)}


def reference_status(files, mode):
    """The same reference identity required by the MPC build's archive gate."""
    reference = native_files(ROOT / "skin")
    sizes = json.loads((ROOT / "components/sizes.json").read_text(encoding="utf-8"))
    errors = []
    if reference_archive.contract(reference) != reference_archive.contract(files):
        errors.append("Functional UI contract differs from reference")
    if mode != sizes["sizes"]["list.container"]:
        errors.append("List container differs from reference")
    for name, data in reference.items():
        if name.endswith(".png") and any(word in Path(name).name for word in ("marker", "sentinel", "instance_")):
            if files.get(name) != data:
                errors.append("Protocol picture differs: " + name)
    return {"referenceCompatible": not errors, "compatibilityIssues": errors}


def checked_native(native, draft=False):
    """Validate a native layout; a draft keeps going and reports every error as a warning (not installable on a device)."""
    findings = document.validator.check_skin_schema(native)
    drafted = []
    if findings.errors:
        if not draft:
            raise ValueError("Skin validation failed: " + "; ".join(f"{p}: {m}" for p, m in findings.errors[:3]))
        drafted += [{"severity": "draft-error", "path": path, "message": message, "count": 1} for path, message in findings.errors]
    imported = document.validator.Findings()
    page = document.validator.load_skin_tui(native / "TUI.json", imported)["pageData"]
    if imported.errors:
        if not draft:
            raise ValueError(str(imported.errors[0]))
        drafted += [{"severity": "draft-error", "path": "$", "message": str(error), "count": 1} for error in imported.errors]
    mode = document.validator.skin_list_container(page["componentDefinitions"]["localComponentDefinitions"])
    if mode is None:
        raise ValueError("Unknown native list container")
    return mode, drafted + [{"severity":"warning", "path":path, "message":message, "count":count}
                  for message,(count,path) in findings.warnings.items()]


def write_verified(files, root):
    """Only accept the already verified archive member mapping."""
    for name, data in files.items():
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)


def inspect_archive(archive):
    manifest, files = reference_archive.read_archive(archive)
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        write_verified(files, root)
        mode, warnings = checked_native(root / "Plugin Skins")
        if mode != manifest["listContainer"]:
            raise ValueError("Manifest list container differs from layout")
        skin_palette.validate(json.loads(files["colors.json"]))
    result = {k:v for k,v in manifest.items() if k != "files"}
    result.update(reference_status(files, mode))
    preview = files.get("preview.png")
    result.update(fileCount=len(files), diagnostics=warnings, installable=False, hasPreview=preview is not None)
    if preview is not None and len(preview) <= 256 * 1024:
        result["previewBase64"] = base64.b64encode(preview).decode("ascii")
    return result


def import_archive(archive, output, mode="native"):
    if mode not in ("native", "modular"):
        raise ValueError("Unsupported import format")
    archive = Path(archive)
    manifest, files = reference_archive.read_archive(archive)

    def generate(stage):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            write_verified(files, root)
            native = root / "Plugin Skins"
            actual_mode, _ = checked_native(native)
            if actual_mode != manifest["listContainer"]:
                raise ValueError("Manifest list container differs from layout")
            skin_palette.validate(json.loads(files["colors.json"]))
            # Retain the materialized palette identity in editor-only metadata.
            (native / "colors.json").write_bytes(files["colors.json"])
            (native / ORIGIN).write_text(json.dumps({
                "version": 1, "paletteSha256": reference_archive.sha(files["colors.json"]),
                "id": manifest["id"], "name": manifest["name"],
                "sourceCommit": manifest["sourceCommit"],
                "baselineColors": json.loads(files["colors.json"])["colors"],
            }, indent=2) + "\n", encoding="utf-8")
            if mode == "modular":
                converted = root / "modular"
                split(native, converted)
                restored = root / "restored"
                compile_layout(converted, restored)
                if reference_archive.contract(native_files(restored)) != manifest["uiContractSha256"]:
                    raise ValueError("Modular conversion changes native positions; import natively instead")
                copy_resources(converted, stage)
            else:
                copy_resources(native, stage)
    publish(output, generate, archive)
    return {"output": str(output), "revision": document.revision(output),
            "format": mode, "manifest": {k:v for k,v in manifest.items() if k != "files"}}


def export_archive(source, output, expected, name, identifier, *, materialized=False, draft=False):
    source, output = Path(source), Path(output)
    if source.is_symlink() or not source.is_dir():
        raise ValueError("Unsafe source directory")
    if not materialized and expected is None:
        raise ValueError("Document revision is required")
    if expected is not None and document.revision(source) != expected:
        raise ValueError("Stale package revision")
    if not isinstance(name, str) or not name.strip() or len(name)>100:
        raise ValueError("Skin name must have 1–100 characters")
    if not isinstance(identifier, str) or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,63}", identifier):
        raise ValueError("Skin ID must contain lowercase letters, digits, hyphens or underscores")
    if output.suffix.lower() != ".zip":
        raise ValueError("Output must have .zip extension")
    if source.resolve() in output.resolve().parents:
        raise ValueError("Output must be outside source")
    rev = document.revision(source)
    with tempfile.TemporaryDirectory() as temp:
        stage = Path(temp) / "package"
        stage.mkdir()
        native = stage / "Plugin Skins"
        if materialized:
            # Generated artwork export or an already assembled package root.
            native.mkdir()
            copy_resources(source / "Plugin Skins", native)
            shutil.copyfile(source / "colors.json", stage / "colors.json")
        else:
            compile_layout(source, native)
            palette = native / "colors.json"
            origin = native / ORIGIN
            if palette.exists():
                if not origin.is_file():
                    raise ValueError("Palette is a draft; build generated artwork, then package that export")
                record = json.loads(origin.read_text(encoding="utf-8"))
                if record.get("version") != 1 or record.get("paletteSha256") != reference_archive.sha(palette.read_bytes()):
                    raise ValueError("Palette changed; build generated artwork before packaging")
                shutil.move(palette, stage / "colors.json")
            else:
                # No separate palette means the native artwork must be the
                # reference; do not silently assign the wrong palette to art.
                for image in native.rglob("*.png"):
                    baseline = ROOT / "skin" / image.relative_to(native)
                    if not baseline.is_file() or baseline.read_bytes() != image.read_bytes():
                        raise ValueError("Non-reference artwork needs its materialized companion palette")
                (stage / "colors.json").write_text(json.dumps(skin_palette.preset("reference"), indent=2)+"\n", encoding="utf-8")
            origin.unlink(missing_ok=True)
        if document.revision(source) != rev:
            raise ValueError("Document changed during package staging")
        skin_palette.validate(json.loads((stage / "colors.json").read_text(encoding="utf-8")))
        mode, warnings = checked_native(native, draft)
        status = reference_status(native_files(native), mode)
        reference_lock = ROOT / "REFERENCE_SOURCE"
        if reference_lock.is_file():
            source_commit = reference_lock.read_text(encoding="ascii").splitlines()[0]
        else:
            import subprocess
            git = shutil.which("git")
            commit = subprocess.run([git, "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True) if git else None
            source_commit = commit.stdout.strip() if commit is not None and commit.returncode == 0 else "uncommitted"
        # An incompatible layout is a valid desktop archive, never deployment approval.
        reference_archive.pack(SimpleNamespace(root=stage, output=output, id=identifier,
            name=name.strip(), commit=source_commit, reference=None, list_container=mode))
        return {"output":str(output), "manifest":{k:v for k,v in reference_archive.verify(output).items() if k!="files"},
                "diagnostics":warnings, "installable":False, **status}


def scan_archives(directory):
    root = Path(directory)
    if root.is_symlink() or not root.is_dir():
        raise ValueError("Invalid package directory")
    rows = []
    for path in sorted(root.iterdir(), key=lambda x: x.name.casefold()):
        if path.suffix.lower() != ".zip":
            continue
        try:
            if path.is_symlink():
                raise ValueError("Symlink package")
            manifest = reference_archive.verify(path)
            rows.append({"path":str(path), "name":manifest["name"], "id":manifest["id"],
                         "version":manifest["version"], "integrityVerified":True})
        except (ValueError, OSError, KeyError, TypeError, RuntimeError, reference_archive.zipfile.BadZipFile) as exc:
            rows.append({"path":str(path), "name":path.name, "integrityVerified":False, "error":str(exc)})
    return rows


def stage_reference_archive(archive, output):
    """Release build gate: one verified reference-compatible skin, no device changes."""
    manifest, files = reference_archive.read_archive(archive)
    status = reference_status(files, manifest["listContainer"])
    if not status["referenceCompatible"]:
        raise ValueError("; ".join(status["compatibilityIssues"]))
    # Release builds ship the current canonical palette with the matching
    # binary; the installed-binary switch has its own stricter version gate.
    skin_palette.validate(json.loads(files["colors.json"]))

    def generate(stage):
        write_verified(files, stage)
        mode, _ = checked_native(stage / "Plugin Skins")
        if mode != manifest["listContainer"]:
            raise ValueError("Manifest list container differs from layout")

    publish(output, generate, archive)
    return status


def main():
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    stage = commands.add_parser("stage", help="prepare one reference-compatible skin for a release build")
    stage.add_argument("archive")
    stage.add_argument("output")
    args = parser.parse_args()
    if args.command == "stage":
        stage_reference_archive(args.archive, args.output)


if __name__ == "__main__":
    main()

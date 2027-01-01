#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and bundle desktop Studio with its reference data and native renderer."""

import argparse
import hashlib
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "app"
PLATFORM = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
EXE = "synthyboy_skin_preview" + (".exe" if PLATFORM == "windows" else "")


def command(args, **kwargs):
    subprocess.run([str(arg) for arg in args], check=True, **kwargs)


def seal_macos_bundle(app, renderer, identity):
    # The Flutter build signs its own files. Seal again after staging the
    # reference resources so the extracted app has a valid resource envelope.
    # A Developer ID identity keeps the granted macOS permissions across updates and
    # is required for notarisation; "-" is the local ad hoc signature.
    sign = ["codesign", "--force", "--sign", identity]
    if identity != "-":
        sign += ["--options", "runtime", "--timestamp"]
        for nested in sorted((app / "Contents/Frameworks").iterdir()):
            command([*sign, nested])
    command([*sign, renderer])
    # The build adds get-task-allow, which notarisation rejects; sign with the release entitlements.
    command([*sign, "--entitlements", APP / "macos/Runner/Release.entitlements", app])
    command(["codesign", "--verify", "--deep", "--strict", app])


def prepare_reference(repo, temporary):
    for name in (
        "components",
        "docs/screens",
        "docs/ui-components/screens",
        "skin",
        "tools/reference/reference_state",
    ):
        shutil.copytree(
            ROOT / name,
            repo / name,
            ignore=shutil.ignore_patterns("*.py", "*.pyc", "__pycache__", ".DS_Store"),
        )
    for name in (
        "REFERENCE_SOURCE",
        "schemas/skin-tui.schema.json",
        "schemas/skin-qlinks.schema.json",
        "LICENSE",
        "NOTICE",
        "THIRD_PARTY.md",
        "docs/params.json",
        "docs/ui-components/README.md",
        "shell-mpc/host_list.inc",
        "shell-mpc/ui/AGENTS.md",
        "shell-mpc/overlay/overlay_layout.json",
    ):
        target = repo / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / name, target)

    # Materialize the Studio palette while building so the app opens it as data.
    archive = temporary / "studio.zip"
    command([sys.executable, ROOT / "scripts/build-studio-skin.py", archive], cwd=ROOT, timeout=600)
    command(
        [
            sys.executable,
            "-c",
            "from skin_package import import_archive; import sys; "
            "import_archive(sys.argv[1], sys.argv[2])",
            archive,
            repo / "studio-reference",
        ],
        cwd=ROOT / "tools/reference",
        timeout=120,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--renderer", type=Path, required=True)
    parser.add_argument("--flutter", default="flutter")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--sign-identity", default="-", help="macOS codesign identity; default is ad hoc")
    parser.add_argument("--notary-profile", help="notarytool keychain profile; notarises and staples the app")
    args = parser.parse_args()
    # Dead or private links in the published tree stop the release.
    command([sys.executable, ROOT / "tools/release/check-public-links.py", "--root", ROOT, "--self", "Safian/TUISkinDeck",
             "--exclude", "^app/test/", "--pending-tag", "v" + re.search(r"^version: *([^+\s]+)", (APP / "pubspec.yaml").read_text(), re.M)[1]])
    flutter = shutil.which(args.flutter)
    if not flutter:
        parser.error("Flutter SDK not found; pass --flutter /path/to/flutter")
    output = args.output.resolve()
    if output.exists() or not args.renderer.is_file():
        parser.error("Use a new output path and a built renderer")

    bootstrap = [sys.executable, APP / "bootstrap.py", "--flutter", flutter]
    if args.offline:
        bootstrap.append("--offline")
    command(bootstrap)
    command([flutter, "build", PLATFORM, "--release"], cwd=APP)

    if PLATFORM == "macos":
        built = next((APP / "build/macos/Build/Products/Release").glob("*.app"))
    elif PLATFORM == "windows":
        built = APP / "build/windows/x64/runner/Release"
    else:
        machine = platform.machine().lower()
        arch = {"aarch64": "arm64", "arm64": "arm64", "x86_64": "x64", "amd64": "x64", "riscv64": "riscv64"}.get(machine)
        if not arch:
            parser.error(f"Unsupported Linux architecture: {machine}")
        built = APP / "build/linux" / arch / "release/bundle"
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".studio-release-") as tmp:
        temp = Path(tmp)
        bundle = temp / "Studio"
        if PLATFORM == "macos":
            app = bundle / built.name
            shutil.copytree(built, app, symlinks=True)
            runtime = app / "Contents/Resources/studio-runtime"
        else:
            shutil.copytree(built, bundle, symlinks=True)
            runtime = bundle / "studio-runtime"
        runtime.mkdir(parents=True)
        prepare_reference(runtime / "repo", temp)
        renderer = runtime / EXE
        shutil.copy2(args.renderer, renderer)
        if PLATFORM == "macos":
            seal_macos_bundle(app, renderer, args.sign_identity)
            if args.notary_profile:
                upload = temp / "notarize.zip"
                command(["ditto", "-c", "-k", "--keepParent", app, upload])
                command(["xcrun", "notarytool", "submit", upload, "--keychain-profile", args.notary_profile, "--wait"])
                command(["xcrun", "stapler", "staple", app])

        output.mkdir()
        if PLATFORM == "macos":
            archive = output / "TUISkinDeck-macos.zip"
            command(["ditto", "-c", "-k", "--sequesterRsrc", "--keepParent", app, archive])
        elif PLATFORM == "windows":
            archive = Path(
                shutil.make_archive(str(output / "TUISkinDeck-windows"), "zip", root_dir=bundle)
            )
        else:
            archive = Path(
                shutil.make_archive(str(output / "TUISkinDeck-linux"), "gztar", root_dir=bundle)
            )
        with archive.open("rb") as source:
            digest = hashlib.sha256()
            for block in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(block)
            digest = digest.hexdigest()
        (output / (archive.name + ".sha256")).write_text(
            f"{digest}  {archive.name}\n", encoding="ascii"
        )
        print(archive)


if __name__ == "__main__":
    main()

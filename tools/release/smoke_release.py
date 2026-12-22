#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify a native release archive after extraction into a fresh directory."""

import argparse
import hashlib
import json
import os
import plistlib
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import zipfile


def verify_folder(root):
    runtime = next(root.rglob("studio-runtime"))
    windows = sys.platform == "win32"
    if sys.platform == "darwin":
        contents = runtime.parents[1]
        bundle = plistlib.loads((contents / "Info.plist").read_bytes())
        executable = contents / "MacOS" / bundle["CFBundleExecutable"]
        subprocess.run(
            ["codesign", "--verify", "--deep", "--strict", contents.parent],
            check=True,
            capture_output=True,
            timeout=30,
        )
    else:
        executable = runtime.parent / (
            "synthyboy_skin_studio.exe" if windows else "synthyboy_skin_studio"
        )
    renderer = runtime / ("synthyboy_skin_preview.exe" if windows else "synthyboy_skin_preview")
    for path in runtime.rglob("*"):
        if path.name.lower() in {"python", "__pycache__"} or path.suffix.lower() in {
            ".py",
            ".pyc",
            ".pyo",
        }:
            raise RuntimeError(f"Unexpected Python runtime content: {path.relative_to(runtime)}")

    empty_path = root / "empty-path"
    empty_path.mkdir()
    env = {
        key: value
        for key, value in os.environ.items()
        if not key.startswith(("PYTHON", "SYNTHYBOY_"))
    }
    env.update(PATH=str(empty_path), SYNTHYBOY_PYTHON=str(empty_path / "python-unavailable"))

    home = root / "smoke-home"
    home.mkdir()
    env.update(HOME=str(home), USERPROFILE=str(home))
    repo = runtime / "repo"
    for name in ("skin-tui", "skin-qlinks"):
        schema = json.loads((repo / "schemas" / f"{name}.schema.json").read_bytes())
        if not schema.get("$schema"):
            raise RuntimeError(f"Missing schema declaration: {name}")
    if not (repo / "REFERENCE_SOURCE").read_text(encoding="ascii").strip():
        raise RuntimeError("Missing reference source")
    reference = repo / "studio-reference"
    if (
        json.loads((reference / "studio-package.json").read_text(encoding="utf-8"))["id"]
        != "studio"
    ):
        raise RuntimeError("Missing materialized Studio palette")
    for file in ("TUI.json", "Q-Links.json"):
        if not (reference / file).stat().st_size:
            raise RuntimeError(f"Empty reference file: {file}")
    overlays = json.loads((repo / "shell-mpc" / "overlay" / "overlay_layout.json").read_bytes())
    if not overlays["views"] or not (repo / "docs" / "ui-components" / "screens").is_dir():
        raise RuntimeError("Missing overlay layout or editor help")
    rect = json.loads(
        subprocess.check_output(
            [renderer, "--geometry", "play-env"],
            cwd=root,
            env=env,
            timeout=30,
        )
    )
    if len(rect) != 4 or min(rect[2:]) <= 0:
        raise RuntimeError("Bundled renderer returned invalid scene geometry")
    preview = subprocess.run(
        [
            renderer,
            "env",
            "160",
            "120",
            "0.5",
            reference / "colors.json",
            repo / "components/sizes.json",
            "1",
        ],
        check=True,
        capture_output=True,
        timeout=30,
        cwd=root,
        env=env,
    )
    if len(preview.stdout) != 160 * 120 * 4 or not any(preview.stdout[3::4]):
        raise RuntimeError("Bundled renderer returned an invalid or empty image")

    with subprocess.Popen(
        [executable], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=root, env=env
    ) as app:
        try:
            output, _ = app.communicate(timeout=6)
            raise RuntimeError(
                f"App exited during startup ({app.returncode}): {output.decode(errors='replace')}"
            )
        except subprocess.TimeoutExpired:
            app.terminate()
            try:
                app.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                app.kill()
                app.communicate()
    print(
        "Python-free bundle, materialized Studio reference, "
        "native preview and desktop startup passed"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("distribution", type=Path)
    args = parser.parse_args()
    platform = {"darwin": "macos", "win32": "windows", "linux": "linux"}[sys.platform]
    extension = ".tar.gz" if platform == "linux" else ".zip"
    (archive,) = args.distribution.glob(f"*-{platform}{extension}")
    digest = archive.with_name(archive.name + ".sha256").read_text(encoding="ascii").split()[0]
    with archive.open("rb") as source:
        actual = hashlib.sha256()
        for block in iter(lambda: source.read(1024 * 1024), b""):
            actual.update(block)
        if actual.hexdigest() != digest:
            raise RuntimeError(f"Checksum mismatch for {archive.name}")
    with tempfile.TemporaryDirectory(prefix="studio-smoke-") as temporary:
        root = Path(temporary)
        if platform == "macos":
            subprocess.run(["ditto", "-x", "-k", archive, root], check=True, timeout=120)
        elif platform == "linux":
            with tarfile.open(archive, "r:gz") as bundle:
                bundle.extractall(root, filter="data")
        else:
            with zipfile.ZipFile(archive) as bundle:
                bundle.extractall(root)
        verify_folder(root)


if __name__ == "__main__":
    main()

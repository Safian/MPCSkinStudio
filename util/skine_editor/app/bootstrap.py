#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate Flutter desktop runners without replacing the authored application."""
import argparse
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--flutter", default="flutter")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    flutter = shutil.which(args.flutter)
    if not flutter:
        parser.error("Flutter SDK not found; pass --flutter /path/to/flutter")
    with tempfile.TemporaryDirectory() as directory:
        generated = Path(directory) / "synthyboy_skin_studio"
        subprocess.run([flutter, "create", "--platforms=macos,windows,linux",
                        "--project-name=synthyboy_skin_studio", "--org=org.synthyboy",
                        "--no-pub", str(generated)], check=True)
        for platform in ("macos", "windows", "linux"):
            target = root / platform
            if not target.exists():
                shutil.copytree(generated / platform, target)
        # Developer checkout mode runs the trusted local Python backend.
        # Release signing and entitlements are a separate packaging gate.
        for entitlements in (root / "macos/Runner").glob("*.entitlements"):
            data = plistlib.loads(entitlements.read_bytes())
            if data.get("com.apple.security.app-sandbox"):
                data["com.apple.security.app-sandbox"] = False
            if data.get("keychain-access-groups") == []:
                data.pop("keychain-access-groups")
            entitlements.write_bytes(plistlib.dumps(data))
    command = [flutter, "pub", "get"]
    if args.offline:
        command.append("--offline")
    subprocess.run(command, cwd=root, check=True)


if __name__ == "__main__":
    main()

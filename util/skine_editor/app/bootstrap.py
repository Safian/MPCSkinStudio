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


def prepare_linux_runner(root):
    cmake = root / "linux/CMakeLists.txt"
    contents = cmake.read_text(encoding="utf-8")
    marker = "include(flutter/generated_plugins.cmake)"
    if "SKIN_STUDIO_HAS_LITERAL_WARNING" in contents:
        return
    if contents.count(marker) != 1:
        raise ValueError("Update the Linux runner for this Flutter template")
    # The locked libsecret adapter vendors an older nlohmann/json header.
    # New Clang versions warn on its literal syntax; keep all other -Werror checks.
    settings = """
if(TARGET flutter_secure_storage_linux_plugin AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-Wno-error=deprecated-literal-operator" SKIN_STUDIO_HAS_LITERAL_WARNING)
  if(SKIN_STUDIO_HAS_LITERAL_WARNING)
    target_compile_options(flutter_secure_storage_linux_plugin PRIVATE -Wno-error=deprecated-literal-operator)
  endif()
endif()
"""
    cmake.write_text(contents.replace(marker, marker + "\n" + settings, 1), encoding="utf-8")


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
    prepare_linux_runner(root)
    command = [flutter, "pub", "get"]
    if args.offline:
        command.append("--offline")
    subprocess.run(command, cwd=root, check=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate the Flutter runners (macos, windows, linux, ios, android, web) without replacing the authored application: a runner is copied only when it is missing."""
import argparse
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile

from configure_project_sharing import configure_project_sharing


PLATFORMS = ("macos", "windows", "linux", "ios", "android", "web")


IOS_SIGNING_TEAM = os.environ.get("APPLE_TEAM_ID", "").strip()


def configure_ios_signing(root):
    if not IOS_SIGNING_TEAM:
        return
    project = root / "ios/Runner.xcodeproj/project.pbxproj"
    if not project.is_file():
        return
    original = project.read_text(encoding="utf-8")
    # Existing runners keep the first bundle ID, so that app data stays; new ones get the second.
    bundles = ("org.synthyboy.synthyboySkinStudio", "hu.safian.tuiskindeck")
    # Match the three Runner configurations by bundle ID. Keep signing choices
    # local to the app target so other projects still use their own identities.
    settings = re.compile(r"(\t{3}buildSettings = \{\n)(.*?)(^\t{3}\};)",
                          re.MULTILINE | re.DOTALL)
    configured = 0

    def sign_runner(match):
        nonlocal configured
        body = match[2]
        names = "|".join(map(re.escape, bundles))
        if not re.search(rf'^\t{{4}}PRODUCT_BUNDLE_IDENTIFIER = "?(?:{names})"?;$',
                         body, re.MULTILINE):
            return match[0]
        configured += 1
        body = re.sub(
            r'^\t{4}"?(?:DEVELOPMENT_TEAM|CODE_SIGN_STYLE|PROVISIONING_PROFILE(?:_SPECIFIER)?)'
            r'(?:\[[^\n]+?\])?"? = [^\n]*;\n',
            "", body, flags=re.MULTILINE,
        )
        signing = (f"\t\t\t\tDEVELOPMENT_TEAM = {IOS_SIGNING_TEAM};\n"
                   "\t\t\t\tCODE_SIGN_STYLE = Automatic;\n")
        return match[1] + signing + body + match[3]

    updated = settings.sub(sign_runner, original)
    if configured != 3:
        raise ValueError("Update iOS signing for this Flutter Runner template")
    if updated != original:
        project.write_text(updated, encoding="utf-8")


def prepare_linux_runner(root):
    cmake = root / "linux/CMakeLists.txt"
    contents = cmake.read_text(encoding="utf-8")
    marker = "include(flutter/generated_plugins.cmake)"
    if contents.count(marker) != 1:
        raise ValueError("Update the Linux runner for this Flutter template")
    # Flutter exports its own _Unwind_* symbols. Resolve the system unwinder
    # first so libsecret failures reach the plugin's C++ exception handler.
    unwind = 'target_link_options(${BINARY_NAME} PRIVATE "-Wl,--push-state,--no-as-needed,-lgcc_s,--pop-state")'
    if unwind not in contents:
        contents = contents.replace(marker, marker + "\n" + unwind, 1)
        cmake.write_text(contents, encoding="utf-8")
    if "SKIN_STUDIO_HAS_LITERAL_WARNING" in contents:
        return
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


def apply_icons(root):
    """Put the app's icons over the Flutter defaults of the generated runners (icons/for-PLATFORM)."""
    icons = Path(__file__).resolve().parent / "icons"
    for source in sorted(icons.glob("for-*/**/*")):
        if source.is_dir():
            continue
        relative = source.relative_to(icons)
        runner = root / relative.parts[0].removeprefix("for-")
        if runner.is_dir():
            target = runner.joinpath(*relative.parts[1:])
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)


def configure_voice_input(root):
    purpose = {
        "NSMicrophoneUsageDescription": "Dictate a request to the AI Agent using the microphone.",
        "NSSpeechRecognitionUsageDescription": "Convert your dictated request into editable text.",
    }
    for platform in ("ios", "macos"):
        info = root / platform / "Runner/Info.plist"
        if info.is_file():
            old = info.read_bytes()
            data = plistlib.loads(old)
            data.update(purpose)
            new = plistlib.dumps(data, sort_keys=False)
            if new != old:
                info.write_bytes(new)
    for path in (root / "macos/Runner").glob("*.entitlements"):
        old = path.read_bytes()
        data = plistlib.loads(old)
        data["com.apple.security.device.audio-input"] = True
        new = plistlib.dumps(data)
        if new != old:
            path.write_bytes(new)
    manifest = root / "android/app/src/main/AndroidManifest.xml"
    if not manifest.is_file():
        return
    old = manifest.read_text(encoding="utf-8")
    new = old
    for permission in ("RECORD_AUDIO", "INTERNET"):
        name = f"android.permission.{permission}"
        if name not in new:
            new = new.replace("    <application", f'    <uses-permission android:name="{name}"/>\n    <application', 1)
    action = "android.speech.RecognitionService"
    if action not in new:
        intent = f'        <intent>\n            <action android:name="{action}"/>\n        </intent>\n'
        if "</queries>" in new:
            new = new.replace("    </queries>", intent + "    </queries>", 1)
        else:
            new = new.replace("</manifest>", "    <queries>\n" + intent + "    </queries>\n</manifest>", 1)
    if new != old:
        manifest.write_text(new, encoding="utf-8")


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
        generated = Path(directory) / "tuiskindeck"
        subprocess.run([flutter, "create", "--platforms=" + ",".join(PLATFORMS),
                        "--project-name=tuiskindeck", "--org=hu.safian",
                        "--no-pub", str(generated)], check=True)
        for platform in PLATFORMS:
            source, target = generated / platform, root / platform
            if target.exists() or not source.is_dir():
                # Disabled platforms do not block an unrelated target.
                continue
            if platform == "ios":
                info = source / "Runner/Info.plist"
                data = plistlib.loads(info.read_bytes())
                data["CFBundleDisplayName"] = "TUISkinDeck"
                info.write_bytes(plistlib.dumps(data, sort_keys=False))
                # file_picker is only used for documents, never photos or audio.
                podfile = Path(flutter).resolve().parents[1] / "packages/flutter_tools/templates/cocoapods/Podfile-ios"
                if podfile.is_file():
                    (source / "Podfile").write_text(
                        "Pod::PICKER_MEDIA = false\nPod::PICKER_AUDIO = false\n"
                        + podfile.read_text(encoding="utf-8").replace("# platform :ios,", "platform :ios,"),
                        encoding="utf-8",
                    )
            if platform == "android":
                manifest = source / "app/src/main/AndroidManifest.xml"
                text = manifest.read_text(encoding="utf-8")
                manifest.write_text(text.replace('android:label="tuiskindeck"',
                                                 'android:label="TUISkinDeck"', 1), encoding="utf-8")
            shutil.copytree(source, target)
        if (root / "ios/Runner/Info.plist").is_file():
            info = root / "ios/Runner/Info.plist"
            data = plistlib.loads(info.read_bytes())
            purpose = "Connect to your MPC over the local network to back up, preview and restore plugin skins."
            if data.get("NSLocalNetworkUsageDescription") != purpose:
                data["NSLocalNetworkUsageDescription"] = purpose
                info.write_bytes(plistlib.dumps(data, sort_keys=False))
        # Desktop development builds need access to local project folders.
        # Release signing and entitlements are a separate packaging gate.
        for entitlements in (root / "macos/Runner").glob("*.entitlements"):
            data = plistlib.loads(entitlements.read_bytes())
            if data.get("com.apple.security.app-sandbox"):
                data["com.apple.security.app-sandbox"] = False
            # file_picker refuses to open a folder dialog unless the key exists, sandboxed or not.
            data["com.apple.security.files.user-selected.read-write"] = True
            if data.get("keychain-access-groups") == []:
                data.pop("keychain-access-groups")
            entitlements.write_bytes(plistlib.dumps(data))
    if (root / "linux").is_dir():
        prepare_linux_runner(root)
    configure_ios_signing(root)
    configure_project_sharing(root)
    configure_voice_input(root)
    apply_icons(root)
    command = [flutter, "pub", "get"]
    if args.offline:
        command.append("--offline")
    subprocess.run(command, cwd=root, check=True)


if __name__ == "__main__":
    main()

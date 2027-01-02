#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: run.py [TARGET] [--build] [--release] [--device ID] [--flutter PATH] [-- FLUTTER_ARGS...]

Runs TUISkinDeck from this checkout. TARGET defaults to this computer's desktop:
  macos | windows | linux   the desktop app (the runner is generated on first use)
  android                   Android phone or emulator; --build creates an APK without a device
  iphone                    the iOS app in the first booted iOS simulator (else the connected iPhone); needs macOS and Xcode
  web                       the browser app in Chrome; skins are kept in the browser's own storage
--device ID selects a device listed by `flutter devices` (required for multiple Android targets).
--build builds the app without starting it; --release selects the release mode (default: debug).
On macOS a build also replaces /Applications/TUISkinDeck.app; an ad hoc build never replaces a team-signed one.
Everything after `--` goes to Flutter unchanged, e.g. `run.py -- --dart-define=X=1`."""
import argparse
import json
import platform
import shutil
import subprocess
import sys
from pathlib import Path

APP = Path(__file__).resolve().parent / "app"
HOST = {"Darwin": "macos", "Windows": "windows", "Linux": "linux"}.get(platform.system())
# target -> (Flutter device id, Flutter build subcommand, the desktop system it needs, or why it cannot run yet)
TARGETS = {
    "macos": ("macos", "macos", "macos", None),
    "windows": ("windows", "windows", "windows", None),
    "linux": ("linux", "linux", "linux", None),
    "iphone": ("ios", "ios", "macos", None),
    "android": ("android", "apk", None, None),
    "web": ("chrome", "web", None, None),
}


def devices(flutter):
    """Use Flutter's device IDs rather than assuming a platform name is a device ID."""
    shown = subprocess.run([flutter, "devices", "--machine"], capture_output=True, text=True)
    try:
        rows = json.loads(shown.stdout)
    except ValueError:
        return []
    if shown.returncode or not isinstance(rows, list):
        return []
    return [row for row in rows if isinstance(row, dict) and row.get("id") and row.get("isSupported", True)]


def booted_simulator(flutter):
    """The id of the first booted iOS simulator, or None."""
    return next((row["id"] for row in devices(flutter) if row.get("targetPlatform") == "ios" and row.get("emulator")), None)


def android_device(flutter):
    ids = [row["id"] for row in devices(flutter)
           if str(row.get("targetPlatform")).split("-")[0] == "android"]
    if not ids:
        sys.exit("Android device not found. Start an emulator or connect a phone, then check `flutter devices`.")
    if len(ids) != 1:
        sys.exit("Choose an Android target with --device ID: " + ", ".join(ids))
    return ids[0]


def team_signed(app):
    """True when the app is signed with a team identity, not ad hoc."""
    shown = subprocess.run(["codesign", "-dv", "--verbose=2", str(app)], capture_output=True, text=True)
    team = next((line.partition("=")[2] for line in shown.stderr.splitlines() if line.startswith("TeamIdentifier=")), "")
    return shown.returncode == 0 and team not in ("", "not set")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("target", nargs="?", default=HOST, choices=sorted(TARGETS))
    parser.add_argument("--build", action="store_true")
    parser.add_argument("--release", action="store_true")
    parser.add_argument("--device", help="Flutter device ID from `flutter devices`")
    parser.add_argument("--flutter", default="flutter")
    # Parse Studio flags even after TARGET. Pass only the suffix after -- to Flutter.
    argv = sys.argv[1:]
    split = argv.index("--") if "--" in argv else len(argv)
    args = parser.parse_args(argv[:split])
    extra = argv[split + 1:]
    if args.target is None:
        parser.error("no desktop target for this system; name one")
    device, build, needs, blocker = TARGETS[args.target]
    if blocker:
        sys.exit(f"{args.target}: not runnable yet: {blocker}.")
    if needs is not None and needs != HOST:
        sys.exit(f"{args.target}: run this on {needs}; this computer is {HOST or platform.system()}.")
    flutter = shutil.which(args.flutter)
    if not flutter:
        sys.exit("Flutter SDK not found; pass --flutter /path/to/flutter")
    runner = {"iphone": "ios"}.get(args.target, args.target)
    if runner == "ios" or not (APP / runner).is_dir() or not (APP / ".dart_tool").is_dir():
        subprocess.run([sys.executable, str(APP / "bootstrap.py"), "--flutter", flutter], check=True)
    if not (APP / runner).is_dir():
        sys.exit(f"Flutter did not generate the {runner} runner. Enable the platform in the Flutter SDK.")
    if not args.device and not args.build:
        if args.target == "iphone":
            device = booted_simulator(flutter) or device
        elif args.target == "android":
            device = android_device(flutter)
    device = args.device or device
    mode = ["--release"] if args.release else ["--debug"]
    command = [flutter, "build", build, *mode, *extra] if args.build else [flutter, "run", "-d", device, *mode, *extra]
    rc = subprocess.run(command, cwd=APP).returncode
    if rc == 0 and build == "macos" and args.build:
        config = "Release" if args.release else "Debug"
        built_app = APP / "build/macos/Build/Products" / config / "TUISkinDeck.app"
        if built_app.is_dir():
            dest_app = Path("/Applications/TUISkinDeck.app")
            if not team_signed(built_app):
                # macOS permissions and saved passwords follow the signature of the installed copy.
                if dest_app.exists() and team_signed(dest_app):
                    sys.exit(f"Not installed: {built_app} is signed ad hoc and would replace the team-signed "
                             f"{dest_app}. Sign the build with your team identity and copy it there.")
                print("Warning: installing an ad hoc signed app; saved passwords stay in a file, not in the Keychain.")
            if dest_app.exists():
                shutil.rmtree(dest_app)
            subprocess.run(["ditto", str(built_app), str(dest_app)], check=True)
            print(f"Installed copy to {dest_app}")
    sys.exit(rc)


if __name__ == "__main__":
    main()

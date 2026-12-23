# MPC Skin Studio

> **Alpha software:** MPC Skin Studio runs and is usable, but not all features are complete yet and bugs may occur during use. Please back up your MPC skins and projects before making changes — use at your own risk.

MPC Skin Studio is an open-source visual editor and live preview tool for Akai MPC standalone plugin skins. It opens plugin skin layouts, lets you edit screens, controls, artwork, and Q-Links, preview and control them live over LAN, and export ready-to-use skin packages.

## Downloads (`v0.1.0` Alpha)

Available on **macOS, Windows, Linux, iOS, Android, and Web** (all built from one shared Dart/Flutter core):

| Platform | Download / Availability | Notes |
|---|---|---|
| **macOS** (Apple Silicon / Intel) | [MPC-Skin-Studio-macos.zip](https://github.com/Safian/MPCSkinStudio/releases/download/v0.1.0/MPC-Skin-Studio-macos.zip) | Portable `.app` bundle (alpha, ad-hoc signed) |
| **Windows** (x64) | [MPC-Skin-Studio-windows.zip](https://github.com/Safian/MPCSkinStudio/releases/download/v0.1.0/MPC-Skin-Studio-windows.zip) | Portable desktop bundle |
| **Linux** (x64) | [MPC-Skin-Studio-linux.tar.gz](https://github.com/Safian/MPCSkinStudio/releases/download/v0.1.0/MPC-Skin-Studio-linux.tar.gz) | Portable desktop bundle (GTK 3 / libsecret) |
| **Android** | [MPC-Skin-Studio-android.apk](https://github.com/Safian/MPCSkinStudio/releases/download/v0.1.0/MPC-Skin-Studio-android.apk) | Direct APK download · Google Play submission pending |
| **iOS** | [TestFlight (Public Alpha)](https://testflight.apple.com/join/h7N7kfDt) | Submitted for TestFlight Beta Review (`v0.1.0 (2)`) · or build from source with Xcode |
| **Web** | Run from source (`python3 run.py web`) | Browser-based editor with local browser storage |

All release files and SHA-256 checksums are published on the [**v0.1.0 Alpha Release page**](https://github.com/Safian/MPCSkinStudio/releases/tag/v0.1.0).

### What you can do
- **Visual skin & Q-Link editor:** Edit tabs, screens, layers, reusable components, colours, fonts, and physical 1–16 Q-Link assignments.
- **Live Play mode & MPC LAN sync:** Connect to your MPC over SSH on the local network to download skins, preview at 120 fps, mirror MPC screen changes, and send live touch controls.
- **Cross-platform:** Runs on macOS, Windows, Linux, iOS, Android, and Web from one Dart/Flutter core.
- **Import, export & GitHub:** Work with skin folders, Studio `.zip` archives, or import/export directly with GitHub repositories and pull requests.
- **Optional AI design assistant:** Generate layout drafts, themes, and artwork using Claude, Gemini, OpenAI, local models, or Apple Intelligence.

- [User guide](docs/studio/usermanual/README.md)
- [Import and editing support](docs/studio/workflows.md)
- [Repository layout](docs/REPOSITORY_LAYOUT.md)
- [Community release and packaging](RELEASING.md)

## Run from source

Install Flutter and your platform's desktop compiler tools, Python 3, Git and CMake. From the repository root:

```sh
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install -r tools/reference/requirements.txt
cmake -S . -B build-studio -DCMAKE_BUILD_TYPE=Release
cmake --build build-studio --config Release --target synthyboy_skin_preview
python3 run.py
```

Other targets: `python3 run.py web` (Chrome; skins live in the browser's own storage) or `python3 run.py android` (Android device or emulator), or `python3 run.py iphone` (the first booted iOS simulator, or `--device ID`; needs macOS and Xcode). Web, Android and iOS run the Dart document core inside the app and need no Python; they edit skins with the MPC's own elements and import or export ZIP files ([standalone core](docs/studio/workflows.md#standalone-core)).

On Windows, activate `.venv\Scripts\Activate.ps1` in PowerShell, use `python` and select `windows`. On Linux, select `linux`. Python runs the development launcher and prepares release assets. The installed editor runs independently.

The preview renderer and the bundled SynthyBoy reference are vendored in this repository; no plugin checkout is needed. The editor works with local files. Optional AI providers require user configuration. [Provider setup](docs/studio/ai-architecture.md#provider-api)

## Native builds from one Dart source tree

The Flutter editor and the command-line tool share `app/lib/core`. Keep document handling, SDK widgets and revision logic there. The CLI in `tool/kit.dart` handles arguments and files. Desktop and mobile share the Dart editor core. Desktop also uses the bundled native renderer for SynthyBoy scene previews.

```sh
cd app
flutter pub get
flutter build macos --release
dart compile exe tool/kit.dart -o build/mpcskin
```

Use the corresponding Flutter target on Windows or Linux. Run `build/mpcskin --help` for the five CLI commands. Both `new` and `insert` require a new output directory. For distribution, follow [the packaging instructions](RELEASING.md).

## License

MPC Skin Studio is licensed under [AGPL-3.0-or-later](LICENSE). The pinned SynthyBoy reference includes its own third-party notices and font license.

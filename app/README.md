# Skin Studio developer checkout

Install a stable Flutter SDK, the target desktop toolchain and Python with Pillow and jsonschema. From this folder:

```sh
python3 bootstrap.py
flutter run -d macos
```

Use `windows` or `linux` as the device on that platform (Windows: `python bootstrap.py`). [Bootstrap](bootstrap.py) generates missing runners without replacing authored files; `--flutter` selects an SDK and `--offline` uses cached Pub dependencies. Root file access and network connections use the macOS desktop runner. [Distribution and checks](../docs/studio/delivery.md).

`python3 bootstrap.py` also generates the enabled mobile and web runners; start them with `flutter run -d chrome` or `flutter run -d <simulator id>` (or `python3 ../run.py web` / `iphone`). All targets use the [Dart editor core](lib/core/skin_core.dart).

Set `APPLE_TEAM_ID` before running `bootstrap.py` to configure iOS device signing while keeping the app identifier. Run it before building from an older checkout.

For Android, install the Android SDK and Java toolchain for Flutter. From the repository root, use `python3 run.py android` with a connected device or running emulator. If several are available, use `python3 run.py android --device ID` with the ID from `flutter devices`. Use `python3 run.py android --build` for a debug APK without launching the app. The APK is written to `app/build/app/outputs/flutter-apk/app-debug.apk`. Android uses the same Dart editor as iOS, stores projects in private app storage, and opens ZIP files through the system picker. Export a copy before clearing app data or uninstalling.

[Desktop resource discovery](lib/studio_runtime.dart) finds reference data and the native renderer next to the executable or in the development checkout.

See the [user manual](../docs/studio/usermanual/README.md) and [AI provider setup](../docs/studio/ai-architecture.md#provider-api).

## Portable distribution

Build the native preview as described in the [preview contract](../docs/studio/preview.md#preview).
Run on the target OS with the build-time Python requirements installed:

```sh
python3 ../tools/release/release.py --renderer NATIVE_PREVIEW --output NEW_DIST_DIRECTORY
```

The distribution contains the Flutter app, trusted reference data, the prepared Studio skin and the native preview executable. The installed app requires no Python. Use the [local release procedure](../RELEASING.md#candidate-build) to verify the extracted app on each platform.

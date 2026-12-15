# Skin Studio developer checkout

Install a stable Flutter SDK, the target desktop toolchain and Python with Pillow and jsonschema. From this folder:

```sh
python3 bootstrap.py
flutter run -d macos
```

Use `windows` or `linux` as the device on that platform (Windows: `python bootstrap.py`). [Bootstrap](bootstrap.py) generates missing runners without replacing authored files; `--flutter` selects an SDK and `--offline` uses cached Pub dependencies. The macOS development runner uses the trusted Python subprocess outside App Sandbox. [Distribution and checks](../docs/delivery.md).

The [bridge resolver](lib/tool_bridge.dart) looks for `util/skine_editor/skin_bridge.py` in ancestors of the working directory or executable. Override with `SYNTHYBOY_SKIN_BRIDGE`; choose Python with `SYNTHYBOY_PYTHON`. Imported documents cannot configure these executables.

See the [user manual](../docs/usermanual/README.md) and [AI provider setup](../docs/ai-architecture.md#provider-api).

## Portable distribution

Build the native preview as described in the [preview contract](../docs/preview.md#preview).
Supply a relocatable, target-native CPython distribution with the repository Python requirements installed; run on the target OS:

```sh
python3 release.py --runtime PORTABLE_PYTHON --renderer NATIVE_PREVIEW --output NEW_DIST_DIRECTORY
```

The script checks the bundled bridge, palette renderer and fixture executable before producing an archive and SHA-256 checksum. The [desktop CI matrix](../../../.github/workflows/skin-studio.yml) runs the same script on macOS, Windows and Linux. The executable detects bundled resources before checkout paths; no system Python is needed in the portable distribution.

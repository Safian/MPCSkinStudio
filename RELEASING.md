# Community release

MPC Skin Studio is delivered as a desktop app through GitHub Releases. An exported `.skin` file is a separate artifact that can be used with a compatible plugin.

## Candidate build

1. Set the version in `util/skine_editor/app/pubspec.yaml` and pin the supported SynthyBoy reference in `reference.lock`. Describe compatible plugin versions and import limitations in the release notes.
2. Run the [desktop workflow](.github/workflows/skin-studio.yml) for macOS, Windows and Linux. It builds the app with its Python dependencies and native preview renderer, validates the bundled bridge and creates a portable archive plus a SHA-256 file for each platform. State the tested OS versions and architectures alongside the files.
3. Extract each archive on a clean target machine without a developer checkout or system Python. Launch the editor, open a reference skin, edit a control, preview it, save and reopen the project, and export a skin. Test activation on a compatible MPC separately before claiming hardware compatibility. Check the [editing and deployment scope](util/skine_editor/docs/delivery.md).
4. Review the packaged licenses and dependency notices, including the bundled Python runtime, Flutter and native libraries. Release notes should explain how to report bugs and that sending document context to an AI provider requires user approval.

## Publish portable files

- **macOS** — distribute a ZIP containing the `.app`. For normal Gatekeeper installation, sign the app and nested executables with Developer ID, notarize it, staple the ticket, and rebuild the final ZIP. Verify the signed package on a clean Mac. [Apple distribution guide](https://developer.apple.com/documentation/xcode/packaging-mac-software-for-distribution)
- **Windows** — distribute the whole release directory as a ZIP with its DLLs and runtime, or package it with an installer. Test the final package on Windows. [Flutter Windows distribution](https://docs.flutter.dev/deployment/windows)
- **Linux** — distribute the complete target-native bundle as a tar archive. Test on a clean distribution and list required system packages. The [Flutter desktop supported platforms](https://docs.flutter.dev/reference/supported-platforms) are a starting point for the support matrix.

Create a draft GitHub pre-release for the candidate version. Attach only tested files and the checksums computed after any signing or repackaging. Record known limitations before publishing. [GitHub Releases documentation](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository)

CI artifacts are unsigned build candidates. The community download requires the platform smoke tests and packaging checks above.

## Open MPC Companion apps

After a stable GitHub Release is public, open a pull request in `open-mpc/mpc-vst-plugins` adding one object to `catalog/apps.json`. List only platforms with tested downloads. This is the Companion apps registry, so the listing links to the desktop release. [Open MPC submission rules](https://github.com/open-mpc/mpc-vst-plugins/blob/main/catalog/README.md#companion-apps)

The current archive names can be matched with these rules. Update labels to the actual verified architectures before submitting.

```json
{
  "id": "mpc-skin-studio",
  "title": "MPC Skin Studio",
  "summary": "Desktop editor for previewing, editing and exporting MPC plugin skins.",
  "author": "Safian Szabolcs",
  "license": "AGPL-3.0-or-later",
  "repo": "Safian/MPCSkinStudio",
  "release": "https://github.com/Safian/MPCSkinStudio/releases/latest",
  "platforms": ["macos", "windows", "linux"],
  "assets": [
    {"platform": "macos", "label": "macOS (ZIP)", "pattern": "SynthyBoy-Skin-Studio-macos.zip"},
    {"platform": "windows", "label": "Windows (ZIP)", "pattern": "SynthyBoy-Skin-Studio-windows.zip"},
    {"platform": "linux", "label": "Linux (tar.gz)", "pattern": "SynthyBoy-Skin-Studio-linux.tar.gz"}
  ]
}
```

Open MPC follows the latest stable release and resolves links, version and checksums from GitHub asset digests or a `SHA256SUMS` release asset. Use `tools/app_check.py` in the catalog checkout to validate the proposed registry change. [Open MPC release workflow](https://open-mpc.github.io/workflow.html#a-desktop-tool-not-a-plugin)

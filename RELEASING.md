# Community release

TUISkinDeck is delivered as a desktop app through GitHub Releases. The editor exports native skin files in a standard ZIP.

## Candidate build

1. Set the version in `app/pubspec.yaml` and name the supported SynthyBoy reference state (the vendored files) in the release notes. Describe compatible plugin versions and import limitations in the release notes.
   Run `python3 tools/release/check-public-links.py --root . --self Safian/TUISkinDeck --exclude "^app/test/"` (`release.py` runs it too); add `--extra NOTES.md` for the release notes.
2. On release verification (when requested per `AGENTS.md`), run the [local checks](docs/studio/delivery.md#tests-and-acceptance) and package on each supported desktop OS. Record OS versions and architectures alongside each archive and its SHA-256 file. Linux is built locally in a container (`tools/release/linux-docker.sh OUTPUT_DIR`). Windows is built on GitHub Actions after the release exists (`tools/release/windows-ci.sh TAG`), from a temporary branch; no workflow stays in the repository.
3. Extract each archive on a clean target machine without a developer checkout or system Python. Launch the editor, open a reference skin, edit a control, preview it, save and reopen the project, and export a skin. Test activation on a compatible MPC separately before claiming hardware compatibility. Check the [editing and deployment scope](docs/studio/delivery.md).
4. Review the packaged licenses and dependency notices, including Flutter and the native libraries. Release notes should explain how to report bugs and that sending document context to an AI provider requires user approval.

For a local portable build, follow the [source setup](README.md#run-from-source)
through the CMake build. From the repository root, use a new output directory.

```sh
python3 tools/release/release.py --renderer build-studio/native/preview/synthyboy_skin_preview --output studio-dist
python3 tools/release/smoke_release.py studio-dist
```

On Windows use the renderer's actual configuration directory and `.exe` suffix.
The local macOS package uses ad hoc signing. Complete distribution signing and
notarization before sharing it publicly.

## Publish portable files

- **macOS** — distribute a ZIP containing the `.app`. For normal Gatekeeper installation, sign the app and nested executables with Developer ID, notarize it, staple the ticket, and rebuild the final ZIP. Verify the signed package on a clean Mac. [Apple distribution guide](https://developer.apple.com/documentation/xcode/packaging-mac-software-for-distribution)
- **Windows** — distribute the whole release directory as a ZIP with its DLLs and runtime, or package it with an installer. Test the final package on Windows. [Flutter Windows distribution](https://docs.flutter.dev/deployment/windows)
- **Linux** — distribute the complete target-native bundle as a tar archive. Keep each architecture in a separate output directory because the archive names match. On Debian 12, install GTK 3, libsecret, Mesa and the desktop settings schemas (`libgtk-3-0 libsecret-1-0 libgl1-mesa-dri libgl1 libegl1 libgles2 gsettings-desktop-schemas`). Saved credentials need an unlocked Secret Service provider such as GNOME Keyring. Check startup both with and without a keyring. The [Flutter desktop supported platforms](https://docs.flutter.dev/reference/supported-platforms) are a starting point for the support matrix.

Create a draft GitHub release for the candidate version and publish it as a normal release, not a pre-release, so that it is the latest release. Attach only tested files and the checksums computed after any signing or repackaging. Record known limitations before publishing. [GitHub Releases documentation](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository)

The macOS build seals the completed bundle with an ad hoc signature for local verification. Community downloads require the platform smoke tests and distribution signing checks above.

## Open MPC Companion apps

After a stable GitHub Release is public, open a pull request in `open-mpc/mpc-vst-plugins` adding one object to `catalog/apps.json`. List only platforms with tested downloads. This is the Companion apps registry, so the listing links to the desktop release. [Open MPC submission rules](https://github.com/open-mpc/mpc-vst-plugins/blob/main/catalog/README.md#companion-apps)

The current archive names can be matched with these rules. Update labels to the actual verified architectures before submitting.

```json
{
  "id": "tuiskindeck",
  "title": "TUISkinDeck",
  "summary": "Desktop editor for previewing, editing and exporting MPC plugin skins.",
  "author": "Safian Szabolcs",
  "license": "AGPL-3.0-or-later",
  "repo": "Safian/TUISkinDeck",
  "release": "https://github.com/Safian/TUISkinDeck/releases/latest",
  "platforms": ["macos", "windows", "linux"],
  "assets": [
    {"platform": "macos", "label": "macOS (ZIP)", "pattern": "TUISkinDeck-macos.zip"},
    {"platform": "windows", "label": "Windows (ZIP)", "pattern": "TUISkinDeck-windows.zip"},
    {"platform": "linux", "label": "Linux (tar.gz)", "pattern": "TUISkinDeck-linux.tar.gz"}
  ]
}
```

Open MPC follows the latest stable release and resolves links, version and checksums from GitHub asset digests or a `SHA256SUMS` release asset. Use `tools/app_check.py` in the catalog checkout to validate the proposed registry change. [Open MPC release workflow](https://open-mpc.github.io/workflow.html#a-desktop-tool-not-a-plugin)

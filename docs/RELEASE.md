# Releasing SynthyBoy

See the [release stage and project compatibility](VERSIONS.md) for user expectations.

## Product versioning

The product version has ONE source: `<version>major.minor.patch.build</version>` in `mpc-package/version.xml`. CMake (project VERSION, build number), `scripts/product_version.py`, `scripts/build-mpc.sh` (writes `version` and `build` into the built `plugin.json`) and `scripts/package-mpc-release.py` read that file. The VST2 integer version follows the formula major multiplied by 1000 plus minor multiplied by 100 plus patch multiplied by 10 plus the build number, meaning version 0.1.0 build 1 evaluates to 101. State and packs have independent versions. See [state format](ARCHITECTURE.md#42-state-and-preset-format) and [content packs](CONTENT-PACKS.md).

Version lines: the main line (`develop`) carries the version that follows the last tag (`vMAJOR.MINOR.PATCH`). A side branch keeps the major.minor.patch of the tag it left; its fourth number is the id of the branch, not a counter, so a device build or a stamped screen photo names the branch it came from. A side branch writes its id into `mpc-package/version.xml` when it starts, and that change is not merged into the main line.

## Host parameter index freeze

A saved project stores the host index of every automated or Q-Link-assigned parameter, and the index is the line number in `shell-mpc/host_list.inc`. `shell-mpc/host_list.lock` is the baseline: the entries in host order. Before the packages of a release are built, run `python3 scripts/host-list-lock.py update` and then `python3 scripts/host-list-lock.py release`, and commit the lock: it records `# released N`, the entries that belong to the released version. From then on the check (`python3 scripts/host-list-lock.py check`, the `synthyboy_py_host_list_lock` ctest) fails when a released index is renumbered, removed or points at another parameter key, and `update --accept-removal` refuses to touch it; a new parameter is appended at the end of the list and the lock is updated. The lock records the released list as it is on the branch that is released; the next release runs `release` again to include the entries appended since.

## Release package for the MPC

The release rules require TWO archives, both with the display overlay enabled:
* **armv7**: for MPC Key 61 and all other 32-bit ARM standalone devices (MPC One, One+, MPC Live, Live II, MPC X, X SE, Key 37, Force).
* **aarch64**: for MPC XL and MPC Live III (64-bit ARM / Gen2).

During development and testing, build only for the architecture of the device being worked on (`--arch arm32` for Key 61, `--arch arm64` for XL). Both architectures are built together only for a release or a release candidate.

The two packaging tools produce different archives:
1. **Open MPC release tool (`tools/release.py` from Open MPC)**: packages portable community release archives (`SynthyBoy-<version>-mpc-armv7.zip` and `SynthyBoy-<version>-mpc-aarch64.zip`) with device-side `install.sh` / `uninstall.sh`, `INSTALL.md`, catalog manifest (`mpc-plugin.json`), and self-contained `portable/Safian - VST - SynthyBoy/` plugin directory. The full pre-push check requires `release.py` and `catalog_check.py` for the mock archive tests. It can find the shared Open MPC tools from a linked worktree. Set `OPEN_MPC_TOOLS_DIR` to use another Open MPC tools checkout.
2. **Standalone Akai MPC packager (`scripts/package-mpc-release.py`)**: packages built standalone plugin folder(s) directly into two native release archives for extraction to `VST2 Plugins/` on internal drive, SD card, or USB storage:
   - `SynthyBoy-MPC-<version>-armv7.zip`
   - `SynthyBoy-MPC-<version>-aarch64.zip`

### Packaging with the Open MPC release tool

Follow the [Open MPC workflow](https://open-mpc.github.io/workflow.html). Stage each architecture separately using the single-architecture package folder from the native archive. Keep the matching GPU helper and manifest entry in each folder, and exclude the other architecture's binary and helper. Supply the catalog entry XML for that architecture with the permanent SynthyBoy plugin identity.

Set `stage` to the extracted plugin folder, `open_mpc_tools` to the Open MPC tools directory, `entry` to the entry XML, and `version` to the release version. Use `binary=synthyboy-arm32.so` for armv7 or `binary=synthyboy-arm64.so` for aarch64:

```sh
python3 "$open_mpc_tools/release.py" --so "$stage/VST/$binary" --skin "$stage" \
  --entry "$entry" --version "$version" --repo Safian/SynthyBoy \
  --license AGPL-3.0-or-later --so-path "VST/$binary" -o dist/
```

Check each resulting ZIP with `tools/catalog_check.py ARCHIVE --catalog --expect-id synthyboy --expect-repo Safian/SynthyBoy`. Both archives and the registry entry use the same catalog ID. Record the SHA-256 of each ZIP. Before publishing, run the installer and uninstaller on each target. Check sound, factory preset loading, page changes, Q-Link input, and saving and reopening a test project. Record the release CPU measurements in the [measurement register](https://github.com/Safian/SynthyBoy/blob/main/docs/measurements/README.md). Record the checked combinations of plugin version, device and firmware in `tested.json` at the public repository root.

### Packaging with package-mpc-release.py

From a clean source revision with the MPC SDK configured:

```sh
scripts/release-candidate.sh --source-url https://github.com/Safian/SynthyBoy
```

This runs the full suite, including the native packaging tests and `shell-mpc/accept.py`, builds both architectures, and runs `scripts/package-mpc-release.py`. To package an already built plugin folder, pass it to the packager with `--plugin-dir`, `--out` and `--source-url`. Use `--arch all|armv7|aarch64` to select the archives.

The packager refuses a plugin binary built with the developer log (`SYNTHYBOY_MPC_DEV_LOG=ON`); build the release with `scripts/build-mpc.sh --release`.

Before a release, renew every screen photo from the MPC XL in one run, without a gate or a filter: `python3 scripts/update-images.py --device xl`. The release goes out when every catalogue row is fresh (`python3 scripts/screen_freshness.py`).

The release command supports macOS Bash 3.2 and uses the default skin archive unless you pass `--skin-archive FILE`.

The packager performs strict verification of the plugin folder before creating the archives:
* **Binaries**:
  - `armv7` requires `VST/synthyboy-arm32.so` and the executable `VST/synthyboy-overlay-gpu-arm32`. Both require ELF 32-bit ARM, machine 40, little-endian.
  - `aarch64` requires `VST/synthyboy-arm64.so` and the executable `VST/synthyboy-overlay-gpu-arm64`. Both require ELF 64-bit AArch64, machine 183, little-endian.
  - `--arch all`: requires both binaries.
* **Manifest & Metadata**: `plugin.json` must declare the matching binary (`file32` for armv7, `file64` for aarch64); the resulting archive includes a clean single-architecture `plugin.json` without dangling references. `version.xml` must exist.
* **Skins**: `Plugin Skins/` must contain `TUI.json` and `Q-Links.json`.
* **Content**: `Content/presets/`, every `Content/packs/<pack id>/` and `Presets/*.xpl` must be the content of `--content-root` (default: `content/` of the repository): the same `contentpack.json`, every listed file with its size and checksum, no unlisted file, and the browser presets of `browser-presets.sha256`. A folder built with `--xpl-presets off` is refused.
* **No other file**: a file outside the binaries named by `plugin.json`, the GPU helpers, `Plugin Skins/` (`.json`, `.png`), `Content/colors.json`, `Content/sizes.json`, `Content/screen-photo-build.json` and the checked content is refused.

On any verification failure, the script aborts with a descriptive error message and exit code 1.

The output consists of `SynthyBoy-MPC-<version>-armv7.zip` and `SynthyBoy-MPC-<version>-aarch64.zip`, each holding exactly the single top-level plugin folder `Safian - VST - SynthyBoy/` with architecture-tailored `INSTALL.txt` and `LICENSE` included inside the folder. The archives are reproducible (sorted entries, fixed timestamps, macOS metadata files such as `._*` and `.DS_Store` excluded) and accompanied by `<zip>.sha256`.

The included `INSTALL.txt` gives the [installation procedure](https://github.com/Safian/SynthyBoy/blob/main/docs/usermanual/INSTALL.md), release source URL and license.

## Exporting the public source

Use `scripts/export-public-repo.py --ref COMMIT --out DIR` to export the selected Git commit. The script validates the staged files, links and index before creating the destination. Use `--check` without an output directory to verify a commit. Add `--init-git` when producing a new repository with one initial commit.

## MPC Plugin Program Presets (.xpl)

The Akai MPC host stores instrument preset files in its proprietary Plugin Program (`.xpl`) format under the user preset directory (`MPC Documents/Plugin Presets/Instruments/Safian - VST - SynthyBoy/`) and within the plugin package folder itself (`Presets/NNN-<Category>-<Name>.xpl`).

On the MPC XL, programmatically generated `.xpl` preset files placed directly in the package directory (`<package>/Presets/`) have been verified to appear in and load from the host's **Sounds** browser without manual saving on the device.

### Package integration

The package includes the prepared browser set from `content/browser-presets/` in `Presets/`. Files use the name `NNN-<Category>-<Name>.xpl`. Restart the MPC application after replacing the set to refresh the Sounds browser.

> [!NOTE]
> **Checked on the Key 61:** a set written with the XL path (`/nvme/VST2 Plugins/.../synthyboy-arm64.so`) shows its list and loads its presets on the Key 61, so one shared set serves both. Not verified: the shared set on the MPC XL itself after a package install.

For optional skins, follow the [theme archive workflow](ui-components/theme.md#neon-and-studio-skin-packages).

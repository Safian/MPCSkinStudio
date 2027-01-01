# Verification and delivery

## Deployment

Schema/semantic validation is distinct from hardware approval; generic findings separate structure from reference-schema differences. See the [bundled reference revision](../../REFERENCE_SOURCE).

The editor exports native skin ZIPs and editable Studio ZIPs. A native export contains the files that belong in the plugin skin folder. Use the existing MPC connection to preview and apply a matching skin on supported equipment. Desktop distributions carry the native preview executable and trusted reference data. Python prepares reference artwork during the build. Signed installers and hardware acceptance require separate target verification.

## Tests and acceptance

Per `AGENTS.md`, tests and analyzer/build gates are run only on explicit user request or release verification (ordinary development produces runnable builds). When requested, run the desktop checks locally from the repository root with the Python environment activated and the renderer path set for the current platform:

```sh
export SYNTHYBOY_GPU_PREVIEW="$PWD/build-studio/native/preview/synthyboy_skin_preview"
(cd app && flutter pub get && flutter analyze && flutter test) || exit 1
for suite in tools/reference/tests/test_skin_studio*.py; do
  python3 tools/reference/tests/run_bridge.py "$suite" || exit 1
done
```

Follow the [candidate build instructions](../../RELEASING.md#candidate-build)
to verify the archive, bundled resources, native renderer and application startup.

Use the [C++ fixture setup](preview.md#preview) for native scene tests. Fixture coverage includes lossless round trips, snapshots, foreign isolation, artwork repair, GPU adapters, archive gates, provider transport and approval; see the Python suite and [Flutter tests](../../app/test/). Review binding and ownership before visual preference. Desktop execution, actual provider endpoints and each target MPC are separate acceptance targets.

## Connect over the local network

In a native build, choose **Add → Connect to MPC** on the same local network as a standalone MPC with Developer Mode SSH access. Enter the device address and SSH credentials, verify its fingerprint, then select an installed plugin. In the editor, tap the MPC connection status to open the same dialog.

- **Download skin as new project** reads the selected plugin’s installed files and opens a new Studio project. **Open or link a project** can reopen the linked local project. If the installed files have changed, choose which copy to edit.
- **Update project from MPC** pulls the installed files into the open Studio project. This update can be undone in the editor. **Save separate MPC backup** keeps a separate copy of the files currently installed on the MPC.
- **Send skin to MPC** writes the open Studio layout, Q-Link definitions and artwork to the selected plugin. When the copies differ, choose **Use the Studio skin** and confirm **Send files**. **Keep installed skin** leaves the MPC files in place. Studio backs up the active skin and verifies the files on the MPC after transfer. **Send files only** makes the new files available on the next plugin insert.
- On XL, **Project saved · send and reload** also reloads SynthyBoy when its Track Edit chooser is recognized and only its manufacturer group is expanded. Save the project and preset first. **Restore original** restores the original files for the next plugin insert.

Before sending or restoring, Studio verifies a ZIP of the installed files in `mpc-backups/lan` under the app storage folder. Identical ZIPs share one file. Choose **Add project → MPC backups** to open a verified local copy as a new project offline. The list shows the plugin and the first save time for each ZIP. The MPC keeps the original across repeated sends and one previous skin after a successful switch. A successful restore ends that cycle. The next send saves a fresh original. If an interrupted operation leaves the LAN lock in place, save your work and restart the MPC to clear it.

Original ZIPs from older XL sessions remain separate under `mpc-backups`. Import those ZIPs as projects to use them again. **Restore original** uses only the current LAN backup on the MPC.

Studio remembers the last successful address and reconnects in the background using its pinned SSH fingerprint. If authentication needs a password or key, enable **Remember SSH credentials on this device** to store them in the system secure store. Use **Connect another MPC** to keep more than one session open and choose the active MPC from the connection list.

## Live Play control & view sync

When a downloaded skin project is open on a connected MPC (Key 61 or XL), choose **Play screen** (or **Live Play · fast skin UI** in the LAN dialog) to control the hardware at 120 fps locally without video streaming:

- **Direct touch (`LiveSkinControl`)**: drags sample at 65 ms (`>= 8 px` mid-drag, `>= 6 px` on release, `45 ms` swipe duration) over a persistent SSH `/bin/sh` pipe to `/tmp/mtouch` (Key 61) or `/tmp/xtouch` (XL), avoiding double-tap native popups and guaranteeing a final flush on finger release.
- **View sync (`MpcViewFollower`)**: watches `/tmp/synthyboy-overlay-status.txt` (or `synthyboyeq`) every 250 ms and switches Play tabs automatically when the MPC changes screens; displays an amber **`MPC popup`** chip if `state` becomes `hidden`.
- **Pure-local toggle & diagnostics**: tap the top-right **`LIVE CTRL`** / **`LOCAL`** badge in Play mode to toggle pure-local UI testing, and use the adjacent log icon (or **Report a problem → Diagnostic log**) to inspect or copy the 500-entry ring-buffer timings.

## XL Filter Cutoff control

Back up and open the installed SynthyBoy instrument over the Studio network connection. Open **Filter 1** in Studio and on the awake XL with Cutoff visible. Save the MPC project. Select **Control Filter 1 on XL** from the editor menu. The live view combines the native picture and SynthyBoy GPU layer. Drag Cutoff in that picture and read the updated value in the same view. The gesture is sent when you release the knob.

Studio does not install XL developer helpers. Automatic reload needs executable `/tmp/drmgrab` and `/tmp/xtouch` on the MPC. Live Cutoff control also requires executable `/tmp/pgrab` and `gzip`. Reconnect after installing helpers. Without them the corresponding actions stay hidden and you can still send files for the next plugin insert. Studio verifies the installed layout, page markers, and Cutoff nameplate before sending a touch. If the screen changes, bring Filter 1 back and open the live view again.

## MPC Remote Screen

Plugin graphics are not in the MPC's screen sharing. With a saved SSH connection Studio reads the plugin display plane (`drmgrab`, `pgrab` on the MPC) and lays it over the picture.

Studio can show and touch an MPC over the screen sharing of the MPC itself ([protocol](https://github.com/inmusic-software/mpc-sdk/tree/main/features/protocols/screen-sharing), MPC OS 3.10.1 or later). On the MPC, open **Preferences > Enhancements** and switch on **Enable Enhancements**, then **Remote Screen**. The Remote tab uses this view for a connected MPC and reads the Remote Screen password from the MPC over the saved SSH connection, so there is nothing to type. **SSH capture** stays one button away: it needs the developer helpers and shows plugin graphics. Without an SSH connection, choose **MPC Remote Screen** on the Remote tab and enter the address too; no SSH is needed then.

The picture is the one the MPC software draws, so graphics that a plugin draws on its own display layer are not expected to appear in it. Sound is not played. The MPC accepts one viewer at a time.

## Exchange projects

On iOS and Android use **Share editable Studio ZIP** to send an editable copy using the system share sheet. To receive a ZIP, open it with MPC Editor from Files on iOS, use Open With on macOS, or use Android's share or open action if the source app offers the ZIP. Each accepted archive imports as a new project in Skin Projects. Desktop versions can also open a saved ZIP through the import picker.

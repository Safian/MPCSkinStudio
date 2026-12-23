# tools/mpc-device

Small static programs that run ON the MPC and that `.agents/skills/mpc-open-screen/mpc-screen.py` copies to the device on demand (it needs root over SSH and the kernel DRM / evdev interfaces; nothing here is part of the plugin).

Copyright (C) 2026 Safian Szabolcs. SPDX-License-Identifier: AGPL-3.0-or-later.

| Source | Binary | What it does |
|---|---|---|
| `drmgrab.c` | `drmgrab`, `arm64/drmgrab` | Reads the framebuffer an active DRM CRTC scans out (the host picture). Prints `W H PITCH FOURCC MODIFIER` and the raw pixels to stdout. Read-only. Usage: `drmgrab [/dev/dri/cardN]`. |
| `pgrab.c` | `pgrab-arm32`, `pgrab-arm64` | Reads the framebuffer of ONE display plane (the plugin's overlay plane). Same output format. Usage: `pgrab /dev/dri/cardN PLANE_ID`. Read-only. |
| `mtouch.c` | `mtouch` | Key 61 touch injector (`/dev/input/event0`): `tap X Y [holdms]`, `drag X1 Y1 X2 Y2 [ms]`, `info`; X, Y in the upright 1280x800 picture. |
| `xtouch.c` | `xtouch-arm64` | XL touch injector (panel rotated the other way). It identifies the built-in ILI210x touchscreen even if its event node changes at boot. `info` reports the selected node without touching the screen. |

## Build

```sh
tools/mpc-device/build.sh [--out DIR]
```

Needs Docker; cross-compiles with a Debian 12 toolchain, static, `-Werror`. `DIR` defaults to `$MPC_TOOLS`, else `.hw-local/mpc-tools` in the folder that holds the checkout; this is where `mpc-screen.py` looks for the binaries.

## Key 61 live browser view

With SSH access configured in `scripts/device-env.sh`, run this from the checkout:

```sh
python3 scripts/k61-live-screen.py
```

Open [the live screen](http://127.0.0.1:8765/). Use `--port` to choose another local port or `--fps` to limit capture requests. Close the browser tab to pause capture. Press Ctrl-C to stop the server. The viewer carries the screen image and uses read-only capture over SSH.

Python needs Pillow. The Key 61 needs the existing `/tmp/drmgrab` and `/tmp/pgrab` helpers. If they are missing, build the device tools above and run `python3 .agents/skills/mpc-open-screen/mpc-screen.py photo /tmp/key61.png` once to copy them over. From an isolated worktree, set `MPC_TOOLS` to the shared device tools folder if the default path does not contain its `devices.env`.

The capture keeps the host and SynthyBoy planes only if their framebuffer IDs agree before and after the read. It uses the same composition as `mpc-screen.py`, including for the dimmed standby picture. It uses Zstandard when the CLI is available at both ends and gzip otherwise. For scripts, `/frame.jpg` returns the next complete frame, `/stream.mjpg` streams the frames, and `/status` reports the latest capture state.

## MP4 screen recording

With SSH access, Pillow, Zstandard and FFmpeg on the Mac, build the streaming helper for the MPC you want to record:

```sh
tools/mpc-device/build.sh --recorder-only --device k61
python3 scripts/mpc-record-screen.py --device k61 --seconds 8 ~/Movies/synthyboy-key61.mp4

tools/mpc-device/build.sh --recorder-only --device xl
python3 scripts/mpc-record-screen.py --device xl --seconds 8 ~/Movies/synthyboy-xl.mp4
```

Open a SynthyBoy page with a live graph and wait for the recording message before playing or using the controls. Both the native screen and the SynthyBoy overlay are recorded. The output contains video only. The recorder takes the device lock and prepares the temporary capture helpers if needed.

The summary reports frames received from the MPC, changes to the complete image and overlay, and frames written to the MP4. The file plays at 30 fps. It repeats the previous image when no new capture is available at an output frame boundary. The streaming helper defaults to 36 source captures per second, timestamps frames on the device and sends the native background again when its pixels change. The recorder uses request-driven capture if the streaming helper has not been built. Use `--fps` to set the source rate explicitly. See the recording measurements for [Key 61](https://github.com/Safian/SynthyBoy/blob/main/docs/measurements/README.md#m-682) and [XL](https://github.com/Safian/SynthyBoy/blob/main/docs/measurements/README.md#m-679).

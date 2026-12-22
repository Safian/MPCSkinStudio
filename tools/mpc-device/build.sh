#!/bin/bash
# SynthyBoy - tools/mpc-device/build.sh: cross-build the small device tools of the mpc-open-screen skill.
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Usage: tools/mpc-device/build.sh [--out DIR] [--recorder-only [--device k61|xl]]
#   Builds static binaries in a Debian 12 container (Docker; MPC_DOCKER overrides the docker command, MPC_BUILD_IMAGE the image):
#     DIR/pgrab-arm32  DIR/pgrab-arm64   overlay plane grabber (pgrab.c)
#     DIR/drmgrab      DIR/arm64/drmgrab host screen grabber (drmgrab.c)
#     DIR/mtouch                         Key 61 touch injector (mtouch.c, armv7)
#     DIR/xtouch-arm64                   XL touch injector (xtouch.c, aarch64)
#   --recorder-only builds screen-stream with Zstandard for the chosen device (default XL).
#   DIR defaults to $MPC_TOOLS, else .hw-local/mpc-tools in the folder that holds the checkout: where mpc-screen.py looks.
# Quiet on success (one line); the failing detail on error. Exit 0 / 1. Safe to run twice.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
if [ -n "${MPC_TOOLS:-}" ]; then
    out=$MPC_TOOLS
elif common_git=$(git -C "$here" rev-parse --path-format=absolute --git-common-dir 2>/dev/null); then
    out=$(dirname "$(dirname "$common_git")")/.hw-local/mpc-tools
else
    out=$(cd "$here/../../.." && pwd)/.hw-local/mpc-tools
fi
recorder_only=0
recorder_device=xl
while [ $# -gt 0 ]; do
    case $1 in
        -h|--help) sed -n '2,13p' "$0"; exit 0 ;;
        --recorder-only) recorder_only=1; shift ;;
        --device) recorder_device=${2:?--device needs k61 or xl}; shift 2 ;;
        --out) out=${2:?--out needs a directory}; shift 2 ;;
        *) echo "build.sh: unknown argument $1 (see --help)" >&2; exit 2 ;;
    esac
done
docker_cmd=${MPC_DOCKER:-docker}
image=${MPC_BUILD_IMAGE:-debian:12-slim}
mkdir -p "$out/arm64"
log=$(mktemp)
trap 'rm -f "$log"' EXIT
if [ "$recorder_only" = 1 ]; then
    case "$recorder_device" in
        k61) platform=linux/arm/v7; arch=arm32 ;;
        xl) platform=linux/arm64; arch=arm64 ;;
        *) echo "build.sh: unknown recorder device $recorder_device" >&2; exit 2 ;;
    esac
    mkdir -p "$out/$arch"
    if ! "$docker_cmd" run --rm --platform "$platform" -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" -e RECORDER_ARCH="$arch" \
            -v "$here":/src:ro -v "$out":/out "$image" sh -ec '
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends gcc libc6-dev libdrm-dev libzstd-dev
gcc -O3 -static -Wall -Wextra -Werror -I/usr/include/libdrm /src/screen-stream.c -o /tmp/screen-stream -lzstd -pthread
install -m 755 -o "$HOST_UID" -g "$HOST_GID" /tmp/screen-stream "/out/$RECORDER_ARCH/screen-stream"
' >"$log" 2>&1; then
        cat "$log"
        exit 1
    fi
    echo "$recorder_device screen-stream built into $out/$arch"
    exit 0
fi
if ! "$docker_cmd" run --rm -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
        -v "$here":/src:ro -v "$out":/out "$image" bash -c '
set -eu
if ! command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 || ! command -v arm-linux-gnueabihf-gcc >/dev/null 2>&1; then
    apt-get update -qq
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends gcc-aarch64-linux-gnu libc6-dev-arm64-cross gcc-arm-linux-gnueabihf libc6-dev-armhf-cross
fi
flags="-O2 -static -Wall -Wextra -Werror"
a32="arm-linux-gnueabihf-gcc -march=armv7-a -mfpu=neon -mfloat-abi=hard $flags"
a64="aarch64-linux-gnu-gcc $flags"
$a32 /src/pgrab.c -o /out/pgrab-arm32
$a64 /src/pgrab.c -o /out/pgrab-arm64
$a32 /src/drmgrab.c -o /out/drmgrab
$a64 /src/drmgrab.c -o /out/arm64/drmgrab
$a32 /src/mtouch.c -o /out/mtouch
$a64 /src/xtouch.c -o /out/xtouch-arm64
chown "$HOST_UID:$HOST_GID" /out/pgrab-arm32 /out/pgrab-arm64 /out/drmgrab /out/arm64/drmgrab /out/mtouch /out/xtouch-arm64
' > "$log" 2>&1; then
    cat "$log"; exit 1
fi
echo "mpc-device tools built into $out"

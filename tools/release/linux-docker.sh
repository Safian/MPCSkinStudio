#!/bin/bash
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
# Usage: tools/release/linux-docker.sh OUTPUT_DIR [FLUTTER_VERSION]
# Builds and smoke-tests the Linux x64 package of the committed HEAD in a Debian container.
set -euo pipefail

if [[ "${1:-}" != --inside ]]; then
    [[ $# -ge 1 && "$1" != --help ]] || { sed -n 4,5p "$0"; exit 1; }
    mkdir -p "$1"
    out=$(cd "$1" && pwd)
    root=$(cd "$(dirname "$0")/../.." && pwd)
    version=${2:-$(flutter --version | awk 'NR==1{print $2}')}
    src=$(mktemp -d)
    trap 'rm -rf "$src"' EXIT
    git clone -q --depth 1 "file://$root" "$src/repo"
    exec_args=(--rm --platform linux/amd64 -v "$src/repo:/src:ro" -v "$out:/out"
        -v tuiskindeck-pub:/root/.pub-cache)
    docker run "${exec_args[@]}" python:3.13-bookworm bash /src/tools/release/linux-docker.sh --inside "$version"
    exit
fi

apt-get update -qq
apt-get install -y -qq git curl unzip xz-utils zip clang cmake ninja-build pkg-config \
    libgtk-3-dev libsecret-1-dev libjsoncpp-dev libglu1-mesa xvfb xauth libgl1-mesa-dri \
    gsettings-desktop-schemas >/dev/null
git config --global --add safe.directory '*'
git clone -q --depth 1 --branch "$2" https://github.com/flutter/flutter.git /opt/flutter
export PATH="/opt/flutter/bin:$PATH"
git clone -q /src /work
cd /work
pip install -q -r tools/reference/requirements.txt
cmake -S . -B build-studio -DCMAKE_BUILD_TYPE=Release
cmake --build build-studio --target synthyboy_skin_preview --parallel 4
python tools/release/release.py --renderer build-studio/native/preview/synthyboy_skin_preview --output /tmp/dist
xvfb-run -a python tools/release/smoke_release.py /tmp/dist
cp /tmp/dist/TUISkinDeck-linux.tar.gz* /out/

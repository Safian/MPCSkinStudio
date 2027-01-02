#!/bin/sh
# Builds app/assets/hardware/hwshim-{armv7,aarch64}.so (needs Docker).
set -e
root=$(cd "$(dirname "$0")/../.." && pwd)
docker run --rm -v "$root":/w debian:bookworm sh -c '
  apt-get -qq update >/dev/null && apt-get -qq install -y gcc-arm-linux-gnueabihf gcc-aarch64-linux-gnu libc6-dev-armhf-cross libc6-dev-arm64-cross >/dev/null
  for a in "armv7 arm-linux-gnueabihf" "aarch64 aarch64-linux-gnu"; do
    set -- $a
    $2-gcc -O2 -Wall -shared -fPIC -s -o /w/app/assets/hardware/hwshim-$1.so /w/tools/hwshim/hwshim.c -ldl
  done'

// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

/// The awk lookup of the two planes in the kernel's display state, shared by both scripts.
const _planes = r'''
planes() {
    awk -v primary_id="plane[$primary_plane]:" -v overlay_id="plane[$overlay_plane]:" '
        /^plane\[/ {
            plane = $1
            pid = plane
            sub(/^plane\[/, "", pid)
            sub(/\]:$/, "", pid)
        }
        /fb=/ {
            val = $0
            sub(/^.*fb=/, "", val)
            sub(/[^0-9].*$/, "", val)
            if (val !~ /^[0-9]+$/) next
            if (plane == primary_id) {
                primary = val
            } else if (plane == overlay_id) {
                overlay = val
                overlay_pid = pid
            } else if (val + 0 > 0 && pid != "40" && fallback_fb == "") {
                fallback_fb = val
                fallback_pid = pid
            }
        }
        /crtc-pos=/ {
            pos = $0
            sub(/^.*crtc-pos=/, "", pos)
            sub(/[[:space:]].*$/, "", pos)
            if (match(pos, /\+[0-9]+\+[0-9]+$/)) {
                xy = substr(pos, RSTART + 1, RLENGTH - 1)
                split(xy, coords, "+")
                pos_x[pid] = coords[1] + 0
                pos_y[pid] = coords[2] + 0
            }
        }
        END {
            if (primary !~ /^[0-9]+$/) exit 1
            if ((overlay == "" || overlay + 0 == 0) && fallback_fb != "") {
                overlay = fallback_fb
                overlay_pid = fallback_pid
            }
            if (overlay == "") {
                overlay = 0
                overlay_pid = 0
            }
            ox = (overlay_pid in pos_x) ? pos_x[overlay_pid] : 0
            oy = (overlay_pid in pos_y) ? pos_y[overlay_pid] : 0
            print primary, overlay, overlay_pid, ox, oy
        }' "$1"
}
''';

/// Request-driven capture script sent over SSH to the MPC (`sh -c`).
/// Kept as a Dart constant rather than a bundled asset so Apple App Store
/// validation never flags a `#!` script inside `flutter_assets` as unsigned code.
const String mpcScreenCaptureScript =
    r'''#!/bin/sh
# SynthyBoy - request-driven capture of the host and SynthyBoy display planes.
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu

case "${1:-}" in
    zstd) compress() { zstd -q -1 -c; } ;;
    gzip) compress() { gzip -c; } ;;
    *) exit 2 ;;
esac

primary_plane=${2:?Missing primary plane ID}
overlay_plane=${3:?Missing overlay plane ID}

scratch=$(mktemp -d /tmp/synthyboy-live-screen.XXXXXX)
trap 'rm -f "$scratch/host" "$scratch/previous-host" "$scratch/overlay" "$scratch/frame"; rmdir "$scratch"' EXIT
trap 'exit 1' HUP INT TERM
cd "$scratch"

''' +
    _planes +
    r'''

# A page change can move a plane in the middle of this first look, so look again for a while.
tries=0
while :; do
    for card in /dev/dri/card*; do
        state=/sys/kernel/debug/dri/${card##*card}/state
        if planes "$state" >/dev/null 2>&1 && /tmp/drmgrab "$card" >host 2>/dev/null; then
            break
        fi
        state=
    done
    if test -n "$state" || test "$tries" -ge 20; then break; fi
    tries=$((tries + 1))
    sleep 1
done
[ -x /tmp/pgrab ] || { echo "Missing MPC overlay grabber" >&2; exit 1; }
test -n "$state" || { echo "MPC display planes are unavailable" >&2; exit 1; }

capture() {
    before=$(planes "$state") || return 1
    set -- $before
    primary_before=$1
    overlay_fb=$2
    active_overlay=$3
    overlay_x=${4:-0}
    overlay_y=${5:-0}
    test "$primary_before" -gt 0 || return 1
    /tmp/drmgrab "$card" >host 2>/dev/null || return 1
    if test "$overlay_fb" -gt 0 && test "$active_overlay" -gt 0; then
        if ! /tmp/pgrab "$card" "$active_overlay" >overlay 2>/dev/null || ! test -s overlay; then
            : >overlay
            overlay_fb=0
            overlay_x=0
            overlay_y=0
        fi
    else
        : >overlay
        overlay_fb=0
        overlay_x=0
        overlay_y=0
    fi
    after=$(planes "$state") || return 1
    set -- $after
    test "$primary_before" = "$1" || return 1

    host_size=0
    if cmp -s host previous-host; then
        compress <overlay >frame || return 1
    else
        cat host overlay | compress >frame || return 1
        host_size=$(wc -c <host)
        mv host previous-host || return 1
    fi
    brightness=-1
    for level in /sys/class/backlight/*/actual_brightness; do
        [ -r "$level" ] || continue
        read -r brightness <"$level" || brightness=-1
        break
    done
    printf '%s %s %s %s %s %s\n' "$(wc -c <frame)" "$host_size" "$overlay_fb" "$brightness" "$overlay_x" "$overlay_y"
    cat frame
}

while IFS= read -r request; do
    capture || printf '0 0 0 -1\n'
done
''';

/// Request-driven capture of the plugin plane alone, laid over the MPC's own screen sharing,
/// which does not contain it. Answers each request with `length plane-visible x y panel-w panel-h`
/// and `length` bytes of gzip; `same` while nothing changed.
const String mpcOverlayCaptureScript =
    r'''#!/bin/sh
set -eu
primary_plane=${1:?Missing primary plane ID}
overlay_plane=${2:?Missing overlay plane ID}

[ -x /tmp/drmgrab ] && [ -x /tmp/pgrab ] || { echo "Missing MPC screen grabbers" >&2; exit 1; }
scratch=$(mktemp -d /tmp/studio-overlay.XXXXXX)
trap 'rm -f "$scratch/overlay" "$scratch/previous" "$scratch/frame"; rmdir "$scratch"' EXIT
trap 'exit 1' HUP INT TERM
cd "$scratch"

''' +
    _planes +
    r'''
tries=0
while :; do
    for card in /dev/dri/card*; do
        state=/sys/kernel/debug/dri/${card##*card}/state
        if planes "$state" >/dev/null 2>&1; then
            break
        fi
        state=
    done
    if test -n "$state" || test "$tries" -ge 20; then break; fi
    tries=$((tries + 1))
    sleep 1
done
test -n "$state" || { echo "MPC display planes are unavailable" >&2; exit 1; }
panel=$(/tmp/drmgrab "$card" 2>/dev/null | head -n 1)
set -- $panel
panel_w=${1:?No panel size}
panel_h=${2:?No panel size}
last=

answer() {
    set -- $(planes "$state") 0 0 0 0 0
    now="$2 $3 $4 $5"
    if test "$2" -gt 0 && test "$3" -gt 0 && /tmp/pgrab "$card" "$3" >overlay 2>/dev/null && test -s overlay; then
        if test "$now" = "$last" && cmp -s overlay previous; then
            echo same
            return
        fi
        gzip -1 -c <overlay >frame
        printf '%s 1 %s %s %s %s\n' "$(wc -c <frame)" "$4" "$5" "$panel_w" "$panel_h"
        cat frame
        mv overlay previous
        last=$now
    else
        printf '0 0 0 0 %s %s\n' "$panel_w" "$panel_h"
        last=
    fi
}

while IFS= read -r request; do
    answer
done
''';

#!/bin/sh
# SynthyBoy - runs the SDK's host_sim and judges its result with one allowance: the plugin's display-only parameters (every parameter at or above the engine parameter count: the pad pressure, the overlay instance and the native UI cells such as FX Cell n and the tab labels, which the plugin publishes from its UI) hold live
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
# values, not state. host_sim's state round-trip check (save the chunk, change every parameter, load the chunk, compare) compares them too, and a
# display tick that lands between the save and the compare changes such a value for a legitimate reason. A run is accepted when host_sim exits 0, or when
# every FAIL line it printed is about a display parameter (index >= the number of engine parameters) or is the summary of that same round-trip check, and the number
# of FAIL lines equals the failures it counts. host_sim prints at most 5 parameters, in ascending index order: when 5 display parameters are printed and it counts more, no engine parameter (lower index) failed, so the rest are display parameters too. Anything else (an engine parameter, any other check) fails as before. The SDK tool itself is not changed.
#   Usage: shell-mpc/host-sim-run.sh HOST_SIM LIB ENGINE_PARAM_COUNT LOGFILE host_sim-arguments...
# Exit 0 accepted, 1 not accepted (the log is kept). The engine parameters of the state round trip are therefore still compared exactly; the display parameters are
# not in the chunk and writes to them are ignored (shell-mpc/tests/host_index_map_host.cpp pins their names and places).
set -u
HS=$1; LIB=$2; N=$3; LOG=$4; shift 4
"$HS" "$LIB" "$@" > "$LOG" 2>&1
rc=$?
[ $rc -eq 0 ] && exit 0
awk -v n="$N" '
    /^FAIL/ {
        fails++
        if ($0 ~ /^FAIL  state round-trip: [0-9]+ parameter\(s\) did not come back from the saved chunk$/) { summaries++; missing = $4 + 0; next }
        if (match($0, /^FAIL  param [0-9]+ "[^"]*": saved /)) {
            split($0, a, " "); if (a[3] + 0 >= n) { display++; next }
        }
        bad++
    }
    /^Result: FAIL/ { if (match($0, /[0-9]+ failures/)) declared = substr($0, RSTART, RLENGTH) + 0 }
    END { exit (display > 0 && summaries == 1 && (missing == display || (display == 5 && missing > 5)) && bad == 0 && fails == declared) ? 0 : 1 }
' "$LOG"

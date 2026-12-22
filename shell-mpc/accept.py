#!/usr/bin/env python3
# Acceptance for shell-mpc (native build + SDK host simulator). Needs MPC_SDK.
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: shell-mpc/accept.py [--list]

Runs the jobs of the table below side by side and stops at the first failure. What a job does is its shell function in shell-mpc/accept-groups.sh.
  - pool heavy: a build tree (the main tree and the five that depend only on the sources), at most 2 at once, each build through a heavy slot of the
    machine with -j4 (scripts/slot-lib.sh). Do not wrap this script in buildslot.sh: the jobs take the slots themselves.
  - pool light: a check group, at most 4 at once. A job starts when every job it waits for has finished OK, in the order of the table.
  - every job has its own log, developer log and profile report (MPCKIT_LOG_FILE, SYNTHYBOY_MPC_PROFILE_REPORT), so no two jobs share a file.
  - the first failing job stops the others and its whole log is shown (the line `ACCEPT FAIL: <what>` names the check); all logs are kept in
    /tmp/synthyboy-<uid>/<checkout>/accept/logs/.
  - two runs in one checkout never write the same trees: the run holds a lock on them (exit 75 when another run holds it).
--list prints the jobs and what each waits for, without building anything. Exit 0 when every job passed (last line `ACCEPT OK`), 1 on a failure.
"""
import fcntl
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

# name, pool, waits for, function of accept-groups.sh. The order is the start order: the main tree first, then the trees most checks wait for.
JOBS = [
    ("main", "heavy", (), "job_main"),
    ("tl", "heavy", (), "job_tree_tl"),
    ("al", "heavy", (), "job_tree_al"),
    ("tsan", "heavy", (), "job_tree_tsan"),
    ("asan", "heavy", (), "job_tree_asan"),
    ("nolog", "heavy", (), "job_tree_nolog"),
    ("hostsim", "light", ("main",), "grp_hostsim"),
    ("package", "light", ("main",), "grp_package"),
    ("overlay_a", "light", ("main",), "grp_overlay_a"),
    ("overlay_b", "light", ("main",), "grp_overlay_b"),
    ("drivers", "light", ("main",), "grp_drivers"),
    ("play", "light", ("main",), "grp_play"),
    ("stress_pad", "light", ("main",), "grp_stress_pad"),
    ("robust2", "light", ("main",), "grp_robust2"),
    ("misc", "light", ("main",), "grp_misc"),
    ("drivers2", "light", ("main",), "grp_drivers2"),
    ("ctest_hosts", "heavy", ("main",), "grp_ctest_hosts"),
    ("tsan_live_plugin", "light", ("main", "tl"), "grp_tsan_live_plugin"),
    ("tsan_live_overlay", "light", ("main", "tl"), "grp_tsan_live_overlay"),
    ("qrouter", "light", ("main", "tl"), "grp_qrouter"),
    ("robust", "light", ("main", "tl"), "grp_robust"),
    ("asan_live", "light", ("main", "al"), "grp_asan_live"),
    ("tsan_plugin", "light", ("main", "tsan"), "grp_tsan_plugin"),
    ("overlay_asan", "light", ("main", "asan"), "grp_overlay_asan"),
    ("release_proof", "light", ("main", "nolog"), "grp_release_proof"),
]
POOL_MAX = {"heavy": 2, "light": 4}
ROOT = Path(__file__).resolve().parent.parent
GROUPS = "shell-mpc/accept-groups.sh"


def build_root() -> Path:
    """One folder per checkout: the POSIX checksum of the checkout's path names it."""
    checksum = subprocess.run(["cksum"], input=(str(ROOT) + "\n").encode(), capture_output=True, check=True).stdout.split()[0].decode()
    return Path(f"/tmp/synthyboy-{os.getuid()}") / checksum / "accept"


def stop(running: dict) -> None:
    for process in running.values():
        try:
            os.killpg(process.pid, signal.SIGTERM)   # the job's shell is the leader of its own process group: every build and host of the job ends with it
        except ProcessLookupError:
            pass


def main() -> int:
    arguments = sys.argv[1:]
    if arguments in (["-h"], ["--help"]):
        print(__doc__.strip())
        return 0
    if arguments == ["--list"]:
        for name, pool, needs, function in JOBS:
            print(f"{name:<18} {pool:<6} waits for: {' '.join(needs) or '-':<10} {function}")
        return 0
    if arguments:
        print(f"accept.py: unknown argument {arguments[0]} (see --help)", file=sys.stderr)
        return 2
    if not os.environ.get("MPC_SDK"):
        print("accept.py: MPC_SDK must point at mpc-plugin-builder-sdk", file=sys.stderr)
        return 2

    root = build_root()
    logs = root / "logs"
    root.mkdir(parents=True, exist_ok=True)
    lock = os.open(root / ".lock", os.O_RDWR | os.O_CREAT, 0o644)
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        print(f"accept.py: another run holds {root / '.lock'}", file=sys.stderr)
        return 75
    subprocess.run(["rm", "-rf", str(logs)], check=True)
    logs.mkdir()

    functions = {name: function for name, _, _, function in JOBS}
    pending = [name for name, _, _, _ in JOBS]
    table = {name: (pool, needs) for name, pool, needs, _ in JOBS}
    running: dict = {}
    finished: set = set()

    def interrupted(*_):
        stop(running)
        sys.exit(130)

    signal.signal(signal.SIGINT, interrupted)
    signal.signal(signal.SIGTERM, interrupted)

    while pending or running:
        for name, process in list(running.items()):
            code = process.poll()
            if code is None:
                continue
            del running[name]
            (logs / f"{name}.rc").write_text(f"{code}\n")   # what wait_tree of accept-groups.sh reads
            if code != 0:
                stop(running)
                print(f"==================== ACCEPT: job '{name}' failed (exit {code}); its output follows; the logs of all jobs: {logs} ====================", flush=True)
                sys.stdout.write((logs / f"{name}.log").read_text(errors="replace"))
                return 1
            finished.add(name)
        for name in list(pending):
            pool, needs = table[name]
            if not set(needs) <= finished or sum(1 for other in running if table[other][0] == pool) >= POOL_MAX[pool]:
                continue
            environment = dict(os.environ, SB_ACCEPT_ROOT=str(root), SB_TREE_LOCKED="1",
                               MPCKIT_LOG_FILE=str(logs / f"{name}.dev.log"), SYNTHYBOY_MPC_PROFILE_REPORT=str(logs / f"{name}.profile.txt"))
            with open(logs / f"{name}.log", "wb") as log:
                running[name] = subprocess.Popen(["sh", "-c", f". ./{GROUPS}; {functions[name]}"], cwd=ROOT, env=environment, stdin=subprocess.DEVNULL,
                                                 stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            pending.remove(name)
        time.sleep(1)

    # every job passed: what they printed (the informational lines of the checks), in the order of the table
    for name, _, _, _ in JOBS:
        text = (logs / f"{name}.log").read_text(errors="replace")
        if text:
            print(f"---- {name} ----")
            sys.stdout.write(text)
    print("ACCEPT OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())

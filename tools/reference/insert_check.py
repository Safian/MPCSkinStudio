#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: insert_check.py SKIN_FOLDER WORK_FOLDER [--tab N] [--screen N]

Inserts every base element of sdk_widgets.json into one screen of a copy of SKIN_FOLDER (one edit each, as the app does)
and prints the elements the document refuses. Exit code 1 when any is refused. WORK_FOLDER must not exist or be empty."""
import argparse
import sys
from pathlib import Path

import skin_document as document
import skin_kit


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("skin")
    parser.add_argument("work")
    parser.add_argument("--tab", type=int, default=0)
    parser.add_argument("--screen", type=int, default=0)
    args = parser.parse_args()
    work = Path(args.work)
    work.mkdir(parents=True, exist_ok=True)
    if any(work.iterdir()):
        sys.exit("WORK_FOLDER is not empty")
    source, failed = Path(args.skin), []
    items = skin_kit.widgets()
    for number, item in enumerate(items):
        output = work / f"step-{number}"
        w, h = item["size"]
        try:
            document.apply_edits(source, output, document.revision(source), args.tab, args.screen,
                                 [{"op": "insertInstance", "template": {"sdk": item["id"]}, "rect": [40, 40, w, h]}])
            source = output
        except (ValueError, KeyError) as exc:
            failed.append(f"{item['id']}: {exc}")
    print("\n".join(failed) if failed else f"{len(items)} base elements inserted; result: {source}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()

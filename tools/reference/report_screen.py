#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: report_screen.py SOURCE_DIR TAB SCREEN

Summarize how the Studio projection of one screen treats each component type:
node count, preview kind (group, native-primitive, unsupported), editable
top-level nodes and nodes with visibility conditions the preview cannot evaluate.
"""
import argparse
from collections import defaultdict
from pathlib import Path

import skin_document


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('tab', type=int)
    parser.add_argument('screen', type=int)
    args = parser.parse_args()
    page = skin_document.project(args.source, args.tab, args.screen)
    rows = defaultdict(lambda: {'nodes': 0, 'top': 0, 'editable': 0, 'unsupportedGates': 0, 'preview': set(), 'definition': set()})
    for node in page['nodes']:
        row = rows[node['type']]
        row['nodes'] += 1
        row['top'] += node['id'].count('/') == 1
        row['editable'] += bool(node['editable'])
        row['unsupportedGates'] += bool(node['unsupportedGates'])
        row['preview'].add(node['preview'])
        row['definition'].add(node['definitionSource'] or '-')
    print(f"{page['name']}: {len(page['nodes'])} nodes, fidelity {page['fidelity']}")
    print('type\tnodes\ttop\teditable\tunsupportedGates\tpreview\tdefinitionSource')
    for kind, row in sorted(rows.items()):
        print('\t'.join(map(str, (kind, row['nodes'], row['top'], row['editable'], row['unsupportedGates'],
                                   ','.join(sorted(row['preview'])), ','.join(sorted(row['definition']))))))


if __name__ == '__main__':
    main()

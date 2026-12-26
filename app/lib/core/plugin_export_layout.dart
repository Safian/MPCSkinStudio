// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Match skin_layout.py: only the screen positions are represented by file
// names. Keep the original JSON tokens, including duplicate SDK versions.
import 'dart:typed_data';

import 'lossless_json.dart';
import 'skin_files.dart';
import 'skin_store.dart' show comparePathParts;

typedef PluginFiles = Map<String, Uint8List>;
final modularScreen = RegExp(r'^tab[^/]*/screen[^/]*\.json$');

void validateModularLayoutKeys(
  Iterable<String> keys, {
  String itemLabel = 'modular resource',
}) {
  for (final key in keys) {
    if (const {'layout.json', 'tui-common.json', 'qlinks-common.json'}.contains(key) ||
        modularScreen.hasMatch(key)) {
      continue;
    }
    if (!key.startsWith('resources/') ||
        const {
          'resources/TUI.json',
          'resources/Q-Links.json',
          'resources/layout.json',
        }.contains(key)) {
      throw CoreError('Unexpected $itemLabel: $key');
    }
  }
}

Obj _object(Object? value) {
  if (value is! Obj) throw const CoreError('Expected an MPC layout object');
  return value;
}

Obj _read(PluginFiles input, String name) {
  final bytes = input[name];
  if (bytes == null) throw CoreError('Missing $name');
  return _object(loads(decodeUtf8(bytes, name)));
}

Uint8List _encode(Object value) => Uint8List.fromList(dumpsBytes(value));

(Obj, Obj) _common(Obj tui, Obj links) {
  final page = _object(get(tui, 'pageData'));
  for (final section in [page, links]) {
    if (get(get(section, 'info'), 'type') != 'CompleteDescription') {
      throw const CoreError('Converting layouts requires complete TUI and Q-Link descriptions');
    }
  }
  return (page, _object(get(links, 'Screen Mode Q-Links')));
}

int _position(Obj object, String key, int base) {
  final pair = object.pairs.where((p) => p.key == key).firstOrNull;
  final token = pair?.value;
  if (token is! RawNumber || !RegExp(r'^[0-9]+$').hasMatch(token.raw)) {
    throw CoreError('Invalid screen position: $key');
  }
  final value = int.parse(token.raw) - base;
  if (value < 0 || value > 98) throw CoreError('Unsupported screen position: $key');
  pop(object, key);
  return value;
}

PluginFiles splitPluginLayout(PluginFiles native) {
  if (!native.containsKey('Q-Links.json')) {
    throw const CoreError('Modular export requires a Q-Link map. Choose Native project instead.');
  }
  final tui = _read(native, 'TUI.json'), links = _read(native, 'Q-Links.json');
  final (page, screenMode) = _common(tui, links);
  final screens = pop(page, 'tabs'), mappings = pop(screenMode, 'map');
  if (screens is! List || screens.isEmpty || mappings is! List) {
    throw const CoreError('Expected screens and their Q-Link assignments');
  }
  final rows = <(int, int), Obj>{};
  for (final raw in mappings) {
    final row = _object(raw);
    final key = (_position(row, 'Tab', 1), _position(row, 'SubTab', 1));
    if (rows.containsKey(key)) throw const CoreError('Duplicate Q-Link position');
    rows[key] = row;
  }
  final result = <String, Uint8List>{
    'layout.json': _encode({'formatVersion': 1, 'format': 'modular'}),
    'tui-common.json': _encode(tui),
    'qlinks-common.json': _encode(links),
    for (final entry in native.entries)
      if (!nativeFiles.contains(entry.key)) 'resources/${entry.key}': entry.value,
  };
  final positions = <(int, int)>[];
  String number(int index) => (index + 1).toString().padLeft(2, '0');
  for (final raw in screens) {
    final screen = _object(raw);
    final tab = _position(screen, 'fnKeyIndex', 0);
    final sub = _position(screen, 'fnKeySubIndex', 0);
    final row = rows.remove((tab, sub));
    if (row == null) throw const CoreError('Missing Q-Link assignment or duplicate screen');
    final name = get(screen, 'tabName');
    if (name is! String || name.isEmpty) throw const CoreError('Missing screen name');
    positions.add((tab, sub));
    result['tab${number(tab)}/screen${number(sub)}.json'] = _encode({'tui': screen, 'qlinks': row});
  }
  if (rows.isNotEmpty) throw const CoreError('Unmatched Q-Link assignments');
  // The compiler enumerates folders, not the digits in their names. Reject
  // gaps instead of silently shifting screen indices and navigation actions.
  positions.sort((a, b) => a.$1 == b.$1 ? a.$2.compareTo(b.$2) : a.$1.compareTo(b.$1));
  var tab = -1, sub = -1;
  for (final position in positions) {
    if (position.$1 != tab) {
      tab++;
      sub = -1;
    }
    if (position.$1 != tab || position.$2 != ++sub) {
      throw const CoreError('A modular layout needs consecutive tabs and screens starting at zero');
    }
  }
  return result;
}

PluginFiles nativePluginLayout(PluginFiles input) {
  if (!input.containsKey('layout.json')) {
    if (!input.containsKey('TUI.json')) {
      throw const CoreError('The plugin skin is missing TUI.json.');
    }
    if (!input.containsKey('Q-Links.json')) {
      _read(input, 'TUI.json');
      return {...input};
    }
    return {...input, for (final name in nativeFiles) name: _encode(_read(input, name))};
  }
  final layout = _read(input, 'layout.json');
  if (nativeFiles.any(input.containsKey) ||
      get(layout, 'format') != 'modular' ||
      get(layout, 'formatVersion') != 1) {
    throw const CoreError('Unsupported or ambiguous source layout');
  }
  final tui = _read(input, 'tui-common.json'), links = _read(input, 'qlinks-common.json');
  final (page, screenMode) = _common(tui, links);
  final paths = input.keys.where(modularScreen.hasMatch).toList()..sort(comparePathParts);
  if (paths.isEmpty) throw const CoreError('Missing modular screens');
  final screens = <Obj>[], rows = <Obj>[];
  String? folder;
  var tab = -1, sub = 0;
  for (final path in paths) {
    final current = path.split('/').first;
    if (folder != current) {
      tab++;
      sub = 0;
      folder = current;
    }
    final item = _read(input, path);
    if (item.length != 2) throw CoreError('Unexpected screen fields: $path');
    final screen = _object(get(item, 'tui')), row = _object(get(item, 'qlinks'));
    put(screen, 'fnKeyIndex', tab, before: 'componentDefinition');
    put(screen, 'fnKeySubIndex', sub, before: 'componentDefinition');
    final first = row.pairs.firstOrNull?.key;
    put(row, 'Tab', tab + 1, before: first);
    put(row, 'SubTab', sub + 1, before: first);
    screens.add(screen);
    rows.add(row);
    sub++;
  }
  put(page, 'tabs', screens);
  put(screenMode, 'map', rows);
  return {
    for (final entry in input.entries)
      if (entry.key.startsWith('resources/')) entry.key.substring('resources/'.length): entry.value,
    'TUI.json': _encode(tui),
    'Q-Links.json': _encode(links),
  };
}

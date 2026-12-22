// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';

import '../core/lossless_json.dart';
import '../core/plugin_export_layout.dart';
import '../core/skin_package.dart';

String digest(List<int> data) => sha256.convert(data).toString();

final _resource = RegExp(r'^[A-Za-z0-9_][A-Za-z0-9 _.-]*\.(png|json)$');
bool deviceName(String name) =>
    _resource.hasMatch(name) && name.length <= 98 && !name.contains('..') && !name.contains('\n');

Map<String, String> inventory(String lines) {
  final result = <String, String>{};
  for (final line in const LineSplitter().convert(lines)) {
    if (line.length < 67 || !RegExp(r'^[0-9a-f]{64}  ').hasMatch(line)) {
      throw const CoreError('Unexpected XL file digest.');
    }
    final name = line.substring(66);
    if (!deviceName(name) || result.containsKey(name)) {
      throw const CoreError('Unsupported installed resource name.');
    }
    result[name] = line.substring(0, 64);
  }
  if (!result.containsKey('TUI.json') || !result.containsKey('Q-Links.json')) {
    throw const CoreError('Incomplete plugin skin.');
  }
  return result;
}

// Keep functional JSON (including duplicate keys and parameter handles) intact.
// A different root background and artwork references are visual changes.
String visualContract(Uint8List bytes) {
  const colours = {
    'colour',
    'backgroundColour',
    'outlineColour',
    'textColour',
    'fillColour',
    'lineColour',
    'foregroundColour',
    'gradientColour',
    'selectedColour',
    'unselectedColour',
    'valueColour',
  };
  Object? visit(Object? v, {bool movable = false}) {
    if (v is Obj) {
      final data = v.pairs.where((p) => p.key == 'componentData').firstOrNull?.value;
      final editable =
          data is Obj &&
          !RegExp('marker|sentinel|overlay instance', caseSensitive: false).hasMatch(dumps(data));
      final absolute =
          movable && v.pairs.any((p) => p.key == 'boundsType' && unraw(p.value) == 'Absolute');
      final label = v.pairs.any((p) => p.key == 'type' && unraw(p.value) == 'Text');
      return Obj([
        for (final pair in v.pairs)
          if (!colours.contains(pair.key))
            Pair(
              pair.key,
              (absolute && pair.key == 'bounds' || label && pair.key == 'text') &&
                      unraw(pair.value) is String
                  ? '@visual'
                  : visit(pair.value, movable: editable && pair.key == 'bounds'),
            ),
      ]);
    }
    if (v is List) return v.map((item) => visit(item)).toList();
    final s = unraw(v);
    if (s is String && RegExp(r'^native_(kbd(_bg)?|action)_[0-9a-f]{20}\.png$').hasMatch(s)) {
      return s.replaceFirst(RegExp('[0-9a-f]{20}'), '@art');
    }
    return v;
  }

  final root = loads(utf8.decode(bytes));
  final page = has(root, 'pageData') ? get(root, 'pageData') : null;
  final tabs = has(page, 'tabs') ? get(page, 'tabs') : null;
  if (tabs is List) {
    for (final tab in tabs) {
      final definition = has(tab, 'componentDefinition') ? get(tab, 'componentDefinition') : null;
      final bg = has(definition, 'backgroundData') ? get(definition, 'backgroundData') : null;
      for (final state in ['focussed', 'unfocussed']) {
        final image = has(bg, state) ? get(bg, state) : null;
        if (image is! Obj) continue;
        for (final key in image.pairs.where((p) => p.key == 'image')) {
          final name = unraw(key.value);
          if (name is String &&
              (name.isEmpty || deviceName(name) && name.endsWith('.png') && !protectedArt(name))) {
            key.value = '';
          }
        }
      }
    }
  }
  return dumps(visit(root));
}

bool protectedArt(String name) =>
    RegExp('marker|sentinel|instance_', caseSensitive: false).hasMatch(name);

PluginFiles delta(PluginFiles files, Map<String, String> installed, PluginFiles json) {
  final changed = <String, Uint8List>{};
  if (files.length > studioMaxFiles ||
      files.values.fold<int>(0, (n, b) => n + b.length) > studioMaxBytes) {
    throw const CoreError('Skin exceeds XL preview limits.');
  }
  for (final name in installed.keys) {
    if ((protectedArt(name) || name.endsWith('.json')) && !files.containsKey(name)) {
      throw CoreError('Missing installed resource: $name. Import this MPC’s plugin skin first.');
    }
  }
  final names = {for (final n in installed.keys) n.toLowerCase(): n};
  for (final e in files.entries) {
    final name = e.key;
    if (name == 'browser_images/soundsmode.png') continue;
    if (!deviceName(name) ||
        (names.containsKey(name.toLowerCase()) && names[name.toLowerCase()] != name)) {
      throw CoreError('Unsupported preview file: $name');
    }
    if (digest(e.value) == installed[name]) continue;
    if (protectedArt(name)) throw CoreError('Protected MPC artwork: $name');
    if (name.endsWith('.json')) {
      final original = json[name];
      if (original == null || digest(original) != installed[name]) {
        throw CoreError('Missing or changed XL definition: $name');
      }
      final same = name == 'Q-Links.json'
          ? dumps(loads(utf8.decode(original))) == dumps(loads(utf8.decode(e.value)))
          : visualContract(original) == visualContract(e.value);
      if (!same) {
        throw CoreError(
          'Incompatible controls or layout in $name. Use a matching plugin skin for visual preview.',
        );
      }
    }
    changed[name] = e.value;
  }
  return changed;
}

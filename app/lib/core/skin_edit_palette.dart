// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_store.dart';

final _rgb = RegExp(r'^#[a-fA-F0-9]{6}$');

Json _colours(Object? document, [Iterable<String> required = const []]) {
  if (document is! Json || document['version'] != 1 || document['colors'] is! Json) {
    throw const CoreError('Expected a version 1 colour document.');
  }
  final colors = document['colors'] as Json;
  if (!required.every(colors.containsKey)) {
    throw const CoreError('Palette omits canonical colour roles.');
  }
  if (colors.values.any((value) => value is! String || !_rgb.hasMatch(value))) {
    throw const CoreError('Palette roles require #RRGGBB.');
  }
  return colors;
}

Future<String> _path(SkinStore store, String source) async {
  final modular = await store.read(storeJoin(source, 'layout.json')) != null;
  return storeJoin(source, modular ? 'resources/colors.json' : 'colors.json');
}

Future<Json> _read(SkinStore store, String path, Json reference) async {
  final bytes = await store.read(path);
  final input = bytes == null
      ? (Map<String, dynamic>.of(reference)..remove('variants'))
      : jsonDecode(utf8.decode(bytes));
  final roles = _colours(input, _colours(reference).keys);
  return {...input as Json, 'colors': Map<String, dynamic>.of(roles)};
}

Json _preset(Json reference, Object? name) {
  final base = _colours(reference);
  if (name == 'reference') return base;
  final variants = reference['variants'] as Json?;
  Json resolve(Object? name, Set<Object?> visited) {
    final variant = variants?[name];
    if (variant is! Json || !visited.add(name)) {
      throw const CoreError('Unknown or cyclic palette preset.');
    }
    final roles = Map<String, dynamic>.of(variant);
    final parent = roles.remove('extends');
    if (roles.entries.any(
      (role) =>
          !base.containsKey(role.key) ||
          role.value is! String ||
          !_rgb.hasMatch(role.value as String),
    )) {
      throw const CoreError('Invalid palette preset colour.');
    }
    return {if (parent != null) ...resolve(parent, visited), ...roles};
  }

  return {...base, ...resolve(name, {})};
}

const paletteEditOperations = {'setPaletteRole', 'setPalettePreset', 'importPalette'};

Future<Json> applyDocumentPalette(
  SkinStore store,
  String source,
  Json reference,
  List<Json> edits, {
  Json? imported,
}) async {
  final path = await _path(store, source);
  final document = await _read(store, path, reference);
  final colors = document['colors'] as Json;
  final previous = Map<String, dynamic>.of(colors);
  for (final edit in edits) {
    switch (edit['op']) {
      case 'setPaletteRole':
        final role = edit['role'];
        final value = edit['value'];
        if (!colors.containsKey(role) || value is! String || !_rgb.hasMatch(value)) {
          throw const CoreError('Unknown role or invalid #RRGGBB.');
        }
        colors[role as String] = value.toLowerCase();
        break;
      case 'setPalettePreset':
        colors.addAll(_preset(reference, edit['preset']));
        break;
      case 'importPalette':
        colors.addAll(_colours(imported, _colours(reference).keys));
        break;
    }
  }
  if (previous.length != colors.length ||
      previous.entries.any((role) => colors[role.key] != role.value)) {
    await store.write(
      path,
      utf8.encode('${const JsonEncoder.withIndent('  ').convert(document)}\n'),
    );
  }
  return colors;
}

String labelRoleColour(Json reference, Json roles, Object? role) {
  final colour = roles[role];
  final opacity = (reference['opacity'] as Json?)?['opaque'];
  if (colour is! String || opacity is! int || opacity < 0 || opacity > 255) {
    throw const CoreError('Unknown label colour role.');
  }
  return opacity.toRadixString(16).padLeft(2, '0') + colour.substring(1);
}

Future<Json> documentPaletteInfo(SkinStore store, String source, Json reference) async {
  final path = await _path(store, source);
  final colors = (await _read(store, path, reference))['colors'] as Json;
  final base = _colours(reference);
  final package = path.replaceFirst(RegExp(r'colors\.json$'), 'studio-package.json');
  final bytes = await store.read(package);
  final origin = bytes == null ? null : jsonDecode(utf8.decode(bytes));
  final stored = origin is Json ? origin['baselineColors'] : null;
  final baseline = stored is Json && stored.values.every((v) => v is String && _rgb.hasMatch(v))
      ? stored
      : base;
  final groups = <String, Set<String>>{};
  for (final role in baseline.entries) {
    final color = colors[role.key];
    if (color is! String) continue;
    groups
        .putIfAbsent((role.value as String).substring(1).toLowerCase(), () => {})
        .add(color.substring(1).toLowerCase());
  }
  return {
    'roles': colors,
    'reference': base,
    'presets': ['reference', ...((reference['variants'] as Json?)?.keys ?? const <String>[])],
    'mapping': {
      for (final entry in groups.entries)
        if (entry.value.length == 1 && entry.value.single != entry.key)
          entry.key: entry.value.single,
    },
    'ambiguous': [
      for (final entry in groups.entries)
        if (entry.value.length > 1) entry.key,
    ]..sort(),
    'authored': await store.read(path) != null,
    'fidelity': 'draft-colours-only',
  };
}

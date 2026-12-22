// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:path/path.dart' as p;

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'plugin_export_io.dart';
import 'plugin_export_layout.dart';
import 'skin_files.dart';
import 'skin_folder_export.dart' show readLayout;
import 'skin_folder_export_io.dart' show writeLayout;
import 'skin_package.dart' show checkPackageNames;
import 'skin_store.dart';
import 'skin_store_io.dart';

final _rgb = RegExp(r'^#[a-fA-F0-9]{6}$');
final _argb = RegExp(r'^[a-fA-F0-9]{8}$');

bool _validRoles(Object? roles) =>
    roles is Json && roles.values.every((v) => v is String && _rgb.hasMatch(v));

Json _document(Uint8List bytes, [Iterable<String> requiredRoles = const []]) {
  final data = jsonDecode(utf8.decode(bytes));
  if (data is! Json ||
      data['version'] is! int ||
      data['version'] != 1 ||
      !_validRoles(data['colors']) ||
      !requiredRoles.every((data['colors'] as Json).containsKey)) {
    throw const CoreError('Expected a version 1 palette with all required #RRGGBB colour roles.');
  }
  return data;
}

Uint8List _encode(Json data) =>
    utf8.encode('${const JsonEncoder.withIndent('  ').convert(data)}\n');

void _apply(Object? node, Map<String, String> mapping) {
  if (node is List) {
    for (final item in node) {
      _apply(item, mapping);
    }
  } else if (node is Obj) {
    for (final pair in node.pairs) {
      final value = unraw(pair.value);
      if (value is String && pair.key.toLowerCase().endsWith('colour') && _argb.hasMatch(value)) {
        final colour = mapping[value.substring(2).toLowerCase()];
        if (colour != null) pair.value = value.substring(0, 2) + colour;
      } else {
        _apply(value, mapping);
      }
    }
  }
}

/// Reads canonical data relative to the trusted editor installation only.
/// The draft replaces literal layout colours, leaving artwork and Q-Links
/// unchanged. It does not claim component regeneration or MPC validation.
Future<Json> nativePalette(String method, Json args, String? rootPath) async {
  try {
    if (rootPath == null) throw const CoreError('The reference palette is unavailable.');
    final reference = _document(
      await File(p.join(rootPath, 'components', 'colors.json')).readAsBytes(),
    )..remove('variants');
    final base = reference['colors'] as Json;
    if (method == 'colourRoles') return base;
    if (method != 'exportPalette' && method != 'renderPaletteDraft') {
      throw const CoreError('Unsupported palette operation.');
    }

    final store = IoSkinStore();
    final source = storePath(args['source'] as String);
    final output = storePath(args['output'] as String);
    final origin = (await resolvedPath(store, source)).toLowerCase();
    final target = (await resolvedPath(store, output)).toLowerCase();
    if (storeWithin(origin, target) || storeWithin(target, origin) || await store.exists(output)) {
      throw const CoreError('Choose a new destination outside the source skin.');
    }
    Future<void> verify() async {
      await checkFolders(store, source, null, null);
      if (await revision(store, source) != args['revision']) {
        throw const CoreError('Stale palette revision. Reopen the skin.');
      }
    }

    await verify();
    final modular = await store.read(storeJoin(source, 'layout.json')) != null;
    final root = modular ? storeJoin(source, 'resources') : source;
    final bytes = await store.read(storeJoin(root, 'colors.json'));
    final current = bytes == null ? reference : _document(bytes, base.keys);
    if (method == 'exportPalette') {
      await verify();
      await store.writeNew(output, _encode(current));
      return {'output': output};
    }

    final metadata = await store.read(storeJoin(root, 'studio-package.json'));
    final originInfo = metadata == null ? null : jsonDecode(utf8.decode(metadata));
    final prior = originInfo is Json ? originInfo['baselineColors'] : null;
    final baseline = _validRoles(prior) ? prior as Json : base;
    final roles = current['colors'] as Json;
    final groups = <String, Set<String>>{};
    for (final entry in baseline.entries) {
      final next = roles[entry.key] as String?;
      if (next == null) continue;
      final old = (entry.value as String).substring(1).toLowerCase();
      groups.putIfAbsent(old, () => <String>{}).add(next.substring(1).toLowerCase());
    }
    final mapping = {
      for (final e in groups.entries)
        if (e.value.length == 1 && e.value.single != e.key) e.key: e.value.single,
    };
    final input = await readLayout(store, source);
    if (modular) {
      for (final key in input.keys) {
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
          throw CoreError('Unexpected modular resource: $key');
        }
      }
    }
    final native = modular ? nativePluginLayout(input) : input;
    checkPackageNames(native.keys.map((name) => 'Plugin Skins/$name'), allowTouchOnly: true);
    native.remove('colors.json');
    native.remove('studio-package.json');
    for (final name in native.keys.toList()) {
      if (name.contains('/') || !name.endsWith('.json') || name == 'Q-Links.json') continue;
      final tree = loads(decodeUtf8(native[name]!, name));
      if (name == 'TUI.json' && !has(tree, 'pageData')) {
        throw const CoreError('Missing MPC page data.');
      }
      _apply(tree, mapping);
      native[name] = Uint8List.fromList(dumpsBytes(tree));
    }
    final report = <String, dynamic>{
      'fidelity': 'draft-colours-only',
      'installable': false,
      'legacyImages': native.keys.where((name) => name.toLowerCase().endsWith('.png')).toList()
        ..sort(),
      'ambiguousReferenceColours': [
        for (final e in groups.entries)
          if (e.value.length > 1) e.key,
      ]..sort(),
    };
    await writeLayout(store, output, {
      for (final entry in native.entries) 'Plugin Skins/${entry.key}': entry.value,
      'colors.json': _encode(current),
      'render-report.json': _encode(report),
    }, verify);
    return {'output': output, 'report': report};
  } on CoreError catch (error) {
    throw BridgeException(error.message);
  } on FileSystemException catch (error) {
    throw BridgeException(error.toString());
  } on FormatException catch (error) {
    throw BridgeException(error.message);
  }
}

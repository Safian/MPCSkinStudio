// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:json_schema/json_schema.dart';
import 'package:path/path.dart' as p;

import 'core/bridge_types.dart';
import 'core/skin_files.dart' as files;
import 'core/skin_structure.dart' show loadSkinTui;
import 'core/skin_store.dart';
import 'core/lossless_json.dart' show plain;

Future<FileSystemEntityType> _kind(String path) => FileSystemEntity.type(path, followLinks: false);

Future<Json> _read(String path) async {
  if (await _kind(path) == FileSystemEntityType.file) {
    final value = jsonDecode(await File(path).readAsString());
    if (value is Json) return value;
  }
  throw BridgeException('Invalid reference file: ${p.basename(path)}');
}

/// Only the trusted desktop checkout or bundled runtime can supply component
/// metadata. A plugin imported into a project never supplies this root.
Future<List<Json>> nativeCatalogue(String? root, {bool plain = false}) async {
  if (plain || root == null || root.isEmpty) return [];
  final native = Directory(p.join(root, 'components', 'native'));
  if (!await native.exists()) return [];
  try {
    final order = await _read(p.join(native.path, 'catalog-order.json'));
    final first = order['first'], last = order['last'];
    if (first is! List || last is! List) {
      throw const BridgeException('Invalid component order.');
    }
    final items = <({int group, num rank, String id, Json item})>[];
    await for (final folder in native.list(followLinks: false)) {
      if (folder is! Directory) continue;
      final path = p.join(folder.path, 'catalog.json');
      if (await _kind(path) != FileSystemEntityType.file) continue;
      final meta = await _read(path);
      if (meta['approved'] != true) continue;
      final id = p.basename(folder.path);
      final start = first.indexOf(id), end = last.indexOf(id);
      final group = start >= 0
          ? 0
          : end >= 0
          ? 2
          : 1;
      final rank = group == 0
          ? start
          : group == 2
          ? end
          : meta['order'];
      if (rank is! num || !rank.isFinite) {
        throw BridgeException('Invalid catalogue order for $id.');
      }
      items.add((
        group: group,
        rank: rank,
        id: id,
        item: <String, dynamic>{
          'id': id,
          'metadata': meta,
          'imageDirectory': p.join(folder.path, 'img'),
        },
      ));
    }
    items.sort((a, b) {
      final group = a.group.compareTo(b.group);
      if (group != 0) return group;
      final rank = a.rank.compareTo(b.rank);
      return rank != 0 ? rank : a.id.compareTo(b.id);
    });
    return [for (final row in items) row.item];
  } on FileSystemException catch (error) {
    throw BridgeException(error.toString());
  } on FormatException catch (error) {
    throw BridgeException('Invalid component catalogue: ${error.message}');
  }
}

/// Find the Studio skin published by desktop packaging or the local build.
Future<Json> studioReference(String? root, {Directory? temporaryRoot}) async {
  final cache = p.join((temporaryRoot ?? Directory.systemTemp).path, 'synthyboy-studio-reference');
  final candidates = [if (root != null) p.join(root, 'studio-reference'), p.join(cache, 'source')];
  try {
    for (final source in candidates) {
      final parentType = await _kind(cache);
      if (parentType != FileSystemEntityType.notFound &&
          parentType != FileSystemEntityType.directory) {
        throw const BridgeException('Invalid Studio reference cache.');
      }
      final type = await _kind(source);
      if (type == FileSystemEntityType.directory) {
        for (final file in ['TUI.json', 'Q-Links.json', 'colors.json', 'studio-package.json']) {
          final path = p.join(source, file);
          if (await _kind(path) != FileSystemEntityType.file || await File(path).length() == 0) {
            throw BridgeException('Incomplete Studio reference. Missing $file.');
          }
        }
        if ((await _read(p.join(source, 'studio-package.json')))['id'] != 'studio') {
          throw const BridgeException('Unexpected Studio reference palette.');
        }
        return {'source': source};
      }
      if (type != FileSystemEntityType.notFound) {
        throw const BridgeException('Invalid Studio reference folder.');
      }
    }
    throw const BridgeException('The Studio reference is unavailable on this device.');
  } on FileSystemException catch (error) {
    throw BridgeException(error.toString());
  } on FormatException catch (error) {
    throw BridgeException('Invalid Studio reference: ${error.message}');
  }
}

/// Apply the pinned schemas to the same snapshot as the structural checks.
/// Never resolve schemas from the imported project.
Future<Json> validateReferenceSchemas(
  String root,
  SkinStore store,
  String source,
  Json report,
) async {
  final findings = List<Json>.from(report['diagnostics'] as List);
  if (report['valid'] == true) {
    for (final (name, schema) in const [
      ('TUI.json', 'skin-tui'),
      ('Q-Links.json', 'skin-qlinks'),
    ]) {
      final path = storeJoin(source, name);
      final validator = JsonSchema.create(
        await _read(p.join(root, 'schemas', '$schema.schema.json')),
      );
      final data = name == 'TUI.json'
          ? (await loadSkinTui(store, path)).doc
          : plain(await files.readDoc(store, path));
      final result = validator.validate(data);
      for (final error in result.errors.take(256)) {
        findings.add({
          'severity': 'error',
          'path': '$name${error.instancePath}',
          'message': error.message,
        });
      }
    }
  }
  if (await files.revision(store, source) != report['revision']) {
    throw const BridgeException('Source changed during schema validation.');
  }
  return {
    ...report,
    'scope': 'reference-schema',
    'valid': report['valid'] == true && findings.isEmpty,
    'diagnostics': findings,
  };
}

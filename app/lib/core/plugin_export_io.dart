// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:path/path.dart' as p;

import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'skin_store.dart';
import 'skin_store_io.dart';

Directory _directory(IoSkinStore store, String path) {
  final normal = storePath(path);
  return Directory(
    store.root.isEmpty ? normal : p.join(store.root, normal.replaceFirst(RegExp(r'^/'), '')),
  );
}

/// Resolve symlinked parents too, including a ZIP that does not exist yet.
Future<String> resolvedPath(SkinStore store, String path) async {
  if (store is! IoSkinStore) return storePath(path);
  var current = _directory(store, path).absolute.path;
  final suffix = <String>[];
  while (await FileSystemEntity.type(current, followLinks: false) ==
      FileSystemEntityType.notFound) {
    final parent = p.dirname(current);
    if (parent == current) throw const CoreError('Could not resolve export path.');
    suffix.add(p.basename(current));
    current = parent;
  }
  final root = await File(current).resolveSymbolicLinks();
  return storePath(p.joinAll([root, ...suffix.reversed]));
}

Future<String> _real(Directory folder) async {
  if (await FileSystemEntity.type(folder.path, followLinks: false) !=
      FileSystemEntityType.directory) {
    throw CoreError('Missing or redirected directory: ${folder.path}');
  }
  return folder.resolveSymbolicLinks();
}

Future<void> checkFolders(SkinStore store, String source, String? project, String? target) async {
  if (store is! IoSkinStore) return;
  final input = await _real(_directory(store, source));
  if (project != null && target != null) {
    final parent = await _real(_directory(store, project));
    final dest = await _real(_directory(store, target));
    if (!p.equals(p.dirname(dest), parent) ||
        storeWithin(storePath(input).toLowerCase(), storePath(dest).toLowerCase()) ||
        storeWithin(storePath(dest).toLowerCase(), storePath(input).toLowerCase())) {
      throw const CoreError('The project skin must be separate from the source skin');
    }
  }
  for (final folder in [source, if (target != null) target]) {
    await for (final entity in _directory(
      store,
      folder,
    ).list(recursive: true, followLinks: false)) {
      if (entity is Link || (entity is! Directory && entity is! File)) {
        throw CoreError('Unsupported or linked skin resource: ${entity.path}');
      }
    }
  }
}

/// Keep unrelated files, empty folders and the original tree until the new
/// one has been fully written. No Studio sidecars or locks in the plugin.
Future<bool> publishOnDisk(
  SkinStore store,
  String target,
  PluginFiles output,
  Set<String> obsolete,
  bool modular,
  Future<void> Function() verify,
) async {
  if (store is! IoSkinStore) return false;
  final destination = _directory(store, target);
  final temporary = await destination.parent.createTemp('.mpc-export-');
  final stage = Directory(p.join(temporary.path, 'new'));
  final backup = Directory(p.join(temporary.path, 'previous'));
  var retain = false;
  try {
    await stage.create();
    await for (final entity in destination.list(recursive: true, followLinks: false)) {
      final name = p.relative(entity.path, from: destination.path);
      final relative = storePath(name);
      final next = p.join(stage.path, name);
      if (!p.isWithin(stage.path, next)) throw const CoreError('Invalid project path');
      if (entity is Directory) {
        await Directory(next).create(recursive: true);
      } else if (entity is File) {
        if (obsolete.contains(relative) || output.containsKey(relative)) continue;
        await File(next).parent.create(recursive: true);
        await entity.copy(next);
      } else {
        throw const CoreError('The project contains a link or unsupported file');
      }
    }
    if (modular) await Directory(p.join(stage.path, 'resources')).create(recursive: true);
    for (final entry in output.entries) {
      final next = File(p.join(stage.path, entry.key));
      if (!p.isWithin(stage.path, next.path)) throw const CoreError('Unsafe export path');
      await next.parent.create(recursive: true);
      await next.create(exclusive: true);
      await next.writeAsBytes(entry.value, flush: true);
    }
    await verify();
    // Do not yield between these renames. If rollback itself fails, keep
    // the original folder and report its precise recovery path.
    destination.renameSync(backup.path);
    try {
      stage.renameSync(destination.path);
    } catch (_) {
      try {
        backup.renameSync(destination.path);
      } catch (_) {
        retain = true;
        throw CoreError('Restore the original skin from ${backup.path}');
      }
      rethrow;
    }
    return true;
  } finally {
    if (!retain) {
      try {
        await temporary.delete(recursive: true);
      } on FileSystemException {
        // Cleanup failure cannot undo publication.
      }
    }
  }
}

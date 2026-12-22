// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:path/path.dart' as p;

import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'skin_store.dart';
import 'skin_store_io.dart';

Directory _folder(IoSkinStore store, String path) {
  final normal = storePath(path);
  return Directory(
    store.root.isEmpty ? normal : p.join(store.root, normal.replaceFirst(RegExp(r'^/'), '')),
  );
}

Future<void> _publish(Directory target, Future<void> Function(Directory) build) async {
  await target.parent.create(recursive: true);
  final temp = await target.parent.createTemp('.studio-export-');
  try {
    final stage = await Directory(p.join(temp.path, 'export')).create();
    await build(stage);
    if (FileSystemEntity.typeSync(target.path, followLinks: false) !=
        FileSystemEntityType.notFound) {
      throw const CoreError('Choose a new folder name; the target exists');
    }
    stage.renameSync(target.path);
  } finally {
    try {
      await temp.delete(recursive: true);
    } on FileSystemException {
      // A failure removing the staging directory must not invalidate a committed export.
    }
  }
}

Future<bool> writeLayout(
  SkinStore store,
  String output,
  PluginFiles data,
  Future<void> Function() verify,
) async {
  if (store is! IoSkinStore) return false;
  await _publish(_folder(store, output), (stage) async {
    await _writeFiles(stage, data);
    await verify();
  });
  return true;
}

Future<void> _writeFiles(Directory stage, PluginFiles data) async {
  if (data.containsKey('layout.json')) await Directory(p.join(stage.path, 'resources')).create();
  for (final entry in data.entries) {
    final file = File(p.join(stage.path, entry.key));
    if (!p.isWithin(stage.path, file.path)) throw const CoreError('Invalid layout path');
    await file.parent.create(recursive: true);
    await file.create(exclusive: true);
    await file.writeAsBytes(entry.value, flush: true);
  }
}

Future<void> _copy(Directory source, Directory out, {String? omit}) async {
  await for (final item in source.list(followLinks: false)) {
    final name = p.basename(item.path);
    if (const {'.git', '.DS_Store', '__MACOSX'}.contains(name) ||
        (omit != null && p.equals(item.path, omit))) {
      continue;
    }
    final path = p.join(out.path, name);
    if (item is Directory) {
      await _copy(item, await Directory(path).create(), omit: omit);
    } else if (item is File) {
      await item.copy(path);
    } else {
      throw CoreError('Unsupported or linked resource: $name');
    }
  }
}

/// Export the edited skin alone if its original plugin folder is unavailable.
/// A plugin copy must retain binary permissions and every other skin. Never
/// remove a path derived from project metadata, even in a staging directory.
Future<String?> exportFolder(
  SkinStore store,
  String skin,
  String output,
  String? plugin,
  String relative,
  Future<void> Function(String) checkSource,
  Future<void> Function() verify,
  Future<PluginFiles> Function() asModular,
) async {
  if (store is! IoSkinStore) return null;
  final source = _folder(store, skin);
  Directory? original;
  var modular = false;
  String? omit;
  if (plugin != null && plugin.isNotEmpty && relative.isNotEmpty) {
    final folder = _folder(store, plugin);
    if (await folder.exists() && !await File(p.join(folder.path, 'TUI.json')).exists()) {
      if (relative.contains(RegExp(r'[:\\]')) ||
          relative
              .split('/')
              .any(
                (part) =>
                    part.isEmpty ||
                    part.startsWith('.') ||
                    part.endsWith(' ') ||
                    part.endsWith('.'),
              )) {
        throw const CoreError('Invalid project skin path');
      }
      await checkSource(plugin);
      if (await FileSystemEntity.type(folder.path, followLinks: false) !=
          FileSystemEntityType.directory) {
        throw const CoreError('Redirected plugin folder');
      }
      var cursor = folder.path;
      for (final part in relative.split('/')) {
        cursor = p.join(cursor, part);
        if (await FileSystemEntity.type(cursor, followLinks: false) !=
            FileSystemEntityType.directory) {
          throw const CoreError('Original plugin skin is missing or redirected');
        }
      }
      final native =
          await FileSystemEntity.type(p.join(cursor, 'TUI.json'), followLinks: false) ==
          FileSystemEntityType.file;
      modular =
          await FileSystemEntity.type(p.join(cursor, 'layout.json'), followLinks: false) ==
          FileSystemEntityType.file;
      if (native == modular) {
        throw const CoreError('Original plugin skin is missing or redirected');
      }
      original = folder;
      omit = cursor;
    }
  }
  await _publish(_folder(store, output), (stage) async {
    var target = stage;
    if (original != null) {
      await _copy(original, stage, omit: omit);
      target = await Directory(p.join(stage.path, relative)).create(recursive: true);
    }
    if (modular) {
      await _writeFiles(target, await asModular());
    } else {
      await _copy(source, target);
    }
    await verify();
  });
  return original == null ? 'skin' : 'plugin';
}

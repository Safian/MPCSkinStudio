// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:path/path.dart' as p;

import '../parameter_settings.dart';
import 'bridge_types.dart';
import 'lossless_json.dart';
import 'parameter_catalogue.dart';
import 'skin_projects.dart';
import 'skin_store.dart';

Future<Json> importProjectPath(
  SkinStore store,
  String folder,
  String source, {
  String? name,
}) async {
  final type = await FileSystemEntity.type(source, followLinks: false);
  if (type == FileSystemEntityType.directory) {
    return importPluginFolder(store, folder, source, name: name);
  }
  if (type != FileSystemEntityType.file) {
    throw const CoreError('Choose an existing ZIP, TUI.json or project folder.');
  }
  final fileName = p.basename(source);
  final isTui = fileName.toLowerCase() == 'tui.json';
  if (!isTui && !fileName.toLowerCase().endsWith('.zip')) {
    throw const CoreError('Choose a ZIP or TUI.json file.');
  }
  final bytes = await _readBounded(File(source), skinByteLimit);
  return isTui
      ? importTui(store, folder, bytes, source: source, name: name)
      : importSkin(store, folder, bytes, source: source, fileName: fileName, name: name);
}

Future<Uint8List> _readBounded(File file, int maximum) async {
  final length = await file.length();
  if (length > maximum) throw const CoreError('The selected files are too large.');
  final data = BytesBuilder(copy: false);
  await for (final block in file.openRead(0, length + 1)) {
    if (data.length + block.length > length) {
      throw const CoreError('The source changed during import. Try again.');
    }
    data.add(block);
  }
  if (data.length != length) throw const CoreError('The source changed during import. Try again.');
  return data.takeBytes();
}

Future<Json?> _readManifest(String path) async {
  final type = await FileSystemEntity.type(path, followLinks: false);
  if (type == FileSystemEntityType.notFound) return null;
  if (type != FileSystemEntityType.file) throw const CoreError('Invalid project manifest.');
  final document = jsonDecode(utf8.decode(await _readBounded(File(path), 8 * 1024 * 1024)));
  if (document is! Json || document['version'] != 1) {
    throw const CoreError('Invalid project manifest.');
  }
  return document;
}

/// Discover only skin locations in a plugin checkout. Plugin binaries and
/// unrelated resources never enter the editor or count towards its byte limit.
Future<Json> importPluginFolder(
  SkinStore store,
  String folder,
  String source, {
  String? name,
}) async {
  final directory = Directory(source);
  if (await FileSystemEntity.type(source, followLinks: false) != FileSystemEntityType.directory) {
    throw const CoreError('Choose an existing, non-linked plugin or skin folder.');
  }
  final root = await directory.resolveSymbolicLinks();
  final markers = <String>[];
  Future<void> scan(Directory dir, int depth) async {
    final children = <Directory>[];
    await for (final entity in dir.list(followLinks: false)) {
      final leaf = p.basename(entity.path);
      if (leaf.startsWith('.') || leaf == '__MACOSX') continue;
      if (entity is Directory && depth < skinSearchDepth) {
        children.add(entity);
      } else if (entity is File && skinMarkerNames.contains(leaf)) {
        markers.add(p.split(p.relative(entity.path, from: root)).join('/'));
      }
    }
    for (final child in children) {
      await scan(child, depth + 1);
    }
  }

  final project = await _readManifest(p.join(root, 'project.json'));
  final theme = project == null ? null : await _readManifest(p.join(root, 'theme.json'));
  final workspace = project == null
      ? await _readManifest(p.join(root, 'studio-project.json'))
      : null;
  final List<String> skins;
  String? expectedRevision;
  Object? preview;
  if (project != null) {
    skins = const ['skin'];
    preview = project['parameterSettings'];
  } else if (workspace != null) {
    final history = workspace['history'], cursor = workspace['cursor'];
    if (history is! List || cursor is! int || cursor < 0 || cursor >= history.length) {
      throw const CoreError('Invalid active workspace snapshot.');
    }
    final row = history[cursor];
    if (row is! Json ||
        row['folder'] is! String ||
        row['revision'] is! String ||
        !RegExp(r'^snapshot-[1-9][0-9]*$').hasMatch(row['folder'] as String)) {
      throw const CoreError('Invalid active workspace snapshot.');
    }
    skins = [row['folder'] as String];
    expectedRevision = row['revision'] as String;
    final settings = workspace['parameterHistory'];
    if (settings is Json) {
      for (var index = cursor; index >= 0; index--) {
        if (!settings.containsKey(index.toString())) continue;
        preview = settings[index.toString()];
        break;
      }
    }
  } else {
    await scan(Directory(root), 0);
    skins = findSkinFolders(markers);
    if (skins.isEmpty) {
      throw const CoreError(
        'No MPC skin found. Select a folder containing TUI.json or a modular skin.',
      );
    }
  }
  final chosen = skins.first;
  final skin = chosen.isEmpty ? root : p.joinAll([root, ...chosen.split('/')]);
  if (!p.equals(root, skin) && !p.isWithin(root, skin)) {
    throw const CoreError('Invalid skin folder.');
  }
  final selected = Directory(skin);
  if (await FileSystemEntity.type(skin, followLinks: false) != FileSystemEntityType.directory ||
      !p.equals(await selected.resolveSymbolicLinks(), skin)) {
    throw const CoreError('The imported skin folder is missing or redirected.');
  }
  final contents = <String, Uint8List>{};
  var total = 0, count = 0;
  await for (final entity in selected.list(recursive: true, followLinks: false)) {
    if (++count > skinFileLimit) throw const CoreError('Too many files in the skin.');
    if (entity is Link) throw const CoreError('The skin contains a symbolic link.');
    if (entity is Directory) continue;
    if (entity is! File ||
        await FileSystemEntity.type(entity.path, followLinks: false) != FileSystemEntityType.file ||
        !p.equals(await entity.resolveSymbolicLinks(), entity.path)) {
      throw const CoreError('The skin contains a redirected or unsupported file.');
    }
    final relative = p.split(p.relative(entity.path, from: skin)).join('/');
    if (isIgnoredSkinPath(relative)) continue;
    final data = await _readBounded(entity, skinByteLimit - total);
    contents[relative] = data;
    total += data.length;
  }
  final base = p.basename(root);
  final storedName = project?['name'];
  final settings = <String, dynamic>{};
  if (project != null || workspace != null) {
    final catalogue = ParameterCatalogue.parse((project ?? workspace)?['parameterCatalogue'])
        .record;
    if (catalogue != null) settings['parameterCatalogue'] = catalogue;
    if (preview != null) {
      settings['parameterSettings'] = ParameterSettings.encode(ParameterSettings.decode(preview));
    }
  }
  return importSkinFiles(
    store,
    folder,
    contents,
    skins: skins,
    source: source,
    kind: project != null || workspace != null
        ? 'project'
        : chosen.isEmpty
        ? 'skin'
        : 'plugin',
    name: name ?? (storedName is String ? storedName : null),
    studio: project != null || workspace != null,
    expectedRevision: expectedRevision,
    projectSettings: settings,
    projectTheme: theme,
    fallback: const {'skin', 'plugin skins', 'skins'}.contains(base.toLowerCase())
        ? p.basename(p.dirname(root))
        : base,
  );
}

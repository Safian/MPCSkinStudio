// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:io';

import 'package:path/path.dart' as p;

import '../core/lossless_json.dart' show CoreError;
import '../mpc/mpc_remote_models.dart';

const bool localFsSupported = true;

Future<bool> _listable(String path) async {
  try {
    final dir = Directory(path);
    if (!await dir.exists()) return false;
    await dir.list().take(1).toList();
    return true;
  } catch (_) {
    return false;
  }
}

/// Well-known folders that exist and can be read (a sandboxed app only sees
/// the folders the user picked).
Future<List<({String label, String path})>> localQuickFolders() async {
  final home = Platform.environment['HOME'] ?? Platform.environment['USERPROFILE'];
  if (home == null) return const [];
  final candidates = <({String label, String path})>[
    (label: 'Home', path: home),
    (label: 'Desktop', path: p.join(home, 'Desktop')),
    (label: 'Downloads', path: p.join(home, 'Downloads')),
    (label: 'Music', path: p.join(home, 'Music')),
    (label: 'Documents', path: p.join(home, 'Documents')),
  ];
  return [
    for (final c in candidates)
      if (await _listable(c.path)) c,
  ];
}

Future<List<MpcFileEntry>> listLocalDirectory(String path) async {
  final entries = <MpcFileEntry>[];
  try {
    await for (final entity in Directory(path).list(followLinks: false)) {
      final name = p.basename(entity.path);
      if (name.startsWith('.')) continue;
      FileStat stat;
      try {
        stat = await entity.stat();
      } catch (_) {
        continue;
      }
      final isDir = stat.type == FileSystemEntityType.directory;
      entries.add(
        MpcFileEntry(
          name: name,
          remotePath: entity.path,
          isDirectory: isDir,
          sizeBytes: isDir ? 0 : stat.size,
          modifiedEpochSec: stat.modified.millisecondsSinceEpoch ~/ 1000,
        ),
      );
    }
  } on FileSystemException catch (error) {
    throw CoreError(
      'Could not open this folder on your computer: ${error.osError?.message ?? error.message}. '
      'Use "Choose folder…" to grant access.',
    );
  }
  entries.sort((a, b) {
    if (a.isDirectory != b.isDirectory) return a.isDirectory ? -1 : 1;
    return a.name.toLowerCase().compareTo(b.name.toLowerCase());
  });
  return entries;
}

void _validateLocalName(String name) {
  final trimmed = name.trim();
  if (trimmed.isEmpty || trimmed == '.' || trimmed == '..' || trimmed.contains('/') || trimmed.contains('\\')) {
    throw const CoreError('Enter a valid name without slashes.');
  }
}

Future<void> createLocalDirectory(String parent, String name) async {
  _validateLocalName(name);
  final dir = Directory(p.join(parent, name.trim()));
  if (await dir.exists()) throw CoreError('"${name.trim()}" already exists here.');
  await dir.create();
}

Future<void> renameLocalEntry(String path, String newName) async {
  _validateLocalName(newName);
  final target = p.join(p.dirname(path), newName.trim());
  if (target == path) return;
  if (await FileSystemEntity.type(target) != FileSystemEntityType.notFound &&
      target.toLowerCase() != path.toLowerCase()) {
    throw CoreError('"${newName.trim()}" already exists here.');
  }
  if (await FileSystemEntity.isDirectory(path)) {
    await Directory(path).rename(target);
  } else {
    await File(path).rename(target);
  }
}

Future<void> deleteLocalEntries(List<MpcFileEntry> entries) async {
  for (final entry in entries) {
    if (entry.isDirectory) {
      await Directory(entry.remotePath).delete(recursive: true);
    } else {
      await File(entry.remotePath).delete();
    }
  }
}

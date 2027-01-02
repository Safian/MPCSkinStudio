// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:path/path.dart' as p;

/// Only private undo copies of autosaved projects participate. Never infer
/// ownership of an old recovery folder from its name in the shared OS temp.
class UndoFolders {
  UndoFolders(String root) : _base = root.isEmpty ? null : Directory(p.join(root, 'undo')) {
    if (_base != null) unawaited(_sweep(_base));
  }

  final Directory? _base;
  final _owned = <Directory, RandomAccessFile>{};
  static final _name = RegExp(r'^(?:synthyboy-studio|studio-initial)-(\d+)-[a-zA-Z0-9]+$');
  static File _lease(Directory folder) => File(p.join(folder.path, '.studio-undo-v1'));

  Future<String> create(String prefix) async {
    final base = _base ?? Directory.systemTemp;
    await base.create(recursive: true);
    final folder = await base.createTemp('$prefix$pid-');
    final handle = await _lease(folder).open(mode: FileMode.append);
    try {
      await handle.lock(FileLock.exclusive);
      _owned[folder] = handle;
      return folder.path.replaceAll('\\', '/');
    } catch (_) {
      await handle.close();
      rethrow;
    }
  }

  // Empty leases are recovery data. Set the byte only after projectSave
  // returns, and remove it before committing another edit to the document.
  void markSaved(bool saved) {
    for (final handle in _owned.values) {
      if (saved) {
        if (handle.lengthSync() == 0) handle.writeByteSync(1);
      } else {
        handle.truncateSync(0);
        handle.setPositionSync(0);
      }
    }
  }

  static const _noteName = '.studio-undo-unsaved.json';
  static final _snapshot = RegExp(r'^(initial|(?:snapshot|ai-draft|art-draft)-\d+)$');

  /// Records which snapshot holds edits that could not be saved, so that a later start can
  /// bring them back.
  Future<void> noteUnsaved(String snapshot, String name) async {
    for (final folder in _owned.keys) {
      if (!p.isWithin(folder.path, snapshot)) continue;
      await File(p.join(folder.path, _noteName)).writeAsString(
        jsonEncode({'name': name, 'snapshot': p.basename(snapshot)}),
        flush: true,
      );
    }
  }

  /// The user discarded the unsaved edits, so a later start must not bring them back.
  Future<void> forgetUnsaved() async {
    for (final folder in _owned.keys) {
      final note = File(p.join(folder.path, _noteName));
      if (await note.exists()) await note.delete();
    }
  }

  /// Unsaved edits that an earlier run left behind.
  static Future<List<({String folder, String snapshot, String name})>> orphans(String root) async {
    final found = <({String folder, String snapshot, String name})>[];
    final base = Directory(p.join(root, 'undo'));
    if (root.isEmpty || !await base.exists()) return found;
    await for (final folder in base.list(followLinks: false)) {
      if (folder is! Directory) continue;
      final match = _name.firstMatch(p.basename(folder.path));
      if (match == null || match[1] == '$pid') continue;
      try {
        final lease = _lease(folder);
        final note = File(p.join(folder.path, _noteName));
        if (!await lease.exists() || !await note.exists()) continue;
        final handle = await lease.open(mode: FileMode.append);
        try {
          // A running instance holds the lock; a saved copy has its byte set.
          await handle.lock(FileLock.exclusive);
          if (await handle.length() != 0) continue;
        } finally {
          await handle.close();
        }
        final data = jsonDecode(await note.readAsString()) as Map<String, dynamic>;
        final name = data['name'], snapshot = data['snapshot'];
        if (name is! String || snapshot is! String || !_snapshot.hasMatch(snapshot)) continue;
        final path = p.join(folder.path, snapshot);
        if (!await Directory(path).exists()) continue;
        found.add((
          folder: folder.path.replaceAll('\\', '/'),
          snapshot: path.replaceAll('\\', '/'),
          name: name,
        ));
      } on FileSystemException {
        // A live owner or an inaccessible folder.
      } on FormatException {
        // A note cut short; the snapshots stay where they are.
      }
    }
    return found;
  }

  static Future<void> discard(String folder) => _discard(Directory(folder));

  Future<void> release({required bool saved, String? nextPath}) async {
    final previous = Map.of(_owned);
    _owned.clear();
    for (final entry in previous.entries) {
      final root = entry.key.path;
      final keep =
          !saved ||
          (nextPath != null &&
              (p.equals(root, nextPath) ||
                  p.isWithin(root, nextPath) ||
                  p.isWithin(nextPath, root)));
      try {
        try {
          if (keep) entry.value.truncateSync(0);
        } finally {
          await entry.value.close();
        }
        if (!keep) await _discard(entry.key);
      } on FileSystemException {
        // Leave uncertain copies in place and still release the other leases.
      }
    }
  }

  static Future<void> _sweep(Directory base) async {
    try {
      await for (final folder in base.list(followLinks: false)) {
        if (folder is! Directory) continue;
        final match = _name.firstMatch(p.basename(folder.path));
        // POSIX locks belong to the process, including its other isolates.
        if (match == null || match[1] == '$pid') continue;
        try {
          final file = _lease(folder);
          if (await FileSystemEntity.type(file.path, followLinks: false) !=
              FileSystemEntityType.file) {
            final stat = await folder.stat();
            if (DateTime.now().difference(stat.modified) > const Duration(hours: 24) &&
                await folder.list(followLinks: false).isEmpty) {
              await folder.delete();
            }
            continue;
          }
          final handle = await file.open(mode: FileMode.append);
          try {
            await handle.lock(FileLock.exclusive);
            if (await handle.length() != 1) continue;
            await handle.setPosition(0);
            if (await handle.readByte() != 1) continue;
          } finally {
            await handle.close();
          }
          await _discard(folder);
        } on FileSystemException {
          // A live owner, another collector or an inaccessible folder.
        }
      }
    } on FileSystemException {
      // No previous undo store or no access to it.
    }
  }

  static Future<void> _discard(Directory folder) async {
    try {
      await for (final child in folder.list(followLinks: false)) {
        if (child is File &&
            (child.path == _lease(folder).path || p.basename(child.path) == _noteName)) {
          continue;
        }
        if (child is! Directory || !_snapshot.hasMatch(p.basename(child.path))) {
          return;
        }
      }
      await folder.delete(recursive: true);
    } on FileSystemException {
      // Cleanup cannot fail a successful save.
    }
  }
}

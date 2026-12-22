// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The skin store on a real file system (macOS, Windows, Linux, iOS). With an empty [root] a store path is the
// absolute file path itself, so the Python tools and the Dart core see the same files.
import 'dart:io';
import 'dart:typed_data';

import 'package:path/path.dart' as p;

import 'skin_store.dart';

class IoSkinStore implements SnapshotStore {
  IoSkinStore([this.root = '']);
  final String root;

  String _real(String path) {
    final normal = storePath(path);
    if (root.isEmpty) return normal;
    final joined = p.normalize(p.join(root, normal.startsWith('/') ? normal.substring(1) : normal));
    if (!p.equals(root, joined) && !p.isWithin(root, joined)) {
      throw StateError('Path escapes the store root: $path');
    }
    return joined;
  }

  String _store(String real) {
    final normal = real.replaceAll('\\', '/');
    if (root.isEmpty) return normal;
    final base = root.replaceAll('\\', '/');
    return '/${p.posix.relative(normal, from: base)}';
  }

  @override
  Future<Uint8List?> read(String path) async {
    final file = File(_real(path));
    return await file.exists() ? await file.readAsBytes() : null;
  }

  @override
  Future<void> write(String path, List<int> bytes) => _write(path, bytes, exclusive: false);

  @override
  Future<void> writeNew(String path, List<int> bytes) => _write(path, bytes, exclusive: true);

  Future<void> _write(String path, List<int> bytes, {required bool exclusive}) async {
    final file = File(_real(path));
    await file.parent.create(recursive: true);
    // Isolate concurrent checkpoint writes. A neighbouring "*.partial" can
    // itself belong to the imported skin and must never be truncated.
    final stage = await file.parent.createTemp('.studio-write-');
    try {
      final partial = File(p.join(stage.path, 'data'));
      await partial.writeAsBytes(bytes, flush: true);
      if (exclusive) {
        // Reserve only once all bytes are ready. Failed reservations must
        // never remove an existing export owned by somebody else.
        file.createSync(exclusive: true);
        try {
          partial.renameSync(file.path);
        } catch (_) {
          file.deleteSync();
          rethrow;
        }
      } else {
        await partial.rename(file.path);
      }
    } finally {
      await _discard(stage);
    }
  }

  Future<void> _discard(Directory stage) async {
    try {
      await stage.delete(recursive: true);
    } on FileSystemException {
      // Cleanup must not mask a failed write or report a committed save as failed.
    }
  }

  // Never descend into an in-flight write or a stage left behind by a crash.
  Stream<File> _files(Directory root) async* {
    final pending = [root];
    while (pending.isNotEmpty) {
      await for (final entity in pending.removeLast().list(followLinks: false)) {
        if (entity is File) yield entity;
        if (entity is Directory && !p.basename(entity.path).startsWith('.studio-write-')) {
          pending.add(entity);
        }
      }
    }
  }

  @override
  Future<List<String>> list(String prefix) async {
    final directory = Directory(_real(prefix));
    if (!await directory.exists()) return [];
    final result = <String>[];
    await for (final file in _files(directory)) {
      result.add(_store(file.path));
    }
    return result..sort();
  }

  @override
  Future<void> delete(String prefix) async {
    final path = _real(prefix);
    if (await FileSystemEntity.isDirectory(path)) {
      await Directory(path).delete(recursive: true);
    } else if (await File(path).exists()) {
      await File(path).delete();
    }
  }

  @override
  Future<bool> exists(String path) async {
    final real = _real(path);
    if (await File(real).exists()) return true;
    final directory = Directory(real);
    if (!await directory.exists()) return false;
    return !await _files(directory).isEmpty;
  }

  // POSIX advisory locks are process-wide. Guard same-isolate editors as
  // well, before opening the descriptor, since closing it can release a lock.
  static final _saving = <String>{};

  @override
  Future<void> withProjectLock(String target, Future<void> Function() save) async {
    final parent = await Directory(_real(target)).parent.resolveSymbolicLinks();
    final path = p.join(parent, '.studio-save.lock');
    if (!_saving.add(path)) throw StateError('Project is being saved by another editor.');
    try {
      // Keep a stable inode across saves. Closing the handle, including on an
      // app crash, releases the OS lock without requiring stale-file cleanup.
      final handle = await File(path).open(mode: FileMode.append);
      try {
        try {
          await handle.lock(FileLock.exclusive);
        } on FileSystemException {
          throw StateError('Cannot lock project for autosave. Another editor may be saving it.');
        }
        await save();
      } finally {
        await handle.close();
      }
    } finally {
      _saving.remove(path);
    }
  }

  Directory _backup(Directory destination) => Directory('${destination.path}.studio-previous');

  @override
  Future<void> recoverTree(String target) async {
    final destination = Directory(_real(target));
    final backup = _backup(destination);
    // Keep the two renames synchronous so a concurrent refresh in this isolate
    // cannot mistake an in-progress save for a crash.
    if (!destination.existsSync() && backup.existsSync()) backup.renameSync(destination.path);
  }

  @override
  Future<void> replaceTree(String target, Map<String, String> sources) async {
    await recoverTree(target);
    await _publish(target, sources, replace: true);
  }

  @override
  Future<void> copyTree(String from, String to) async {
    await _publish(to, await copySources(this, from, to), replace: false);
  }

  @override
  Future<void> stageResources(String target, Map<String, String> sources) =>
      _publish(target, sources, replace: false, scratch: true);

  Future<void> _publish(
    String target,
    Map<String, String> sources, {
    required bool replace,
    bool scratch = false,
  }) async {
    // The source can be on a different volume. Only rename a sibling of
    // the output so the final path is never visible until all writes succeed.
    final destination = Directory(_real(target));
    await destination.parent.create(recursive: true);
    final backup = _backup(destination);
    final stage = await destination.parent.createTemp('.skin-saving-');
    try {
      final parents = <String, Future<void>>{};
      await forEachFile(sources.entries, (entry) async {
        final file = File(p.normalize(p.join(stage.path, entry.key)));
        if (!p.isWithin(stage.path, file.path)) throw StateError('Invalid project file path.');
        final parent = file.parent;
        if (parent.path != stage.path) {
          await parents.putIfAbsent(parent.path, () async {
            await parent.create(recursive: true);
          });
        }
        if (scratch) {
          // A private undo snapshot is never a user checkpoint. The OS can
          // copy its artwork without a round trip through the Dart heap.
          // No hard links: subsequent edits cannot mutate an older revision.
          await File(_real(entry.value)).copy(file.path);
        } else {
          // Preserve durability for project saves and permanent copies.
          final bytes = await read(entry.value);
          if (bytes == null) {
            throw StateError('Source file disappeared during publish: ${entry.value}');
          }
          await file.writeAsBytes(bytes, flush: true);
        }
      });
      if (!replace) {
        if (FileSystemEntity.typeSync(destination.path, followLinks: false) !=
            FileSystemEntityType.notFound) {
          throw StateError('Choose a new project directory.');
        }
        stage.renameSync(destination.path);
        return;
      }
      // A backup alongside a complete target survived a previously committed save.
      if (backup.existsSync() && destination.existsSync()) backup.deleteSync(recursive: true);
      if (destination.existsSync()) destination.renameSync(backup.path);
      try {
        stage.renameSync(destination.path);
      } catch (_) {
        await recoverTree(target);
        rethrow;
      }
    } finally {
      if (stage.existsSync()) {
        await _discard(stage);
      } else if (replace && backup.existsSync() && destination.existsSync()) {
        // Detach the backup synchronously before asynchronous deletion so a
        // subsequent swap cannot accidentally lose its own recovery copy.
        try {
          final retired = backup.renameSync(stage.path);
          await _discard(retired);
        } on FileSystemException {
          // A committed backup can be retired by the next save.
        }
      }
    }
  }
}

/// The folder that holds the Studio's projects on this machine; `~/.synthyboy-skin-studio` on desktop.
String desktopRoot() {
  final home = Platform.environment['HOME'] ?? Platform.environment['USERPROFILE'] ?? '.';
  return p.join(home, '.synthyboy-skin-studio').replaceAll('\\', '/');
}

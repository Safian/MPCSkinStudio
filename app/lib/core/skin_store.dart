// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Where the standalone core keeps skins: a folder tree of files addressed by posix path strings. The core never
// touches dart:io; the app picks an implementation (real files on desktop and iOS, IndexedDB in the browser).
import 'dart:typed_data';

import 'package:path/path.dart' as p;

abstract class SkinStore {
  /// The bytes of the file at [path], or null when there is none.
  Future<Uint8List?> read(String path);

  /// Writes [bytes] to [path], creating the folders above it.
  Future<void> write(String path, List<int> bytes);

  /// Creates a new export without overwriting an existing file or folder.
  Future<void> writeNew(String path, List<int> bytes);

  /// Every file path under the folder [prefix] (recursive, posix, sorted); the paths include the prefix.
  Future<List<String>> list(String prefix);

  /// Removes the file at [prefix] or the whole folder tree below it.
  Future<void> delete(String prefix);

  /// True for a file, or for a folder that holds at least one file.
  Future<bool> exists(String path);

  /// Publishes a complete copy of [from] under a new [to]. Never merge a
  /// partially copied project into an existing directory, even on failure.
  Future<void> copyTree(String from, String to);

  /// Keep an optimistic revision check and publication together across writers.
  Future<void> withProjectLock(String target, Future<void> Function() save);

  /// Restore the previous tree after an interrupted swap, if needed.
  Future<void> recoverTree(String target);

  /// Replace the destination as a unit. Keys are relative names, values are source paths.
  Future<void> replaceTree(String target, Map<String, String> sources);
}

/// Fast path for a fresh working snapshot, never for a durable export.
/// Implementations publish all validated relative paths or fail as a unit.
abstract interface class SnapshotStore implements SkinStore {
  Future<void> stageResources(String target, Map<String, String> sources);
}

/// Limit open files and in-flight writes, including on failure. Future.wait
/// drains every worker before callers are allowed to remove a failed stage.
Future<void> forEachFile<T>(Iterable<T> entries, Future<void> Function(T) action) async {
  final iterator = entries.iterator;
  var failed = false;
  Future<void> worker() async {
    while (!failed && iterator.moveNext()) {
      try {
        await action(iterator.current);
      } catch (_) {
        failed = true;
        rethrow;
      }
    }
  }

  await Future.wait([for (var i = 0; i < 4; i++) worker()]);
}

/// Collect source paths before staging a new copy, including when the
/// destination is on another volume. A missing source is not an empty project.
Future<Map<String, String>> copySources(SkinStore store, String from, String to) async {
  final source = storePath(from), target = storePath(to);
  if (storeWithin(source, target) || storeWithin(target, source)) {
    throw StateError('Project folders must not overlap.');
  }
  final files = await store.list(source);
  if (files.isEmpty) throw StateError('No files to copy.');
  return {for (final file in files) storeRelative(source, file): file};
}

/// Normalised posix form of a store path: no `.` or `..` segments, no trailing slash.
String storePath(String path) {
  final normal = p.posix.normalize(path.replaceAll('\\', '/'));
  return normal.length > 1 && normal.endsWith('/')
      ? normal.substring(0, normal.length - 1)
      : normal;
}

/// The store path of [child] below [folder].
String storeJoin(String folder, String child) => storePath(p.posix.join(folder, child));

/// [path] relative to [folder] (both normalised store paths).
String storeRelative(String folder, String path) => p.posix.relative(path, from: folder);

/// True when [path] is [folder] or lies below it.
bool storeWithin(String folder, String path) =>
    p.posix.equals(folder, path) || p.posix.isWithin(folder, path);

/// Orders two relative paths like Python's `sorted(Path.rglob)`: segment by segment, not as one string.
int comparePathParts(String a, String b) {
  final x = a.split('/'), y = b.split('/');
  for (var i = 0; i < x.length && i < y.length; i++) {
    if (x[i] == y[i]) continue;
    // Python compares Unicode code points; String.compareTo uses UTF-16
    // code units, placing some supplementary characters before BMP names.
    final left = x[i].runes.iterator, right = y[i].runes.iterator;
    while (left.moveNext()) {
      if (!right.moveNext()) return 1;
      final order = left.current.compareTo(right.current);
      if (order != 0) return order;
    }
    return -1;
  }
  return x.length.compareTo(y.length);
}

/// A store held in memory (tests, the parity check, short-lived work).
class MemorySkinStore implements SkinStore {
  final Map<String, Uint8List> files = {};

  @override
  Future<Uint8List?> read(String path) async => files[storePath(path)];

  @override
  Future<void> write(String path, List<int> bytes) async {
    files[storePath(path)] = Uint8List.fromList(bytes);
  }

  @override
  Future<void> writeNew(String path, List<int> bytes) async {
    final target = storePath(path);
    if (files.keys.any((key) => storeWithin(target, key))) {
      throw StateError('Choose a new file.');
    }
    files[target] = Uint8List.fromList(bytes);
  }

  @override
  Future<List<String>> list(String prefix) async {
    final folder = storePath(prefix);
    final start = folder.endsWith('/') ? folder : '$folder/';
    return files.keys.where((key) => key.startsWith(start)).toList()..sort();
  }

  @override
  Future<void> delete(String prefix) async {
    final target = storePath(prefix);
    files.removeWhere((key, _) => storeWithin(target, key));
  }

  @override
  Future<bool> exists(String path) async {
    final target = storePath(path);
    return files.containsKey(target) || files.keys.any((key) => p.posix.isWithin(target, key));
  }

  final _saving = <String>{};

  @override
  Future<void> withProjectLock(String target, Future<void> Function() save) async {
    if (!_saving.add(target)) throw StateError('Project is being saved by another editor.');
    try {
      await save();
    } finally {
      _saving.remove(target);
    }
  }

  @override
  Future<void> recoverTree(String target) async {}

  @override
  Future<void> replaceTree(String target, Map<String, String> sources) async {
    final replacement = {
      for (final entry in sources.entries)
        storeJoin(target, entry.key): Uint8List.fromList((await read(entry.value))!),
    };
    files.removeWhere((key, _) => storeWithin(target, key));
    files.addAll(replacement);
  }

  @override
  Future<void> copyTree(String from, String to) async {
    final sources = await copySources(this, from, to);
    final target = storePath(to);
    if (files.keys.any((key) => storeWithin(target, key))) {
      throw StateError('Choose a new project directory.');
    }
    files.addAll({
      for (final entry in sources.entries)
        storeJoin(target, entry.key): Uint8List.fromList(files[entry.value]!),
    });
  }
}

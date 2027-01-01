// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Reading, writing and publishing skin folders in a store: ports of the file-level helpers of skin_document.py
// (`revision`, `layout_format`) and skin_layout.py (`NATIVE`, `copy_resources`, `publish`).
import 'dart:convert';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';
import 'package:path/path.dart' as p;

import 'lossless_json.dart';
import 'skin_store.dart';

/// Native touchscreen layout and its optional hardware assignment file.
const nativeFiles = ['TUI.json', 'Q-Links.json'];

const _resourceSuffixes = {
  '.json',
  '.png',
  '.jpg',
  '.jpeg',
  '.bmp',
  '.gif',
  '.ttf',
  '.otf',
  '.svg',
  '.webp',
};

const _ignoredNames = {'.DS_Store', '__MACOSX', '.git', '.gitignore', 'Thumbs.db', 'desktop.ini'};

/// Files that a computer or a repository leaves next to a skin. They are not part of it: they are
/// not imported, copied or hashed.
bool isIgnoredSkinPath(String relative) {
  final parts = relative.split('/');
  final name = parts.last.toLowerCase();
  return parts.any(_ignoredNames.contains) ||
      parts.last.startsWith('._') ||
      name.endsWith('.md') ||
      name.endsWith('.txt');
}

/// A short-lived read view for a single inspection or projection. Reuse
/// the exact document bytes hashed in this scan. Never cache across edits,
/// since another editor can change a file without changing its size.
class _DocumentView extends MemorySkinStore {
  _DocumentView(this.source, this.root);
  final SkinStore source;
  final String root;
  final names = <String>{};
  int remaining = 16 * 1024 * 1024;

  void remember(String path, Uint8List bytes) {
    names.add(path);
    if (path.endsWith('.json') && bytes.length <= remaining) {
      files[path] = bytes;
      remaining -= bytes.length;
    }
  }

  @override
  Future<Uint8List?> read(String path) async {
    final key = storePath(path);
    if (!names.contains(key)) return null;
    return files[key] ?? await source.read(key);
  }

  @override
  Future<List<String>> list(String prefix) async {
    final folder = storePath(prefix);
    return names.where((key) => folder == root || p.posix.isWithin(folder, key)).toList()..sort();
  }
}

Future<(String, SkinStore)> documentSnapshot(SkinStore store, String source) async {
  final root = storePath(source);
  final view = _DocumentView(store, root);
  final hash = await _scan(store, root, view);
  return (hash, view);
}

Future<String> revision(SkinStore store, String source) => _scan(store, storePath(source), null);

Future<String> _scan(SkinStore store, String root, _DocumentView? view) async {
  final files = await store.list(root);
  if (files.isEmpty) throw const CoreError('Unsafe or missing document directory');
  final relative = [
    for (final file in files)
      if (!isIgnoredSkinPath(storeRelative(root, file))) storeRelative(root, file),
  ]..sort(comparePathParts);
  final digests = <String, List<int>>{};
  await forEachFile(relative, (name) async {
    final path = storeJoin(root, name);
    final bytes = await store.read(path);
    if (bytes == null) throw CoreError('Document changed while computing revision: $name');
    view?.remember(path, bytes);
    digests[name] = sha256.convert(bytes).bytes;
  });
  // Completion order varies. Hash names and digests in canonical path order.
  final input = BytesBuilder();
  for (final name in relative) {
    final encoded = utf8.encode(name);
    // dart2js has no setUint64. Keep the eight-byte big-endian prefix on all platforms.
    final length = ByteData(8)
      ..setUint32(0, encoded.length ~/ 0x100000000)
      ..setUint32(4, encoded.length & 0xffffffff);
    input.add(length.buffer.asUint8List());
    input.add(encoded);
    input.add(digests[name]!);
  }
  return sha256.convert(input.toBytes()).toString();
}

/// "native" or "modular"; raises when both or neither layout is present.
Future<String> layoutFormat(SkinStore store, String root) async {
  // Probe file names, not the contents of potentially large TUI and Q-Link files.
  final folder = storePath(root);
  final files = (await store.list(folder)).toSet();
  final native = files.contains(storeJoin(folder, nativeFiles.first));
  final links = storeJoin(folder, nativeFiles.last);
  if (files.any((file) => file != links && file.toLowerCase() == links.toLowerCase())) {
    throw const CoreError('Use the exact Q-Links.json file name.');
  }
  final modular = files.contains(storeJoin(folder, 'layout.json'));
  if (native == modular || (modular && files.contains(links))) {
    throw const CoreError('Ambiguous or absent layout');
  }
  return native ? 'native' : 'modular';
}

/// The native layout only: the standalone core does not read the modular split layout.
Future<void> requireNative(SkinStore store, String root) async {
  if (await layoutFormat(store, root) != 'native') {
    throw const CoreError('Not available in the standalone app: the modular layout');
  }
}

/// Absence is distinct from an empty, unreadable or malformed assignment file.
Future<Obj?> readQLinks(SkinStore store, String path) async {
  final bytes = await store.read(path);
  if (bytes == null) return null;
  final doc = loads(decodeUtf8(bytes, path));
  if (doc is! Obj) throw const CoreError('Invalid Q-Links.json document.');
  return doc;
}

Future<Object?> readDoc(SkinStore store, String path) async {
  final bytes = await store.read(path);
  if (bytes == null) throw CoreError('Missing or unsafe file: $path');
  return loads(decodeUtf8(bytes, path));
}

String decodeUtf8(Uint8List bytes, String path) {
  try {
    return utf8.decode(bytes);
  } on FormatException {
    throw CoreError('Not valid UTF-8 text: $path');
  }
}

Future<void> writeDoc(SkinStore store, String path, Object? value) =>
    store.write(path, dumpsBytes(value));

/// Copies the files of [src] below [dst] (only skin resources; the first path segments in [excluded] are skipped).
Future<void> copyResources(
  SkinStore store,
  String src,
  String dst, {
  Set<String> excluded = const {},
  bool scratch = false,
}) async {
  final root = storePath(src);
  final entries = <String, String>{};
  for (final file in await store.list(root)) {
    final relative = storeRelative(root, file);
    if (excluded.contains(relative.split('/').first) || isIgnoredSkinPath(relative)) continue;
    if (!_resourceSuffixes.contains(p.posix.extension(relative).toLowerCase())) {
      throw CoreError('unexpected skin resource: $file');
    }
    entries[relative] = file;
  }
  if (scratch && store is SnapshotStore && entries.isNotEmpty) {
    await store.stageResources(dst, entries);
    return;
  }
  await forEachFile(entries.entries, (entry) async {
    final bytes = await store.read(entry.value);
    if (bytes == null) throw CoreError('Missing or unsafe file: ${entry.value}');
    await store.write(storeJoin(dst, entry.key), bytes);
  });
}

/// Runs [build] on a fresh folder [output]; the folder is removed again when it fails. Never writes in place.
Future<void> publish(
  SkinStore store,
  String output,
  String source,
  Future<void> Function(String stage) build,
) async {
  final out = storePath(output), src = storePath(source);
  if (storeWithin(src, out)) throw const CoreError('output must be outside source');
  if (await store.exists(out)) throw const CoreError('output already exists; use a new directory');
  try {
    await build(out);
  } catch (_) {
    await store.delete(out);
    rethrow;
  }
}

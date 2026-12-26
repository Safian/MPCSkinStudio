// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure-Dart skin transport abstraction and built-in implementations for local
// folders, simulated MPC stores, ZIP archives, and GitHub repositories.
import 'dart:convert';
import 'dart:math' show Random, min;
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:crypto/crypto.dart';
import 'package:path/path.dart' as p;

import 'github_exchange.dart';
import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'skin_projects.dart'
    show findSkinFolders, isIgnoredSkinPath, skinByteLimit, skinFileLimit, skinSearchDepth;
import 'skin_store.dart';

enum SkinConnectionKind { localFolder, zipArchive, github, mpcLan, simulatedMpc }

const _validLayouts = {'runtime', 'native', 'modular'};
final _backupIdPattern = RegExp(r'^([0-9a-f]{64})\.zip$');
final _sha256Hex = RegExp(r'^[0-9a-f]{64}$');

class SkinDiff {
  const SkinDiff({
    this.added = const [],
    this.modified = const [],
    this.removed = const [],
    this.unchanged = const [],
  });

  final List<String> added;
  final List<String> modified;
  final List<String> removed;
  final List<String> unchanged;

  bool get hasChanges => added.isNotEmpty || modified.isNotEmpty || removed.isNotEmpty;
  int get changedCount => added.length + modified.length + removed.length;

  String get summary {
    if (!hasChanges) {
      return unchanged.isEmpty ? 'No changes' : 'No changes (${unchanged.length} unchanged)';
    }
    final parts = <String>[
      if (added.isNotEmpty) '+${added.length} added',
      if (modified.isNotEmpty) '~${modified.length} modified',
      if (removed.isNotEmpty) '-${removed.length} removed',
      if (unchanged.isNotEmpty) '${unchanged.length} unchanged',
    ];
    return parts.join(', ');
  }

  static SkinDiff compute(PluginFiles local, PluginFiles remote) {
    final keys = <String>{...local.keys, ...remote.keys}.toList()..sort(comparePathParts);
    final added = <String>[];
    final modified = <String>[];
    final removed = <String>[];
    final unchanged = <String>[];
    for (final key in keys) {
      final l = local[key];
      final r = remote[key];
      if (l != null && r == null) {
        added.add(key);
      } else if (l == null && r != null) {
        removed.add(key);
      } else if (l != null && r != null) {
        if (_bytesEqual(l, r)) {
          unchanged.add(key);
        } else {
          modified.add(key);
        }
      }
    }
    return SkinDiff(
      added: List<String>.unmodifiable(added),
      modified: List<String>.unmodifiable(modified),
      removed: List<String>.unmodifiable(removed),
      unchanged: List<String>.unmodifiable(unchanged),
    );
  }
}

class SkinTarget {
  const SkinTarget({
    required this.id,
    required this.name,
    required this.location,
    required this.layout,
    this.supportsPush = true,
    this.supportsRestore = false,
  });

  final String id;
  final String name;
  final String location;

  /// `'runtime'`, `'native'`, or `'modular'`.
  final String layout;
  final bool supportsPush;
  final bool supportsRestore;
}

class SkinBackupRecord {
  const SkinBackupRecord({
    required this.id,
    required this.label,
    required this.timestamp,
    required this.fileCount,
  });

  final String id;
  final String label;
  final DateTime timestamp;
  final int fileCount;
}

abstract interface class SkinConnection {
  SkinConnectionKind get kind;
  String get label;
  bool get supportsBackup;
  Future<List<SkinTarget>> listTargets();
  Future<PluginFiles> pull(SkinTarget target);
  Future<SkinDiff> diff(SkinTarget target, PluginFiles local);
  Future<void> push(SkinTarget target, PluginFiles files, {bool createBackup = true});
  Future<List<SkinBackupRecord>> listBackups(SkinTarget target);
  Future<PluginFiles> restoreBackup(SkinTarget target, String backupId);
}

class StoreFolderConnection implements SkinConnection {
  StoreFolderConnection(
    this.store,
    String root, {
    this.kind = SkinConnectionKind.localFolder,
    String? label,
    String? backupRoot,
  }) : root = storePath(root),
       _backupRootOverride = backupRoot == null ? null : storePath(backupRoot),
       label =
           label ??
           (p.posix.basename(storePath(root)).isEmpty
               ? storePath(root)
               : p.posix.basename(storePath(root)));

  final SkinStore store;
  final String root;
  final String? _backupRootOverride;

  @override
  final SkinConnectionKind kind;

  @override
  final String label;

  @override
  bool get supportsBackup => true;

  String _backupRootFor(String targetPath) {
    if (_backupRootOverride != null) return _backupRootOverride;
    final candidate = storeJoin(root, '.studio-backups');
    if (storeWithin(targetPath, candidate)) {
      final parent = p.posix.dirname(targetPath);
      if (parent != '.' && parent != targetPath) {
        return storeJoin(parent, '.studio-backups');
      }
      return '$targetPath.studio-backups';
    }
    return candidate;
  }

  Future<String?> _detectLayout(String folder) async {
    final hasTui = await store.read(storeJoin(folder, 'TUI.json')) != null;
    final hasLayout = await store.read(storeJoin(folder, 'layout.json')) != null;
    if (hasTui && hasLayout) {
      throw CoreError('Ambiguous skin layout in $folder.');
    }
    if (hasLayout) return 'modular';
    if (hasTui) {
      return p.posix.basename(folder) == 'Plugin Skins' ? 'runtime' : 'native';
    }
    return null;
  }

  SkinTarget _targetFor(String folder, String layout) {
    final rel = folder == root ? '.' : storeRelative(root, folder);
    final base = p.posix.basename(folder);
    final parentName = p.posix.basename(p.posix.dirname(folder));
    final displayName = rel == '.'
        ? base
        : (parentName.isEmpty || parentName == '.')
        ? rel
        : '$parentName · $base';
    return SkinTarget(
      id: rel,
      name: displayName,
      location: folder,
      layout: layout,
      supportsPush: true,
      supportsRestore: true,
    );
  }

  @override
  Future<List<SkinTarget>> listTargets() async {
    final targets = <SkinTarget>[];
    final seen = <String>{};

    Future<void> probe(String folder) async {
      final normal = storePath(folder);
      if (!seen.add(normal)) return;
      final layout = await _detectLayout(normal);
      if (layout != null) targets.add(_targetFor(normal, layout));
    }

    await probe(root);
    await probe(storeJoin(root, 'Plugin Skins'));
    await probe(storeJoin(root, 'Data/Plugin Skins'));
    await probe(storeJoin(root, 'skin'));

    if (targets.isEmpty) {
      final all = await store.list(root);
      final filtered = <String>[];
      for (final file in all) {
        final rel = storeRelative(root, file);
        if (_isSkippedStoreRelative(rel)) continue;
        filtered.add(rel);
      }
      final candidateDirs = <String>{};
      for (final rel in filtered) {
        final parts = rel.split('/');
        if (parts.length - 1 > skinSearchDepth) continue;
        if (parts.last == 'TUI.json' || parts.last == 'layout.json') {
          final dir = parts.sublist(0, parts.length - 1).join('/');
          candidateDirs.add(dir.isEmpty ? root : storeJoin(root, dir));
        }
      }
      final sorted = candidateDirs.toList()..sort(comparePathParts);
      for (final dir in sorted) {
        await probe(dir);
      }
    }

    return targets;
  }

  String _resolveTargetPath(SkinTarget target) {
    final location = storePath(target.location);
    if (!storeWithin(root, location)) {
      throw CoreError('Target ${target.location} is outside $root.');
    }
    return location;
  }

  Future<PluginFiles> _readFolder(String folder) async {
    final paths = await store.list(folder);
    if (paths.length > skinFileLimit) throw const CoreError('Too many files in the skin.');
    final result = <String, Uint8List>{};
    var total = 0;
    for (final path in paths) {
      final rel = storeRelative(folder, path);
      if (_isSkippedStoreRelative(rel)) continue;
      if (!storeWithin(folder, path) || storeJoin(folder, rel) != path || rel.split('/').contains('..')) {
        throw CoreError('Invalid skin path: $rel');
      }
      final bytes = await store.read(path);
      if (bytes == null || (total += bytes.length) > skinByteLimit) {
        throw CoreError('Missing or oversized skin resource: $rel');
      }
      result[rel] = bytes;
    }
    return result;
  }

  @override
  Future<PluginFiles> pull(SkinTarget target) async {
    final folder = _resolveTargetPath(target);
    final files = await _readFolder(folder);
    if (!files.containsKey('TUI.json') && !files.containsKey('layout.json')) {
      throw CoreError('No MPC skin found at $folder.');
    }
    return files;
  }

  @override
  Future<SkinDiff> diff(SkinTarget target, PluginFiles local) async {
    final folder = _resolveTargetPath(target);
    final remote = await store.exists(folder) ? await _readFolder(folder) : const <String, Uint8List>{};
    return SkinDiff.compute(local, remote);
  }

  Future<void> _createBackup(SkinTarget target, String targetPath, PluginFiles existing) async {
    final backupDir = _backupRootFor(targetPath);
    final zipPrefix = target.layout == 'runtime' ? 'Plugin Skins/' : 'skin/';
    final archive = Archive();
    final keys = existing.keys.toList()..sort(comparePathParts);
    for (final name in keys) {
      archive.add(ArchiveFile.bytes('$zipPrefix$name', existing[name]!));
    }
    final zipBytes = ZipEncoder().encodeBytes(archive, modified: DateTime.utc(2000));
    final id = sha256.convert(zipBytes).toString();
    final zipPath = storeJoin(backupDir, '$id.zip');
    if (!await store.exists(zipPath)) {
      await store.writeNew(zipPath, zipBytes);
    }
    final verified = await store.read(zipPath);
    if (verified == null || sha256.convert(verified).toString() != id) {
      throw const CoreError('Skin backup verification failed.');
    }
    _decodeSkinZip(verified);
    final meta = {
      'id': id,
      'targetId': target.id,
      'label': target.name,
      'layout': target.layout,
      'timestamp': DateTime.now().toUtc().toIso8601String(),
      'fileCount': existing.length,
    };
    await store.write(storeJoin(backupDir, '$id.meta.json'), utf8.encode(jsonEncode(meta)));
  }

  @override
  Future<void> push(SkinTarget target, PluginFiles files, {bool createBackup = true}) async {
    _validatePushFiles(files, target.layout);
    final targetPath = _resolveTargetPath(target);
    await store.withProjectLock(targetPath, () async {
      await store.recoverTree(targetPath);
      if (createBackup && await store.exists(targetPath)) {
        final existing = await _readFolder(targetPath);
        if (existing.isNotEmpty) {
          await _createBackup(target, targetPath, existing);
        }
      }
      await _writeTargetFiles(targetPath, files);
    });
  }

  Future<void> _writeTargetFiles(String targetPath, PluginFiles files) async {
    final parent = p.posix.dirname(targetPath);
    final stage = storeJoin(
      parent == '.' ? '' : parent,
      '.studio-stage-${Random.secure().nextInt(1 << 30)}',
    );
    if (await store.exists(stage)) {
      throw const CoreError('Could not reserve a staging directory.');
    }
    try {
      final sources = <String, String>{};
      final keys = files.keys.toList()..sort(comparePathParts);
      for (final name in keys) {
        final stagedPath = storeJoin(stage, name);
        await store.writeNew(stagedPath, files[name]!);
        sources[name] = stagedPath;
      }
      await store.replaceTree(targetPath, sources);
    } finally {
      await store.delete(stage);
    }
  }

  @override
  Future<List<SkinBackupRecord>> listBackups(SkinTarget target) async {
    final targetPath = _resolveTargetPath(target);
    final backupDir = _backupRootFor(targetPath);
    final records = <SkinBackupRecord>[];
    for (final path in await store.list(backupDir)) {
      final rel = storeRelative(backupDir, path);
      final id = _backupIdPattern.firstMatch(rel)?.group(1);
      if (id == null) continue;
      final metaBytes = await store.read(storeJoin(backupDir, '$id.meta.json'));
      Map<String, dynamic>? meta;
      if (metaBytes != null) {
        try {
          final decoded = jsonDecode(utf8.decode(metaBytes));
          if (decoded is Map<String, dynamic>) meta = decoded;
        } catch (_) {
          // Ignore malformed sidecar and fall back to defaults.
        }
      }
      if (meta != null && meta['targetId'] is String && meta['targetId'] != target.id) {
        continue;
      }
      final parsedTime = meta?['timestamp'] is String
          ? DateTime.tryParse(meta!['timestamp'] as String)
          : null;
      final label = meta?['label'] is String && (meta!['label'] as String).isNotEmpty
          ? meta['label'] as String
          : target.name;
      var fileCount = meta?['fileCount'] is int ? meta!['fileCount'] as int : -1;
      if (fileCount < 0) {
        final zipBytes = await store.read(path);
        if (zipBytes != null) {
          try {
            fileCount = _zipEntryCount(zipBytes);
          } catch (_) {
            fileCount = 0;
          }
        } else {
          fileCount = 0;
        }
      }
      records.add(
        SkinBackupRecord(
          id: id,
          label: label,
          timestamp: parsedTime ?? DateTime.fromMillisecondsSinceEpoch(0, isUtc: true),
          fileCount: fileCount,
        ),
      );
    }
    records.sort((a, b) => b.timestamp.compareTo(a.timestamp));
    return records;
  }

  @override
  Future<PluginFiles> restoreBackup(SkinTarget target, String backupId) async {
    if (!_sha256Hex.hasMatch(backupId)) {
      throw const CoreError('Invalid backup identifier.');
    }
    final targetPath = _resolveTargetPath(target);
    final backupDir = _backupRootFor(targetPath);
    final zipPath = storeJoin(backupDir, '$backupId.zip');
    final zipBytes = await store.read(zipPath);
    if (zipBytes == null || sha256.convert(zipBytes).toString() != backupId) {
      throw const CoreError('Skin backup verification failed.');
    }
    final extracted = _decodeSkinZip(zipBytes);
    final folders = findSkinFolders(extracted.keys);
    if (folders.isEmpty) {
      throw const CoreError('The backup archive contains no valid MPC skin.');
    }
    final folder = folders.first;
    final prefix = folder.isEmpty ? '' : '$folder/';
    final restored = <String, Uint8List>{
      for (final entry in extracted.entries)
        if (entry.key.startsWith(prefix) && !isIgnoredSkinPath(entry.key.substring(prefix.length)))
          entry.key.substring(prefix.length): entry.value,
    };
    _validatePushFiles(restored, target.layout);
    await store.withProjectLock(targetPath, () async {
      await store.recoverTree(targetPath);
      await _writeTargetFiles(targetPath, restored);
    });
    return restored;
  }
}

class ZipArchiveConnection implements SkinConnection {
  ZipArchiveConnection({
    Uint8List? initialBytes,
    this.layout = 'runtime',
    this.label = 'ZIP archive',
  }) : _currentBytes = initialBytes == null ? null : Uint8List.fromList(initialBytes) {
    if (!_validLayouts.contains(layout)) {
      throw const CoreError('Unknown plugin ZIP layout.');
    }
  }

  final String layout;

  @override
  final String label;

  Uint8List? _currentBytes;
  Uint8List? _lastExportBytes;

  Uint8List? get lastExportBytes => _lastExportBytes;

  @override
  SkinConnectionKind get kind => SkinConnectionKind.zipArchive;

  @override
  bool get supportsBackup => false;

  String _defaultFolderFor(String targetLayout) =>
      targetLayout == 'runtime' ? 'Plugin Skins' : 'skin';

  @override
  Future<List<SkinTarget>> listTargets() async {
    final bytes = _currentBytes;
    if (bytes == null) {
      final folder = _defaultFolderFor(layout);
      return [
        SkinTarget(
          id: folder,
          name: label,
          location: folder,
          layout: layout,
          supportsPush: true,
          supportsRestore: false,
        ),
      ];
    }
    final files = _decodeSkinZip(bytes);
    final folders = findSkinFolders(files.keys);
    return [
      for (final folder in folders)
        SkinTarget(
          id: folder.isEmpty ? '.' : folder,
          name: folder.isEmpty ? label : folder,
          location: folder,
          layout: _detectZipFolderLayout(files, folder),
          supportsPush: true,
          supportsRestore: false,
        ),
    ];
  }

  String _detectZipFolderLayout(PluginFiles files, String folder) {
    final prefix = folder.isEmpty ? '' : '$folder/';
    if (files.containsKey('${prefix}layout.json')) return 'modular';
    if (p.posix.basename(folder) == 'Plugin Skins') return 'runtime';
    return 'native';
  }

  @override
  Future<PluginFiles> pull(SkinTarget target) async {
    final bytes = _currentBytes;
    if (bytes == null) {
      throw const CoreError('This ZIP archive has no skin data yet.');
    }
    final extracted = _decodeSkinZip(bytes);
    final folder = target.location == '.' ? '' : target.location;
    final prefix = folder.isEmpty ? '' : '$folder/';
    final result = <String, Uint8List>{};
    for (final entry in extracted.entries) {
      if (!entry.key.startsWith(prefix)) continue;
      final rel = entry.key.substring(prefix.length);
      if (rel.isEmpty || isIgnoredSkinPath(rel)) continue;
      result[rel] = entry.value;
    }
    if (!result.containsKey('TUI.json') && !result.containsKey('layout.json')) {
      throw CoreError('No MPC skin found in ZIP target ${target.name}.');
    }
    return result;
  }

  @override
  Future<SkinDiff> diff(SkinTarget target, PluginFiles local) async {
    if (_currentBytes == null) {
      return SkinDiff.compute(local, const {});
    }
    return SkinDiff.compute(local, await pull(target));
  }

  @override
  Future<void> push(SkinTarget target, PluginFiles files, {bool createBackup = true}) async {
    _validatePushFiles(files, target.layout);
    final folder = target.location == '.' ? '' : target.location;
    final prefix = folder.isEmpty ? '' : '$folder/';
    final archive = Archive();
    if (target.layout == 'modular' && !files.keys.any((name) => name.startsWith('resources/'))) {
      archive.add(ArchiveFile.directory('${prefix}resources/'));
    }
    final keys = files.keys.toList()..sort(comparePathParts);
    for (final name in keys) {
      archive.add(ArchiveFile.bytes('$prefix$name', files[name]!));
    }
    final encoded = ZipEncoder().encodeBytes(archive, modified: DateTime.utc(1980));
    _lastExportBytes = encoded;
    _currentBytes = encoded;
  }

  @override
  Future<List<SkinBackupRecord>> listBackups(SkinTarget target) async => const [];

  @override
  Future<PluginFiles> restoreBackup(SkinTarget target, String backupId) =>
      Future.error(const CoreError('ZIP archives do not store backups.'));
}

class GitHubSkinConnection implements SkinConnection {
  GitHubSkinConnection(
    this.exchange, {
    this.branch,
    String folder = '',
    this.layout = 'native',
    String? label,
  }) : folder = githubFolder(folder),
       label = label ?? '${exchange.repository.owner}/${exchange.repository.name}' {
    if (!_validLayouts.contains(layout)) {
      throw const CoreError('Unknown GitHub skin layout.');
    }
  }

  final GitHubExchange exchange;
  final String? branch;
  final String folder;
  final String layout;

  @override
  final String label;

  ({Uri url, bool opened})? _lastProposeResult;
  ({Uri url, bool opened})? get lastProposeResult => _lastProposeResult;

  @override
  SkinConnectionKind get kind => SkinConnectionKind.github;

  @override
  bool get supportsBackup => false;

  Future<(String root, List<String> folders, ZipDirectory zip)> _inspectArchive(
    Uint8List bytes,
  ) async {
    try {
      final zip = _readZipDirectory(bytes);
      final names = zip.fileHeaders.map((entry) => entry.filename).toList();
      final roots = {for (final name in names) name.split('/').first};
      if (roots.length != 1 || roots.single.isEmpty || !names.every((name) => name.contains('/'))) {
        throw const CoreError('Unexpected GitHub archive layout.');
      }
      final root = '${roots.single}/';
      final folders = findSkinFolders(names.map((name) => name.substring(root.length)));
      return (root, folders, zip);
    } on CoreError {
      rethrow;
    } catch (_) {
      throw const CoreError('GitHub did not return a readable archive.');
    }
  }

  String _targetLayout(Map<String, Uint8List> files, String targetFolder) {
    if (files.containsKey('layout.json')) return 'modular';
    if (p.posix.basename(targetFolder) == 'Plugin Skins') return 'runtime';
    return 'native';
  }

  @override
  Future<List<SkinTarget>> listTargets() async {
    final ref = await exchange.resolveRef(branch ?? '');
    final bytes = await exchange.archive(ref);
    final (root, folders, zip) = await _inspectArchive(bytes);
    final requested = folder == '.' ? '' : folder;
    final matching = folder.isEmpty
        ? folders
        : folders.where((candidate) => candidate == requested).toList();
    final names = zip.fileHeaders.map((e) => e.filename).toSet();
    return [
      for (final item in matching)
        SkinTarget(
          id: item.isEmpty ? '.' : item,
          name: item.isEmpty ? label : item,
          location: item,
          layout: names.contains('$root${item.isEmpty ? '' : '$item/'}layout.json')
              ? 'modular'
              : (p.posix.basename(item) == 'Plugin Skins' ? 'runtime' : 'native'),
          supportsPush: true,
          supportsRestore: false,
        ),
    ];
  }

  @override
  Future<PluginFiles> pull(SkinTarget target) async {
    final ref = await exchange.resolveRef(branch ?? '');
    final bytes = await exchange.archive(ref);
    final (root, folders, _) = await _inspectArchive(bytes);
    final targetFolder = target.location == '.' ? '' : target.location;
    if (!folders.contains(targetFolder)) {
      throw CoreError('Skin folder not found in repository: ${target.id}.');
    }
    final prefix = targetFolder.isEmpty ? root : '$root$targetFolder/';
    final exclude = <String>{
      for (final other in folders)
        if (other != targetFolder && other.isNotEmpty && '$root$other/'.startsWith(prefix))
          '$root$other/',
    };
    final extracted = _decodeSkinZip(bytes, prefix: prefix, exclude: exclude);
    final files = <String, Uint8List>{
      for (final entry in extracted.entries)
        if (!isIgnoredSkinPath(entry.key.substring(prefix.length)))
          entry.key.substring(prefix.length): entry.value,
    };
    if (!files.containsKey('TUI.json') && !files.containsKey('layout.json')) {
      throw CoreError('No MPC skin found at ${target.id}.');
    }
    // Verify detected layout matches expected usage cleanly if needed.
    _targetLayout(files, targetFolder);
    return files;
  }

  @override
  Future<SkinDiff> diff(SkinTarget target, PluginFiles local) async {
    final remote = await pull(target);
    return SkinDiff.compute(local, remote);
  }

  @override
  Future<void> push(SkinTarget target, PluginFiles files, {bool createBackup = true}) async {
    _validatePushFiles(files, target.layout);
    final destination = target.location.isEmpty || target.location == '.'
        ? (folder.isEmpty ? '.' : folder)
        : target.location;
    _lastProposeResult = await exchange.propose(
      base: branch ?? '',
      folder: destination,
      files: files,
      modular: target.layout == 'modular',
    );
  }

  @override
  Future<List<SkinBackupRecord>> listBackups(SkinTarget target) async => const [];

  @override
  Future<PluginFiles> restoreBackup(SkinTarget target, String backupId) =>
      Future.error(const CoreError('GitHub connections do not store local backups.'));
}

bool _bytesEqual(Uint8List a, Uint8List b) {
  if (identical(a, b)) return true;
  if (a.length != b.length) return false;
  for (var i = 0; i < a.length; i++) {
    if (a[i] != b[i]) return false;
  }
  return true;
}

bool _isSkippedStoreRelative(String rel) {
  final parts = rel.split('/');
  return parts.any(
    (part) =>
        part == '.studio-backups' ||
        part.startsWith('.studio-stage-') ||
        part.startsWith('.mpc-export-') ||
        part == '.DS_Store' ||
        part == '__MACOSX' ||
        part == '.git',
  );
}

void _validatePushFiles(PluginFiles files, String targetLayout) {
  if (files.isEmpty) {
    throw const CoreError('Cannot push an empty skin.');
  }
  if (files.length > skinFileLimit) {
    throw const CoreError('Too many files in the skin.');
  }
  var total = 0;
  for (final entry in files.entries) {
    final name = entry.key;
    final parts = name.split('/');
    if (name.startsWith('/') ||
        name.contains('\\') ||
        name.contains(':') ||
        name.contains('\x00') ||
        parts.any((part) => part.isEmpty || part == '.' || part == '..')) {
      throw CoreError('Invalid skin resource path: $name');
    }
    total += entry.value.length;
    if (total > skinByteLimit) {
      throw const CoreError('The skin exceeds the transfer size limit.');
    }
  }
  if (targetLayout == 'modular') {
    if (!files.containsKey('layout.json') || files.containsKey('TUI.json')) {
      throw const CoreError('Modular target requires layout.json without TUI.json.');
    }
  } else {
    if (!files.containsKey('TUI.json') || files.containsKey('layout.json')) {
      throw const CoreError('Native/runtime target requires TUI.json without layout.json.');
    }
  }
}

ZipDirectory _readZipDirectory(Uint8List bytes) {
  final zip = ZipDirectory()..read(InputMemoryStream(bytes));
  if (zip.filePosition < 0 || zip.totalCentralDirectoryEntries != zip.fileHeaders.length) {
    throw const CoreError('Missing or incomplete ZIP directory.');
  }
  return zip;
}

int _zipEntryCount(Uint8List bytes) {
  final zip = _readZipDirectory(bytes);
  return zip.fileHeaders.where((h) => !h.filename.endsWith('/')).length;
}

class _BoundedOutput extends OutputMemoryStream {
  _BoundedOutput({required this.maxBytes, super.size});

  final int maxBytes;
  int _written = 0;

  @override
  void writeByte(int value) {
    if (_written + 1 > maxBytes) throw const CoreError('The archive is too large.');
    _written += 1;
    super.writeByte(value);
  }

  @override
  void writeBytes(List<int> bytes, {int? length}) {
    final count = length ?? bytes.length;
    if (_written + count > maxBytes) throw const CoreError('The archive is too large.');
    _written += count;
    super.writeBytes(bytes, length: length);
  }
}

PluginFiles _decodeSkinZip(
  Uint8List bytes, {
  String? prefix,
  Set<String> exclude = const {},
}) {
  try {
    final all = _readZipDirectory(bytes).fileHeaders;
    final entries = prefix == null
        ? all
        : all.where((entry) {
            final name = entry.filename;
            if (!name.startsWith(prefix)) return false;
            var slash = prefix.length - 1;
            for (var depth = 0; depth < skinSearchDepth && exclude.isNotEmpty; depth++) {
              slash = name.indexOf('/', slash + 1);
              if (slash < 0) break;
              if (exclude.contains(name.substring(0, slash + 1))) return false;
            }
            return true;
          }).toList();
    if (entries.length > skinFileLimit) {
      throw const CoreError('The archive is too large.');
    }
    var total = 0;
    final names = <String>{};
    for (final entry in entries) {
      final name = entry.filename;
      if (!names.add(name)) throw const CoreError('The archive contains duplicate paths.');
      if (entry.uncompressedSize < 0 || entry.uncompressedSize > skinByteLimit - total) {
        throw const CoreError('The archive is too large.');
      }
      total += entry.uncompressedSize;
      final parts = (name.endsWith('/') ? name.substring(0, name.length - 1) : name).split('/');
      if (entry.file?.filename != name ||
          name.contains('\\') ||
          ((entry.externalFileAttributes >> 16) & 0xf000) == 0xa000 ||
          parts.any(
            (part) =>
                part.isEmpty ||
                part == '.' ||
                part == '..' ||
                part.contains(':') ||
                part.contains('\x00'),
          )) {
        throw const CoreError('The archive contains an unsafe path.');
      }
      if (entry.file!.uncompressedSize != entry.uncompressedSize) {
        throw CoreError('Inconsistent ZIP resource size: $name');
      }
      if ((entry.generalPurposeBitFlag & 1) != 0 || (entry.file!.flags & 1) != 0) {
        throw const CoreError('Encrypted ZIP files are not supported.');
      }
    }
    final extracted = <String, Uint8List>{};
    var actualTotal = 0;
    for (final entry in entries) {
      final name = entry.filename;
      if (name.endsWith('/')) continue;
      if (name.startsWith('__MACOSX/') || name.split('/').last == '.DS_Store') {
        continue;
      }
      final output = _BoundedOutput(
        maxBytes: skinByteLimit - actualTotal,
        size: min(entry.uncompressedSize + 1, 32768),
      );
      entry.file!.decompress(output);
      final data = output.getBytes();
      actualTotal += data.length;
      if (data.length != entry.uncompressedSize || getCrc32(data) != entry.crc32) {
        throw CoreError('Damaged ZIP resource: $name');
      }
      extracted[name] = data;
    }
    return extracted;
  } on CoreError {
    rethrow;
  } catch (_) {
    throw const CoreError('This file is not a readable ZIP archive.');
  }
}

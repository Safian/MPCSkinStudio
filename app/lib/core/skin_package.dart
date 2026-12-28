// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A portable Studio project ZIP. A native layout can be shared without making
// extra plugin metadata or claiming that it can be installed on hardware.
import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:crypto/crypto.dart';
import 'package:path/path.dart' as p;

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'skin_files.dart' as files;
import 'skin_store.dart';
import 'skin_validation.dart' as validation;

const studioManifest = 'studio-manifest.json';
const _folder = 'Plugin Skins';
const studioMaxBytes = 64 * 1024 * 1024;
const studioMaxFiles = 2048;
const _extensions = {
  '.json',
  '.png',
  '.jpeg',
  '.jpg',
  '.gif',
  '.bmp',
  '.ttf',
  '.otf',
  '.svg',
  '.webp',
};
final _reserved = RegExp(r'^(con|prn|aux|nul|com[1-9]|lpt[1-9])(\..*)?$', caseSensitive: false);
final _unsafe = RegExp(r'[\x00-\x1f\x7f<>:"\\|?*]');

void _checkIdentity(Object? name, Object? id) {
  if (name is! String ||
      name.trim().isEmpty ||
      name.runes.length > 100 ||
      RegExp(r'[\x00-\x1f\x7f]').hasMatch(name)) {
    throw const CoreError('Choose a package name with 1–100 printable characters');
  }
  if (id is! String || !RegExp(r'^[a-z0-9][a-z0-9_-]{0,63}$').hasMatch(id)) {
    throw const CoreError(
      'Choose a package ID with lowercase letters, digits, hyphens or underscores',
    );
  }
}

/// Track files and folders independently so the order of ZIP entries cannot
/// hide a file/directory collision or an ambiguous case-insensitive path.
void checkPackageNames(Iterable<String> names, {bool allowTouchOnly = false}) {
  final paths = <String, String>{};
  final leaves = <String>{};
  for (final name in names) {
    final parts = name.split('/');
    if (parts.length < 2 ||
        parts.first != _folder ||
        !_extensions.contains(p.posix.extension(name).toLowerCase()) ||
        utf8.encode(name).length > 4096) {
      throw CoreError('Unsupported package resource: $name');
    }
    var prefix = '';
    for (final part in parts) {
      if (part.isEmpty ||
          part == '__MACOSX' ||
          part.startsWith('.') ||
          part.endsWith('.') ||
          part.endsWith(' ') ||
          _unsafe.hasMatch(part) ||
          _reserved.hasMatch(part) ||
          utf8.encode(part).length > 255) {
        throw CoreError('Unsafe package resource: $name');
      }
      prefix = prefix.isEmpty ? part : '$prefix/$part';
      final key = prefix.toLowerCase();
      if (leaves.contains(key) ||
          (paths.containsKey(key) && (paths[key] != prefix || prefix == name))) {
        throw CoreError('Conflicting package paths: $name');
      }
      paths[key] = prefix;
    }
    leaves.add(name.toLowerCase());
  }
  if (!names.contains('$_folder/TUI.json') ||
      (!allowTouchOnly && !names.contains('$_folder/Q-Links.json'))) {
    throw const CoreError('A package requires TUI.json and Q-Links.json');
  }
}

/// Ordinary imported ZIPs have no Studio manifest.
/// For Studio packages validate the entire payload before choosing a skin or
/// creating a project. Hashes detect corruption, they do not prove authorship.
Json? verifyStudioPackage(Map<String, Uint8List> members) {
  final raw = members[studioManifest];
  if (raw == null) return null;
  if (members.length > studioMaxFiles ||
      members.values.fold<int>(0, (n, b) => n + b.length) > studioMaxBytes) {
    throw const CoreError('Studio package exceeds size limits');
  }
  final Object? manifest;
  try {
    // Keep the numeric token on web too, where 1.0 is otherwise an int.
    final parsed = loads(utf8.decode(raw));
    if (parsed is! Obj ||
        !parsed.pairs.any(
          (pair) =>
              pair.key == 'formatVersion' &&
              pair.value is RawNumber &&
              (pair.value as RawNumber).raw == '1',
        )) {
      throw const CoreError('Invalid Studio package version');
    }
    manifest = plain(parsed);
  } on FormatException {
    throw const CoreError('Unreadable Studio package manifest');
  }
  if (manifest is! Json ||
      (manifest['format'] != 'TUISkinDeck' && manifest['format'] != 'MPCSkinStudio') ||
      manifest['installable'] != false ||
      manifest['files'] is! Json) {
    throw const CoreError('Invalid Studio package manifest');
  }
  _checkIdentity(manifest['name'], manifest['id']);
  final hashes = manifest['files'] as Json;
  final names = members.keys.where((name) => name != studioManifest);
  checkPackageNames(names);
  if (hashes.length != members.length - 1 ||
      names.any((name) => hashes[name] != sha256.convert(members[name]!).toString())) {
    throw const CoreError('Studio package contents differ from the manifest');
  }
  return manifest;
}

Future<Json> exportPackage(
  SkinStore store,
  String source,
  String expected,
  String name,
  String id, {
  String? output,
}) async {
  _checkIdentity(name.trim(), id);
  final root = storePath(source);
  final target = output == null ? null : storePath(output);
  if (target != null) {
    if (p.posix.extension(target).toLowerCase() != '.zip' ||
        storeWithin(root.toLowerCase(), target.toLowerCase())) {
      throw const CoreError('Choose a .zip file outside the skin folder');
    }
    if (await store.exists(target)) {
      throw const CoreError('Choose a new file name; the target exists');
    }
  }

  // Validate exactly the bytes to be shipped, even if the source changes
  // between the initial enumeration and the final revision check.
  final snapshot = MemorySkinStore();
  final paths = await store.list(root);
  final resources = <String, String>{};
  final ignored = <String>[];
  for (final path in paths) {
    final relative = storeRelative(root, path);
    if (!storeWithin(root, path) ||
        storeJoin(root, relative) != path ||
        relative.split('/').contains('..')) {
      throw CoreError('Unsafe source path: $path');
    }
    if (relative.split('/').last == '.DS_Store') {
      ignored.add(path);
      continue;
    }
    if (resources.containsKey('$_folder/$relative')) {
      throw CoreError('Unsafe source path: $path');
    }
    resources['$_folder/$relative'] = path;
  }
  if (resources.length + 1 > studioMaxFiles) throw const CoreError('Too many files in the package');
  final names = resources.keys.toList()..sort();
  checkPackageNames(names);
  var total = 0;
  final hashes = <String, String>{};
  final archive = Archive();
  for (final member in names) {
    final bytes = await store.read(resources[member]!);
    if (bytes == null) throw const CoreError('A package resource disappeared');
    total += bytes.length;
    if (total > studioMaxBytes) throw const CoreError('Studio package exceeds size limits');
    await snapshot.write(member, bytes);
    final frozen = snapshot.files[member]!;
    hashes[member] = sha256.convert(frozen).toString();
    archive.add(ArchiveFile.bytes(member, frozen));
  }
  // The portable manifest identifies only the exported resources. Finder
  // metadata contributes to the source revision, not the package revision.
  final checked = await validation.validate(snapshot, _folder);
  if (checked['valid'] != true) {
    throw const CoreError('Fix the native layout errors before exporting a package');
  }
  var metadataBytes = 0;
  for (final path in ignored) {
    final bytes = await store.read(path);
    if (bytes == null || (metadataBytes += bytes.length) > studioMaxBytes) {
      throw const CoreError('Missing or oversized folder metadata');
    }
    await snapshot.write(storeJoin(_folder, storeRelative(root, path)), bytes);
  }
  final frozenRevision = ignored.isEmpty
      ? checked['revision']
      : await files.revision(snapshot, _folder);
  if (frozenRevision != expected || await files.revision(store, root) != expected) {
    throw const CoreError('Stale package revision');
  }
  final manifest = <String, dynamic>{
    'format': 'TUISkinDeck',
    'formatVersion': 1,
    'installable': false,
    'id': id,
    'name': name.trim(),
    'revision': checked['revision'],
    'files': hashes,
  };
  final metadata = utf8.encode(jsonEncode(manifest));
  if (total + metadata.length > studioMaxBytes) {
    throw const CoreError('Studio package exceeds size limits');
  }
  archive.add(ArchiveFile.bytes(studioManifest, metadata));
  final bytes = ZipEncoder().encodeBytes(archive, modified: DateTime.utc(1980));
  if (bytes.length > studioMaxBytes) {
    throw const CoreError('Compressed package exceeds size limits');
  }
  if (target != null) await store.writeNew(target, bytes);
  return {
    if (target == null) 'bytes': bytes else 'output': target,
    'manifest': manifest,
    'diagnostics': checked['diagnostics'],
    'installable': false,
  };
}

// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Skin projects on a store: import a ZIP (as bytes) into an editable project, export it again. Port of
// tools/reference/skin_projects.py. A project is a folder `<store>/<id>/` holding `project.json` and the editable
// skin in `skin/`. An import never creates a project unless a skin was found and opens.
import 'dart:convert';
import 'dart:math' show Random, min;
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:path/path.dart' as p;

import 'bridge_types.dart';
import 'github_exchange.dart' show GitHubRepository;
import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'skin_document.dart';
import 'skin_kit.dart';
import 'skin_edits.dart' show nativeImageKeys;
import 'skin_files.dart' as files;
import 'skin_files.dart' show isIgnoredSkinPath;
import 'skin_pages.dart';
import 'skin_package.dart' show studioManifest, studioMaxBytes, studioMaxFiles, verifyStudioPackage;
import 'skin_store.dart';
import 'parameter_catalogue.dart';

export 'skin_files.dart' show isIgnoredSkinPath;

const skinByteLimit = 256 * 1024 * 1024;
const skinFileLimit = 8192;
const skinSearchDepth = 6;
const _themeFile = 'theme.json';

/// Beside the skin folder of a project made from a scene: its source, and its versions and conversation.
const sceneFile = 'scene.json';
const sceneStateFile = 'scene-studio.json';

String _slug(String name) {
  var slug = name
      .toLowerCase()
      .replaceAll(RegExp(r'[^a-z0-9]+'), '-')
      .replaceAll(RegExp(r'^-+|-+$'), '');
  if (slug.length > 40) slug = slug.substring(0, 40);
  return slug.isEmpty ? 'skin' : slug;
}

String _json(Object? value) => '${const JsonEncoder.withIndent('  ').convert(value)}\n';

Future<Json> _layoutSummary(SkinStore store, String skin) async {
  try {
    final rows = (await inspect(store, skin))['screens'] as List;
    return {
      'tabs': {for (final r in rows) r['tab']}.length,
      'screens': rows.length,
    };
  } catch (_) {
    return {'tabs': 0, 'screens': 0};
  }
}

Future<String> _freeFolder(SkinStore store, String folder, String id) async {
  var project = storeJoin(folder, id);
  var n = 2;
  while (await store.exists(project)) {
    project = storeJoin(folder, '$id-$n');
    n++;
  }
  return project;
}

/// Stage away from the destination. A concurrent import may win the same
/// project name between the availability check and copyTree. Never remove
/// the winner in that case, and never list half-written projects.
Future<Json> _createProject(
  SkinStore store,
  String folder,
  String title,
  Future<Json> Function(String skin) build,
) async {
  final random = Random.secure();
  final nonce = List.generate(
    16,
    (_) => random.nextInt(256).toRadixString(16).padLeft(2, '0'),
  ).join();
  final stage = storeJoin(folder, '.studio-import-$nonce');
  if (await store.exists(stage)) {
    throw const CoreError('Could not reserve a project staging directory');
  }
  try {
    final details = await build(storeJoin(stage, 'skin'));
    final project = await _freeFolder(store, folder, _slug(title));
    final record = {
      'version': 1,
      'id': storeRelative(folder, project),
      'name': title,
      'format': 'native',
      'source': '',
      'created': DateTime.now().millisecondsSinceEpoch ~/ 1000,
      ...details,
    };
    await store.writeNew(storeJoin(stage, 'project.json'), utf8.encode(_json(record)));
    await store.copyTree(stage, project);
    return {...record, 'path': storeJoin(project, 'skin')};
  } finally {
    try {
      await store.delete(stage);
    } catch (_) {
      // A cleanup error must not turn a successfully published project into
      // a reported failure or hide the original import error.
    }
  }
}

/// A new project from the MPC base kit.
Future<Json> newProject(SkinStore store, String folder, String? name) async {
  final title = (name ?? 'New skin').trim().isEmpty ? 'New skin' : name!.trim();
  return _createProject(store, folder, title, (skin) async {
    await newSkin(store, skin);
    return {
      'kind': 'new',
      'skinPath': '',
      'otherSkins': <String>[],
      ...await _layoutSummary(store, skin),
    };
  });
}

Future<List<Json>> listProjects(SkinStore store, String folder) async {
  final root = storePath(folder);
  final ids = <String>{};
  for (final file in await store.list(root)) {
    final relative = storeRelative(root, file).split('/');
    if (relative.length > 1 && !relative.first.startsWith('.')) ids.add(relative.first);
  }
  final rows = <Json>[];
  for (final id in ids.toList()..sort()) {
    try {
      final bytes = await store.read(storeJoin(root, '$id/project.json'));
      if (bytes == null) continue;
      await store.recoverTree(storeJoin(root, '$id/skin'));
      if (await store.read(storeJoin(root, '$id/skin/TUI.json')) == null) continue;
      final record = jsonDecode(utf8.decode(bytes)) as Json;
      if (record['id'] == id) rows.add({...record, 'path': storeJoin(root, '$id/skin')});
    } catch (_) {
      continue;
    }
  }
  return rows;
}

/// Copy saved design data only. Device links, chat and history stay local to the original.
Future<Json> duplicateProject(SkinStore store, String folder, String id) async {
  if (!RegExp(r'^[a-zA-Z0-9_-]+$').hasMatch(id)) throw const CoreError('Unknown project');
  final root = storeJoin(folder, id);
  final source = storeJoin(root, 'skin');
  late Json result;
  await store.withProjectLock(source, () async {
    await store.recoverTree(source);
    final bytes = await store.read(storeJoin(root, 'project.json'));
    if (bytes == null || !await store.exists(storeJoin(source, 'TUI.json'))) {
      throw const CoreError('The project is incomplete.');
    }
    final record = jsonDecode(utf8.decode(bytes)) as Json;
    if (record['id'] != id) throw const CoreError('Project identity changed.');
    final names = (await listProjects(store, folder)).map((r) => r['name']).toSet();
    final base = "${record['name'] ?? 'Skin'} copy";
    var title = base;
    for (var n = 2; names.contains(title); n++) {
      title = '$base $n';
    }
    result = await _createProject(store, folder, title, (skin) async {
      await store.copyTree(source, skin);
      final theme = await store.read(_themePath(source));
      if (theme != null) await store.writeNew(_themePath(skin), theme);
      for (final name in const [sceneFile, sceneStateFile]) {
        final bytes = await store.read(storeJoin(root, name));
        if (bytes != null) {
          await store.writeNew(storeJoin(p.posix.dirname(storePath(skin)), name), bytes);
        }
      }
      return {
        for (final key in const [
          'format',
          'kind',
          'source',
          'skinPath',
          'otherSkins',
          'githubRef',
          'githubLayout',
          'layout',
          'tabs',
          'screens',
          'parameterSettings',
          'parameterCatalogue',
        ])
          if (record.containsKey(key)) key: record[key],
      };
    });
  });
  return result;
}

/// Keep the folder, plugin settings, and saved screen data unchanged.
Future<Json> renameProject(
  SkinStore store,
  String folder,
  String id,
  String name, {
  required String expectedName,
}) async {
  final title = name.trim();
  if (title.isEmpty || title.contains(RegExp(r'[\x00-\x1f]'))) {
    throw const CoreError('Enter a project name on one line.');
  }
  if (!RegExp(r'^[a-z0-9-]+$').hasMatch(id)) throw const CoreError('Unknown project');
  final file = storeJoin(folder, '$id/project.json');
  final original = await store.read(file);
  if (original == null) throw const CoreError('Project no longer exists.');
  final record = jsonDecode(utf8.decode(original)) as Json;
  if (record['id'] != id || (record['name'] ?? '') != expectedName) {
    throw const CoreError('Project changed. Check its current name and try again.');
  }
  record['name'] = title;
  await store.write(file, utf8.encode(_json(record)));
  return {'id': id, 'name': title};
}

Future<Json> deleteProject(SkinStore store, String folder, String id) async {
  final target = storeJoin(folder, id);
  if (!RegExp(r'^[a-z0-9-]+$').hasMatch(id) ||
      await store.read(storeJoin(target, 'project.json')) == null) {
    throw const CoreError('Unknown project');
  }
  await store.delete(target);
  return {'deleted': id};
}

ZipDirectory _zipDirectory(Uint8List bytes) {
  final zip = ZipDirectory()..read(InputMemoryStream(bytes));
  if (zip.filePosition < 0 || zip.totalCentralDirectoryEntries != zip.fileHeaders.length) {
    throw const CoreError('Missing or incomplete ZIP directory');
  }
  return zip;
}

class _BoundedOutputStream extends OutputMemoryStream {
  _BoundedOutputStream({required this.maxBytes, super.size});

  final int maxBytes;
  int _written = 0;

  @override
  void writeByte(int value) {
    if (_written + 1 > maxBytes) throw const CoreError('The archive is too large');
    _written += 1;
    super.writeByte(value);
  }

  @override
  void writeBytes(List<int> bytes, {int? length}) {
    final count = length ?? bytes.length;
    if (_written + count > maxBytes) throw const CoreError('The archive is too large');
    _written += count;
    super.writeBytes(bytes, length: length);
  }
}

/// Safe reading of a ZIP: no traversal, no links, bounded size. Returns relative path -> bytes.
Map<String, Uint8List> _extractZip(
  Uint8List bytes, {
  String? prefix,
  Set<String> exclude = const {},
}) {
  // Read central directory metadata first. ZipDecoder would eagerly expand
  // symbolic links and collapse duplicate filenames before we can reject them.
  try {
    final all = _zipDirectory(bytes).fileHeaders;
    final entries = prefix == null
        ? all
        : all.where((entry) {
            final name = entry.filename;
            if (!name.startsWith(prefix)) return false;
            // Skip nested skins without scanning every other folder for each file.
            var slash = prefix.length - 1;
            for (var depth = 0; depth < skinSearchDepth && exclude.isNotEmpty; depth++) {
              slash = name.indexOf('/', slash + 1);
              if (slash < 0) break;
              if (exclude.contains(name.substring(0, slash + 1))) return false;
            }
            return true;
          }).toList();
    final studio = entries.any((e) => e.filename == studioManifest);
    final limit = studio ? studioMaxBytes : skinByteLimit;
    if (entries.length > (studio ? studioMaxFiles : skinFileLimit)) {
      throw const CoreError('The archive is too large');
    }
    var total = 0;
    final names = <String>{};
    for (final entry in entries) {
      final name = entry.filename;
      if (!names.add(name)) throw const CoreError('The archive contains duplicate paths');
      if (entry.uncompressedSize < 0 || entry.uncompressedSize > limit - total) {
        throw const CoreError('The archive is too large');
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
        throw const CoreError('The archive contains an unsafe path');
      }
      if (studio && name.endsWith('/')) {
        throw const CoreError('Unexpected directory entry in Studio package');
      }
      if (entry.file!.uncompressedSize != entry.uncompressedSize) {
        throw CoreError('Inconsistent ZIP resource size: $name');
      }
      if ((entry.generalPurposeBitFlag & 1) != 0 || (entry.file!.flags & 1) != 0) {
        throw const CoreError('Encrypted ZIP files are not supported');
      }
    }
    final extracted = <String, Uint8List>{};
    var actualTotal = 0;
    for (final entry in entries) {
      final name = entry.filename;
      if (name.endsWith('/')) continue;
      if (!studio && (name.startsWith('__MACOSX/') || name.split('/').last == '.DS_Store')) {
        continue;
      }
      // archive 4.5.2 routes every decompress write through decodeLimited,
      // including stored entries which getStream would return directly.
      final output = _BoundedOutputStream(
        maxBytes: limit - actualTotal,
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
    throw const CoreError('This file is not a readable ZIP archive');
  }
}

const skinMarkerNames = {'TUI.json', 'layout.json', 'tui-common.json', 'qlinks-common.json'};

/// Folders (relative to the archive root, '' for the root itself) that hold a native or modular skin, best first.
List<String> findSkinFolders(Iterable<String> paths) {
  final found = <String>[];
  final keys = paths.toSet();
  for (final path in keys) {
    final parts = path.split('/');
    if (parts.last == 'layout.json') {
      final prefix = path.substring(0, path.length - 'layout.json'.length);
      if (!keys.contains('${prefix}tui-common.json') ||
          !keys.contains('${prefix}qlinks-common.json')) {
        continue;
      }
    } else if (parts.last != 'TUI.json') {
      continue;
    }
    final folder = parts.sublist(0, parts.length - 1);
    if (folder.length > skinSearchDepth ||
        folder.any((part) => part.startsWith('.') || part == '__MACOSX')) {
      continue;
    }
    found.add(folder.join('/'));
  }
  int rank(String a, String b) {
    final x = a.isEmpty ? <String>[] : a.split('/'), y = b.isEmpty ? <String>[] : b.split('/');
    if (x.length != y.length) return x.length.compareTo(y.length);
    final nameA = x.isEmpty ? 'archive' : x.last, nameB = y.isEmpty ? 'archive' : y.last;
    final plainA = nameA == 'Plugin Skins' || nameA == 'skin',
        plainB = nameB == 'Plugin Skins' || nameB == 'skin';
    if (plainA != plainB) return plainA ? -1 : 1;
    return a.toLowerCase().compareTo(b.toLowerCase());
  }

  return found.toSet().toList()..sort(rank);
}

void _checkTree(Iterable<String> relatives) {
  final names = <String, String>{};
  final leaves = <String>{};
  for (final relative in relatives) {
    var prefix = '';
    for (final part in relative.split('/')) {
      if (part.isEmpty ||
          part == '.' ||
          part == '..' ||
          part.contains('\\') ||
          part.contains(':')) {
        throw const CoreError('The skin contains an unsafe path');
      }
      prefix = prefix.isEmpty ? part : '$prefix/$part';
      final key = prefix.toLowerCase();
      if (leaves.contains(key) ||
          (names.containsKey(key) && (names[key] != prefix || prefix == relative))) {
        throw const CoreError('The skin contains conflicting file or directory paths');
      }
      names[key] = prefix;
      if (names.length > skinFileLimit) throw const CoreError('The skin is too large');
    }
    leaves.add(relative.toLowerCase());
  }
}

/// GitHub wraps each archive in one directory. Discover layouts before
/// extracting so unrelated source files and links never enter the editor.
class RepositorySkinArchive {
  RepositorySkinArchive(this._bytes) {
    try {
      final names = _zipDirectory(_bytes).fileHeaders.map((entry) => entry.filename).toList();
      final roots = {for (final name in names) name.split('/').first};
      if (roots.length != 1 || roots.single.isEmpty || !names.every((name) => name.contains('/'))) {
        throw const CoreError('Unexpected GitHub archive layout.');
      }
      _root = '${roots.single}/';
      folders = findSkinFolders(names.map((name) => name.substring(_root.length)));
      if (folders.isEmpty) {
        throw const CoreError('No native or modular MPC skin found in this repository.');
      }
    } on CoreError {
      rethrow;
    } catch (_) {
      throw const CoreError('GitHub did not return a readable archive.');
    }
  }

  final Uint8List _bytes;
  late final String _root;
  late final List<String> folders;

  Future<Json> importProject(
    SkinStore store,
    String projects,
    String folder,
    Uri repository,
    String name, {
    String ref = '',
  }) {
    final repo = GitHubRepository.parse(repository.toString());
    if (!folders.contains(folder)) {
      throw const CoreError('Choose a skin folder from the repository.');
    }
    final prefix = folder.isEmpty ? _root : '$_root$folder/';
    final others = folders.where((path) => path != folder).toList();
    final extracted = _extractZip(
      _bytes,
      prefix: prefix,
      exclude: {
        for (final path in others)
          if (path.isNotEmpty && '$_root$path/'.startsWith(prefix)) '$_root$path/',
      },
    );
    final input = <String, Uint8List>{};
    for (final entry in extracted.entries) {
      final path = entry.key.substring(prefix.length);
      if (!isIgnoredSkinPath(path)) input[path] = entry.value;
    }
    return importSkinFiles(
      store,
      projects,
      input,
      skins: [folder, ...others],
      source: repo.url.toString(),
      kind: 'archive',
      fallback: name,
      projectSettings: {
        'githubRef': ref.trim(),
        'githubLayout': input.containsKey('layout.json')
            ? 'modular'
            : p.posix.basename(folder) == 'Plugin Skins'
            ? 'runtime'
            : 'native',
      },
    );
  }
}

/// A project from the bytes of a ZIP archive. [fileName] names the project when [name] is not given.
Future<Json> importSkin(
  SkinStore store,
  String folder,
  Uint8List bytes, {
  String fileName = 'skin.zip',
  String source = '',
  String? name,
}) async {
  final files = _extractZip(bytes);
  final manifest = verifyStudioPackage(files);
  final skins = findSkinFolders(files.keys);
  if (skins.isEmpty) throw CoreError('No native or modular MPC skin found in $fileName');
  final skin = skins.first;
  final prefix = skin.isEmpty ? '' : '$skin/';
  final inside = {
    for (final e in files.entries)
      if (e.key.startsWith(prefix) && !isIgnoredSkinPath(e.key.substring(prefix.length)))
        e.key.substring(prefix.length): e.value,
  };
  final dot = fileName.lastIndexOf('.');
  var base = dot > 0 ? fileName.substring(0, dot) : fileName;
  if (const ['skin', 'plugin skins', 'skins'].contains(base.toLowerCase())) {
    base = source.isEmpty ? 'skin' : p.basename(p.dirname(p.absolute(source)));
  }
  return importSkinFiles(
    store,
    folder,
    inside,
    skins: skins,
    source: source,
    kind: 'archive',
    name: name,
    fallback: (manifest?['name'] as String?) ?? base,
    studio: manifest != null,
  );
}

/// Import a self-contained native layout. Individual file access cannot
/// carry the neighboring definitions, artwork or Q-Link map with it.
Future<Json> importTui(
  SkinStore store,
  String folder,
  Uint8List bytes, {
  String source = '',
  String? name,
}) async {
  if (bytes.length > skinByteLimit) throw const CoreError('The layout is too large.');
  final document = loads(utf8.decode(bytes));
  final page = get(document, 'pageData');
  final definitions = get(page, 'componentDefinitions');
  final imports = has(definitions, 'importFiles') ? get(definitions, 'importFiles') : null;
  bool usesArtwork(Object? node) {
    if (node is Obj) {
      return node.pairs.any((pair) {
        final value = unraw(pair.value);
        if ((nativeImageKeys.contains(pair.key) || pair.key == 'filmStrip') &&
            value is String &&
            value.isNotEmpty) {
          return true;
        }
        return usesArtwork(value);
      });
    }
    return node is List && node.any(usesArtwork);
  }

  if ((imports is List && imports.isNotEmpty) || usesArtwork(page)) {
    throw const CoreError(
      'This TUI.json uses separate skin files. Choose Import project folder to include them.',
    );
  }
  return importSkinFiles(
    store,
    folder,
    {'TUI.json': bytes},
    skins: const [''],
    source: source,
    kind: 'tui',
    name: name,
    fallback: 'TUI',
  );
}

/// Folder and archive imports take the same path from here. Assemble split
/// screens and check that the first page opens before publishing any files.
Future<Json> importSkinFiles(
  SkinStore store,
  String folder,
  PluginFiles input, {
  required List<String> skins,
  required String source,
  required String kind,
  required String fallback,
  String? name,
  bool studio = false,
  String? expectedRevision,
  Json? projectSettings,
  Json? projectTheme,
}) async {
  _checkTree(input.keys);
  final modular = input.containsKey('layout.json');
  if (modular) {
    validateModularLayoutKeys(input.keys, itemLabel: 'modular skin file');
  }
  final inside = modular ? nativePluginLayout(input) : input;
  _checkTree(inside.keys);
  if (inside.values.fold<int>(0, (sum, b) => sum + b.length) > skinByteLimit) {
    throw const CoreError('The skin is too large');
  }
  final requested = (name == null || name.isEmpty ? fallback : name).trim();
  final title = requested.isEmpty ? 'Skin' : requested;
  if (projectSettings?['parameterCatalogue'] == null) {
    final derived = ParameterCatalogue.fromSkin(inside, name: title);
    if (derived.record != null) {
      projectSettings = {...?projectSettings, 'parameterCatalogue': derived.record};
    }
  }
  final work = MemorySkinStore();
  for (final e in inside.entries) {
    work.files['skin/${e.key}'] = e.value;
  }
  final String layout;
  final List<(int, int, Obj)> rows;
  try {
    if (expectedRevision != null && await files.revision(work, 'skin') != expectedRevision) {
      throw const CoreError('The saved project snapshot changed.');
    }
    final page = get(await files.readDoc(work, 'skin/TUI.json'), 'pageData');
    if (get(get(page, 'info'), 'type') != 'CompleteDescription') {
      throw const CoreError('Partial descriptions require the original plugin layout.');
    }
    final tabs = get(page, 'tabs') as List;
    if (tabs.isEmpty) throw const CoreError('This skin has no screens.');
    final positions = <(int, int)>{};
    for (final tab in tabs) {
      final index = get(tab, 'fnKeyIndex'), sub = get(tab, 'fnKeySubIndex');
      if (index is! int ||
          sub is! int ||
          index < 0 ||
          sub < 0 ||
          !positions.add((index + 1, sub + 1))) {
        throw const CoreError('Invalid or duplicate screen position.');
      }
      if (get(tab, 'version') != 1 || !has(tab, 'componentDefinition')) {
        throw const CoreError('Named and unknown screen roots cannot be edited as inline screens.');
      }
    }
    // Never let normalization drop a foreign plugin's assignments or
    // manufacture rows for screens whose original bindings are unknown.
    final links = await files.readQLinks(work, 'skin/Q-Links.json');
    if (links != null) {
      for (final row in get(get(links, 'Screen Mode Q-Links'), 'map') as List) {
        final index = get(row, 'Tab'), sub = get(row, 'SubTab');
        if (index is! int || sub is! int || !positions.remove((index, sub))) {
          throw const CoreError('Duplicate or unmatched Q-Link assignment.');
        }
      }
      if (positions.isNotEmpty) {
        throw const CoreError('Missing Q-Link assignments for one or more screens.');
      }
    }
    layout = studio ? 'Studio package: kept as exported' : await normaliseLayout(work, 'skin');
    rows = await screenDocuments(work, 'skin');
    await project(work, 'skin', rows.first.$1, rows.first.$2);
  } on TypeError {
    throw const CoreError('Invalid native MPC screen or Q-Link data.');
  }
  return _createProject(store, folder, title, (skinPath) async {
    if (projectTheme != null) {
      await store.writeNew(_themePath(skinPath), utf8.encode(_json(_validatedTheme(projectTheme))));
    }
    final entries = work.files.entries.toList();
    for (var start = 0; start < entries.length; start += 4) {
      await Future.wait([
        for (final e in entries.skip(start).take(4))
          store.writeNew(storeJoin(skinPath, storeRelative('skin', e.key)), e.value),
      ]);
    }
    return {
      'kind': kind,
      'source': source,
      'skinPath': skins.first,
      'otherSkins': [for (final s in skins.skip(1)) s.isEmpty ? '.' : s],
      'layout': layout,
      'tabs': rows.map((row) => row.$1).toSet().length,
      'screens': rows.length,
      ...?projectSettings,
    };
  });
}

/// Zip of the project skin with the native files in Plugin Skins/.
Future<Uint8List> exportZip(SkinStore store, String skin) async {
  final root = storePath(skin);
  final relatives = [for (final file in await store.list(root)) storeRelative(root, file)]
    ..sort(comparePathParts);
  if (!relatives.contains('TUI.json')) throw const CoreError('Missing project skin');
  _checkTree(relatives);
  final archive = Archive();
  var total = 0;
  for (final relative in relatives) {
    if (isIgnoredSkinPath(relative)) continue;
    final data = await store.read(storeJoin(root, relative));
    if (data == null) throw CoreError('Missing skin resource: $relative');
    total += data.length;
    if (total > skinByteLimit) throw const CoreError('The skin is too large');
    archive.add(ArchiveFile.bytes('Plugin Skins/$relative', data));
  }
  return ZipEncoder().encodeBytes(archive);
}

/// Replace the project's skin with the edited snapshot (copy first, then swap, so a failure keeps the old skin).
Future<Json> saveProject(
  SkinStore store,
  String skinSource,
  String projectSkin, {
  String? expectedRevision,
}) async {
  final source = storePath(skinSource), target = storePath(projectSkin);
  if (!target.endsWith('/skin')) throw const CoreError('Not a project skin');
  final parent = target.substring(0, target.lastIndexOf('/'));
  if (await store.read(storeJoin(parent, 'project.json')) == null ||
      await store.read(storeJoin(source, 'TUI.json')) == null) {
    throw const CoreError('Not a project skin');
  }
  if (source == target) return {'saved': false};
  if (storeWithin(source.toLowerCase(), target.toLowerCase()) ||
      storeWithin(target.toLowerCase(), source.toLowerCase())) {
    throw const CoreError('A skin snapshot and its destination must not overlap');
  }
  final sources = <String, String>{};
  final input = await store.list(source);
  for (final file in input) {
    final relative = storeRelative(source, file);
    if (!isIgnoredSkinPath(relative)) sources[relative] = file;
  }
  _checkTree(sources.keys);
  String? savedRevision;
  if (!sources.containsKey('TUI.json')) throw const CoreError('Missing project skin');
  await store.withProjectLock(target, () async {
    await store.recoverTree(target);
    if (expectedRevision != null && await files.revision(store, target) != expectedRevision) {
      throw const CoreError(
        'Project changed externally. Save your edits separately before reopening it.',
      );
    }
    await store.replaceTree(target, sources);
    // Usually the immutable snapshot's revision is the saved revision.
    // Recompute only if the copy omitted non-skin metadata.
    if (input.length != sources.length) savedRevision = await files.revision(store, target);
  });
  return {'saved': true, if (savedRevision != null) 'revision': savedRevision};
}

String _themePath(String projectSkin) {
  final parent = storePath(projectSkin);
  return storeJoin(parent.substring(0, parent.lastIndexOf('/')), _themeFile);
}

Future<void> _requireProject(SkinStore store, String projectSkin) async {
  final parent = storePath(projectSkin);
  if (await store.read(storeJoin(parent.substring(0, parent.lastIndexOf('/')), 'project.json')) ==
      null) {
    throw const CoreError('Not a project skin');
  }
}

/// The project's own theme: free-form named colours and sizes; empty for a new project.
Future<Json> themeGet(SkinStore store, String projectSkin) async {
  await _requireProject(store, projectSkin);
  final bytes = await store.read(_themePath(projectSkin));
  if (bytes == null) {
    return {'version': 1, 'colors': <String, dynamic>{}, 'sizes': <String, dynamic>{}};
  }
  return jsonDecode(utf8.decode(bytes)) as Json;
}

Json _validatedTheme(Json theme) {
  final colors = theme['colors'], sizes = theme['sizes'];
  if (colors is! Map || sizes is! Map || colors.length > 500 || sizes.length > 500) {
    throw const CoreError('Invalid theme');
  }
  final name = RegExp(r'^[A-Za-z0-9._-]{1,48}$');
  for (final e in colors.entries) {
    if (!name.hasMatch(e.key as String) ||
        e.value is! String ||
        !RegExp(r'^#[0-9a-fA-F]{6}$').hasMatch(e.value as String)) {
      throw CoreError('Invalid colour ${e.key}: use #RRGGBB');
    }
  }
  for (final e in sizes.entries) {
    final numbers = e.value is List ? e.value as List : [e.value];
    if (!name.hasMatch(e.key as String) ||
        numbers.isEmpty ||
        numbers.length > 4 ||
        numbers.any((n) => n is! num || !n.isFinite || n < 0 || n > 100000)) {
      throw CoreError('Invalid size ${e.key}: 1 to 4 non-negative numbers');
    }
  }
  return {
    'version': 1,
    'colors': {for (final e in colors.entries) e.key: (e.value as String).toLowerCase()},
    'sizes': sizes,
  };
}

Future<Json> themeSet(SkinStore store, String projectSkin, Json theme) async {
  final clean = _validatedTheme(theme);
  await _requireProject(store, projectSkin);
  await store.write(_themePath(projectSkin), utf8.encode(_json(clean)));
  return clean;
}

/// Publish only the layers picked in the screen composer. Keep native objects
/// intact (including duplicate keys, aliases, conditional states and order).
Future<Json> composeScreen(
  SkinStore store,
  String folder,
  String source,
  Json page,
  Set<int> layers,
  bool background,
  bool links,
) async {
  final root = storePath(source);
  if (storeWithin(root, storePath(folder))) {
    throw const CoreError('Choose a skin folder outside the project library.');
  }
  final paths = (await store.list(root)).map((file) => storeRelative(root, file)).toList();
  _checkTree(paths);
  if (paths.length > skinFileLimit) throw const CoreError('Too many files in the skin.');
  var total = 0;
  for (final path in paths) {
    final bytes = await store.read(storeJoin(root, path));
    if (bytes == null || (total += bytes.length) > skinByteLimit) {
      throw const CoreError('Missing or oversized skin resource.');
    }
  }
  return _createProject(store, folder, '${page['name']} Studio', (skin) async {
    await files.copyResources(store, root, skin);
    if (await files.revision(store, skin) != page['revision']) {
      throw const CoreError('The source has changed. Choose the screen again.');
    }
    final selected = await selectedScreen(store, skin, page['tab'] as int, page['screen'] as int);
    final definition = get(selected.tab, 'componentDefinition') as Obj;
    final entries = get(definition, 'componentsData') as List;
    replace(definition, 'componentsData', [
      for (var i = 0; i < entries.length; i++)
        if (layers.contains(i)) entries[i],
    ]);
    if (!background) {
      for (final state in ['focussed', 'unfocussed']) {
        final data = get(get(definition, 'backgroundData'), state) as Obj;
        replace(data, 'image', '');
        replace(data, 'colour', 'ff151921');
      }
    }
    final q = selected.q;
    if (q != null && !links) {
      final assignments = get(q, 'Q-Links') as Obj;
      for (final key in assignments.pairs.map((p) => p.key).toList()) {
        replace(assignments, key, -1);
      }
    }
    replace(selected.tab, 'fnKeyIndex', 0);
    replace(selected.tab, 'fnKeySubIndex', 0);
    replace(get(selected.doc, 'pageData') as Obj, 'tabs', [selected.tab]);
    await files.writeDoc(store, selected.path, selected.doc);
    if (q != null) {
      replace(q, 'Tab', 1);
      replace(q, 'SubTab', 1);
      replace(get(selected.qdoc, 'Screen Mode Q-Links') as Obj, 'map', [q]);
      await files.writeDoc(store, selected.qpath, selected.qdoc);
    }
    await project(store, skin, 0, 0);
    return {'kind': 'new', 'skinPath': '', 'otherSkins': <String>[], 'tabs': 1, 'screens': 1};
  });
}

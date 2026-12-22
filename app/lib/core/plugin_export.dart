// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// A plugin export carries only MPC resources. Unlike a Studio package it
// carries no project information, parameter catalogue or Studio manifest.
import 'dart:convert';
import 'dart:math' show Random;
import 'dart:typed_data';

import 'package:archive/archive.dart';

import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'plugin_export_stub.dart' if (dart.library.io) 'plugin_export_io.dart' as disk;
import 'skin_files.dart' as files;
import 'skin_package.dart' show checkPackageNames;
import 'skin_store.dart';
import 'skin_validation.dart' as validation;

bool _editorFile(String name) {
  final parts = name.toLowerCase().split('/');
  final file = parts.last;
  return parts.any((part) => part.startsWith('.') || part == '__macosx') ||
      (file.startsWith('studio-') && file.endsWith('.json')) ||
      const {'project.json', 'theme.json', 'colors.json', 'skin-sync.json'}.contains(file);
}

Future<(String, String)> _destination(SkinStore store, String root) async {
  final runtime = storeJoin(root, 'Plugin Skins');
  final development = storeJoin(root, 'skin');
  final installed = await store.exists(runtime);
  final source = await store.exists(development);
  if (source == installed) {
    throw const CoreError('Choose a plugin root with exactly one existing skin folder');
  }
  final target = installed ? runtime : development;
  Future<bool> hasFile(String name) async => await store.read(storeJoin(target, name)) != null;
  final native = await hasFile('TUI.json');
  final modular = await hasFile('layout.json');
  if (installed) {
    final plugin = await store.read(storeJoin(root, 'plugin.json'));
    if (plugin == null || jsonDecode(utf8.decode(plugin)) is! Map || !native || modular) {
      throw const CoreError('Expected plugin.json and an existing native Plugin Skins folder');
    }
    return (target, 'runtime');
  }
  if (modular) {
    final layout = await files.readDoc(store, storeJoin(target, 'layout.json'));
    if (get(layout, 'format') != 'modular' ||
        get(layout, 'formatVersion') != 1 ||
        await hasFile('TUI.json') ||
        await hasFile('Q-Links.json') ||
        !await hasFile('tui-common.json') ||
        !await hasFile('qlinks-common.json')) {
      throw const CoreError('Unrecognized modular plugin project');
    }
    return (target, 'modular');
  }
  if (!native || await store.exists(storeJoin(root, 'project.json'))) {
    throw const CoreError('Choose a plugin source project with an existing native skin');
  }
  return (target, 'native');
}

Future<PluginExportPlan> preparePluginExport(
  SkinStore store, {
  required String source,
  required String revision,
  String? projectRoot,
  String zipLayout = 'runtime',
}) async {
  final input = storePath(source);
  final project = projectRoot == null ? null : storePath(projectRoot);
  if (!const {'runtime', 'native', 'modular'}.contains(zipLayout)) {
    throw const CoreError('Unknown plugin ZIP layout');
  }
  final (target, layout) = project == null
      ? (zipLayout == 'runtime' ? 'Plugin Skins' : 'skin', zipLayout)
      : await _destination(store, project);
  if (project != null &&
      (storeWithin(input.toLowerCase(), target.toLowerCase()) ||
          storeWithin(target.toLowerCase(), input.toLowerCase()))) {
    throw const CoreError('Choose a plugin target separate from the open skin');
  }
  await disk.checkFolders(store, input, project, project == null ? null : target);
  final raw = MemorySkinStore();
  final paths = await store.list(input);
  if (paths.length > 8192) throw const CoreError('Too many files in the skin');
  var size = 0;
  for (final path in paths) {
    final relative = storeRelative(input, path);
    if (!storeWithin(input, path) ||
        storeJoin(input, relative) != path ||
        relative.split('/').contains('..')) {
      throw CoreError('Invalid skin resource: $path');
    }
    final data = await store.read(path);
    if (data == null || (size += data.length) > 256 * 1024 * 1024) {
      throw CoreError('Missing or oversized plugin resource: $relative');
    }
    await raw.writeNew('input/$relative', data);
  }
  if (await files.revision(raw, 'input') != revision) {
    throw const CoreError('The open skin changed. Export again.');
  }
  final native = nativePluginLayout({
    for (final entry in raw.files.entries)
      if (!_editorFile(entry.key)) entry.key.substring('input/'.length): entry.value,
  });
  checkPackageNames(native.keys.map((name) => 'Plugin Skins/$name'), allowTouchOnly: true);
  final touchOnly = !native.containsKey('Q-Links.json');
  if (touchOnly && layout == 'modular') {
    throw const CoreError('This touch layout has no Q-Link map. Choose a native export.');
  }
  final frozen = MemorySkinStore();
  for (final entry in native.entries) {
    frozen.files['skin/${entry.key}'] = entry.value;
  }
  final report = await validation.validate(frozen, 'skin');
  if (report['valid'] != true) {
    final finding = (report['diagnostics'] as List).first;
    throw CoreError("Cannot export ${finding['path']}: ${finding['message']}");
  }
  final output = layout == 'modular' ? splitPluginLayout(native) : native;
  final existing = <String>{};
  String? previous;
  if (project != null) {
    previous = await files.revision(store, target);
    for (final path in await store.list(target)) {
      final name = storeRelative(target, path);
      if (!storeWithin(target, path) || storeJoin(target, name) != path) {
        throw CoreError('Invalid target path: $path');
      }
      existing.add(name);
    }
    if (layout != 'modular' && existing.contains('Q-Links.json') == touchOnly) {
      throw const CoreError(
        'The source and destination disagree about Q-Link support. Export to a separate folder.',
      );
    }
    if (layout == 'modular' && !existing.any(modularScreen.hasMatch)) {
      throw const CoreError('No existing modular screen in this plugin project');
    }
  }
  // Old screen descriptors must not create phantom tabs on the next build.
  final obsolete = layout == 'modular'
      ? existing.where(modularScreen.hasMatch).toSet().difference(output.keys.toSet())
      : <String>{};
  final conflicts = existing
      .where((key) => output.containsKey(key) || obsolete.contains(key))
      .length;
  final plan = PluginExportPlan._(
    store,
    input,
    revision,
    project,
    target,
    layout,
    output,
    previous,
    obsolete,
    conflicts,
  );
  await plan._verify();
  return plan;
}

class PluginExportPlan {
  PluginExportPlan._(
    this._store,
    this._source,
    this._revision,
    this._project,
    this.target,
    this.layout,
    this._output,
    this._previous,
    this._obsolete,
    this.conflicts,
  );
  final SkinStore _store;
  final String _source, _revision;
  final String? _project, _previous;
  final PluginFiles _output;
  final Set<String> _obsolete;
  final String target, layout;
  final int conflicts;
  int get fileCount => _output.length;

  Future<void> _verify() async {
    final project = _project;
    await disk.checkFolders(_store, _source, project, project == null ? null : target);
    if (await files.revision(_store, _source) != _revision) {
      throw const CoreError('The open skin changed. Export again.');
    }
    if (project != null &&
        (await _destination(_store, project) != (target, layout) ||
            await files.revision(_store, target) != _previous)) {
      throw const CoreError('The destination changed. Choose the plugin again.');
    }
  }

  /// A private copy of the validated runtime resources for device preview.
  Future<PluginFiles> runtimeSnapshot() async {
    if (_project != null || layout != 'runtime') throw const CoreError('Expected a runtime skin');
    await _verify();
    return {for (final e in _output.entries) e.key: Uint8List.fromList(e.value)};
  }

  Future<PluginFiles> repositorySnapshot() async {
    if (_project != null) throw const CoreError('Choose a repository export.');
    await _verify();
    return {for (final entry in _output.entries) entry.key: Uint8List.fromList(entry.value)};
  }

  Future<Uint8List> zip() async {
    if (_project != null) throw const CoreError('Choose a ZIP export');
    await _verify();
    final archive = Archive();
    if (layout == 'modular' && !_output.keys.any((name) => name.startsWith('resources/'))) {
      archive.add(ArchiveFile.directory('$target/resources/'));
    }
    for (final name in _output.keys.toList()..sort(comparePathParts)) {
      archive.add(ArchiveFile.bytes('$target/$name', _output[name]!));
    }
    return ZipEncoder().encodeBytes(archive, modified: DateTime.utc(1980));
  }

  Future<void> publish({bool overwrite = false}) async {
    final project = _project;
    if (project == null || !overwrite) {
      throw const CoreError('Confirm the plugin project before writing');
    }
    await _verify();
    if (await disk.publishOnDisk(
      _store,
      target,
      _output,
      _obsolete,
      layout == 'modular',
      _verify,
    )) {
      return;
    }
    // Non-filesystem stores commit through their transactional tree API.
    await _store.withProjectLock(target, () async {
      final stage = storeJoin(project, '.mpc-export-${Random.secure().nextInt(1 << 30)}');
      if (await _store.exists(stage)) throw const CoreError('Project export already in progress');
      try {
        final sources = <String, String>{};
        for (final path in await _store.list(target)) {
          final relative = storeRelative(target, path);
          if (!_obsolete.contains(relative)) sources[relative] = path;
        }
        for (final entry in _output.entries) {
          final path = storeJoin(stage, entry.key);
          await _store.writeNew(path, entry.value);
          sources[entry.key] = path;
        }
        await _verify();
        await _store.replaceTree(target, sources);
      } finally {
        await _store.delete(stage);
      }
    });
  }
}

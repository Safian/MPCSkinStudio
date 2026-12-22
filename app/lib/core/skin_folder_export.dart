// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:math' show Random;
import 'dart:typed_data';

import 'bridge_types.dart';
import 'lossless_json.dart';
import 'plugin_export_layout.dart';
import 'plugin_export_stub.dart' if (dart.library.io) 'plugin_export_io.dart' as disk;
import 'skin_files.dart';
import 'skin_folder_export_stub.dart' if (dart.library.io) 'skin_folder_export_io.dart' as folders;
import 'skin_package.dart' show checkPackageNames;
import 'skin_projects.dart' show skinFileLimit, skinByteLimit, isIgnoredSkinPath;
import 'skin_store.dart';

Future<void> _separate(SkinStore store, String input, String output) async {
  final origin = (await disk.resolvedPath(store, input)).toLowerCase();
  final target = (await disk.resolvedPath(store, output)).toLowerCase();
  if (storeWithin(origin, target) || storeWithin(target, origin)) {
    throw const CoreError('The destination must be outside the original project.');
  }
  if (await store.exists(output)) {
    throw const CoreError('Choose a new folder name; the target exists');
  }
}

Future<Json> exportFolder(
  SkinStore store,
  String skin,
  String output,
  String? plugin,
  String relative,
) async {
  await _separate(store, skin, output);
  await disk.checkFolders(store, skin, null, null);
  final expected = await revision(store, skin);
  Future<void> verify() async {
    if (expected != await revision(store, skin)) {
      throw const CoreError('The skin changed during export.');
    }
  }

  final kind = await folders.exportFolder(
    store,
    skin,
    output,
    plugin,
    relative,
    (path) => _separate(store, path, output),
    verify,
    () async {
      final native = await readLayout(store, storePath(skin));
      checkPackageNames(native.keys.map((name) => 'Plugin Skins/$name'));
      return splitPluginLayout(native);
    },
  );
  if (kind == null) {
    await store.copyTree(skin, output);
  }
  return {'output': output, 'kind': kind ?? 'skin'};
}

Future<PluginFiles> readLayout(SkinStore store, String source) async {
  final paths = await store.list(source);
  if (paths.length > skinFileLimit) throw const CoreError('Too many files in the skin.');
  var total = 0;
  final input = <String, Uint8List>{};
  for (final path in paths) {
    final name = storeRelative(source, path);
    if (isIgnoredSkinPath(name)) continue;
    if (!storeWithin(source, path) ||
        storeJoin(source, name) != path ||
        name.split('/').contains('..')) {
      throw const CoreError('Invalid layout path.');
    }
    final bytes = await store.read(path);
    if (bytes == null || (total += bytes.length) > skinByteLimit) {
      throw CoreError('Missing or oversized layout resource: $name');
    }
    input[name] = bytes;
  }
  return input;
}

Future<Json> convertLayout(
  SkinStore store,
  String source,
  String output, {
  required bool split,
  String format = 'auto',
}) async {
  final root = storePath(source);
  await _separate(store, root, output);
  await disk.checkFolders(store, root, null, null);
  final expected = await revision(store, root);
  final actual = await layoutFormat(store, root);
  if ((split && actual != 'native') || (format != 'auto' && actual != format)) {
    throw const CoreError('The source does not match the requested layout.');
  }
  final input = await readLayout(store, root);
  if (actual == 'modular') {
    for (final name in input.keys) {
      if (const {'layout.json', 'tui-common.json', 'qlinks-common.json'}.contains(name) ||
          modularScreen.hasMatch(name)) {
        continue;
      }
      if (!name.startsWith('resources/') ||
          const {
            'resources/TUI.json',
            'resources/Q-Links.json',
            'resources/layout.json',
          }.contains(name)) {
        throw CoreError('Unexpected modular skin file: $name');
      }
    }
  }
  final native = actual == 'native' ? input : nativePluginLayout(input);
  checkPackageNames(native.keys.map((name) => 'Plugin Skins/$name'), allowTouchOnly: !split);
  final outputFiles = split ? splitPluginLayout(native) : native;
  Future<void> verify() async {
    if (expected != await revision(store, root)) {
      throw const CoreError('The source changed during conversion.');
    }
  }

  if (!await folders.writeLayout(store, output, outputFiles, verify)) {
    final random = Random.secure();
    final stage = '$output.staging-${List.generate(16, (_) => random.nextInt(256)).join('-')}';
    if (await store.exists(stage)) throw const CoreError('Could not reserve a staging folder.');
    try {
      for (final entry in outputFiles.entries) {
        await store.writeNew(storeJoin(stage, entry.key), entry.value);
      }
      await verify();
      await store.copyTree(stage, output);
    } finally {
      try {
        await store.delete(stage);
      } catch (_) {
        // Do not report a published export as a failed operation.
      }
    }
  }
  return {'output': output};
}

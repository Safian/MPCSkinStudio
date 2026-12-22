// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:archive/archive.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';
import 'package:synthyboy_skin_studio/platform/bridge_factory_io.dart';

void main() {
  test('desktop offers the native scene kinds to the preview picker', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    addTearDown(() => debugDefaultTargetPlatformOverride = null);
    final bridge = createBridge(IoSkinStore(), SdkKit([]));
    final result = await bridge.call('gpuPreviewOptions', {'tab': 'Play'}) as Json;
    expect(result['kinds'], containsAll(['osc', 'env', 'lfo', 'filter']));
  });

  test('desktop opens, edits, exports and reimports a plain skin ZIP', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    addTearDown(() => debugDefaultTargetPlatformOverride = null);
    final scratch = await Directory.systemTemp.createTemp('desktop-zip-');
    addTearDown(() => scratch.delete(recursive: true));
    final store = IoSkinStore();
    final bridge = createBridge(store, SdkKit([]));
    final source = p.join(scratch.path, 'original');
    await bridge.call('blankSkin', {'output': source});
    final info = await bridge.call('openGeneric', {'source': source}) as Json;
    final initial = (info['screens'] as List).first as Json;
    final output = p.join(scratch.path, 'edited');
    final change = await bridge.call('restructurePages', {
      'source': source,
      'output': output,
      'revision': info['revision'],
      'operation': {
        'op': 'renameScreen',
        'tab': initial['tab'],
        'screen': initial['screen'],
        'name': 'Edited',
      },
    }) as Json;
    final archivePath = p.join(scratch.path, 'export.zip');
    await bridge.call('projectExportZip', {'skin': output, 'output': archivePath});
    final bytes = await File(archivePath).readAsBytes();
    final files = {for (final entry in ZipDecoder().decodeBytes(bytes)) entry.name};
    expect(files, {'Plugin Skins/TUI.json', 'Plugin Skins/Q-Links.json'});
    final imported = await bridge.call('projectImport', {
      'source': archivePath,
      'store': p.join(scratch.path, 'projects'),
    }) as Json;
    final reopened = await bridge.call('inspect', {'source': imported['path']}) as Json;
    expect((reopened['screens'] as List).first['name'], 'Edited');
    expect(reopened['revision'], change['revision']);
    expect(await store.read(p.join(source, 'TUI.json')), isA<Uint8List>());
  });
}

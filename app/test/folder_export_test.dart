// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';

void main() {
  test('Dart split and compile preserve layouts, assignments and resources', () async {
    final store = MemorySkinStore();
    final core = SkinCore(store, SdkKit([]));
    await core.call('blankSkin', {'output': 'input'});
    await store.writeNew('input/icons/knob.png', [4, 8, 15]);
    await core.call('split', {'source': 'input', 'output': 'modular'});
    await core.call('compile', {'source': 'modular', 'output': 'compiled'});
    for (final name in ['TUI.json', 'Q-Links.json']) {
      Object? data(String folder) => jsonDecode(utf8.decode(store.files['$folder/$name']!));
      expect(data('compiled'), data('input'));
    }
    expect(store.files['compiled/icons/knob.png'], [4, 8, 15]);
    await expectLater(
      core.call('compile', {'source': 'modular', 'output': 'input'}),
      throwsA(isA<CoreError>()),
    );
  });

  test('export copies plugin siblings and replaces only the selected skin in the copy', () async {
    final sandbox = await Directory.systemTemp.createTemp('studio-export-');
    addTearDown(() => sandbox.delete(recursive: true));
    final store = IoSkinStore(sandbox.path);
    final core = SkinCore(store, SdkKit([]));
    await core.call('blankSkin', {'output': '/edited'});
    await store.writeNew('/plugin/Plugin Skins/TUI.json', [1]);
    await store.writeNew('/plugin/plugin.json', [2]);
    await store.writeNew('/plugin/Plugin Skins/old.png', [3]);
    final result = await core.call('projectExportFolder', {
      'skin': '/edited',
      'plugin': '/plugin',
      'skinPath': 'Plugin Skins',
      'output': '/copy',
    });
    expect(result['kind'], 'plugin');
    expect(await store.read('/copy/plugin.json'), [2]);
    expect(await store.read('/copy/Plugin Skins/TUI.json'), await store.read('/edited/TUI.json'));
    expect(await store.read('/copy/Plugin Skins/old.png'), isNull);
    expect(await store.read('/plugin/Plugin Skins/old.png'), [3]);
    expect(await store.read('/plugin/Plugin Skins/TUI.json'), [1]);
    await expectLater(
      core.call('projectExportFolder', {
        'skin': '/edited',
        'plugin': '/plugin',
        'skinPath': '../edited',
        'output': '/bad',
      }),
      throwsA(isA<CoreError>()),
    );
    expect(await store.exists('/bad'), isFalse);
  });
}

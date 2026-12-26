// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart' show CoreError;
import 'package:synthyboy_skin_studio/core/plugin_export_layout.dart' show PluginFiles;
import 'package:synthyboy_skin_studio/core/skin_connection.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';

Uint8List _bytes(String text) => Uint8List.fromList(utf8.encode(text));

PluginFiles _nativeSample({String tui = '{"version":1}', String extra = 'png-a'}) => {
  'TUI.json': _bytes(tui),
  'Q-Links.json': _bytes('{"qlinks":1}'),
  'art.png': _bytes(extra),
};

PluginFiles _modularSample({String screen1 = '{"s":1}', String? screen2}) => {
  'layout.json': _bytes('{"formatVersion":1,"format":"modular"}'),
  'tui-common.json': _bytes('{"pageData":{"info":{"type":"CompleteDescription"}}}'),
  'qlinks-common.json': _bytes('{"Screen Mode Q-Links":{"info":{"type":"CompleteDescription"}}}'),
  'tab01/screen01.json': _bytes(screen1),
  if (screen2 != null) 'tab01/screen02.json': _bytes(screen2),
  'resources/bg.png': _bytes('bg-bytes'),
};

void main() {
  group('SkinDiff.compute', () {
    test('detects identical files deterministically', () {
      final a = _nativeSample();
      final b = _nativeSample();
      final diff = SkinDiff.compute(a, b);
      expect(diff.hasChanges, isFalse);
      expect(diff.changedCount, 0);
      expect(diff.added, isEmpty);
      expect(diff.modified, isEmpty);
      expect(diff.removed, isEmpty);
      expect(diff.unchanged, ['Q-Links.json', 'TUI.json', 'art.png']);
      expect(diff.summary, 'No changes (3 unchanged)');
    });

    test('categorizes added, modified, removed, and unchanged sorted paths', () {
      final local = <String, Uint8List>{
        'TUI.json': _bytes('updated'),
        'Q-Links.json': _bytes('same'),
        'zeta.png': _bytes('new-z'),
        'alpha.png': _bytes('new-a'),
      };
      final remote = <String, Uint8List>{
        'TUI.json': _bytes('original'),
        'Q-Links.json': _bytes('same'),
        'old.png': _bytes('removed-old'),
        'ancient.png': _bytes('removed-ancient'),
      };
      final diff = SkinDiff.compute(local, remote);
      expect(diff.hasChanges, isTrue);
      expect(diff.changedCount, 5);
      expect(diff.added, ['alpha.png', 'zeta.png']);
      expect(diff.modified, ['TUI.json']);
      expect(diff.removed, ['ancient.png', 'old.png']);
      expect(diff.unchanged, ['Q-Links.json']);
      expect(diff.summary, '+2 added, ~1 modified, -2 removed, 1 unchanged');
    });
  });

  group('StoreFolderConnection', () {
    test('native layout pull, diff, push, verified backup, and restore', () async {
      final store = MemorySkinStore();
      final initial = _nativeSample();
      for (final entry in initial.entries) {
        await store.write('/plugin/skin/${entry.key}', entry.value);
      }

      final conn = StoreFolderConnection(store, '/plugin');
      expect(conn.kind, SkinConnectionKind.localFolder);
      expect(conn.supportsBackup, isTrue);

      final targets = await conn.listTargets();
      expect(targets, hasLength(1));
      final target = targets.single;
      expect(target.layout, 'native');
      expect(target.supportsPush, isTrue);
      expect(target.supportsRestore, isTrue);

      final pulled = await conn.pull(target);
      expect(pulled.keys.toSet(), initial.keys.toSet());
      expect(pulled['TUI.json'], initial['TUI.json']);

      final next = <String, Uint8List>{
        'TUI.json': _bytes('{"version":2}'),
        'Q-Links.json': initial['Q-Links.json']!,
        'new_knob.png': _bytes('knob'),
      };
      final diffBefore = await conn.diff(target, next);
      expect(diffBefore.added, ['new_knob.png']);
      expect(diffBefore.modified, ['TUI.json']);
      expect(diffBefore.removed, ['art.png']);
      expect(diffBefore.unchanged, ['Q-Links.json']);

      await conn.push(target, next);
      final afterPush = await conn.pull(target);
      expect(afterPush.keys.toSet(), next.keys.toSet());
      expect(afterPush['TUI.json'], next['TUI.json']);
      expect(afterPush.containsKey('art.png'), isFalse);

      final backups = await conn.listBackups(target);
      expect(backups, hasLength(1));
      expect(backups.single.fileCount, initial.length);
      expect(await store.exists('/plugin/.studio-backups/${backups.single.id}.zip'), isTrue);

      final restored = await conn.restoreBackup(target, backups.single.id);
      expect(restored.keys.toSet(), initial.keys.toSet());
      expect(restored['TUI.json'], initial['TUI.json']);
      final afterRestore = await conn.pull(target);
      expect(afterRestore['art.png'], initial['art.png']);
      expect(afterRestore.containsKey('new_knob.png'), isFalse);
    });

    test('corrupted backup fails verification on restore', () async {
      final store = MemorySkinStore();
      await store.write('/plugin/skin/TUI.json', _bytes('{"v":1}'));
      final conn = StoreFolderConnection(store, '/plugin');
      final target = (await conn.listTargets()).single;

      await conn.push(target, {'TUI.json': _bytes('{"v":2}')});
      final backup = (await conn.listBackups(target)).single;

      await store.write('/plugin/.studio-backups/${backup.id}.zip', [1, 2, 3]);
      await expectLater(
        conn.restoreBackup(target, backup.id),
        throwsA(isA<CoreError>()),
      );
    });

    test('modular layout detects format and replaces obsolete screens', () async {
      final store = MemorySkinStore();
      final initial = _modularSample(screen1: '{"s":1}', screen2: '{"s":2}');
      for (final entry in initial.entries) {
        await store.write('/mod/skin/${entry.key}', entry.value);
      }

      final conn = StoreFolderConnection(store, '/mod');
      final target = (await conn.listTargets()).single;
      expect(target.layout, 'modular');

      final updated = _modularSample(screen1: '{"s":10}');
      final diff = await conn.diff(target, updated);
      expect(diff.modified, ['tab01/screen01.json']);
      expect(diff.removed, ['tab01/screen02.json']);

      await conn.push(target, updated);
      final pulled = await conn.pull(target);
      expect(pulled.containsKey('tab01/screen02.json'), isFalse);
      expect(pulled['tab01/screen01.json'], _bytes('{"s":10}'));

      final backup = (await conn.listBackups(target)).single;
      await conn.restoreBackup(target, backup.id);
      final restored = await conn.pull(target);
      expect(restored['tab01/screen02.json'], _bytes('{"s":2}'));
    });

    test('simulatedMpc discovers nested Plugin Skins and isolates backups', () async {
      final store = MemorySkinStore();
      final installed = _nativeSample(tui: '{"mpc":"installed"}');
      for (final entry in installed.entries) {
        await store.write('/sim-mpc/VST2 Plugins/SynthyBoy/Plugin Skins/${entry.key}', entry.value);
      }

      final conn = StoreFolderConnection(
        store,
        '/sim-mpc',
        kind: SkinConnectionKind.simulatedMpc,
        label: 'Simulated MPC XL',
      );
      expect(conn.kind, SkinConnectionKind.simulatedMpc);
      expect(conn.label, 'Simulated MPC XL');

      final targets = await conn.listTargets();
      expect(targets, hasLength(1));
      final target = targets.single;
      expect(target.layout, 'runtime');
      expect(target.location, '/sim-mpc/VST2 Plugins/SynthyBoy/Plugin Skins');

      final studioSkin = _nativeSample(tui: '{"mpc":"studio"}', extra: 'png-b');
      final diff = await conn.diff(target, studioSkin);
      expect(diff.modified, ['TUI.json', 'art.png']);

      await conn.push(target, studioSkin);
      expect((await conn.pull(target))['TUI.json'], studioSkin['TUI.json']);

      final backups = await conn.listBackups(target);
      expect(backups, hasLength(1));
      await conn.restoreBackup(target, backups.single.id);
      expect((await conn.pull(target))['TUI.json'], installed['TUI.json']);
    });
  });

  group('ZipArchiveConnection', () {
    for (final layout in ['runtime', 'native', 'modular']) {
      test('round-trips $layout skin files', () async {
        final sample = layout == 'modular' ? _modularSample(screen2: '{"s":2}') : _nativeSample();
        final exporter = ZipArchiveConnection(layout: layout, label: 'Export $layout');
        expect(exporter.kind, SkinConnectionKind.zipArchive);
        expect(exporter.supportsBackup, isFalse);
        expect(exporter.lastExportBytes, isNull);

        final exportTargets = await exporter.listTargets();
        expect(exportTargets, hasLength(1));
        expect(exportTargets.single.layout, layout);

        final emptyDiff = await exporter.diff(exportTargets.single, sample);
        expect(emptyDiff.added.length, sample.length);

        await exporter.push(exportTargets.single, sample);
        final bytes = exporter.lastExportBytes;
        expect(bytes, isNotNull);

        final importer = ZipArchiveConnection(initialBytes: bytes);
        final importTargets = await importer.listTargets();
        expect(importTargets, hasLength(1));
        expect(importTargets.single.layout, layout);

        final pulled = await importer.pull(importTargets.single);
        expect(SkinDiff.compute(sample, pulled).hasChanges, isFalse);

        final sameDiff = await importer.diff(importTargets.single, sample);
        expect(sameDiff.hasChanges, isFalse);
      });
    }
  });
}

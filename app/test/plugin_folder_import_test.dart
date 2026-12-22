// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:io';

import 'package:archive/archive.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart' show CoreError;
import 'package:synthyboy_skin_studio/core/plugin_export_layout.dart';
import 'package:synthyboy_skin_studio/core/plugin_folder_io.dart';
import 'package:synthyboy_skin_studio/core/skin_document.dart';
import 'package:synthyboy_skin_studio/core/skin_edits.dart';
import 'package:synthyboy_skin_studio/core/skin_files.dart';
import 'package:synthyboy_skin_studio/core/skin_pages.dart';
import 'package:synthyboy_skin_studio/core/skin_kit.dart';
import 'package:synthyboy_skin_studio/core/skin_projects.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';

void main() {
  test(
    'TUI-only skins stay touchscreen-only across editing, restructuring and ZIP import',
    () async {
      final store = MemorySkinStore();
      await newSkin(store, 'input');
      await store.delete('input/Q-Links.json');
      final record = await importSkin(store, 'projects', await exportZip(store, 'input'));
      final root = record['path'] as String;
      final page = await project(store, root, 0, 0);
      expect(page['qlinks'], isNull);
      expect(page['qlinkDirections'], isEmpty);
      final rev = page['revision'] as String;
      await expectLater(
        applyEdits(store, SdkKit([]), root, 'bad', rev, 0, 0, [
          {'op': 'setQLink', 'slot': 1, 'parameter': 5},
        ]),
        throwsA(isA<CoreError>()),
      );
      expect(await store.exists('bad'), isFalse);
      await applyEdits(store, SdkKit([]), root, 'edited', rev, 0, 0, [
        {'op': 'setBackgroundColour', 'colour': 'ff223344'},
      ]);
      await createScreens(store, 'edited', 'added', await revision(store, 'edited'), [
        {'name': 'Extra', 'tab': 0, 'placements': [], 'qlinks': []},
      ]);
      await restructure(store, 'added', 'renamed', await revision(store, 'added'), {
        'op': 'renameScreen',
        'tab': 0,
        'screen': 1,
        'name': 'Renamed',
      });
      final reopened = await importSkin(store, 'projects', await exportZip(store, 'renamed'));
      final reopenedRoot = reopened['path'] as String;
      expect((await project(store, reopenedRoot, 0, 1))['name'], 'Renamed');
      expect(
        (await project(store, reopenedRoot, 0, 0))['background']['unfocussed']['colour'],
        'ff223344',
      );
      for (final path in [root, 'edited', 'added', 'renamed', reopenedRoot]) {
        expect(await store.exists('$path/Q-Links.json'), isFalse);
      }
    },
  );

  test('incomplete or duplicated hardware rows are never treated as an absent file', () async {
    for (final duplicate in [true, false]) {
      final store = MemorySkinStore();
      await newSkin(store, 'input');
      const path = 'input/Q-Links.json';
      final data = jsonDecode(utf8.decode((await store.read(path))!));
      final rows = data['Screen Mode Q-Links']['map'] as List;
      rows.removeLast();
      if (duplicate) rows.add(rows.first);
      await store.write(path, utf8.encode(jsonEncode(data)));
      await expectLater(
        importSkin(store, 'projects', await exportZip(store, 'input')),
        throwsA(isA<CoreError>()),
      );
      expect(await store.exists('projects'), isFalse);
    }
  });

  test(
    'nested plugin folder imports only the selected skin and keeps its original files',
    () async {
      final temp = await Directory.systemTemp.createTemp('studio-external-');
      addTearDown(() => temp.delete(recursive: true));
      final disk = IoSkinStore(temp.path), projects = MemorySkinStore();
      await newSkin(disk, '/Vendor/Plugin Skins');
      await disk.write('/Vendor/plugin.json', '{}'.codeUnits);
      await disk.write('/Vendor/Plugin Skins/art.png', [1, 2]);
      final before = await revision(disk, '/Vendor/Plugin Skins');
      final record = await importPluginFolder(projects, 'projects', temp.path);
      expect(record['kind'], 'plugin');
      expect(record['skinPath'], 'Vendor/Plugin Skins');
      expect(record['screens'], 3);
      expect(await revision(projects, record['path'] as String), before);
      expect(await revision(disk, '/Vendor/Plugin Skins'), before);
    },
  );

  test('modular ZIP returns to an editable native project without losing resources', () async {
    final source = MemorySkinStore(), destination = MemorySkinStore();
    await newSkin(source, 'skin');
    await source.write('skin/art.png', [7]);
    final modular = splitPluginLayout({
      for (final entry in source.files.entries) storeRelative('skin', entry.key): entry.value,
    });
    final archive = Archive();
    for (final entry in modular.entries) {
      archive.add(ArchiveFile.bytes('Vendor/skin/${entry.key}', entry.value));
    }
    final record = await importSkin(destination, 'projects', ZipEncoder().encodeBytes(archive));
    expect(record['skinPath'], 'Vendor/skin');
    expect(await revision(destination, record['path'] as String), await revision(source, 'skin'));
  });

  test('unrecognized modular files do not silently disappear during conversion', () async {
    final source = MemorySkinStore();
    await newSkin(source, 'skin');
    final modular = splitPluginLayout({
      for (final entry in source.files.entries) storeRelative('skin', entry.key): entry.value,
    });
    final archive = Archive()..add(ArchiveFile.bytes('skin/extra.json', [1]));
    for (final entry in modular.entries) {
      archive.add(ArchiveFile.bytes('skin/${entry.key}', entry.value));
    }
    await expectLater(
      importSkin(source, 'projects', ZipEncoder().encodeBytes(archive)),
      throwsA(isA<CoreError>()),
    );
    expect(await source.exists('projects'), isFalse);
  });
}

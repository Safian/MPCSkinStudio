// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:convert';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/skin_core.dart';
import 'package:synthyboy_skin_studio/core/skin_projects.dart';

class _ConcurrentImport extends MemorySkinStore {
  @override
  Future<void> copyTree(String from, String to) async {
    await write('$to/user-work', [9]);
    await super.copyTree(from, to);
  }
}

void main() {
  late MemorySkinStore store;
  late SkinCore core;
  late Json args;

  setUp(() async {
    store = MemorySkinStore();
    core = SkinCore(store, SdkKit([]));
    await core.call('blankSkin', {'output': 'source'});
    await store.write('source/.DS_Store', [1, 2, 3]);
    args = {
      'source': 'source',
      'revision': await core.revision('source'),
      'name': 'My setup',
      'id': 'my-setup',
    };
  });

  test('renaming preserves the skin and rejects a stale or blank name', () async {
    final original = await newProject(store, 'projects', 'First');
    final revision = await core.revision(original['path'] as String);
    final request = {
      'store': 'projects',
      'id': original['id'],
      'expectedName': 'First',
      'name': ' Second ',
    };
    await core.call('projectRename', request);
    await expectLater(core.call('projectRename', request), throwsA(isA<CoreError>()));
    await expectLater(
      core.call('projectRename', {...request, 'expectedName': 'Second', 'name': ' '}),
      throwsA(isA<CoreError>()),
    );
    final renamed = (await listProjects(store, 'projects')).single;
    expect(renamed['name'], 'Second');
    expect(renamed['path'], original['path']);
    expect(await core.revision(renamed['path'] as String), revision);
  });

  test(
    'Studio ZIP round-trip preserves the title and native files without device claims',
    () async {
      final result = await core.call('exportPackage', args) as Json;
      expect(result['installable'], isFalse);
      final bytes = result['bytes'] as Uint8List;
      final entries = ZipDecoder().decodeBytes(bytes);
      expect(
        entries.map((entry) => entry.name),
        unorderedEquals([
          'studio-manifest.json',
          'Plugin Skins/TUI.json',
          'Plugin Skins/Q-Links.json',
        ]),
      );
      final imported = await importSkin(store, 'projects', bytes, fileName: 'renamed.zip');
      expect(imported['name'], 'My setup');
      expect(result['manifest']['revision'], await core.revision(imported['path'] as String));
      expect((await listProjects(store, 'projects')).single['id'], imported['id']);
      for (final file in ['TUI.json', 'Q-Links.json']) {
        expect(await store.read("${imported['path']}/$file"), await store.read('source/$file'));
      }
      expect(await core.revision('source'), args['revision']);
    },
  );

  test('a changed package payload is refused before project creation', () async {
    final result = await core.call('exportPackage', args) as Json;
    final altered = Archive();
    for (final entry in ZipDecoder().decodeBytes(result['bytes'] as Uint8List)) {
      final original = entry.readBytes()!;
      altered.add(
        ArchiveFile.bytes(
          entry.name,
          entry.name.endsWith('TUI.json') ? [...original, 32] : original,
        ),
      );
    }
    await expectLater(
      importSkin(store, 'projects', ZipEncoder().encodeBytes(altered)),
      throwsA(isA<CoreError>()),
    );
    expect(await store.exists('projects'), isFalse);
  });

  test('desktop publication never replaces an existing file or writes inside the skin', () async {
    final request = {...args, 'output': 'exports/my.zip'};
    await core.call('exportPackage', request);
    final original = await store.read('exports/my.zip');
    expect(original, isNotNull);
    for (final path in ['exports/my.zip', 'source/nested/my.zip', 'exports/my.png']) {
      await expectLater(
        core.call('exportPackage', {...args, 'output': path}),
        throwsA(isA<CoreError>()),
      );
    }
    expect(await store.read('exports/my.zip'), original);
    expect(await store.exists('source/nested'), isFalse);
  });

  test('stale snapshots, invalid layouts and nonportable paths never publish a package', () async {
    final request = {...args, 'output': 'exports/my.zip'};
    await expectLater(
      core.call('exportPackage', {...request, 'revision': 'stale'}),
      throwsA(isA<CoreError>()),
    );
    for (final path in [
      'source/CON.png',
      'source/ui.png.',
      'source/other.exe',
      'source/tui.json',
    ]) {
      await store.write(path, [1]);
      await expectLater(
        core.call('exportPackage', {...request, 'revision': await core.revision('source')}),
        throwsA(isA<CoreError>()),
      );
      await store.delete(path);
    }
    await store.write('source/Q-Links.json', '{}'.codeUnits);
    await expectLater(
      core.call('exportPackage', {...request, 'revision': await core.revision('source')}),
      throwsA(isA<CoreError>()),
    );
    expect(await store.exists('exports'), isFalse);
  });

  test('plain and Studio ZIPs refuse file/folder collisions without leaving an import', () async {
    for (final paths in [
      ['x.json', 'x.json/p.png'],
      ['x.json/p.png', 'x.json'],
      ['Images/x.png', 'images/y.png'],
    ]) {
      final archive = Archive();
      for (final part in ['TUI.json', 'Q-Links.json']) {
        archive.add(ArchiveFile.bytes(part, (await store.read('source/$part'))!));
      }
      for (final name in paths) {
        archive.add(ArchiveFile.bytes(name, [0]));
        await store.write('source/$name', [0]);
      }
      await expectLater(
        importSkin(store, 'projects', ZipEncoder().encodeBytes(archive)),
        throwsA(isA<CoreError>()),
      );
      await expectLater(
        core.call('exportPackage', {...args, 'revision': await core.revision('source')}),
        throwsA(isA<CoreError>()),
      );
      for (final name in paths) {
        await store.delete('source/$name');
      }
    }
    expect(await store.exists('projects'), isFalse);
  });

  test('failed publication never removes another writer’s project or exposes the stage', () async {
    final bytes = await exportZip(store, 'source');
    for (final fromZip in [false, true]) {
      final other = _ConcurrentImport();
      await expectLater(
        fromZip
            ? importSkin(other, 'projects', bytes, name: 'New skin')
            : newProject(other, 'projects', 'New skin'),
        throwsStateError,
      );
      expect(await other.list('projects'), ['projects/new-skin/user-work']);
      expect(await other.read('projects/new-skin/user-work'), [9]);
    }
  });

  test(
    'Studio ZIP cannot hide undeclared Finder metadata or use a floating-point version',
    () async {
      final result = await core.call('exportPackage', args) as Json;
      for (final metadata in [true, false]) {
        final archive = Archive();
        for (final entry in ZipDecoder().decodeBytes(result['bytes'] as Uint8List)) {
          final bytes = entry.readBytes()!;
          if (!metadata && entry.name == 'studio-manifest.json') {
            archive.add(
              ArchiveFile.string(
                entry.name,
                utf8.decode(bytes).replaceFirst('"formatVersion":1', '"formatVersion":1.0'),
              ),
            );
          } else {
            archive.add(ArchiveFile.bytes(entry.name, bytes));
          }
        }
        if (metadata) archive.add(ArchiveFile.bytes('Plugin Skins/.DS_Store', [1]));
        await expectLater(
          importSkin(store, 'projects', ZipEncoder().encodeBytes(archive)),
          throwsA(isA<CoreError>()),
        );
      }
      expect(await store.exists('projects'), isFalse);
    },
  );

  test('ordinary ZIP import checks the central directory CRC before publishing', () async {
    final bytes = await exportZip(store, 'source');
    final zip = ZipDirectory()..read(InputMemoryStream(bytes));
    bytes[zip.centralDirectoryOffset + 16] ^= 1;
    await expectLater(
      importSkin(store, 'projects', bytes),
      throwsA(
        isA<CoreError>().having(
          (error) => error.message,
          'reason',
          contains('Damaged ZIP resource'),
        ),
      ),
    );
    expect(await store.exists('projects'), isFalse);
  });

  test('save rejects overlapping folders and unrelated project subdirectories', () async {
    await store.write('project/project.json', '{}'.codeUnits);
    await store.write('project/skin/TUI.json', [1]);
    await store.write('project/skin/snapshot/TUI.json', [2]);
    await store.write('project/photos/keep', [3]);
    await expectLater(
      saveProject(store, 'project/skin/snapshot', 'project/skin'),
      throwsA(isA<CoreError>()),
    );
    await expectLater(saveProject(store, 'source', 'project/photos'), throwsA(isA<CoreError>()));
    expect(await store.read('project/photos/keep'), [3]);
    expect(await store.read('project/skin/TUI.json'), [1]);
    expect(await store.read('project/skin/snapshot/TUI.json'), [2]);
  });
}

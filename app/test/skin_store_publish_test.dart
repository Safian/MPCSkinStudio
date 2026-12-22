// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';
import 'dart:typed_data';

import 'package:archive/archive.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart' show CoreError;
import 'package:synthyboy_skin_studio/core/skin_projects.dart' show importSkin, saveProject;
import 'package:synthyboy_skin_studio/core/skin_files.dart' show revision, copyResources;
import 'package:synthyboy_skin_studio/core/skin_store.dart';
import 'package:synthyboy_skin_studio/core/skin_store_io.dart';

class _InterruptedStore extends IoSkinStore {
  _InterruptedStore(super.root);

  @override
  Future<Uint8List?> read(String path) async {
    if (path == '/source/studio-project.json') {
      throw const FileSystemException('Interrupted after copying snapshot');
    }
    return super.read(path);
  }
}

void main() {
  late Directory root;
  late IoSkinStore disk;

  setUp(() async {
    root = await Directory.systemTemp.createTemp('skin-publish-');
    disk = IoSkinStore(root.path);
  });

  tearDown(() async {
    await root.delete(recursive: true);
  });

  test('a failed save as never exposes a partial snapshot directory', () async {
    await disk.write('/source/snapshot-1/TUI.json', [1]);
    await disk.write('/source/studio-project.json', [2]);
    final interrupted = _InterruptedStore(root.path);
    await expectLater(
      interrupted.copyTree('/source', '/project'),
      throwsA(isA<FileSystemException>()),
    );
    expect(await Directory('${root.path}/project').exists(), isFalse);
    expect(await root.list().length, 1);
    await disk.copyTree('/source', '/project');
    expect(await disk.read('/project/studio-project.json'), [2]);
    expect(await disk.read('/project/snapshot-1/TUI.json'), [1]);
  });

  test('working snapshots have independent image files and preserve nested paths', () async {
    await disk.write('/source/TUI.json', [1]);
    await disk.write('/source/icons/deep/a.png', [3, 4]);
    final before = await revision(disk, '/source');
    await copyResources(disk, '/source', '/snapshot', scratch: true);
    expect(await revision(disk, '/snapshot'), before);
    // Write in place so the test would catch accidental hard links.
    await File('${root.path}/snapshot/icons/deep/a.png').writeAsBytes([9]);
    expect(await disk.read('/source/icons/deep/a.png'), [3, 4]);
    expect(await revision(disk, '/source'), before);
  });

  test('a new copy never merges into another project', () async {
    for (final store in <SkinStore>[disk, MemorySkinStore()]) {
      await store.write('/existing/other', [7]);
      await store.write('/source/manifest', [1]);
      await expectLater(store.copyTree('/source', '/existing'), throwsStateError);
      expect(await store.list('/existing'), ['/existing/other']);
      expect(await store.read('/existing/other'), [7]);
      await expectLater(store.copyTree('/source', '/source/nested'), throwsStateError);
      await expectLater(store.copyTree('/missing', '/new'), throwsStateError);
    }
  });

  test('duplicate ZIP names are rejected even when the decoder collapses them', () async {
    final bytes = OutputMemoryStream();
    ZipEncoder()
      ..startEncode(bytes)
      ..add(ArchiveFile.bytes('TUI.json', [1]))
      ..add(ArchiveFile.bytes('TUI.json', [2]))
      ..endEncode();
    final store = MemorySkinStore();
    await expectLater(
      importSkin(store, '/projects', bytes.getBytes()),
      throwsA(isA<CoreError>().having((e) => e.toString(), 'reason', contains('duplicate paths'))),
    );
    expect(store.files, isEmpty);
  });

  test('an export cannot overwrite an existing file or directory', () async {
    for (final store in <SkinStore>[disk, MemorySkinStore()]) {
      await store.writeNew('/exports/skin.zip', [7]);
      await expectLater(store.writeNew('/exports/skin.zip', [3]), throwsA(anything));
      await expectLater(store.writeNew('/exports', [3]), throwsA(anything));
      expect(await store.read('/exports/skin.zip'), [7]);
    }
  });

  test('checkpoint replacement preserves similarly named user files', () async {
    await disk.write('/project/studio-project.json.partial', [9]);
    await disk.write('/project/studio-project.json', [1]);
    await disk.write('/project/studio-project.json', [2]);
    expect(await disk.read('/project/studio-project.json'), [2]);
    expect(await disk.read('/project/studio-project.json.partial'), [9]);
  });

  test('a stale editor cannot replace a newer project after an earlier successful save', () async {
    const target = '/project/skin';
    for (final store in <SkinStore>[disk, MemorySkinStore()]) {
      await store.write('/project/project.json', [1]);
      await store.write('$target/TUI.json', [2]);
      await store.write('/first/TUI.json', [3]);
      await store.write('/second/TUI.json', [4]);
      final original = await revision(store, target);
      await saveProject(store, '/first', target, expectedRevision: original);
      await expectLater(
        saveProject(store, '/second', target, expectedRevision: original),
        throwsA(
          isA<CoreError>().having((e) => e.message, 'reason', contains('changed externally')),
        ),
      );
      expect(await store.read('$target/TUI.json'), [3]);
      await saveProject(store, '/second', target, expectedRevision: await revision(store, target));
      expect(await store.read('$target/TUI.json'), [4]);
    }
  });

  test('two editors sharing a directory cannot both pass the same revision check', () async {
    const target = '/project/skin';
    await disk.write('/project/project.json', [1]);
    await disk.write('$target/TUI.json', [2]);
    await disk.write('/first/TUI.json', [3]);
    await disk.write('/second/TUI.json', [4]);
    final original = await revision(disk, target);
    final second = IoSkinStore(root.path);
    await disk.withProjectLock(target, () async {
      await expectLater(
        saveProject(second, '/second', target, expectedRevision: original),
        throwsStateError,
      );
      expect(await disk.read('$target/TUI.json'), [2]);
    });
    await saveProject(disk, '/first', target, expectedRevision: original);
    expect(await disk.read('$target/TUI.json'), [3]);
  });

  test('recovery distinguishes an interrupted swap from a committed one', () async {
    await disk.write('/skin.studio-previous/TUI.json', [7]);
    await disk.recoverTree('/skin');
    expect(await disk.read('/skin/TUI.json'), [7]);
    await disk.write('/skin.studio-previous/TUI.json', [3]);
    await disk.recoverTree('/skin');
    expect(await disk.read('/skin/TUI.json'), [7]);
    await disk.write('/snapshot/TUI.json', [8]);
    await disk.replaceTree('/skin', {'TUI.json': '/snapshot/TUI.json'});
    expect(await disk.read('/skin/TUI.json'), [8]);
    expect(await disk.exists('/skin.studio-previous'), isFalse);
  });
}

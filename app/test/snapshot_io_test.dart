// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/lossless_json.dart';
import 'package:synthyboy_skin_studio/core/skin_document.dart';
import 'package:synthyboy_skin_studio/core/skin_files.dart';
import 'package:synthyboy_skin_studio/core/skin_kit.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';

class _ObservedStore extends MemorySkinStore {
  final reads = <String, int>{};
  int pending = 0;
  bool removedDuringWrite = false;

  @override
  Future<Uint8List?> read(String path) {
    reads.update(path, (count) => count + 1, ifAbsent: () => 1);
    return super.read(path);
  }

  @override
  Future<void> write(String path, List<int> bytes) async {
    if (path == '/out/a.png') throw StateError('write failed');
    pending++;
    try {
      if (path.startsWith('/out/')) await Future<void>.delayed(Duration.zero);
      await super.write(path, bytes);
    } finally {
      pending--;
    }
  }

  @override
  Future<void> delete(String prefix) {
    if (pending != 0) removedDuringWrite = true;
    return super.delete(prefix);
  }
}

void main() {
  test('projection reuses each document read while computing the snapshot revision', () async {
    final store = _ObservedStore();
    await newSkin(store, '/source');
    final tui = await readDoc(store, '/source/TUI.json');
    final definitions = get(get(tui, 'pageData'), 'componentDefinitions');
    (get(definitions, 'importFiles') as List).add('defs_custom.json');
    await writeDoc(store, '/source/TUI.json', tui);
    await writeDoc(store, '/source/defs_custom.json', {
      'componentDefinitions': {'version': 2, 'importFiles': [], 'localComponentDefinitions': []},
    });
    final before = await revision(store, '/source');
    store.reads.clear();
    final result = await project(store, '/source', 0, 0);
    expect(result['revision'], before);
    expect(store.reads, {
      '/source/TUI.json': 1,
      '/source/Q-Links.json': 1,
      '/source/defs_custom.json': 1,
    });
    expect(await revision(store, '/source'), before);
  });

  test('a projection reuses bytes only within its revision scan', () async {
    final store = _ObservedStore();
    await store.write('/source/TUI.json', [1, 2]);
    final (first, original) = await documentSnapshot(store, '/source');
    await store.write('/source/TUI.json', [3, 4]);
    final (second, changed) = await documentSnapshot(store, '/source');
    expect(first, isNot(second));
    expect(await original.read('/source/TUI.json'), [1, 2]);
    expect(await changed.read('/source/TUI.json'), [3, 4]);
    expect(store.reads['/source/TUI.json'], 2);
  });

  test('a failed snapshot waits for sibling writes before removing the output', () async {
    final store = _ObservedStore();
    await store.write('/source/a.png', [1]);
    await store.write('/source/b.png', [2]);
    final before = await revision(store, '/source');
    await expectLater(
      publish(store, '/out', '/source', (stage) => copyResources(store, '/source', stage)),
      throwsStateError,
    );
    expect(store.removedDuringWrite, isFalse);
    expect(await store.exists('/out'), isFalse);
    expect(await revision(store, '/source'), before);
  });

  test('canonical strings and escaped tokens survive a lossless round trip', () {
    const source = r'{"plain":"Egy 🎛","\u006bey":"a\/b","number":1.00,"mixed":"a\nb\u0043"}';
    final value = loads(source);
    expect(get(value, 'plain'), 'Egy 🎛');
    expect(get(value, 'key'), 'a/b');
    expect(get(value, 'mixed'), 'a\nbC');
    expect(dumps(value), contains(r'"\u006bey": "a\/b"'));
    expect(dumps(value), contains(r'"number": 1.00'));
    expect(dumps(value), contains(r'"mixed": "a\nb\u0043"'));
    expect(() => loads('"bad\nline"'), throwsA(isA<CoreError>()));
  });

  test('duplicate key diagnostics do not leak paths between siblings', () {
    final errors = <(String, String)>[];
    loadsPlain(
      r'[{"componentData":{"data":{"version":1,"version":2}}},{"a":1,"a":2},{"b":1,"b":2}]',
      errors,
    );
    expect(errors.map((error) => error.$1), [r'$[1].a', r'$[2].b']);
  });
}

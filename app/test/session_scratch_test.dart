// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'package:flutter_test/flutter_test.dart';
import 'package:synthyboy_skin_studio/core/skin_store.dart';
import 'package:synthyboy_skin_studio/platform/temp_space.dart';

class _RetryStore extends MemorySkinStore {
  int attempts = 0;

  @override
  Future<void> delete(String prefix) async {
    if (++attempts == 1) throw StateError('Storage temporarily busy');
    await super.delete(prefix);
  }
}

void main() {
  test('closing a session releases only its own scratch and initial undo copy', () async {
    final store = MemorySkinStore();
    final scratch = SessionScratch()
      ..register('/tmp/studio-x')
      ..register('/tmp/initial-x')
      ..register('/tmp/studio-y');
    const before = '/tmp/initial-x/initial';
    const current = '/tmp/studio-x/snapshot-2';
    const future = '/tmp/studio-y/snapshot-3';
    const otherTab = '/tmp/studio-xx/snapshot-1';
    const workspace = '/saved/snapshot-4';
    for (final folder in [before, current, future, otherTab, workspace]) {
      await store.write('$folder/TUI.json', [1, 2]);
    }
    await scratch.collect(store, [before, current, future]);
    expect(await store.list('/tmp'), hasLength(4));
    await scratch.collect(store, []);
    expect(await store.list('/tmp'), ['$otherTab/TUI.json']);
    expect(await store.read('$workspace/TUI.json'), [1, 2]);
  });

  test('a saved workspace stays protected after switching documents', () async {
    final store = MemorySkinStore();
    final scratch = SessionScratch()
      ..register('/tmp/owned')
      ..preserve('/tmp/owned/recovery');
    const file = '/tmp/owned/recovery/snapshot-1/TUI.json';
    await store.write(file, [42]);
    await scratch.collect(store, []);
    expect(await store.read(file), [42]);
  });

  test('a failed cleanup can retry without losing the live document', () async {
    final store = _RetryStore();
    final scratch = SessionScratch()..register('/tmp/owned');
    await store.write('/tmp/owned/file', [1]);
    await scratch.collect(store, []);
    expect(await store.exists('/tmp/owned'), isTrue);
    await scratch.collect(store, ['/tmp/owned/file']);
    expect(store.attempts, 1);
    await scratch.collect(store, []);
    expect(await store.exists('/tmp/owned'), isFalse);
  });
}

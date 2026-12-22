// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The skin store in the browser's own IndexedDB (localStorage holds about 5 MB, too little for a skin with pictures).
// One database, one object store: key = store path, value = the file bytes. API: package:web (IndexedDB bindings).
import 'dart:async';
import 'dart:js_interop';
import 'dart:typed_data';

import 'package:web/web.dart' as web;

import 'skin_store.dart';

class WebSkinStore implements SnapshotStore {
  WebSkinStore._(this._database);
  final web.IDBDatabase _database;
  static const _name = 'synthyboy-skin-studio';
  static const _objects = 'files';

  static Future<WebSkinStore> open() {
    final completer = Completer<WebSkinStore>();
    final request = web.window.indexedDB.open(_name, 1);
    request.onupgradeneeded = ((web.Event _) {
      (request.result as web.IDBDatabase).createObjectStore(_objects);
    }).toJS;
    request.onsuccess = ((web.Event _) => completer.complete(
      WebSkinStore._(request.result as web.IDBDatabase),
    )).toJS;
    request.onerror = ((web.Event _) => completer.completeError(
      StateError('Cannot open the browser storage: ${request.error?.message}'),
    )).toJS;
    return completer.future;
  }

  Future<JSAny?> _run(String mode, web.IDBRequest Function(web.IDBObjectStore store) action) {
    final completer = Completer<JSAny?>();
    final transaction = _database.transaction(_objects.toJS, mode);
    // A request can succeed and the transaction still abort (e.g. quota).
    // Only the transaction's completion confirms a durable change.
    JSAny? result;
    transaction.oncomplete = ((web.Event _) => completer.complete(result)).toJS;
    transaction.onabort = ((web.Event _) {
      if (!completer.isCompleted) {
        completer.completeError(
          StateError(
            'Browser storage failed: ${transaction.error?.message ?? 'transaction aborted'}',
          ),
        );
      }
    }).toJS;
    try {
      final request = action(transaction.objectStore(_objects));
      request.onsuccess = ((web.Event _) {
        result = request.result;
      }).toJS;
    } catch (error, stack) {
      // If queueing any put fails synchronously, roll back the preceding delete too.
      transaction.abort();
      completer.completeError(error, stack);
    }
    return completer.future;
  }

  web.IDBKeyRange _below(String folder) =>
      web.IDBKeyRange.bound('$folder/'.toJS, '$folder\u0030'.toJS, false, true);

  @override
  Future<Uint8List?> read(String path) async {
    final result = await _run('readonly', (store) => store.get(storePath(path).toJS));
    return result == null || result.isUndefined ? null : (result as JSUint8Array).toDart;
  }

  @override
  Future<void> write(String path, List<int> bytes) async {
    final data = bytes is Uint8List ? bytes : Uint8List.fromList(bytes);
    await _run('readwrite', (store) => store.put(data.toJS, storePath(path).toJS));
  }

  void _requireEmpty(web.IDBObjectStore store, web.IDBRequest request) {
    request.onsuccess = ((web.Event _) {
      if ((request.result as JSNumber).toDartInt != 0) store.transaction.abort();
    }).toJS;
  }

  @override
  Future<void> writeNew(String path, List<int> bytes) async {
    final target = storePath(path);
    final data = bytes is Uint8List ? bytes : Uint8List.fromList(bytes);
    await _run('readwrite', (store) {
      _requireEmpty(store, store.count(_below(target)));
      return store.add(data.toJS, target.toJS);
    });
  }

  @override
  Future<List<String>> list(String prefix) async {
    final result = await _run('readonly', (store) => store.getAllKeys(_below(storePath(prefix))));
    return [for (final key in (result as JSArray<JSAny?>).toDart) (key as JSString).toDart]..sort();
  }

  @override
  Future<void> delete(String prefix) async {
    final folder = storePath(prefix);
    await _run('readwrite', (store) => store.delete(folder.toJS));
    await _run('readwrite', (store) => store.delete(_below(folder)));
  }

  @override
  Future<bool> exists(String path) async {
    final folder = storePath(path);
    final own = await _run('readonly', (store) => store.count(folder.toJS));
    if ((own as JSNumber).toDartInt > 0) return true;
    final below = await _run('readonly', (store) => store.count(_below(folder)));
    return (below as JSNumber).toDartInt > 0;
  }

  @override
  Future<void> withProjectLock(String target, Future<void> Function() save) async {
    // An IndexedDB transaction cannot stay open across an asynchronous hash.
    // Hold the origin-wide Web Lock until the write transaction completes.
    if (!web.window.isSecureContext) {
      throw StateError('Open Studio on HTTPS or localhost to autosave safely.');
    }
    // Keep typed Dart errors (including the revision conflict message)
    // instead of returning a boxed JavaScript rejection to the bridge.
    (Object, StackTrace)? failure;
    Future<void> run() async {
      try {
        await save();
      } catch (error, stack) {
        failure = (error, stack);
      }
    }

    await web.window.navigator.locks
        .request('$_name:save:$target', ((web.Lock _) => run().toJS).toJS)
        .toDart;
    final caught = failure;
    if (caught != null) Error.throwWithStackTrace(caught.$1, caught.$2);
  }

  @override
  Future<void> recoverTree(String target) async {}

  // Queue reads synchronously so IndexedDB can service a group in a
  // single transaction. Only publish once every source file is available.
  Future<Map<String, Uint8List>> _stage(String target, Map<String, String> sources) async {
    final staged = <String, Uint8List>{};
    final entries = sources.entries.toList();
    const batch = 64;
    for (var start = 0; start < entries.length; start += batch) {
      final reads = <String, web.IDBRequest>{};
      await _run('readonly', (store) {
        for (var i = start; i < entries.length && i < start + batch; i++) {
          final entry = entries[i];
          reads[storeJoin(target, entry.key)] = store.get(storePath(entry.value).toJS);
        }
        return reads.values.last;
      });
      for (final entry in reads.entries) {
        final result = entry.value.result;
        if (result == null || result.isUndefined) {
          throw StateError('Snapshot source file disappeared.');
        }
        staged[entry.key] = (result as JSUint8Array).toDart;
      }
    }
    return staged;
  }

  @override
  Future<void> replaceTree(String target, Map<String, String> sources) async {
    final replacement = await _stage(target, sources);
    await _run('readwrite', (store) {
      var last = store.delete(_below(storePath(target)));
      for (final entry in replacement.entries) {
        last = store.put(entry.value.toJS, entry.key.toJS);
      }
      return last;
    });
  }

  @override
  Future<void> copyTree(String from, String to) async {
    await stageResources(to, await copySources(this, from, to));
  }

  @override
  Future<void> stageResources(String destination, Map<String, String> sources) async {
    final target = storePath(destination);
    final staged = await _stage(target, sources);
    // Check both the exact key and every descendant in the same transaction
    // as the inserts. A concurrent browser tab may have claimed this name.
    await _run('readwrite', (store) {
      _requireEmpty(store, store.count(target.toJS));
      _requireEmpty(store, store.count(_below(target)));
      late web.IDBRequest last;
      for (final entry in staged.entries) {
        last = store.add(entry.value.toJS, entry.key.toJS);
      }
      return last;
    });
  }
}

String webRoot() => '/synthyboy-skin-studio';

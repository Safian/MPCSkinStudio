// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../core/skin_store.dart';

export 'temp_space_web.dart' if (dart.library.io) 'temp_space_io.dart';

/// One editor's browser scratch roots. Never enumerate the shared temporary
/// directory: other tabs can be working in the same IndexedDB database.
class SessionScratch {
  final _owned = <String>{};

  void register(String created) => _owned.add(storePath(created));

  // If a scratch directory acquires a durable workspace, relinquish ownership
  // for good, even after the user switches away from that workspace.
  void preserve(String workspace) {
    final path = storePath(workspace);
    _owned.removeWhere((root) => storeWithin(root, path) || storeWithin(path, root));
  }

  Future<void> collect(SkinStore store, Iterable<String> livePaths) async {
    if (_owned.isEmpty) return;
    final live = livePaths.map(storePath).toSet();
    for (final root in _owned.toList()) {
      if (live.any((path) => storeWithin(root, path) || storeWithin(path, root))) continue;
      if (!_owned.remove(root)) continue;
      try {
        await store.delete(root);
      } catch (_) {
        // Retry on a later switch rather than fail a successful open/save.
        _owned.add(root);
      }
    }
  }
}

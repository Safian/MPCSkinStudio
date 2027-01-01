// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../platform/skin_store_default.dart';
import '../platform/temp_space.dart';
import 'skin_store.dart';

/// Undo folders of one document in the browser's storage. A closed tab leaves them behind.
class UndoFolders {
  UndoFolders(String root);
  final _created = <String>[];

  Future<String> create(String prefix) async {
    final folder = await createTempFolder(prefix);
    _created.add(folder);
    return folder;
  }

  void markSaved(bool saved) {}

  /// Deletes the folders once their edits are saved, except the one that is opened next.
  Future<void> release({required bool saved, String? nextPath}) async {
    // Unsaved edits keep their snapshots; a later save of another project must not delete them.
    if (!saved) return _created.clear();
    for (final folder in [..._created]) {
      if (nextPath != null && storeWithin(folder, nextPath)) continue;
      await appStore.delete(folder);
      _created.remove(folder);
    }
  }
}

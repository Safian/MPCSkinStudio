// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import '../platform/temp_space.dart';

class UndoFolders {
  UndoFolders(String root);
  Future<String> create(String prefix) => createTempFolder(prefix);
  void markSaved(bool saved) {}
  Future<void> release({required bool saved, String? nextPath}) async {}
}

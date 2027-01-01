// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'core/skin_store_scratch_stub.dart' if (dart.library.io) 'core/skin_store_scratch_io.dart';
import 'core/studio_log.dart';
import 'tool_bridge.dart';

/// Edits that an earlier run could not save come back as new projects, so that nothing existing
/// is overwritten. A snapshot that cannot be read stays where it is.
Future<void> recoverUnsavedEdits(ToolBridge bridge, String root, String projects) async {
  try {
    for (final orphan in await UndoFolders.orphans(root)) {
      try {
        final zip = await bridge.call('projectExportZip', {'skin': orphan.snapshot}) as Json;
        await bridge.call('projectImport', {
          'store': projects,
          'bytes': zip['bytes'],
          'fileName': 'recovered.zip',
          'name': '${orphan.name} (recovered)',
        });
        await UndoFolders.discard(orphan.folder);
      } catch (e) {
        StudioLog.warn('error', 'Could not recover unsaved edits of ${orphan.name}: $e');
      }
    }
  } catch (e) {
    StudioLog.warn('error', 'Could not look for unsaved edits: $e');
  }
}

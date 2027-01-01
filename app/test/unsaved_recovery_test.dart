// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:path/path.dart' as p;
import 'package:tuiskindeck/core/dart_bridge.dart';
import 'package:tuiskindeck/core/skin_core.dart';
import 'package:tuiskindeck/core/skin_store_scratch_io.dart';
import 'package:tuiskindeck/platform/skin_store_default.dart';
import 'package:tuiskindeck/unsaved_recovery.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('unsaved edits of an earlier run come back as a new project, once', () async {
    final root = await Directory.systemTemp.createTemp('studio-recover-');
    addTearDown(() => root.delete(recursive: true));
    final bridge = DartToolBridge(appStore, SdkKit([]));
    final projects = p.join(root.path, 'projects');

    final undo = UndoFolders(root.path);
    final folder = await undo.create('synthyboy-studio-');
    final snapshot = p.join(folder, 'snapshot-1');
    await bridge.call('blankSkin', {'output': snapshot});
    await undo.noteUnsaved(snapshot, 'Lost');
    await undo.release(saved: false);
    // Its own folders belong to a running app; pretend another process made this one.
    await Directory(folder).rename(p.join(root.path, 'undo', 'synthyboy-studio-1-abc'));

    await recoverUnsavedEdits(bridge, root.path, projects);
    await recoverUnsavedEdits(bridge, root.path, projects);

    final rows = await bridge.call('projectList', {'store': projects}) as List;
    expect([for (final row in rows) row['name']], ['Lost (recovered)']);
    expect(await Directory(p.join(root.path, 'undo', 'synthyboy-studio-1-abc')).exists(), isFalse);
  });
}

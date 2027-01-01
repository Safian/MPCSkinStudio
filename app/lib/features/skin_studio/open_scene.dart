// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:material_ui/material_ui.dart';

import '../../tool_bridge.dart';
import 'scene_editor_screen.dart';
import 'scene_project.dart';

/// Opens [record] in the scene editor and returns when it closes. False when the classic editor should open
/// it instead: it has no scene, or the user chose that.
Future<bool> openSceneProject(BuildContext context, Json record) async {
  final project = await SceneProject.load(record);
  if (project == null || !context.mounted) return false;
  if (await project.changedOutside()) {
    if (!context.mounted) return true;
    final restore = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: const Text('This skin was edited outside the scene'),
        content: const Text(
          'The classic editor keeps those edits. The scene version replaces them with the last '
          'version of the scene.',
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c), child: const Text('Cancel')),
          TextButton(
            onPressed: () => Navigator.pop(c, true),
            child: const Text('Use the scene version'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(c, false),
            child: const Text('Open in classic editor'),
          ),
        ],
      ),
    );
    if (restore == null) return true;
    if (!restore) return false;
    if (!context.mounted) return true;
    showDialog<void>(
      context: context,
      barrierDismissible: false,
      builder: (_) => const AlertDialog(content: LinearProgressIndicator()),
    );
    try {
      await project.render();
    } finally {
      if (context.mounted) Navigator.of(context, rootNavigator: true).pop();
    }
  }
  if (!context.mounted) return true;
  final exit = await Navigator.of(
    context,
  ).push(MaterialPageRoute<SceneEditorExit>(builder: (_) => SceneEditorScreen(project: project)));
  return exit != SceneEditorExit.classic;
}

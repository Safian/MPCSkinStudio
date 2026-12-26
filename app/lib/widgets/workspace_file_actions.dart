// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../ai_screen_element.dart';
import '../artwork_repair.dart';
import '../core/parameter_catalogue.dart';
import '../core/plugin_export.dart';
import '../document.dart';
import '../generic_inspector.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../mpc/xl_touch_route.dart';
import '../platform/platform_info.dart';
import '../platform/project_share.dart';
import '../platform/skin_store_default.dart';
import '../state/ui_effect_cubit.dart';
import '../tool_bridge.dart';
import 'workspace_dialogs.dart';

/// Encapsulates async file-picker, dialog, Siri-label, and MPC-route actions
/// invoked from [Workspace].
class WorkspaceFileActions {
  bool _armingXlCutoff = false;

  Future<void> saveProjectChanges(BuildContext context, StudioDocument doc) async {
    if (doc.activeProject == null || doc.busy) return;
    if (doc.needsSave) await doc.retryAutosave();
    if (!context.mounted || doc.needsSave || doc.error != null || doc.activeProject == null) return;
    showStudioSnackBar(
      context,
      kIsWeb ? 'Applied changes saved in this browser.' : 'Applied changes saved on this device.',
      duration: const Duration(seconds: 2),
    );
  }

  Future<void> openSkinFolder(
    BuildContext context,
    StudioDocument doc, {
    bool genericMode = false,
  }) async {
    if (doc.needsSave) {
      final proceed = await showDialog<bool>(
        context: context,
        builder: (c) => AlertDialog(
          title: const Text('Open another document?'),
          content: const Text(
            'Current edits are stored in a temporary snapshot. Export them first if needed.',
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
            FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Continue')),
          ],
        ),
      );
      if (proceed != true || !context.mounted) return;
    }
    try {
      final directory = await FilePicker.platform.getDirectoryPath(
        dialogTitle: genericMode ? 'Open generic MPC draft' : 'Open native skin folder',
      );
      if (directory == null || !context.mounted) return;
      if (genericMode) {
        final info = await doc.bridge.call('inspectGeneric', {'source': directory}) as Json;
        if (!context.mounted) return;
        if ((info['assets'] as List).any((a) => a['available'] != true)) {
          final plan = await doc.bridge.call('repairArtworkPlan', {
            'adapter': 'generic',
            'source': directory,
          }) as Json;
          if (!context.mounted) return;
          final repaired = await showDialog<String>(
            context: context,
            barrierDismissible: false,
            builder: (_) => ArtworkRepair(
              bridge: doc.bridge,
              source: directory,
              plan: plan,
              budget: doc.aiBudget,
            ),
          );
          if (repaired != null && context.mounted) await doc.open(repaired, genericMode: true);
          return;
        }
      }
      final catalogue = await ParameterCatalogue.fromStore(
        appStore,
        directory,
        name: p.basename(directory),
      );
      await doc.open(directory, genericMode: genericMode, plugin: catalogue);
    } catch (e) {
      if (context.mounted) doc.reportError(e);
    }
  }

  Future<void> exportSkin(
    BuildContext context,
    StudioDocument doc, {
    bool native = false,
  }) async {
    try {
      final parent = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Choose export parent folder',
      );
      if (parent == null || !context.mounted) return;
      final name = await showDialog<String>(
        context: context,
        builder: (_) => const OutputNameDialog(),
      );
      if (name != null && context.mounted) {
        await doc.exportDocument(p.join(parent, name), native: native);
      }
    } catch (e) {
      if (context.mounted) doc.reportError(e);
    }
  }

  Future<void> inspectGenericFolder(BuildContext context, StudioDocument doc) async {
    try {
      final directory = await FilePicker.platform.getDirectoryPath(
        dialogTitle: 'Inspect MPC skin folder (read-only)',
      );
      if (directory == null || !context.mounted) return;
      // Modal progress is separate from the current editable document.
      final report = doc.bridge.call('inspectGeneric', {'source': directory});
      await showDialog<void>(
        context: context,
        builder: (_) => FutureBuilder<dynamic>(
          future: report,
          builder: (c, snapshot) {
            if (snapshot.hasData) return GenericInspector(report: snapshot.data as Json);
            return AlertDialog(
              title: const Text('Generic MPC inspection'),
              content: snapshot.hasError
                  ? Text(snapshot.error.toString())
                  : const SizedBox(height: 64, child: Center(child: CircularProgressIndicator())),
              actions: [TextButton(onPressed: () => Navigator.pop(c), child: const Text('Close'))],
            );
          },
        ),
      );
    } catch (e) {
      if (context.mounted) doc.reportError(e);
    }
  }

  Future<bool> confirmArchiveOpen(BuildContext context, StudioDocument doc) async {
    if (!doc.needsSave) return true;
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: const Text('Open another document?'),
        content: const Text('Export current edits first if you need a permanent copy.'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(c, true), child: const Text('Continue')),
        ],
      ),
    );
    return confirmed == true;
  }

  Future<void> openSkinZip(BuildContext context, StudioDocument doc) async {
    if (!await confirmArchiveOpen(context, doc) || !context.mounted) return;
    try {
      final result = await FilePicker.platform.pickFiles(
        type: FileType.custom,
        allowedExtensions: ['zip'],
      );
      final path = result?.files.single.path;
      if (path != null && context.mounted) await doc.openSkinZip(path);
    } catch (error) {
      if (context.mounted) doc.reportError(error);
    }
  }

  Future<void> workspaceFileAction(
    BuildContext context,
    StudioDocument doc,
    String action,
  ) async {
    try {
      if (!isDesktop || action == 'share') {
        final bytes = await doc.exportPackage();
        if (bytes != null && context.mounted) {
          doc.clearNotice();
          if (action == 'share') {
            final box = context.findRenderObject();
            final origin = box is RenderBox && box.hasSize
                ? box.localToGlobal(Offset.zero) & box.size
                : null;
            await shareProjectArchive(bytes, '${doc.activeProject!['id']}.zip', origin: origin);
            return;
          }
          final path = await FilePicker.platform.saveFile(
            dialogTitle: 'Save editable copy',
            fileName: '${doc.activeProject!['id']}.zip',
            bytes: bytes,
            type: FileType.custom,
            allowedExtensions: ['zip'],
          );
          if (context.mounted && (kIsWeb || path != null)) {
            showStudioSnackBar(
              context,
              kIsWeb ? 'Download started.' : 'Editable copy saved.',
            );
          }
        }
        return;
      }
      final folder = await FilePicker.platform.getDirectoryPath(
        dialogTitle: action == 'open' ? 'Open Studio workspace' : 'Choose a destination',
      );
      if (folder == null || !context.mounted) return;
      if (action == 'open') {
        if (await confirmArchiveOpen(context, doc) && context.mounted) {
          await doc.openProject(folder);
        }
        return;
      }
      final name = await showDialog<String>(
        context: context,
        builder: (_) => const OutputNameDialog(),
      );
      if (name == null || !context.mounted) return;
      final output = p.join(folder, name);
      switch (action) {
        case 'backup':
          await doc.exportPackage(output: output.endsWith('.zip') ? output : '$output.zip');
        case 'folder':
          await doc.exportProjectFolder(output);
        case 'save':
          await doc.saveProject(output);
      }
    } catch (e) {
      if (context.mounted) doc.reportError(e);
    }
  }

  Future<void> reviewVoiceLabel(
    BuildContext context,
    StudioDocument doc,
    String text, {
    bool Function()? isClosing,
  }) async {
    if (!context.mounted ||
        (isClosing?.call() ?? false) ||
        ModalRoute.of(context)?.isActive != true) {
      return;
    }
    try {
      if (doc.busy) {
        throw const BridgeException('Wait for the edit to finish, then ask Siri again.');
      }
      final element = AiScreenElement.voiceLabel(doc, text);
      final approval = await showDialog<bool>(
        context: context,
        builder: (dialog) => AlertDialog(
          title: const Text('Review Siri label'),
          content: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text('Screen: ${doc.screen?['name'] ?? 'Current screen'}'),
              const SizedBox(height: 8),
              SelectableText(element.title),
            ],
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(dialog, false), child: const Text('Cancel')),
            FilledButton(
              onPressed: () => Navigator.pop(dialog, true),
              child: const Text('Add label'),
            ),
          ],
        ),
      );
      if (!context.mounted || (isClosing?.call() ?? false) || approval != true) return;
      if (doc.busy ||
          !identical(doc.projection, element.projection) ||
          !canPlaceAgentElement(doc)) {
        throw const BridgeException('The screen changed. Ask Siri again on the intended screen.');
      }
      await doc.placeElements([element.part]);
    } on BridgeException catch (error) {
      if (context.mounted) showStudioSnackBar(context, error.message);
    }
  }

  Future<void> startXlFilterTouch(BuildContext context, StudioDocument doc) async {
    final source = doc.source;
    final revision = doc.inspection?['revision'];
    final projection = doc.projection;
    if (_armingXlCutoff || source == null || revision is! String || !isXlFilterScreen(doc)) return;
    final anchors = doc.nodes.map((node) => xlFilterCutoffAnchor(doc, node)).nonNulls.toSet();
    if (anchors.length != 1) {
      doc.reportError('The active skin does not expose a compatible Filter 1 Cutoff dial.');
      return;
    }
    _armingXlCutoff = true;
    void check() {
      if (!context.mounted ||
          doc.busy ||
          doc.source != source ||
          !identical(doc.projection, projection) ||
          doc.inspection?['revision'] != revision) {
        throw const FormatException('The open Filter 1 screen changed. Enable live control again.');
      }
    }

    try {
      final remoteView = await lan.armXlFilterTouch(
        context,
        () {
          check();
          return preparePluginExport(appStore, source: source, revision: revision);
        },
        check,
        anchors.single,
      );
      if (!context.mounted || remoteView == null) return;
      check();
      await Navigator.of(context).push<void>(MaterialPageRoute(builder: (_) => remoteView));
    } catch (error) {
      if (context.mounted) doc.reportError(error);
    } finally {
      _armingXlCutoff = false;
    }
  }
}

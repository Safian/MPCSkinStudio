// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:flutter/services.dart' show LogicalKeyboardKey;
import 'package:material_ui/material_ui.dart';

import 'core/plugin_export.dart';
import 'core/plugin_export_layout.dart';
import 'core/plugin_export_stub.dart' if (dart.library.io) 'core/plugin_export_io.dart' as disk;
import 'core/skin_connection.dart';
import 'core/skin_files.dart' as files;
import 'core/skin_folder_export.dart';
import 'core/skin_store.dart';
import 'document.dart';
import 'github_dialog.dart';
import 'mpc/lan_stub.dart' if (dart.library.io) 'mpc/lan_dialog.dart' as lan;
import 'platform/platform_info.dart';
import 'platform/project_share.dart';
import 'platform/skin_store_default.dart';
import 'state/ui_effect_cubit.dart';
import 'widgets/connections_dialog.dart';
import 'widgets/skin_diff_sheet.dart';
import 'widgets/studio_chrome.dart';

Future<void> showProjectExportDialog(BuildContext context, StudioDocument doc) async {
  // Pin the open snapshot before a picker or confirmation can yield control.
  final source = doc.source, revision = doc.inspection?['revision'];
  if (doc.busy || source == null || revision is! String) return;
  await _showExport(
    context,
    _ExportDialog(
      source,
      revision,
      doc.activeProject?['name'] ?? doc.activeProject?['id'],
      doc: doc,
      record: doc.activeProject,
    ),
  );
}

Future<void> showMpcSession(BuildContext context, StudioDocument doc) async {
  final source = doc.source, revision = doc.inspection?['revision'];
  if (doc.busy || source == null || revision is! String) return;
  void check() {
    if (doc.busy || doc.source != source || doc.inspection?['revision'] != revision) {
      throw StateError('The open skin changed. Review it again.');
    }
  }

  Future<PluginExportPlan> prepare() {
    check();
    return preparePluginExport(appStore, source: source, revision: revision);
  }

  await lan.showMpcLan(context, prepare, check, doc);
}

String get _projects => storeJoin(storeRoot(), 'projects');

Future<void> showSavedProjectExportDialog(BuildContext context, Map<String, dynamic> record) async {
  final id = record['id'], path = record['path'];
  if (id is! String ||
      !RegExp(r'^[a-zA-Z0-9_-]+$').hasMatch(id) ||
      path is! String ||
      storePath(path) != storeJoin(_projects, '$id/skin')) {
    throw const FormatException('Choose a saved Studio project.');
  }
  final source = storePath(path);
  final revision = await files.revision(appStore, source);
  if (!context.mounted) return;
  await _showExport(context, _ExportDialog(source, revision, record['name'] ?? id, record: record));
}

const _openConnectionsSentinel = '__open_connections__';

Future<void> _showExport(BuildContext context, _ExportDialog dialog) async {
  // Escape and the barrier close it; the dialog's PopScope holds it while an export runs.
  final message = await showDialog<String>(context: context, builder: (_) => dialog);
  if (message == _openConnectionsSentinel && dialog.doc != null && context.mounted) {
    await showConnectionsDialog(context, dialog.doc!);
    return;
  }
  if (message != null && context.mounted) {
    showStudioSnackBar(context, message);
  }
}

class _ExportDialog extends StatefulWidget {
  const _ExportDialog(this.source, this.revision, this.name, {this.doc, this.record});
  final Map<String, dynamic>? record;
  final StudioDocument? doc;
  final Object? name;
  final String source, revision;

  @override
  State<_ExportDialog> createState() => _ExportDialogState();
}

class _ExportDialogState extends State<_ExportDialog> {
  bool plugin = false, working = false;
  late String layout = switch (widget.record?['githubLayout']) {
    'modular' => 'modular',
    'native' => 'native',
    _ => 'runtime',
  };
  String? error;
  PluginExportPlan? plan;

  void _checkSource() {
    final doc = widget.doc;
    // The export plan checks the files against the pinned revision for
    // both flows. An open editor may also have switched to another snapshot.
    if (doc == null) return;
    if (doc.busy || doc.source != widget.source || doc.inspection?['revision'] != widget.revision) {
      throw StateError('The open skin changed. Close this dialog and export again.');
    }
  }

  // Edits can live in a temporary snapshot while the open project autosaves
  // elsewhere. Neither location is an export destination.
  Future<void> _checkDestination(String path, {bool folder = false}) async {
    final activeSkin = widget.doc?.activeProject?['path'];
    final project = widget.doc?.projectPath;
    final target = (await disk.resolvedPath(appStore, path)).toLowerCase();
    for (final root in [
      _projects,
      widget.source,
      if (activeSkin is String) activeSkin,
      if (project != null) project,
    ]) {
      final protected = (await disk.resolvedPath(appStore, root)).toLowerCase();
      if (storeWithin(protected, target) || (folder && storeWithin(target, protected))) {
        throw StateError(
          'Choose a destination outside the source skin and the Studio projects folder.',
        );
      }
    }
  }

  Future<void> _run(Future<String?> Function() action) async {
    if (working) return;
    setState(() {
      working = true;
      error = null;
    });
    try {
      _checkSource();
      final message = await action();
      if (message != null && mounted) Navigator.pop(context, message);
    } catch (e) {
      if (mounted) {
        setState(() {
          error = e is StateError ? e.message : e.toString();
          plan = null;
        });
      }
    } finally {
      if (mounted) setState(() => working = false);
    }
  }

  Future<String?> _chooseProject() async {
    setState(() => plan = null);
    final folder = await FilePicker.platform.getDirectoryPath(
      dialogTitle: 'Choose the plugin project folder',
    );
    if (!mounted || folder == null) return null;
    _checkSource();
    await _checkDestination(folder);
    final pending = await preparePluginExport(
      appStore,
      source: widget.source,
      revision: widget.revision,
      projectRoot: folder,
    );
    if (!mounted) return null;
    _checkSource();
    await _checkDestination(pending.target, folder: true);
    if (!mounted) return null;
    setState(() => plan = pending);
    return null;
  }

  static bool _isEditorFile(String name) {
    final parts = name.toLowerCase().split('/');
    final file = parts.last;
    return parts.any((part) => part.startsWith('.') || part == '__macosx') ||
        (file.startsWith('studio-') && file.endsWith('.json')) ||
        const {'project.json', 'theme.json', 'colors.json', 'skin-sync.json'}.contains(file);
  }

  Future<PluginFiles> _projectedExportFiles(String targetLayout) async {
    final raw = await readLayout(appStore, widget.source);
    final filtered = <String, Uint8List>{
      for (final entry in raw.entries)
        if (!_isEditorFile(entry.key)) entry.key: entry.value,
    };
    final native = nativePluginLayout(filtered);
    return targetLayout == 'modular' ? splitPluginLayout(native) : native;
  }

  Future<String?> _publish() async {
    final pending = plan!;
    final remoteConn = StoreFolderConnection(appStore, pending.target);
    final targets = await remoteConn.listTargets();
    final localFiles = await _projectedExportFiles(pending.layout);
    final diff = targets.isEmpty
        ? SkinDiff.compute(localFiles, const {})
        : await remoteConn.diff(targets.single, localFiles);
    if (!mounted) return null;
    final replace = pending.conflicts > 0 || diff.hasChanges;
    final confirm = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: Text(replace ? 'Replace existing skin files?' : 'Write to this plugin project?'),
        scrollable: true,
        content: SizedBox(
          width: 440,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            mainAxisSize: MainAxisSize.min,
            children: [
              SelectableText(pending.target),
              const SizedBox(height: 12),
              Text('Files to write: ${pending.fileCount}'),
              const SizedBox(height: 12),
              SkinDiffList(diff: diff),
              if (replace) ...[
                const SizedBox(height: 8),
                if (pending.layout == 'modular')
                  const Text('Screen files missing from this export will be removed.'),
                const SizedBox(height: 8),
                Text(
                  'This cannot be undone. Back up the current skin first if you want to keep it.',
                  style: TextStyle(color: Theme.of(c).colorScheme.error),
                ),
              ],
            ],
          ),
        ),
        actions: [
          TextButton(
            autofocus: true,
            onPressed: () => Navigator.pop(c, false),
            child: const Text('Cancel'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(c, true),
            child: Text(replace ? 'Replace files' : 'Write files'),
          ),
        ],
      ),
    );
    if (!mounted || confirm != true) return null;
    _checkSource();
    await _checkDestination(pending.target, folder: true);
    await pending.publish(overwrite: true);
    return 'Exported ${pending.fileCount} files to ${pending.target}';
  }

  Future<String?> _zip({bool share = false}) async {
    final suggested = (widget.name ?? '')
        .toString()
        .trim()
        .replaceAll(RegExp(r'[\\/:*?"<>|\x00-\x1f]'), '_')
        .replaceAll(RegExp(r'^\.+|[. ]+$'), '');
    final name = suggested.isEmpty ? 'skin' : String.fromCharCodes(suggested.runes.take(60));
    String? target;
    if (isDesktop && !share) {
      final path = await FilePicker.platform.saveFile(
        dialogTitle: 'Export a new ZIP',
        fileName: '$name.zip',
        type: FileType.custom,
        allowedExtensions: ['zip'],
      );
      if (path == null || !mounted) return null;
      target = storePath(path.toLowerCase().endsWith('.zip') ? path : '$path.zip');
      await _checkDestination(target);
      if (await appStore.exists(target)) {
        throw StateError('That ZIP already exists. Choose a new name.');
      }
    }
    if (!mounted) return null;
    _checkSource();
    final pending = await preparePluginExport(
      appStore,
      source: widget.source,
      revision: widget.revision,
      projectRoot: null,
      zipLayout: layout,
    );
    final bytes = await pending.zip();
    if (!mounted) return null;
    _checkSource();
    if (share) {
      final box = context.findRenderObject();
      final origin = box is RenderBox && box.hasSize
          ? box.localToGlobal(Offset.zero) & box.size
          : null;
      await shareProjectArchive(bytes, '$name.zip', origin: origin);
      return null;
    }
    if (target != null) {
      await _checkDestination(target);
      await appStore.writeNew(target, bytes);
      return 'Exported $target';
    }
    final saved = await FilePicker.platform.saveFile(
      fileName: '$name.zip',
      bytes: bytes,
      type: FileType.custom,
      allowedExtensions: ['zip'],
    );
    if (kIsWeb) return 'ZIP download started.';
    return saved == null ? null : 'ZIP saved.';
  }

  Future<String?> _github() async {
    final chosenLayout = layout;
    final record = widget.record;
    final ref = record?['githubRef'];
    final path = record?['skinPath'];
    final source = record?['source'];
    final imported = ref is String && path is String && source is String;
    final exported = await showGitHubExport(
      context,
      repository: imported ? source : '',
      base: imported ? ref : '',
      folder: imported
          ? (path.isEmpty ? '.' : path)
          : (chosenLayout == 'runtime' ? 'Plugin Skins' : 'skin'),
      prepare: () {
        _checkSource();
        return preparePluginExport(
          appStore,
          source: widget.source,
          revision: widget.revision,
          zipLayout: chosenLayout,
        );
      },
    );
    return exported ? 'Skin export prepared on GitHub.' : null;
  }

  String _changes(PluginExportPlan pending) {
    final action = pending.layout == 'modular' ? 'replace or remove' : 'replace';
    return 'Existing files to $action: ${pending.conflicts}';
  }

  @override
  Widget build(BuildContext context) => CallbackShortcuts(
    // Escape closes the dialog itself and does not depend on the barrier being dismissible;
    // the PopScope below still holds it while an export runs.
    bindings: {
      const SingleActivator(LogicalKeyboardKey.escape): () => Navigator.of(context).maybePop(),
    },
    child: Focus(autofocus: true, skipTraversal: true, child: _dialog(context)),
  );

  Widget _dialog(BuildContext context) {
    final pending = plan;
    return PopScope<String>(
      canPop: !working,
      child: StudioModal(
        title: 'Export skin',
        titleIcon: Icons.ios_share,
        width: 460,
        canClose: !working,
        footer: Row(
          mainAxisAlignment: MainAxisAlignment.end,
          children: [
            TextButton(
              onPressed: working ? null : () => Navigator.pop(context),
              child: const Text('Cancel'),
            ),
            const Spacer(),
            if (!plugin && supportsProjectSharing) ...[
              OutlinedButton.icon(
                onPressed: working ? null : () => _run(() => _zip(share: true)),
                icon: const Icon(Icons.share, size: 16),
                label: const Text('Share ZIP'),
              ),
              const SizedBox(width: 8),
            ],
            FilledButton(
              onPressed: working || (plugin && pending == null)
                  ? null
                  : () => _run(plugin ? _publish : () => _zip()),
              child: Text(
                plugin
                    ? 'Review changes'
                    : kIsWeb
                    ? 'Download ZIP'
                    : 'Save ZIP',
              ),
            ),
          ],
        ),
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (isDesktop) ...[
                SegmentedButton<bool>(
                  segments: const [
                    ButtonSegment(value: false, label: Text('ZIP archive')),
                    ButtonSegment(value: true, label: Text('Plugin project')),
                  ],
                  showSelectedIcon: false,
                  selected: {plugin},
                  onSelectionChanged: working
                      ? null
                      : (values) => setState(() {
                          plugin = values.single;
                          error = null;
                          plan = null;
                        }),
                ),
                const SizedBox(height: 18),
              ],
              if (plugin) ...[
                const Text(
                  'Choose the folder containing skin/ or Plugin Skins/. You can review changes before writing files.',
                ),
                const SizedBox(height: 12),
                OutlinedButton.icon(
                  onPressed: working ? null : () => _run(_chooseProject),
                  icon: const Icon(Icons.folder_open),
                  label: Text(pending == null ? 'Choose plugin folder' : 'Change folder'),
                ),
                if (pending != null) ...[
                  const SizedBox(height: 12),
                  SelectableText(pending.target),
                  const SizedBox(height: 6),
                  Text(
                    '${pending.layout == 'modular' ? 'Modular' : 'Native'} · ${pending.fileCount} files',
                  ),
                  if (pending.conflicts > 0)
                    Text(
                      _changes(pending),
                      style: TextStyle(color: Theme.of(context).colorScheme.error),
                    ),
                ],
              ] else ...[
                const Text('Skin format'),
                DropdownButton<String>(
                  isExpanded: true,
                  itemHeight: null,
                  value: layout,
                  items: const [
                    DropdownMenuItem(value: 'runtime', child: Text('MPC plugin')),
                    DropdownMenuItem(value: 'native', child: Text('Native project')),
                    DropdownMenuItem(value: 'modular', child: Text('Modular project')),
                  ],
                  onChanged: working
                      ? null
                      : (value) => setState(() {
                          if (value != null) layout = value;
                          error = null;
                        }),
                ),
                const SizedBox(height: 8),
                Text(switch (layout) {
                  'modular' =>
                    'For projects with skin/layout.json. Each screen gets a separate file.',
                  'native' =>
                    'Includes TUI.json and any existing Q-Link assignments in the skin/ folder.',
                  _ => 'For MPC plugins with plugin.json. The ZIP puts the skin in Plugin Skins/.',
                }),
              ],
              if (!plugin && !kIsWeb)
                OutlinedButton.icon(
                  onPressed: working ? null : () => _run(_github),
                  icon: const Icon(Icons.cloud_upload_outlined),
                  label: const Text('Export to GitHub…'),
                ),
              if (lan.lanAvailable && widget.doc != null) ...[
                const Divider(height: 28),
                OutlinedButton.icon(
                  onPressed: working
                      ? null
                      : () => _run(() async {
                          await showMpcSession(context, widget.doc!);
                          if (context.mounted && widget.doc!.source != widget.source) {
                            Navigator.pop(context);
                          }
                          return null;
                        }),
                  icon: const Icon(Icons.send_outlined),
                  label: Text(lan.lanLinked ? 'MPC network session…' : 'Connect to MPC…'),
                ),
              ],
              if (widget.doc != null) ...[
                if (!lan.lanAvailable) const Divider(height: 28) else const SizedBox(height: 8),
                OutlinedButton.icon(
                  onPressed: working
                      ? null
                      : () => Navigator.pop(context, _openConnectionsSentinel),
                  icon: const Icon(Icons.sync_alt_outlined),
                  label: const Text('Connections & Sync…'),
                ),
              ],
              if (working) ...[const SizedBox(height: 16), const LinearProgressIndicator()],
              if (error != null) ...[
                const SizedBox(height: 12),
                SelectableText(
                  error!,
                  style: TextStyle(color: Theme.of(context).colorScheme.error),
                ),
              ],
            ],
          ),
        ),
      ),
    );
  }
}

// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:flutter/services.dart' show Clipboard, ClipboardData;
import 'package:material_ui/material_ui.dart';
import 'package:url_launcher/url_launcher.dart';

import '../core/github_exchange.dart';
import '../core/lossless_json.dart' show CoreError;
import '../core/plugin_export.dart';
import '../core/plugin_export_layout.dart';
import '../core/plugin_export_stub.dart'
    if (dart.library.io) '../core/plugin_export_io.dart'
    as disk;
import '../core/skin_connection.dart';
import '../core/skin_folder_export.dart' show readLayout;
import '../core/skin_store.dart';
import '../document.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../platform/platform_info.dart';
import '../platform/project_share.dart';
import '../platform/skin_store_default.dart';
import '../project_export_dialog.dart' show showMpcSession;
import '../state/ui_effect_cubit.dart';
import '../tool_bridge.dart' show BridgeException;
import '../studio_theme.dart';
import 'skin_diff_sheet.dart';
import 'studio_chrome.dart';

enum _ConnectionTab { local, zip, github, mpcLan }

/// Opens the unified Connections & Sync dialog for [doc].
Future<void> showConnectionsDialog(BuildContext context, StudioDocument doc) async {
  if (doc.busy || doc.source == null || doc.inspection?['revision'] is! String) {
    return;
  }
  await showDialog<void>(
    context: context,
    barrierDismissible: false,
    builder: (_) => _ConnectionsDialog(doc: doc),
  );
}

class _ConnectionsDialog extends StatefulWidget {
  const _ConnectionsDialog({required this.doc});

  final StudioDocument doc;

  @override
  State<_ConnectionsDialog> createState() => _ConnectionsDialogState();
}

class _ConnectionsDialogState extends State<_ConnectionsDialog> {
  _ConnectionTab _tab = isDesktop ? _ConnectionTab.local : _ConnectionTab.zip;
  bool _busy = false;
  String? _error;

  // Local / Simulated MPC state
  bool _simulatedMpc = false;
  String? _folderPath;
  StoreFolderConnection? _folderConnection;
  List<SkinTarget> _folderTargets = const [];
  SkinTarget? _folderTarget;
  SkinDiff? _folderDiff;
  List<SkinBackupRecord> _folderBackups = const [];

  // ZIP state
  String? _zipFileName;
  ZipArchiveConnection? _zipConnection;
  List<SkinTarget> _zipTargets = const [];
  SkinTarget? _zipTarget;
  SkinDiff? _zipDiff;
  late String _zipExportLayout = _initialLayout();

  // GitHub state
  late final TextEditingController _repoController = TextEditingController(
    text: _isImportedFromGitHub ? (widget.doc.activeProject?['source'] as String? ?? '') : '',
  );
  late final TextEditingController _branchController = TextEditingController(
    text: _isImportedFromGitHub ? (widget.doc.activeProject?['githubRef'] as String? ?? '') : '',
  );
  late final TextEditingController _githubFolderController = TextEditingController(
    text: _initialGitHubFolder(),
  );
  final TextEditingController _tokenController = TextEditingController();
  late String _githubLayout = _initialLayout(defaultToNative: true);
  bool _githubOpenPr = true;
  GitHubSkinConnection? _githubConnection;
  GitHubExchange? _githubExchange;
  List<SkinTarget> _githubTargets = const [];
  SkinTarget? _githubTarget;
  SkinDiff? _githubDiff;
  ({Uri url, bool opened})? _githubProposeResult;
  bool _githubNothingChanged = false;

  bool get _isImportedFromGitHub {
    final record = widget.doc.activeProject;
    return record?['githubRef'] is String &&
        record?['skinPath'] is String &&
        record?['source'] is String;
  }

  String _initialLayout({bool defaultToNative = false}) =>
      switch (widget.doc.activeProject?['githubLayout']) {
        'modular' => 'modular',
        'native' => 'native',
        'runtime' => 'runtime',
        _ => defaultToNative ? 'native' : 'runtime',
      };

  String _initialGitHubFolder() {
    if (!_isImportedFromGitHub) return 'skin';
    final path = widget.doc.activeProject?['skinPath'] as String? ?? '';
    return path.isEmpty ? '.' : path;
  }

  bool get _canPullIntoProject =>
      widget.doc.activeProject != null &&
      !widget.doc.generic &&
      widget.doc.inspection?['revision'] is String;

  String get _projectsRoot => storeJoin(storeRoot(), 'projects');

  @override
  void dispose() {
    _repoController.dispose();
    _branchController.dispose();
    _githubFolderController.dispose();
    _tokenController.dispose();
    super.dispose();
  }

  Future<void> _run(Future<void> Function() action) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await action();
    } catch (failure) {
      if (mounted) {
        setState(() => _error = _formatError(failure));
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  String _formatError(Object failure) => switch (failure) {
    CoreError() => failure.message,
    BridgeException() => failure.message,
    StateError() => failure.message,
    FormatException() => failure.message,
    UnsupportedError() => failure.message ?? 'This action is not available on this platform.',
    _ => failure.toString(),
  };

  static bool _isEditorFile(String name) {
    final parts = name.toLowerCase().split('/');
    final file = parts.last;
    return parts.any((part) => part.startsWith('.') || part == '__macosx') ||
        (file.startsWith('studio-') && file.endsWith('.json')) ||
        const {'project.json', 'theme.json', 'colors.json', 'skin-sync.json'}.contains(file);
  }

  (String source, String revision) _requireOpenSnapshot() {
    final source = widget.doc.source;
    final revision = widget.doc.inspection?['revision'];
    if (widget.doc.busy || source == null || revision is! String) {
      throw const CoreError('No open skin snapshot is ready.');
    }
    return (source, revision);
  }

  Future<PluginFiles> _currentLocalFiles(String targetLayout) async {
    final (source, _) = _requireOpenSnapshot();
    final raw = await readLayout(appStore, source);
    final filtered = <String, Uint8List>{
      for (final entry in raw.entries)
        if (!_isEditorFile(entry.key)) entry.key: entry.value,
    };
    if (!filtered.containsKey('TUI.json') && !filtered.containsKey('layout.json')) {
      return filtered;
    }
    final native = nativePluginLayout(filtered);
    if (targetLayout == 'modular' && native.containsKey('Q-Links.json')) {
      return splitPluginLayout(native);
    }
    return native;
  }

  Future<PluginFiles> _preparePushFiles(String targetLayout) async {
    final (source, revision) = _requireOpenSnapshot();
    final plan = await preparePluginExport(
      appStore,
      source: source,
      revision: revision,
      zipLayout: targetLayout,
    );
    return plan.repositorySnapshot();
  }

  Future<void> _checkSafeDestination(String path, {bool folder = false}) async {
    final (source, _) = _requireOpenSnapshot();
    final activeSkin = widget.doc.activeProject?['path'];
    final project = widget.doc.projectPath;
    final target = (await disk.resolvedPath(appStore, path)).toLowerCase();
    for (final root in [
      _projectsRoot,
      source,
      if (activeSkin is String) activeSkin,
      if (project != null) project,
    ]) {
      final protected = (await disk.resolvedPath(appStore, root)).toLowerCase();
      if (storeWithin(protected, target) || (folder && storeWithin(target, protected))) {
        throw const CoreError(
          'Choose a destination outside the source skin and the Studio projects folder.',
        );
      }
    }
  }

  Future<bool> _confirmAction({
    required String title,
    required String message,
    required String confirmLabel,
    SkinDiff? diff,
    bool destructiveWarning = false,
  }) async {
    if (!mounted) return false;
    final result = await showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (dialogContext) => AlertDialog(
        title: Text(title),
        scrollable: true,
        content: SizedBox(
          width: 440,
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Text(message),
              if (diff != null) ...[const SizedBox(height: 12), SkinDiffList(diff: diff)],
              if (destructiveWarning) ...[
                const SizedBox(height: 12),
                Text(
                  'Existing files in the target may be replaced.',
                  style: TextStyle(color: Theme.of(dialogContext).colorScheme.error),
                ),
              ],
            ],
          ),
        ),
        actions: [
          TextButton(
            autofocus: true,
            onPressed: () => Navigator.pop(dialogContext, false),
            child: const Text('Cancel'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(dialogContext, true),
            child: Text(confirmLabel),
          ),
        ],
      ),
    );
    return result == true;
  }

  Future<void> _pullIntoProject(
    SkinConnection connection,
    SkinTarget target, {
    SkinDiff? currentDiff,
  }) async {
    if (!_canPullIntoProject) {
      throw const CoreError('Open an editable Studio project before pulling a skin.');
    }
    final (_, revision) = _requireOpenSnapshot();
    final files = await connection.pull(target);
    if (!mounted) return;
    if (currentDiff != null && currentDiff.hasChanges) {
      final projectName = (widget.doc.activeProject?['name'] as String?) ?? 'the open project';
      final confirmed = await _confirmAction(
        title: 'Pull skin into project?',
        message: 'Replace the editable skin in $projectName with ${target.name}?',
        confirmLabel: 'Pull into project',
        diff: currentDiff,
      );
      if (!confirmed || !mounted) return;
    }
    final normalized = files.containsKey('layout.json')
        ? (() {
            validateModularLayoutKeys(files.keys, itemLabel: 'modular skin file');
            return nativePluginLayout(files);
          })()
        : files;
    await widget.doc.takeMpcSkin(normalized, expectedRevision: revision);
    if (mounted) {
      showStudioSnackBar(context, 'Updated open project from ${target.name}.');
    }
  }

  // ---------------------------------------------------------------------------
  // Local / Simulated MPC
  // ---------------------------------------------------------------------------

  Future<void> _pickLocalFolder() async {
    final folder = await FilePicker.platform.getDirectoryPath(
      dialogTitle: _simulatedMpc
          ? 'Choose Simulated MPC folder'
          : 'Choose local plugin or skin folder',
    );
    if (folder == null || !mounted) return;
    await _checkSafeDestination(folder, folder: true);
    _folderPath = folder;
    await _loadFolderConnection();
  }

  Future<void> _loadFolderConnection() async {
    final path = _folderPath;
    if (path == null) return;
    final conn = StoreFolderConnection(
      appStore,
      path,
      kind: _simulatedMpc ? SkinConnectionKind.simulatedMpc : SkinConnectionKind.localFolder,
    );
    final targets = await conn.listTargets();
    if (!mounted) return;
    final nextTarget =
        targets.where((t) => t.id == _folderTarget?.id).firstOrNull ?? targets.firstOrNull;
    _folderConnection = conn;
    _folderTargets = targets;
    _folderTarget = nextTarget;
    _folderDiff = null;
    _folderBackups = const [];
    if (nextTarget != null) {
      await _refreshFolderTarget(nextTarget);
    } else if (mounted) {
      setState(() {});
    }
  }

  Future<void> _refreshFolderTarget(SkinTarget target) async {
    final conn = _folderConnection;
    if (conn == null) return;
    final localFiles = await _currentLocalFiles(target.layout);
    final diff = await conn.diff(target, localFiles);
    final backups = await conn.listBackups(target);
    if (!mounted) return;
    setState(() {
      _folderTarget = target;
      _folderDiff = diff;
      _folderBackups = backups;
    });
  }

  Future<void> _pushFolderTarget() async {
    final conn = _folderConnection;
    final target = _folderTarget;
    if (conn == null || target == null) return;
    await _checkSafeDestination(target.location, folder: true);
    final files = await _preparePushFiles(target.layout);
    final localFiles = await _currentLocalFiles(target.layout);
    final diff = await conn.diff(target, localFiles);
    if (!mounted) return;
    if (diff.hasChanges) {
      final confirmed = await _confirmAction(
        title: 'Push skin with backup?',
        message: 'A backup of ${target.name} will be saved before writing.',
        confirmLabel: 'Push with backup',
        diff: diff,
        destructiveWarning: true,
      );
      if (!confirmed || !mounted) return;
    }
    await conn.push(target, files, createBackup: true);
    await _refreshFolderTarget(target);
    if (mounted) {
      showStudioSnackBar(context, 'Pushed skin with backup to ${target.name}.');
    }
  }

  Future<void> _restoreFolderBackup(SkinBackupRecord backup) async {
    final conn = _folderConnection;
    final target = _folderTarget;
    if (conn == null || target == null) return;
    await _checkSafeDestination(target.location, folder: true);
    await conn.restoreBackup(target, backup.id);
    await _refreshFolderTarget(target);
    if (mounted) {
      showStudioSnackBar(context, 'Restored backup (${backup.fileCount} files) to ${target.name}.');
    }
  }

  // ---------------------------------------------------------------------------
  // ZIP archive
  // ---------------------------------------------------------------------------

  Future<void> _pickZipArchive() async {
    final picked = await FilePicker.platform.pickFiles(
      dialogTitle: 'Choose skin ZIP archive',
      type: FileType.custom,
      allowedExtensions: const ['zip'],
      withData: true,
    );
    final file = picked?.files.single;
    if (file == null || !mounted) return;
    var bytes = file.bytes;
    if (bytes == null && !kIsWeb && file.path != null) {
      bytes = await appStore.read(storePath(file.path!));
    }
    if (bytes == null) {
      throw const CoreError('Could not read the selected ZIP file.');
    }
    final conn = ZipArchiveConnection(initialBytes: bytes, label: file.name);
    final targets = await conn.listTargets();
    if (!mounted) return;
    _zipFileName = file.name;
    _zipConnection = conn;
    _zipTargets = targets;
    _zipTarget = targets.firstOrNull;
    _zipDiff = null;
    if (_zipTarget != null) {
      await _refreshZipTarget(_zipTarget!);
    } else {
      setState(() {});
    }
  }

  Future<void> _refreshZipTarget(SkinTarget target) async {
    final conn = _zipConnection;
    if (conn == null) return;
    final localFiles = await _currentLocalFiles(target.layout);
    final diff = await conn.diff(target, localFiles);
    if (!mounted) return;
    setState(() {
      _zipTarget = target;
      _zipDiff = diff;
    });
  }

  Future<void> _exportZip({bool share = false}) async {
    final rawName = (widget.doc.activeProject?['name'] ?? widget.doc.activeProject?['id'] ?? 'skin')
        .toString()
        .trim()
        .replaceAll(RegExp(r'[\\/:*?"<>|\x00-\x1f]'), '_')
        .replaceAll(RegExp(r'^\.+|[. ]+$'), '');
    final baseName = rawName.isEmpty ? 'skin' : String.fromCharCodes(rawName.runes.take(60));
    String? desktopTarget;
    if (isDesktop && !share) {
      final path = await FilePicker.platform.saveFile(
        dialogTitle: 'Export skin ZIP',
        fileName: '$baseName.zip',
        type: FileType.custom,
        allowedExtensions: const ['zip'],
      );
      if (path == null || !mounted) return;
      desktopTarget = storePath(path.toLowerCase().endsWith('.zip') ? path : '$path.zip');
      await _checkSafeDestination(desktopTarget);
      if (await appStore.exists(desktopTarget)) {
        throw const CoreError('That ZIP already exists. Choose a new name.');
      }
    }
    final files = await _preparePushFiles(_zipExportLayout);
    final conn = ZipArchiveConnection(layout: _zipExportLayout);
    final targets = await conn.listTargets();
    await conn.push(targets.single, files, createBackup: false);
    final bytes = conn.lastExportBytes;
    if (bytes == null || !mounted) return;
    if (share) {
      final box = context.findRenderObject();
      final origin = box is RenderBox && box.hasSize
          ? box.localToGlobal(Offset.zero) & box.size
          : null;
      await shareProjectArchive(bytes, '$baseName.zip', origin: origin);
      return;
    }
    if (desktopTarget != null) {
      await _checkSafeDestination(desktopTarget);
      await appStore.writeNew(desktopTarget, bytes);
      if (mounted) showStudioSnackBar(context, 'Exported $desktopTarget');
      return;
    }
    final saved = await FilePicker.platform.saveFile(
      fileName: '$baseName.zip',
      bytes: bytes,
      type: FileType.custom,
      allowedExtensions: const ['zip'],
    );
    if (!mounted) return;
    if (kIsWeb) {
      showStudioSnackBar(context, 'ZIP download started.');
    } else if (saved != null) {
      showStudioSnackBar(context, 'ZIP saved.');
    }
  }

  // ---------------------------------------------------------------------------
  // GitHub
  // ---------------------------------------------------------------------------

  GitHubSkinConnection _buildGitHubConnection() {
    final repo = GitHubRepository.parse(_repoController.text);
    final branch = _branchController.text.trim();
    final folder = githubFolder(_githubFolderController.text);
    final exchange = GitHubExchange(repo, token: _tokenController.text);
    _githubExchange = exchange;
    return GitHubSkinConnection(
      exchange,
      branch: branch.isEmpty ? null : branch,
      folder: folder,
      layout: _githubLayout,
    );
  }

  Future<void> _checkGitHub() async {
    final conn = _buildGitHubConnection();
    final targets = await conn.listTargets();
    if (!mounted) return;
    _githubConnection = conn;
    _githubTargets = targets;
    _githubProposeResult = null;
    _githubNothingChanged = false;
    final nextTarget =
        targets.where((t) => t.id == _githubTarget?.id).firstOrNull ?? targets.firstOrNull;
    if (nextTarget != null) {
      await _refreshGitHubTarget(nextTarget);
    } else {
      final localFiles = await _currentLocalFiles(_githubLayout);
      if (!mounted) return;
      setState(() {
        _githubTarget = null;
        _githubDiff = SkinDiff.compute(localFiles, const {});
      });
    }
  }

  Future<void> _refreshGitHubTarget(SkinTarget target) async {
    final conn = _githubConnection;
    if (conn == null) return;
    final localFiles = await _currentLocalFiles(target.layout);
    final diff = await conn.diff(target, localFiles);
    if (!mounted) return;
    setState(() {
      _githubTarget = target;
      _githubLayout = target.layout;
      _githubDiff = diff;
    });
  }

  Future<void> _pushGitHub() async {
    final folder = githubFolder(_githubFolderController.text);
    if (folder.isEmpty) {
      throw const FormatException('Choose a destination folder (or . for repository root).');
    }
    if (_tokenController.text.trim().isEmpty) {
      throw const FormatException('Enter a GitHub token to push or open a pull request.');
    }
    final conn = _buildGitHubConnection();
    final target =
        _githubTarget ??
        SkinTarget(
          id: folder,
          name: folder,
          location: folder,
          layout: _githubLayout,
          supportsPush: true,
          supportsRestore: false,
        );
    final files = await _preparePushFiles(target.layout);
    ({Uri url, bool opened})? result;
    if (_githubOpenPr) {
      await conn.push(target, files, createBackup: false);
      result = conn.lastProposeResult;
    } else {
      final destination = target.location.isEmpty || target.location == '.'
          ? folder
          : target.location;
      result = await _githubExchange!.propose(
        base: _branchController.text.trim(),
        folder: destination,
        files: files,
        modular: target.layout == 'modular',
        openPullRequest: false,
      );
    }
    if (!mounted) return;
    setState(() {
      _tokenController.clear();
      _githubProposeResult = result;
      _githubNothingChanged = result == null;
    });
    if (result == null) {
      showStudioSnackBar(context, 'The skin files already match the target branch.');
    } else {
      showStudioSnackBar(
        context,
        result.opened ? 'Pull request opened on GitHub.' : 'Branch created on GitHub.',
      );
    }
  }

  // ---------------------------------------------------------------------------
  // UI Builders
  // ---------------------------------------------------------------------------

  @override
  Widget build(BuildContext context) {
    final showMpcTab = !kIsWeb && lan.lanAvailable;
    final selectedTab = !showMpcTab && _tab == _ConnectionTab.mpcLan ? _ConnectionTab.zip : _tab;
    final tokens = context.studio;
    final tabs = [
      (tab: _ConnectionTab.local, label: 'Local'),
      (tab: _ConnectionTab.zip, label: 'ZIP'),
      (tab: _ConnectionTab.github, label: 'GitHub'),
      if (showMpcTab) (tab: _ConnectionTab.mpcLan, label: 'MPC'),
    ];

    return PopScope(
      canPop: !_busy,
      child: StudioModal(
        title: 'Connections & Sync',
        titleIcon: Icons.sync_alt_outlined,
        width: 560,
        canClose: !_busy,
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Container(
                padding: const EdgeInsets.all(3),
                decoration: BoxDecoration(
                  color: tokens.surface0,
                  borderRadius: BorderRadius.circular(tokens.radiusSm + 2),
                  border: Border.all(color: tokens.borderSubtle),
                ),
                child: Row(
                  children: [
                    for (final entry in tabs)
                      Expanded(
                        child: GestureDetector(
                          onTap: _busy
                              ? null
                              : () => setState(() {
                                  _tab = entry.tab;
                                  _error = null;
                                }),
                          child: AnimatedContainer(
                            duration: const Duration(milliseconds: 140),
                            padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 7),
                            decoration: BoxDecoration(
                              color: selectedTab == entry.tab
                                  ? tokens.surface4
                                  : Colors.transparent,
                              borderRadius: BorderRadius.circular(tokens.radiusSm - 1),
                            ),
                            child: Text(
                              entry.label,
                              maxLines: 1,
                              softWrap: false,
                              overflow: TextOverflow.ellipsis,
                              textAlign: TextAlign.center,
                              style: TextStyle(
                                fontSize: 12.5,
                                fontWeight: selectedTab == entry.tab
                                    ? FontWeight.w600
                                    : FontWeight.w500,
                                color: selectedTab == entry.tab
                                    ? tokens.textPrimary
                                    : tokens.textSecondary,
                              ),
                            ),
                          ),
                        ),
                      ),
                  ],
                ),
              ),
              const SizedBox(height: 16),
              switch (selectedTab) {
                _ConnectionTab.local => _buildLocalTab(context),
                _ConnectionTab.zip => _buildZipTab(context),
                _ConnectionTab.github => _buildGitHubTab(context),
                _ConnectionTab.mpcLan => _buildMpcLanTab(context),
              },
              if (_busy) ...[const SizedBox(height: 16), const LinearProgressIndicator()],
              if (_error != null) ...[
                const SizedBox(height: 12),
                SelectableText(
                  _error!,
                  style: TextStyle(color: tokens.danger),
                ),
              ],
            ],
          ),
        ),
      ),
    );
  }

  Widget _buildTargetSelector({
    required List<SkinTarget> targets,
    required SkinTarget? selected,
    required ValueChanged<SkinTarget> onSelected,
  }) {
    if (targets.isEmpty) return const SizedBox.shrink();
    if (targets.length == 1) {
      final only = targets.single;
      return Padding(
        padding: const EdgeInsets.only(top: 10),
        child: Text(
          'Target: ${only.name} (${only.layout})',
          style: Theme.of(context).textTheme.bodyMedium?.copyWith(fontWeight: FontWeight.w500),
        ),
      );
    }
    return Padding(
      padding: const EdgeInsets.only(top: 10),
      child: DropdownButtonFormField<SkinTarget>(
        initialValue: selected,
        isExpanded: true,
        decoration: const InputDecoration(labelText: 'Skin target'),
        items: [
          for (final target in targets)
            DropdownMenuItem(
              value: target,
              child: Text(
                '${target.name} (${target.layout})',
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
              ),
            ),
        ],
        onChanged: _busy
            ? null
            : (target) {
                if (target != null) onSelected(target);
              },
      ),
    );
  }

  Widget _buildPullHintIfNeeded(BuildContext context) {
    if (_canPullIntoProject) return const SizedBox.shrink();
    return Padding(
      padding: const EdgeInsets.only(top: 8),
      child: Text(
        'Open an editable Studio project to enable Pull into project.',
        style: Theme.of(context).textTheme.bodySmall
            ?.copyWith(color: Theme.of(context).colorScheme.onSurfaceVariant),
      ),
    );
  }

  Widget _buildLocalTab(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final target = _folderTarget;
    final diff = _folderDiff;
    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SegmentedButton<bool>(
          showSelectedIcon: false,
          selected: {_simulatedMpc},
          segments: const [
            ButtonSegment(value: false, label: Text('Local folder')),
            ButtonSegment(value: true, label: Text('Simulated MPC')),
          ],
          onSelectionChanged: _busy
              ? null
              : (values) {
                  _simulatedMpc = values.single;
                  if (_folderPath != null) {
                    unawaited(_run(_loadFolderConnection));
                  } else {
                    setState(() {});
                  }
                },
        ),
        const SizedBox(height: 12),
        if (!isDesktop)
          Text(
            'Folder connections are available in the desktop app.',
            style: Theme.of(context).textTheme.bodyMedium?.copyWith(color: scheme.onSurfaceVariant),
          )
        else ...[
          Row(
            children: [
              Expanded(
                child: OutlinedButton.icon(
                  onPressed: _busy ? null : () => _run(_pickLocalFolder),
                  icon: const Icon(Icons.folder_open),
                  label: Text(_folderPath == null ? 'Choose folder…' : 'Change folder…'),
                ),
              ),
              if (target != null) ...[
                const SizedBox(width: 8),
                IconButton(
                  tooltip: 'Refresh diff and backups',
                  onPressed: _busy ? null : () => _run(() => _refreshFolderTarget(target)),
                  icon: const Icon(Icons.refresh),
                ),
              ],
            ],
          ),
          if (_folderPath != null) ...[
            const SizedBox(height: 8),
            SelectableText(_folderPath!, style: Theme.of(context).textTheme.bodySmall),
            if (_folderTargets.isEmpty)
              Padding(
                padding: const EdgeInsets.only(top: 10),
                child: Text(
                  'No MPC skin (TUI.json or layout.json) found in this folder.',
                  style: TextStyle(color: scheme.onSurfaceVariant),
                ),
              ),
            _buildTargetSelector(
              targets: _folderTargets,
              selected: target,
              onSelected: (next) => _run(() => _refreshFolderTarget(next)),
            ),
          ],
          if (target != null && diff != null) ...[
            const SizedBox(height: 12),
            SkinDiffList(diff: diff),
            const SizedBox(height: 12),
            Wrap(
              spacing: 8,
              runSpacing: 8,
              children: [
                OutlinedButton.icon(
                  onPressed: _busy || !_canPullIntoProject
                      ? null
                      : () => _run(() async {
                          await _pullIntoProject(_folderConnection!, target, currentDiff: diff);
                          await _refreshFolderTarget(target);
                        }),
                  icon: const Icon(Icons.download_outlined),
                  label: const Text('Pull into project'),
                ),
                FilledButton.icon(
                  onPressed: _busy || !target.supportsPush ? null : () => _run(_pushFolderTarget),
                  icon: const Icon(Icons.upload_outlined),
                  label: const Text('Push with backup'),
                ),
              ],
            ),
            _buildPullHintIfNeeded(context),
            const Divider(height: 24),
            Text('Backups', style: Theme.of(context).textTheme.titleSmall),
            const SizedBox(height: 6),
            if (_folderBackups.isEmpty)
              Text(
                'No backups yet. Pushing creates an automatic verified backup.',
                style: Theme.of(context).textTheme.bodySmall
                    ?.copyWith(color: scheme.onSurfaceVariant),
              )
            else
              ConstrainedBox(
                constraints: const BoxConstraints(maxHeight: 160),
                child: ListView.separated(
                  shrinkWrap: true,
                  itemCount: _folderBackups.length,
                  separatorBuilder: (_, _) => const SizedBox(height: 6),
                  itemBuilder: (_, index) {
                    final backup = _folderBackups[index];
                    final timeText = backup.timestamp.millisecondsSinceEpoch == 0
                        ? 'Unknown time'
                        : backup.timestamp.toLocal().toString().substring(0, 19);
                    return DecoratedBox(
                      decoration: BoxDecoration(
                        color: scheme.surfaceContainerLow,
                        borderRadius: BorderRadius.circular(8),
                        border: Border.all(color: scheme.outlineVariant),
                      ),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                        child: Row(
                          children: [
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text(
                                    backup.label,
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: const TextStyle(fontWeight: FontWeight.w500),
                                  ),
                                  Text(
                                    '$timeText · ${backup.fileCount} files',
                                    style: Theme.of(context).textTheme.bodySmall
                                        ?.copyWith(color: scheme.onSurfaceVariant),
                                  ),
                                ],
                              ),
                            ),
                            const SizedBox(width: 8),
                            OutlinedButton(
                              onPressed: _busy
                                  ? null
                                  : () => _run(() => _restoreFolderBackup(backup)),
                              child: const Text('Restore'),
                            ),
                          ],
                        ),
                      ),
                    );
                  },
                ),
              ),
          ],
        ],
      ],
    );
  }

  Widget _buildZipTab(BuildContext context) {
    final target = _zipTarget;
    final diff = _zipDiff;
    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text('Compare or pull from a skin ZIP', style: Theme.of(context).textTheme.titleSmall),
        const SizedBox(height: 8),
        Row(
          children: [
            Expanded(
              child: OutlinedButton.icon(
                onPressed: _busy ? null : () => _run(_pickZipArchive),
                icon: const Icon(Icons.folder_zip_outlined),
                label: Text(_zipFileName == null ? 'Choose .zip file…' : 'Choose another .zip…'),
              ),
            ),
            if (target != null) ...[
              const SizedBox(width: 8),
              IconButton(
                tooltip: 'Refresh diff',
                onPressed: _busy ? null : () => _run(() => _refreshZipTarget(target)),
                icon: const Icon(Icons.refresh),
              ),
            ],
          ],
        ),
        if (_zipFileName != null) ...[
          const SizedBox(height: 8),
          Text(_zipFileName!, style: Theme.of(context).textTheme.bodySmall),
          if (_zipTargets.isEmpty)
            Padding(
              padding: const EdgeInsets.only(top: 8),
              child: Text(
                'No MPC skin found inside this ZIP archive.',
                style: TextStyle(color: Theme.of(context).colorScheme.onSurfaceVariant),
              ),
            ),
          _buildTargetSelector(
            targets: _zipTargets,
            selected: target,
            onSelected: (next) => _run(() => _refreshZipTarget(next)),
          ),
        ],
        if (target != null && diff != null) ...[
          const SizedBox(height: 12),
          SkinDiffList(diff: diff),
          const SizedBox(height: 10),
          Align(
            alignment: Alignment.centerLeft,
            child: FilledButton.icon(
              onPressed: _busy || !_canPullIntoProject
                  ? null
                  : () => _run(() async {
                      await _pullIntoProject(_zipConnection!, target, currentDiff: diff);
                      await _refreshZipTarget(target);
                    }),
              icon: const Icon(Icons.download_outlined),
              label: const Text('Pull into project'),
            ),
          ),
          _buildPullHintIfNeeded(context),
        ],
        const Divider(height: 24),
        Text('Export skin ZIP', style: Theme.of(context).textTheme.titleSmall),
        const SizedBox(height: 8),
        DropdownButtonFormField<String>(
          initialValue: _zipExportLayout,
          isExpanded: true,
          decoration: const InputDecoration(labelText: 'ZIP layout'),
          items: const [
            DropdownMenuItem(value: 'runtime', child: Text('MPC plugin (runtime · Plugin Skins/)')),
            DropdownMenuItem(value: 'native', child: Text('Native project (native · skin/)')),
            DropdownMenuItem(value: 'modular', child: Text('Modular project (modular · skin/)')),
          ],
          onChanged: _busy
              ? null
              : (value) {
                  if (value != null) setState(() => _zipExportLayout = value);
                },
        ),
        const SizedBox(height: 12),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            if (supportsProjectSharing)
              OutlinedButton.icon(
                onPressed: _busy ? null : () => _run(() => _exportZip(share: true)),
                icon: const Icon(Icons.share),
                label: const Text('Share ZIP'),
              ),
            FilledButton.icon(
              onPressed: _busy ? null : () => _run(() => _exportZip()),
              icon: const Icon(Icons.save_alt),
              label: Text(kIsWeb ? 'Download ZIP' : 'Save ZIP…'),
            ),
          ],
        ),
      ],
    );
  }

  Widget _buildGitHubTab(BuildContext context) {
    final target = _githubTarget;
    final diff = _githubDiff;
    final result = _githubProposeResult;
    final canPushFolder = _githubFolderController.text.trim().isNotEmpty;

    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (kIsWeb)
          Padding(
            padding: const EdgeInsets.only(bottom: 10),
            child: Text(
              'Direct GitHub API requests are available in the installed desktop or mobile app.',
              style: Theme.of(context).textTheme.bodySmall
                  ?.copyWith(color: Theme.of(context).colorScheme.onSurfaceVariant),
            ),
          ),
        TextField(
          controller: _repoController,
          enabled: !_busy,
          autocorrect: false,
          decoration: const InputDecoration(labelText: 'Repository', hintText: 'owner/repository'),
        ),
        const SizedBox(height: 8),
        Row(
          children: [
            Expanded(
              child: TextField(
                controller: _branchController,
                enabled: !_busy,
                autocorrect: false,
                decoration: const InputDecoration(labelText: 'Branch', hintText: 'Default branch'),
              ),
            ),
            const SizedBox(width: 10),
            Expanded(
              child: TextField(
                controller: _githubFolderController,
                enabled: !_busy,
                autocorrect: false,
                onChanged: (_) => setState(() {}),
                decoration: const InputDecoration(labelText: 'Skin folder', hintText: 'skin or .'),
              ),
            ),
          ],
        ),
        const SizedBox(height: 8),
        TextField(
          controller: _tokenController,
          enabled: !_busy,
          obscureText: true,
          autocorrect: false,
          enableSuggestions: false,
          decoration: const InputDecoration(
            labelText: 'GitHub token (optional for public pull/diff)',
          ),
        ),
        const SizedBox(height: 8),
        DropdownButtonFormField<String>(
          initialValue: _githubLayout,
          isExpanded: true,
          decoration: const InputDecoration(labelText: 'Target layout for push'),
          items: const [
            DropdownMenuItem(value: 'native', child: Text('Native (skin/TUI.json)')),
            DropdownMenuItem(value: 'runtime', child: Text('Runtime (Plugin Skins/TUI.json)')),
            DropdownMenuItem(value: 'modular', child: Text('Modular (skin/layout.json)')),
          ],
          onChanged: _busy
              ? null
              : (value) {
                  if (value != null) setState(() => _githubLayout = value);
                },
        ),
        SwitchListTile(
          contentPadding: EdgeInsets.zero,
          title: const Text('Open pull request on push'),
          value: _githubOpenPr,
          onChanged: _busy ? null : (value) => setState(() => _githubOpenPr = value),
        ),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            OutlinedButton.icon(
              onPressed: _busy ? null : () => _run(_checkGitHub),
              icon: const Icon(Icons.compare_arrows),
              label: const Text('Compare / List targets'),
            ),
            if (target != null)
              OutlinedButton.icon(
                onPressed: _busy || !_canPullIntoProject
                    ? null
                    : () => _run(() async {
                        await _pullIntoProject(_githubConnection!, target, currentDiff: diff);
                        await _refreshGitHubTarget(target);
                      }),
                icon: const Icon(Icons.download_outlined),
                label: const Text('Pull into project'),
              ),
            FilledButton.icon(
              onPressed: _busy || !canPushFolder ? null : () => _run(_pushGitHub),
              icon: const Icon(Icons.cloud_upload_outlined),
              label: Text(_githubOpenPr ? 'Push & Open PR' : 'Push branch'),
            ),
          ],
        ),
        _buildPullHintIfNeeded(context),
        if (_githubConnection != null && _githubTargets.isEmpty)
          Padding(
            padding: const EdgeInsets.only(top: 10),
            child: Text(
              'No existing skin matched that folder on GitHub. You can still push to create it.',
              style: Theme.of(context).textTheme.bodySmall
                  ?.copyWith(color: Theme.of(context).colorScheme.onSurfaceVariant),
            ),
          ),
        _buildTargetSelector(
          targets: _githubTargets,
          selected: target,
          onSelected: (next) => _run(() => _refreshGitHubTarget(next)),
        ),
        if (diff != null) ...[const SizedBox(height: 12), SkinDiffList(diff: diff)],
        if (_githubNothingChanged)
          const Padding(
            padding: EdgeInsets.only(top: 10),
            child: Text('The skin files already match the target branch.'),
          ),
        if (result != null) ...[
          const SizedBox(height: 12),
          SelectableText(
            result.opened ? 'Pull request opened:\n${result.url}' : 'Branch ready:\n${result.url}',
          ),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              TextButton(
                onPressed: _busy
                    ? null
                    : () =>
                          _run(() => Clipboard.setData(ClipboardData(text: result.url.toString()))),
                child: const Text('Copy link'),
              ),
              FilledButton(
                onPressed: _busy
                    ? null
                    : () => _run(() async {
                        if (!await launchUrl(result.url, mode: LaunchMode.externalApplication)) {
                          throw StateError('Could not open GitHub. Copy the link to open it.');
                        }
                      }),
                child: Text(result.opened ? 'Open pull request' : 'Open on GitHub'),
              ),
            ],
          ),
        ],
      ],
    );
  }

  Widget _buildMpcLanTab(BuildContext context) =>
      ValueListenableBuilder<({String? model, String endpoint})?>(
        valueListenable: lan.lanStatus,
        builder: (context, status, _) {
          final connected = status != null;
          final label = connected
              ? [
                  if (status.model != null && status.model!.isNotEmpty) status.model!,
                  status.endpoint,
                ].join(' · ')
              : 'No MPC connected over the local network.';
          return Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Text(
                connected ? 'Connected MPC' : 'MPC LAN session',
                style: Theme.of(context).textTheme.titleSmall,
              ),
              const SizedBox(height: 6),
              Text(label),
              const SizedBox(height: 8),
              Text(
                connected
                    ? 'Open the MPC network session to inspect installed targets, compare changes, pull, push with backup, or restore the original skin.'
                    : 'Connect to an MPC in Developer Mode on the same local network to pull, push, or restore skins.',
                style: Theme.of(context).textTheme.bodySmall
                    ?.copyWith(color: Theme.of(context).colorScheme.onSurfaceVariant),
              ),
              const SizedBox(height: 12),
              Align(
                alignment: Alignment.centerLeft,
                child: FilledButton.icon(
                  onPressed: _busy ? null : () => _run(() => showMpcSession(context, widget.doc)),
                  icon: const Icon(Icons.wifi_tethering),
                  label: Text(connected ? 'MPC network session…' : 'Connect to MPC…'),
                ),
              ),
            ],
          );
        },
      );
}

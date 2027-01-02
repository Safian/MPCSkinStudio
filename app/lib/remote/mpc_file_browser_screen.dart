// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../features/deck_agent/deck_agent_models.dart';
import '../features/stems/stem_separation_dialog.dart';
import '../mpc/mpc_remote_models.dart';
import '../platform/platform_info.dart';
import '../state/ui_effect_cubit.dart';
import 'commander/commander_controller.dart';
import 'commander/desktop_commander_view.dart';
import 'commander/mobile_file_browser_view.dart';
import 'commander_widgets.dart';
import 'sample_batch_dialog.dart';

class MpcFileBrowserScreen extends StatefulWidget {
  const MpcFileBrowserScreen({
    super.key,
    required this.endpoint,
    this.deviceTitle,
    this.embedded = false,
    this.active = true,
    this.headerActions = const [],
  });

  final String endpoint;
  final String? deviceTitle;
  final bool embedded;

  /// The shell's own buttons, shown in this screen's page header.
  final List<Widget> headerActions;

  /// False while the screen is kept alive in a hidden tab.
  final bool active;

  @override
  State<MpcFileBrowserScreen> createState() => _MpcFileBrowserScreenState();
}

class _MpcFileBrowserScreenState extends State<MpcFileBrowserScreen>
    implements CommanderPrompts {
  late CommanderController _controller;
  final FocusNode _focus = FocusNode(debugLabel: 'commander');

  @override
  void initState() {
    super.initState();
    _controller = _createController();
    deckAgentRegistry.activeCommander = _controller;
  }

  CommanderController _createController() => CommanderController(
    endpoint: widget.endpoint,
    deviceTitle: widget.deviceTitle,
    prompts: this,
  );

  @override
  void didUpdateWidget(covariant MpcFileBrowserScreen oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.endpoint != widget.endpoint) {
      final oldController = _controller;
      _controller = _createController();
      deckAgentRegistry.activeCommander = _controller;
      oldController.dispose();
    }
  }

  @override
  void dispose() {
    if (identical(deckAgentRegistry.activeCommander, _controller)) {
      deckAgentRegistry.activeCommander = null;
    }
    _controller.dispose();
    _focus.dispose();
    super.dispose();
  }

  // -- CommanderPrompts ------------------------------------------------------

  @override
  void showMessage(String message, {bool isError = false}) {
    if (!mounted) return;
    showStudioSnackBar(context, message, isError: isError);
  }

  @override
  Future<String?> askName({
    required String title,
    String initialValue = '',
    required String hint,
    required String confirmLabel,
  }) async {
    if (!mounted) return null;
    return promptName(
      context,
      title: title,
      initialValue: initialValue,
      hint: hint,
      confirmLabel: confirmLabel,
    );
  }

  @override
  Future<({bool checked})?> askConfirm({
    required String title,
    required String message,
    required String confirmLabel,
    bool destructive = false,
    String? checkboxLabel,
    bool checkboxDefault = true,
    IconData? icon,
  }) async {
    if (!mounted) return null;
    return confirmDialog(
      context,
      title: title,
      message: message,
      confirmLabel: confirmLabel,
      destructive: destructive,
      checkboxLabel: checkboxLabel,
      checkboxDefault: checkboxDefault,
      icon: icon,
    );
  }

  @override
  Future<String?> pickMpcFolder({
    required List<MpcDrive> drives,
    required String startDir,
    required String title,
  }) async {
    if (!mounted) return null;
    return showMpcFolderPicker(
      context,
      endpoint: widget.endpoint,
      drives: drives,
      startDir: startDir,
      title: title,
    );
  }

  @override
  Future<({MpcEditorApp app, bool remember})?> pickOpenWith(String fileName) async {
    if (!mounted) return null;
    return showOpenWithDialog(context, fileName);
  }

  @override
  Future<bool> openWavProcessDialog(
    String endpoint,
    String folderLabel,
    List<MpcFileEntry> wavEntries,
  ) async {
    if (!mounted) return false;
    final samples = [
      for (final e in wavEntries)
        MpcRemoteSample(
          name: e.name,
          relativePath: e.name,
          remotePath: e.remotePath,
          sizeBytes: e.sizeBytes,
          modifiedEpochSec: e.modifiedEpochSec,
        ),
    ];
    final result = await showSampleBatchProcessDialog(context, endpoint: endpoint, samples: samples);
    return result != null && result.succeeded > 0;
  }

  @override
  Future<bool> openStemSeparationDialog(
    String? endpoint,
    MpcFileEntry entry, {
    required bool isLocal,
  }) async {
    if (!mounted) return false;
    final result = await showStemSeparationDialog(
      context,
      endpoint: endpoint,
      entry: entry,
      isLocal: isLocal,
    );
    return result != null && result.stemPaths.isNotEmpty;
  }

  // -- Recursive Search Dialog -----------------------------------------------

  Future<void> _showSearchPopup() async {
    final pane = _controller.activePane;
    if (pane.dir == null || !mounted) return;
    final nameCtrl = TextEditingController(text: _controller.searchController.text);
    final extCtrl = TextEditingController();
    var minMb = 0;
    var includeHidden = _controller.showHidden;

    final run = await showDialog<bool>(
      context: context,
      builder: (c) => StatefulBuilder(
        builder: (c, setLocal) => AlertDialog(
          title: Text('Search in ${p.basename(pane.dir!)} & subfolders'),
          content: SingleChildScrollView(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                TextField(
                  controller: nameCtrl,
                  autofocus: true,
                  decoration: const InputDecoration(
                    labelText: 'File or folder name',
                    hintText: 'e.g. kick, bass, xpj',
                    border: OutlineInputBorder(),
                  ),
                ),
                const SizedBox(height: 10),
                TextField(
                  controller: extCtrl,
                  decoration: const InputDecoration(
                    labelText: 'Extension (optional)',
                    hintText: 'e.g. wav, xpj, xpm',
                    border: OutlineInputBorder(),
                  ),
                ),
                const SizedBox(height: 10),
                DropdownButtonFormField<int>(
                  initialValue: minMb,
                  decoration: const InputDecoration(
                    labelText: 'Minimum file size',
                    border: OutlineInputBorder(),
                  ),
                  items: const [
                    DropdownMenuItem(value: 0, child: Text('Any size')),
                    DropdownMenuItem(value: 1, child: Text('>= 1 MB')),
                    DropdownMenuItem(value: 10, child: Text('>= 10 MB')),
                    DropdownMenuItem(value: 50, child: Text('>= 50 MB')),
                  ],
                  onChanged: (v) => setLocal(() => minMb = v ?? 0),
                ),
                CheckboxListTile(
                  contentPadding: EdgeInsets.zero,
                  value: includeHidden,
                  onChanged: (v) => setLocal(() => includeHidden = v ?? false),
                  title: const Text('Include hidden files (.*)'),
                ),
              ],
            ),
          ),
          actions: [
            TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Cancel')),
            FilledButton.icon(
              onPressed: () => Navigator.pop(c, true),
              icon: const Icon(Icons.search, size: 16),
              label: const Text('Search'),
            ),
          ],
        ),
      ),
    );

    if (run == true && mounted) {
      _controller.searchController.text = nameCtrl.text.trim();
      await _controller.runRecursiveSearch(
        pane,
        nameCtrl.text,
        extension: extCtrl.text,
        minBytes: minMb * 1024 * 1024,
        includeHidden: includeHidden,
      );
    }
    nameCtrl.dispose();
    extCtrl.dispose();
  }

  // -- Build -----------------------------------------------------------------

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: _controller,
      builder: (context, _) {
        if (isDesktop) {
          return DesktopCommanderView(
            controller: _controller,
            focusNode: _focus,
            embedded: widget.embedded,
            active: widget.active,
            headerActions: widget.headerActions,
            onShowSearchPopup: () => unawaited(_showSearchPopup()),
          );
        }
        return MobileFileBrowserView(
          controller: _controller,
          embedded: widget.embedded,
          headerActions: widget.headerActions,
          onShowSearchPopup: () => unawaited(_showSearchPopup()),
        );
      },
    );
  }
}

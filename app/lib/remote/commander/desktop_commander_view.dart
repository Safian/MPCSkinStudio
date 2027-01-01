// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../app_name.dart';
import '../../mpc/mpc_remote_models.dart';
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../platform/platform_info.dart';
import '../../studio_theme.dart';
import '../commander_widgets.dart';
import '../local_fs.dart' as local_fs;
import '../mpc_edit_sessions.dart' show isMpcAudioFile;
import 'commander_controller.dart';
import '../../widgets/app_menu.dart';

class DesktopCommanderView extends StatelessWidget {
  const DesktopCommanderView({
    super.key,
    required this.controller,
    required this.focusNode,
    required this.embedded,
    required this.onShowSearchPopup,
    this.active = true,
  });

  final CommanderController controller;
  final FocusNode focusNode;
  final bool embedded;

  /// False while the view is kept alive in a hidden tab.
  final bool active;
  final VoidCallback onShowSearchPopup;

  bool _isDual(BuildContext context) {
    final size = MediaQuery.sizeOf(context);
    return size.width >= 900 && local_fs.localFsSupported;
  }

  KeyEventResult _onKey(BuildContext context, FocusNode node, KeyEvent event) {
    if (event is! KeyDownEvent) return KeyEventResult.ignored;
    final typing = FocusManager.instance.primaryFocus?.context?.widget is EditableText;
    final key = event.logicalKey;
    final dual = _isDual(context);
    final pane = controller.activePane;
    final selected = pane.selectedEntries;

    if (key == LogicalKeyboardKey.tab && dual && !typing) {
      controller.setMpcActive(!controller.mpcActive);
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.backspace &&
        !typing &&
        controller.canGoUp(pane) &&
        !controller.transferring) {
      controller.goUp(pane);
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.escape && !typing) {
      if (pane.selected.isNotEmpty) {
        controller.clearSelection(pane);
        return KeyEventResult.handled;
      }
      if (controller.preview != null) {
        unawaited(controller.stopPreview());
        return KeyEventResult.handled;
      }
    }
    if ((key == LogicalKeyboardKey.space || key == LogicalKeyboardKey.f3) && !typing) {
      final audio = selected.where((e) => !e.isDirectory && isMpcAudioFile(e.name)).firstOrNull;
      if (audio != null) {
        unawaited(controller.previewEntry(audio, fromMpc: pane.isMpc));
      } else if (controller.preview != null) {
        unawaited(controller.togglePreview());
      }
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f4 && pane.isMpc) {
      final file = selected.where((e) => !e.isDirectory).firstOrNull;
      if (file != null) unawaited(controller.editEntry(file));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f5 && dual) {
      controller.transferAcross(isDual: dual);
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f6 && selected.length == 1) {
      unawaited(controller.renameEntry(pane, selected.first));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f7) {
      unawaited(controller.newFolder(pane));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.f8 && selected.isNotEmpty) {
      unawaited(controller.deleteEntries(pane, selected));
      return KeyEventResult.handled;
    }
    if (key == LogicalKeyboardKey.keyA &&
        (HardwareKeyboard.instance.isMetaPressed || HardwareKeyboard.instance.isControlPressed) &&
        !typing) {
      controller.selectAll(pane);
      return KeyEventResult.handled;
    }
    return KeyEventResult.ignored;
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final colours = Theme.of(context).colorScheme;
    final dual = _isDual(context);

    final scaffold = Scaffold(
      backgroundColor: colours.surfaceContainerLow,
      appBar: AppBar(
        automaticallyImplyLeading: !embedded,
        centerTitle: false,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            const Text('File Commander', style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700)),
            Text(controller.deviceTitle ?? controller.endpoint, style: tokens.caption),
          ],
        ),
        actions: [
          if (remote_mpc.remoteMpcSupported && !dual) ...[
            PopupMenuButton<String>(
              tooltip: 'Upload',
              enabled: controller.mpc.dir != null && !controller.transferring,
              icon: const Icon(Icons.upload_file_outlined, size: 20),
              onSelected: (v) => unawaited(controller.uploadWithPicker(folder: v == 'folder')),
              itemBuilder: (_) => const [
                PopupMenuItem(value: 'files', child: Text('Upload files…')),
                PopupMenuItem(value: 'folder', child: Text('Upload folder…')),
              ],
            ),
            IconButton(
              tooltip: 'New folder',
              onPressed: controller.mpc.dir == null || controller.transferring
                  ? null
                  : () => unawaited(controller.newFolder(controller.mpc)),
              icon: const Icon(Icons.create_new_folder_outlined, size: 20),
            ),
          ],
          IconButton(
            tooltip: 'Refresh',
            onPressed: controller.transferring
                ? null
                : () {
                    unawaited(controller.refresh(controller.mpc));
                    if (dual) unawaited(controller.refresh(controller.leftPane));
                  },
            icon: const Icon(Icons.refresh, size: 20),
          ),
          const SizedBox(width: 8),
        ],
      ),
      body: Focus(
        focusNode: focusNode,
        autofocus: true,
        onKeyEvent: (node, event) => _onKey(context, node, event),
        child: SafeArea(
          child: !remote_mpc.remoteMpcSupported
              ? Center(
                  child: Padding(
                    padding: EdgeInsets.all(tokens.spaceXl),
                    child: Text(
                      'The MPC File Commander requires the desktop or mobile app.',
                      style: tokens.body,
                    ),
                  ),
                )
              : LayoutBuilder(
                  builder: (context, bounds) {
                    final hPad = bounds.maxWidth < 600 ? 10.0 : 24.0;
                    return Padding(
                      padding: EdgeInsets.fromLTRB(hPad, 8, hPad, 8),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          _buildCommanderMenuBar(tokens, dual),
                          SizedBox(height: tokens.spaceXs),
                          Expanded(
                            child: dual
                                ? Row(
                                    crossAxisAlignment: CrossAxisAlignment.stretch,
                                    children: [
                                      Expanded(
                                        child: _buildPane(context, controller.leftPane, dual: true),
                                      ),
                                      _buildCentreButtons(tokens),
                                      Expanded(
                                        child: _buildPane(context, controller.mpc, dual: true),
                                      ),
                                    ],
                                  )
                                : _buildPane(context, controller.mpc, dual: false),
                          ),
                          SizedBox(height: tokens.spaceXs),
                          EditSessionsBar(
                            endpoint: controller.endpoint,
                            onMessage: controller.say,
                          ),
                          if (controller.preview != null) ...[
                            AudioPreviewBar(
                              name: controller.preview!.name,
                              fromMpc: controller.preview!.fromMpc,
                              loading: controller.preview!.loading,
                              state: controller.audio,
                              onToggle: () => unawaited(controller.togglePreview()),
                              onStop: () => unawaited(controller.stopPreview()),
                              onSeek: (ms) => unawaited(controller.seekPreview(ms)),
                            ),
                            SizedBox(height: tokens.spaceXs),
                          ],
                          if (controller.transferring) ...[
                            TransferBar(
                              label: controller.transferLabel ?? 'Working',
                              progress: controller.progress,
                              onCancel: controller.cancelTransfer,
                            ),
                            SizedBox(height: tokens.spaceXs),
                          ],
                          _buildFunctionBar(tokens, dual),
                        ],
                      ),
                    );
                  },
                ),
        ),
      ),
    );

    if (!isMacOs) return scaffold;
    return ScreenMenus(
      active: active,
      menus: _buildMacMenus(dual),
      child: scaffold,
    );
  }

  List<PlatformMenuItem> _buildMacMenus(bool dual) {
    final pane = controller.activePane;
    final selected = pane.selectedEntries;
    final singleAudio =
        selected.length == 1 && !selected.first.isDirectory && isMpcAudioFile(selected.first.name);
    final oneFile = selected.length == 1 && !selected.first.isDirectory;
    final hasWav = pane.isMpc && selected.any(isWavEntry);
    final busy = controller.transferring;

    return [
      PlatformMenu(
        label: appName,
        menus: [
          if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.about))
            const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.about),
          if (PlatformProvidedMenuItem.hasMenu(PlatformProvidedMenuItemType.quit))
            const PlatformProvidedMenuItem(type: PlatformProvidedMenuItemType.quit),
        ],
      ),
      PlatformMenu(
        label: 'Files',
        menus: [
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: 'Play / Preview',
                shortcut: const SingleActivator(LogicalKeyboardKey.f3),
                onSelected: singleAudio && !busy
                    ? () => unawaited(controller.previewEntry(selected.first, fromMpc: pane.isMpc))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Edit on Mac (auto-save to MPC)',
                shortcut: const SingleActivator(LogicalKeyboardKey.f4),
                onSelected: pane.isMpc && oneFile && !busy
                    ? () => unawaited(controller.editEntry(selected.first))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Process WAV (Normalize / BPM / Key)…',
                onSelected: hasWav && !busy
                    ? () => unawaited(controller.processWavEntries(pane, selected))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Separate Stems (Vocals / Drums / Bass / Other)…',
                onSelected: singleAudio && !busy
                    ? () => unawaited(controller.separateStemsEntry(pane, selected.first))
                    : null,
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: pane.isMpc ? 'Copy to…' : 'Upload to MPC',
                shortcut: const SingleActivator(LogicalKeyboardKey.f5),
                onSelected: selected.isNotEmpty && !busy
                    ? () => unawaited(
                        pane.isMpc
                            ? controller.moveOrCopyWithPicker(pane, selected, move: false)
                            : controller.uploadFromLocalPane(),
                      )
                    : null,
              ),
              PlatformMenuItem(
                label: 'Move to…',
                onSelected: pane.isMpc && selected.isNotEmpty && !busy
                    ? () => unawaited(controller.moveOrCopyWithPicker(pane, selected, move: true))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Download selected',
                onSelected: pane.isMpc && selected.isNotEmpty && !busy
                    ? () => unawaited(controller.downloadSelected(only: selected, isDual: dual))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Rename',
                shortcut: const SingleActivator(LogicalKeyboardKey.f6),
                onSelected: selected.length == 1 && !busy
                    ? () => unawaited(controller.renameEntry(pane, selected.first))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Delete',
                shortcut: const SingleActivator(LogicalKeyboardKey.f8),
                onSelected: selected.isNotEmpty && !busy
                    ? () => unawaited(controller.deleteEntries(pane, selected))
                    : null,
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: 'New folder',
                shortcut: const SingleActivator(LogicalKeyboardKey.f7),
                onSelected: pane.dir != null && !busy
                    ? () => unawaited(controller.newFolder(pane))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Upload files…',
                onSelected: controller.mpc.dir != null && !busy
                    ? () => unawaited(controller.uploadWithPicker(folder: false))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Upload folder…',
                onSelected: controller.mpc.dir != null && !busy
                    ? () => unawaited(controller.uploadWithPicker(folder: true))
                    : null,
              ),
              PlatformMenuItem(
                label: 'Search in folder & subfolders…',
                shortcut: const SingleActivator(LogicalKeyboardKey.keyF, meta: true),
                onSelected: pane.dir != null && !busy ? onShowSearchPopup : null,
              ),
            ],
          ),
        ],
      ),
      PlatformMenu(
        label: 'Mark',
        menus: [
          PlatformMenuItem(
            label: 'Select All',
            shortcut: const SingleActivator(LogicalKeyboardKey.keyA, meta: true),
            onSelected: () => controller.selectAll(pane),
          ),
          PlatformMenuItem(
            label: 'Deselect All',
            onSelected: pane.selected.isNotEmpty ? () => controller.clearSelection(pane) : null,
          ),
          PlatformMenuItem(
            label: 'Invert Selection',
            onSelected: () => controller.invertSelection(pane),
          ),
        ],
      ),
      PlatformMenu(
        label: 'View',
        menus: [
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: controller.viewMode == CommanderViewMode.commander
                    ? '✓ Commander Table'
                    : 'Commander Table',
                onSelected: () => controller.setViewMode(CommanderViewMode.commander),
              ),
              PlatformMenuItem(
                label: controller.viewMode == CommanderViewMode.list
                    ? '✓ Compact List'
                    : 'Compact List',
                onSelected: () => controller.setViewMode(CommanderViewMode.list),
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: controller.sortBy == SortColumn.name ? '✓ Sort by Name' : 'Sort by Name',
                onSelected: () => controller.toggleSort(SortColumn.name),
              ),
              PlatformMenuItem(
                label: controller.sortBy == SortColumn.ext
                    ? '✓ Sort by Extension'
                    : 'Sort by Extension',
                onSelected: () => controller.toggleSort(SortColumn.ext),
              ),
              PlatformMenuItem(
                label: controller.sortBy == SortColumn.size ? '✓ Sort by Size' : 'Sort by Size',
                onSelected: () => controller.toggleSort(SortColumn.size),
              ),
              PlatformMenuItem(
                label: controller.sortBy == SortColumn.modified ? '✓ Sort by Date' : 'Sort by Date',
                onSelected: () => controller.toggleSort(SortColumn.modified),
              ),
            ],
          ),
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: controller.showHidden
                    ? '✓ Show Hidden Files (.* / ._*)'
                    : 'Show Hidden Files (.* / ._*)',
                onSelected: controller.toggleShowHidden,
              ),
              PlatformMenuItem(
                label: controller.dragMoves
                    ? '✓ Drag & Drop Moves (instead of Copy)'
                    : 'Drag & Drop Moves (instead of Copy)',
                onSelected: controller.toggleDragMoves,
              ),
            ],
          ),
        ],
      ),
      PlatformMenu(
        label: 'Drives',
        menus: [
          PlatformMenuItemGroup(
            members: [
              PlatformMenuItem(
                label: 'User Projects Folder',
                onSelected: controller.drives.isNotEmpty && !busy
                    ? () => unawaited(controller.openProjectRoot())
                    : null,
              ),
              PlatformMenuItem(
                label: 'Rescan MPC Drives',
                onSelected: !busy ? () => unawaited(controller.loadDrives()) : null,
              ),
            ],
          ),
          if (controller.drives.isNotEmpty)
            PlatformMenuItemGroup(
              members: [
                for (final d in controller.drives)
                  PlatformMenuItem(
                    label: controller.mpc.root == d.path
                        ? '✓ ${controller.driveText(d)}'
                        : controller.driveText(d),
                    onSelected: !busy
                        ? () => unawaited(controller.openDir(controller.mpc, d.path, root: d.path))
                        : null,
                  ),
              ],
            ),
        ],
      ),
    ];
  }

  Widget _buildCentreButtons(StudioTokens tokens) {
    return Padding(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceSm),
      child: Column(
        mainAxisAlignment: MainAxisAlignment.center,
        children: [
          IconButton.filledTonal(
            tooltip: 'Upload selected to the MPC (F5)',
            onPressed: controller.transferring
                ? null
                : () => unawaited(controller.uploadFromLocalPane()),
            icon: const Icon(Icons.arrow_forward, size: 22),
          ),
          SizedBox(height: tokens.spaceSm),
          IconButton.filledTonal(
            tooltip: 'Download selected to this computer (F5)',
            onPressed: controller.transferring
                ? null
                : () => unawaited(controller.downloadSelected(isDual: true)),
            icon: const Icon(Icons.arrow_back, size: 22),
          ),
        ],
      ),
    );
  }

  Widget _buildPane(BuildContext context, CommanderPane pane, {required bool dual}) {
    final tokens = context.studio;
    final active = dual && pane == controller.activePane;

    return DragTarget<DragPayload>(
      onWillAcceptWithDetails: (details) =>
          !controller.transferring && pane.dir != null && details.data.source != pane,
      onAcceptWithDetails: (details) {
        final dir = pane.dir;
        if (dir != null) unawaited(controller.handleDrop(details.data, pane, dir));
      },
      builder: (context, candidateData, rejectedData) {
        final hovering = candidateData.isNotEmpty;
        return Listener(
          onPointerDown: (_) {
            if (dual && controller.activePane != pane) {
              controller.setMpcActive(pane == controller.mpc);
            }
          },
          child: Container(
            decoration: BoxDecoration(
              color: hovering ? tokens.accent.withValues(alpha: 0.06) : tokens.surface1,
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(
                color: hovering ? tokens.success : tokens.borderSubtle,
                width: hovering ? 1.6 : 1,
              ),
            ),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _buildPaneHeader(pane, tokens, active: active),
                _buildNavRow(pane, tokens, dual: dual),
                if (pane.selected.isNotEmpty) _buildSelectionBar(pane, tokens, dual),
                Divider(height: 1, color: tokens.borderSubtle),
                Expanded(child: _buildEntries(context, pane, tokens, dual: dual)),
                _buildPaneStatusBar(pane, tokens),
              ],
            ),
          ),
        );
      },
    );
  }

  Widget _buildPaneStatusBar(CommanderPane pane, StudioTokens tokens) {
    if (pane.dir == null || pane.loading) return const SizedBox.shrink();
    final visible = controller.visible(pane);
    final dirs = visible.where((e) => e.isDirectory).length;
    final files = visible.length - dirs;
    final totalBytes = visible.fold<int>(0, (sum, e) => sum + (e.isDirectory ? 0 : e.sizeBytes));
    final sel = pane.selectedEntries;
    final selBytes = sel.fold<int>(0, (sum, e) => sum + (e.isDirectory ? 0 : e.sizeBytes));

    final summary = sel.isNotEmpty
        ? '${sel.length} selected (${formatBytes(selBytes)})'
        : '$dirs folder${dirs == 1 ? '' : 's'} · $files file${files == 1 ? '' : 's'}'
              '${files > 0 ? ' (${formatBytes(totalBytes)})' : ''}';

    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: 5),
      decoration: BoxDecoration(
        color: tokens.surface2.withValues(alpha: 0.45),
        border: Border(top: BorderSide(color: tokens.borderSubtle)),
        borderRadius: BorderRadius.vertical(bottom: Radius.circular(tokens.radiusMd)),
      ),
      child: Row(
        children: [
          Expanded(
            child: Text(
              summary,
              maxLines: 1,
              overflow: TextOverflow.ellipsis,
              style: tokens.caption.copyWith(
                fontFeatures: const [FontFeature.tabularFigures()],
                color: sel.isNotEmpty ? tokens.accent : tokens.textSecondary,
                fontWeight: sel.isNotEmpty ? FontWeight.w600 : FontWeight.w400,
              ),
            ),
          ),
          if (!controller.showHidden && pane.entries.length > visible.length && pane.query.isEmpty)
            Text(
              '${pane.entries.length - visible.length} hidden',
              style: tokens.caption.copyWith(color: tokens.textMuted),
            ),
        ],
      ),
    );
  }

  Widget _buildPaneHeader(CommanderPane pane, StudioTokens tokens, {bool active = false}) {
    final mpcName = controller.deviceTitle ?? 'MPC';
    final paneLabel = pane.isMpc ? mpcName : 'This computer';
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceSm, 4, tokens.spaceSm, 0),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          children: [
            if (active)
              Container(
                width: 6,
                height: 6,
                margin: const EdgeInsets.only(right: 5),
                decoration: BoxDecoration(color: tokens.accent, shape: BoxShape.circle),
              ),
            Icon(
              pane.isMpc ? Icons.storage_outlined : Icons.computer_outlined,
              size: 16,
              color: active ? tokens.accent : tokens.textSecondary,
            ),
            const SizedBox(width: 5),
            Text(
              paneLabel,
              style: tokens.bodyStrong.copyWith(
                fontSize: 12.5,
                color: active ? tokens.accent : tokens.textPrimary,
              ),
            ),
            SizedBox(width: tokens.spaceXs),
            if (pane.isMpc) ...[
              if (controller.loadingDrives)
                const SizedBox(
                  width: 14,
                  height: 14,
                  child: CircularProgressIndicator(strokeWidth: 2),
                )
              else if (controller.drives.isEmpty)
                Text('No mounted drives found', style: tokens.caption)
              else
                for (final drive in controller.drives) ...[
                  ChoiceChip(
                    visualDensity: const VisualDensity(horizontal: -2, vertical: -3),
                    label: Text(controller.driveText(drive), style: tokens.caption),
                    selected: pane.root == drive.path,
                    onSelected: controller.transferring
                        ? null
                        : (_) => unawaited(controller.openDir(pane, drive.path, root: drive.path)),
                  ),
                  const SizedBox(width: 4),
                ],
              if (controller.mode != MpcTransportMode.unknown)
                Tooltip(
                  message: controller.mode == MpcTransportMode.sftp
                      ? 'Files move over SFTP.'
                      : 'This MPC has no SFTP service, so files move over the SSH shell instead. '
                            'Everything still works.',
                  child: Container(
                    padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 1),
                    decoration: BoxDecoration(
                      color: (controller.mode == MpcTransportMode.sftp
                              ? tokens.success
                              : tokens.warning)
                          .withValues(alpha: 0.14),
                      borderRadius: BorderRadius.circular(tokens.radiusPill),
                    ),
                    child: Text(
                      controller.mode == MpcTransportMode.sftp ? 'SFTP' : 'SSH',
                      style: tokens.caption,
                    ),
                  ),
                ),
            ] else ...[
              for (final folder in controller.quickFolders) ...[
                ActionChip(
                  visualDensity: const VisualDensity(horizontal: -2, vertical: -3),
                  label: Text(folder.label, style: tokens.caption),
                  onPressed: controller.transferring
                      ? null
                      : () => unawaited(controller.openDir(controller.local, folder.path, root: '/')),
                ),
                const SizedBox(width: 4),
              ],
              TextButton.icon(
                onPressed: controller.transferring
                    ? null
                    : () => unawaited(controller.chooseLocalFolder()),
                icon: const Icon(Icons.folder_open, size: 15),
                label: const Text('Choose folder…'),
              ),
            ],
          ],
        ),
      ),
    );
  }

  Widget _buildNavRow(CommanderPane pane, StudioTokens tokens, {required bool dual}) {
    return Padding(
      padding: EdgeInsets.fromLTRB(tokens.spaceXs, 0, tokens.spaceXs, 2),
      child: SizedBox(
        height: 30,
        child: Row(
          children: [
            IconButton(
              tooltip: 'Up one folder (Backspace)',
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
              onPressed: controller.canGoUp(pane) && !controller.transferring
                  ? () => controller.goUp(pane)
                  : null,
              icon: const Icon(Icons.arrow_upward, size: 16),
            ),
            Expanded(child: _buildBreadcrumbs(pane, tokens)),
            if (pane.activeSearchLabel != null)
              Padding(
                padding: const EdgeInsets.only(left: 4),
                child: ActionChip(
                  visualDensity: const VisualDensity(horizontal: -2, vertical: -4),
                  avatar: const Icon(Icons.close, size: 13),
                  label: Text('Search: ${pane.activeSearchLabel}', style: tokens.caption),
                  onPressed: pane.dir == null
                      ? null
                      : () => unawaited(controller.openDir(pane, pane.dir!)),
                ),
              ),
            if (dual)
              IconButton(
                tooltip: 'New folder (F7)',
                padding: EdgeInsets.zero,
                constraints: const BoxConstraints(minWidth: 28, minHeight: 28),
                onPressed: pane.dir == null || controller.transferring
                    ? null
                    : () => unawaited(controller.newFolder(pane)),
                icon: const Icon(Icons.create_new_folder_outlined, size: 16),
              ),
          ],
        ),
      ),
    );
  }

  Widget _buildBreadcrumbs(CommanderPane pane, StudioTokens tokens) {
    final dir = pane.dir;
    if (dir == null) {
      return Text(pane.isMpc ? 'Select a drive' : 'Choose a folder', style: tokens.caption);
    }
    final crumbs = <({String label, String path})>[];
    if (pane.isMpc) {
      final root = pane.root ?? dir;
      final rootLabel = controller.drives.where((d) => d.path == root).firstOrNull?.label ?? root;
      final rel = dir == root
          ? ''
          : (dir.startsWith('$root/') ? dir.substring(root.length + 1) : dir);
      final parts = rel.isEmpty ? const <String>[] : rel.split('/');
      crumbs.add((label: rootLabel, path: root));
      for (var i = 0; i < parts.length; i++) {
        crumbs.add((label: parts[i], path: p.posix.joinAll([root, ...parts.take(i + 1)])));
      }
    } else {
      final parts = p.split(dir);
      for (var i = 0; i < parts.length; i++) {
        crumbs.add((label: parts[i], path: p.joinAll(parts.take(i + 1))));
      }
    }
    return SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      reverse: true,
      child: Row(
        children: [
          for (var i = 0; i < crumbs.length; i++) ...[
            if (i > 0) Icon(Icons.chevron_right, size: 16, color: tokens.textMuted),
            TextButton(
              style: TextButton.styleFrom(
                minimumSize: const Size(0, 28),
                padding: const EdgeInsets.symmetric(horizontal: 6),
              ),
              onPressed: i == crumbs.length - 1 || controller.transferring
                  ? null
                  : () => unawaited(controller.openDir(pane, crumbs[i].path)),
              child: Text(
                crumbs[i].label,
                style: i == crumbs.length - 1 ? tokens.bodyStrong : tokens.body,
              ),
            ),
          ],
        ],
      ),
    );
  }

  Widget _buildSelectionBar(CommanderPane pane, StudioTokens tokens, bool dual) {
    final count = pane.selected.length;
    final selected = pane.selectedEntries;
    return Container(
      padding: EdgeInsets.symmetric(horizontal: tokens.spaceMd, vertical: tokens.spaceXs),
      color: tokens.accent.withValues(alpha: 0.08),
      child: Wrap(
        spacing: tokens.spaceSm,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          Text('$count selected', style: tokens.bodyStrong),
          if (pane.isMpc) ...[
            if (selected.any(isWavEntry))
              FilledButton.tonalIcon(
                onPressed: controller.transferring
                    ? null
                    : () => unawaited(controller.processWavEntries(pane, selected)),
                icon: const Icon(Icons.tune, size: 16),
                label: const Text('Process WAV (Normalize / BPM / Key)…'),
              ),
            FilledButton.icon(
              onPressed: controller.transferring
                  ? null
                  : () => unawaited(controller.downloadSelected(isDual: dual)),
              icon: const Icon(Icons.download_outlined, size: 16),
              label: const Text('Download'),
            ),
          ] else
            FilledButton.icon(
              onPressed: controller.transferring
                  ? null
                  : () => unawaited(controller.uploadFromLocalPane()),
              icon: const Icon(Icons.upload_outlined, size: 16),
              label: const Text('Upload'),
            ),
          PopupMenuButton<String>(
            tooltip: 'More actions',
            enabled: !controller.transferring,
            onSelected: (v) {
              switch (v) {
                case 'copy':
                  unawaited(controller.moveOrCopyWithPicker(pane, selected, move: false));
                case 'move':
                  unawaited(controller.moveOrCopyWithPicker(pane, selected, move: true));
                case 'rename':
                  unawaited(controller.renameEntry(pane, selected.first));
                case 'delete':
                  unawaited(controller.deleteEntries(pane, selected));
              }
            },
            itemBuilder: (_) => [
              if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to…')),
              if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
              if (selected.length == 1)
                const PopupMenuItem(value: 'rename', child: Text('Rename (F6)')),
              PopupMenuItem(
                value: 'delete',
                child: Text('Delete (F8)', style: TextStyle(color: tokens.danger)),
              ),
            ],
            child: const Padding(
              padding: EdgeInsets.all(6),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [Text('More'), Icon(Icons.arrow_drop_down)],
              ),
            ),
          ),
          TextButton(
            onPressed: () => controller.clearSelection(pane),
            child: const Text('Clear'),
          ),
        ],
      ),
    );
  }

  Widget _buildEntries(
    BuildContext context,
    CommanderPane pane,
    StudioTokens tokens, {
    required bool dual,
  }) {
    if (pane.loading) return const Center(child: CircularProgressIndicator());
    if (pane.error != null) {
      return Center(
        child: Padding(
          padding: EdgeInsets.all(tokens.spaceLg),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              SelectableText(
                pane.error!,
                textAlign: TextAlign.center,
                style: tokens.body.copyWith(color: tokens.danger),
              ),
              SizedBox(height: tokens.spaceSm),
              OutlinedButton.icon(
                onPressed: () => unawaited(controller.refresh(pane)),
                icon: const Icon(Icons.refresh, size: 16),
                label: const Text('Retry'),
              ),
            ],
          ),
        ),
      );
    }
    if (pane.dir == null) {
      return Center(
        child: Text(
          pane.isMpc ? 'No drive selected.' : 'Choose a folder to see your files.',
          style: tokens.caption,
        ),
      );
    }
    final visible = controller.visible(pane);
    final showParentRow = controller.canGoUp(pane) && pane.activeSearchLabel == null;
    if (visible.isEmpty && !showParentRow) {
      return Center(
        child: Text(
          pane.entries.isEmpty ? 'This folder is empty.' : 'No matching items.',
          style: tokens.caption,
        ),
      );
    }
    if (controller.viewMode == CommanderViewMode.commander) {
      return _buildCommanderTable(context, pane, visible, tokens, dual: dual);
    }
    return ListView.separated(
      itemCount: visible.length + (showParentRow ? 1 : 0),
      separatorBuilder: (_, _) => Divider(height: 1, color: tokens.borderSubtle),
      itemBuilder: (_, rawIndex) {
        if (showParentRow && rawIndex == 0) {
          return ListTile(
            dense: true,
            leading: Icon(Icons.drive_folder_upload_outlined, size: 21, color: tokens.accent),
            title: Text('..', style: tokens.bodyStrong),
            onTap: controller.transferring ? null : () => controller.goUp(pane),
          );
        }
        final i = showParentRow ? rawIndex - 1 : rawIndex;
        final entry = visible[i];
        final checked = pane.selected.contains(entry.remotePath);
        final audio = !entry.isDirectory && isMpcAudioFile(entry.name);
        final previewing = controller.preview != null &&
            controller.preview!.sourcePath == entry.remotePath &&
            controller.preview!.fromMpc == pane.isMpc;
        return ListTile(
          dense: true,
          selected: checked,
          selectedTileColor: tokens.accent.withValues(alpha: 0.08),
          leading: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Checkbox(
                value: checked,
                visualDensity: VisualDensity.compact,
                onChanged: controller.transferring
                    ? null
                    : (v) => controller.toggleSelection(pane, visible, i, v ?? false),
              ),
              _draggableIcon(pane, entry, tokens, size: 21),
            ],
          ),
          title: Text(
            entry.name,
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
            style: entry.isDirectory ? tokens.bodyStrong : tokens.body,
          ),
          subtitle: entry.isDirectory ? null : Text(formatBytes(entry.sizeBytes), style: tokens.caption),
          trailing: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              if (audio)
                IconButton(
                  tooltip: previewing && controller.audio.playing ? 'Pause preview' : 'Play preview',
                  visualDensity: VisualDensity.compact,
                  onPressed: () => unawaited(controller.previewEntry(entry, fromMpc: pane.isMpc)),
                  icon: Icon(
                    previewing && controller.audio.playing
                        ? Icons.pause_circle_outline
                        : Icons.play_circle_outline,
                    size: 22,
                  ),
                ),
              if (pane.isMpc && !entry.isDirectory)
                IconButton(
                  tooltip: 'Edit — saves go back to the MPC (F4)',
                  visualDensity: VisualDensity.compact,
                  onPressed: controller.transferring
                      ? null
                      : () => unawaited(controller.editEntry(entry)),
                  icon: const Icon(Icons.edit_outlined, size: 19),
                ),
              _rowMenu(pane, entry, tokens, dual: dual),
            ],
          ),
          onTap: entry.isDirectory && !controller.transferring
              ? () => unawaited(controller.openDir(pane, entry.remotePath))
              : (entry.isDirectory
                    ? null
                    : () => controller.toggleSelection(pane, visible, i, !checked)),
          onLongPress: controller.transferring
              ? null
              : () => unawaited(controller.renameEntry(pane, entry)),
        );
      },
    );
  }

  Widget _rowMenu(
    CommanderPane pane,
    MpcFileEntry entry,
    StudioTokens tokens, {
    required bool dual,
  }) {
    return PopupMenuButton<String>(
      enabled: !controller.transferring,
      padding: EdgeInsets.zero,
      iconSize: 18,
      onSelected: (action) => _handleRowAction(action, pane, entry, dual: dual),
      itemBuilder: (_) => _rowMenuItems(pane, entry, tokens),
    );
  }

  List<PopupMenuEntry<String>> _rowMenuItems(
    CommanderPane pane,
    MpcFileEntry entry,
    StudioTokens tokens,
  ) {
    return [
      if (pane.isMpc && isWavEntry(entry))
        const PopupMenuItem(
          value: 'process_wav',
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(Icons.tune, size: 17),
              SizedBox(width: 8),
              Text('Process WAV (Normalize / BPM / Key)…'),
            ],
          ),
        ),
      if (!entry.isDirectory && isMpcAudioFile(entry.name))
        const PopupMenuItem(
          value: 'separate_stems',
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(Icons.graphic_eq, size: 17),
              SizedBox(width: 8),
              Text('Separate Stems (Vocals / Drums / Bass / Other)…'),
            ],
          ),
        ),
      if (pane.isMpc && !entry.isDirectory) ...[
        const PopupMenuItem(value: 'edit', child: Text('Edit (auto-save to MPC)')),
        const PopupMenuItem(value: 'openwith', child: Text('Open With…')),
      ],
      if (!entry.isDirectory && isMpcAudioFile(entry.name))
        const PopupMenuItem(value: 'preview', child: Text('Preview')),
      if (pane.isMpc) const PopupMenuItem(value: 'download', child: Text('Download')),
      if (!pane.isMpc) const PopupMenuItem(value: 'upload', child: Text('Upload to MPC')),
      if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to…')),
      if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
      const PopupMenuItem(value: 'rename', child: Text('Rename')),
      PopupMenuItem(
        value: 'delete',
        child: Text('Delete', style: TextStyle(color: tokens.danger)),
      ),
    ];
  }

  void _handleRowAction(
    String action,
    CommanderPane pane,
    MpcFileEntry entry, {
    required bool dual,
  }) {
    switch (action) {
      case 'process_wav':
        final targets =
            pane.selected.contains(entry.remotePath) && pane.selectedEntries.any(isWavEntry)
            ? pane.selectedEntries
            : [entry];
        unawaited(controller.processWavEntries(pane, targets));
      case 'separate_stems':
        unawaited(controller.separateStemsEntry(pane, entry));
      case 'edit':
        unawaited(controller.editEntry(entry));
      case 'openwith':
        unawaited(controller.openWith(entry));
      case 'preview':
        unawaited(controller.previewEntry(entry, fromMpc: pane.isMpc));
      case 'download':
        unawaited(controller.downloadSelected(only: [entry], isDual: dual));
      case 'upload':
        unawaited(controller.uploadPaths([entry.remotePath]));
      case 'copy':
        unawaited(controller.moveOrCopyWithPicker(pane, [entry], move: false));
      case 'move':
        unawaited(controller.moveOrCopyWithPicker(pane, [entry], move: true));
      case 'rename':
        unawaited(controller.renameEntry(pane, entry));
      case 'delete':
        unawaited(controller.deleteEntries(pane, [entry]));
    }
  }

  Widget _buildCommanderMenuBar(StudioTokens tokens, bool dual) {
    final pane = controller.activePane;
    final selected = pane.selectedEntries;
    final singleAudio =
        selected.length == 1 && !selected.first.isDirectory && isMpcAudioFile(selected.first.name);
    final hasWav = pane.isMpc && selected.any(isWavEntry);

    Widget menuButton(
      String label,
      List<PopupMenuEntry<String>> items,
      void Function(String) onSelect,
    ) {
      return PopupMenuButton<String>(
        enabled: !controller.transferring,
        onSelected: onSelect,
        itemBuilder: (_) => items,
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(label, style: tokens.bodyStrong.copyWith(fontSize: 12.5)),
              const SizedBox(width: 2),
              Icon(Icons.arrow_drop_down, size: 16, color: tokens.textSecondary),
            ],
          ),
        ),
      );
    }

    PopupMenuItem<String> checkItem(String value, String label, bool checked) =>
        PopupMenuItem<String>(
          value: value,
          child: Row(
            children: [
              SizedBox(
                width: 20,
                child: checked ? Icon(Icons.check, size: 16, color: tokens.accent) : null,
              ),
              Expanded(child: Text(label)),
            ],
          ),
        );

    return Container(
      decoration: BoxDecoration(
        color: tokens.surface1,
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          children: [
            if (!isMacOs) ...[
              menuButton(
                'Files',
                [
                  if (singleAudio)
                    const PopupMenuItem(value: 'play', child: Text('Play / Preview (F3)')),
                  if (pane.isMpc && selected.length == 1 && !selected.first.isDirectory)
                    const PopupMenuItem(value: 'edit', child: Text('Edit (F4)')),
                  if (hasWav)
                    const PopupMenuItem(
                      value: 'process_wav',
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Icon(Icons.tune, size: 17),
                          SizedBox(width: 8),
                          Text('Process WAV (Normalize / BPM / Key)…'),
                        ],
                      ),
                    ),
                  if (singleAudio)
                    const PopupMenuItem(
                      value: 'separate_stems',
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Icon(Icons.graphic_eq, size: 17),
                          SizedBox(width: 8),
                          Text('Separate Stems (Vocals / Drums / Bass / Other)…'),
                        ],
                      ),
                    ),
                  if (selected.isNotEmpty) ...[
                    if (pane.isMpc) const PopupMenuItem(value: 'copy', child: Text('Copy to… (F5)')),
                    if (pane.isMpc) const PopupMenuItem(value: 'move', child: Text('Move to…')),
                    if (pane.isMpc)
                      const PopupMenuItem(value: 'download', child: Text('Download selected')),
                    if (!pane.isMpc)
                      const PopupMenuItem(value: 'upload', child: Text('Upload to MPC (F5)')),
                    if (selected.length == 1)
                      const PopupMenuItem(value: 'rename', child: Text('Rename (F6)')),
                    PopupMenuItem(
                      value: 'delete',
                      child: Text('Delete (F8)', style: TextStyle(color: tokens.danger)),
                    ),
                    const PopupMenuDivider(),
                  ],
                  const PopupMenuItem(value: 'new_folder', child: Text('New folder (F7)')),
                  if (pane.isMpc)
                    const PopupMenuItem(value: 'upload_files', child: Text('Upload files…')),
                  if (pane.isMpc)
                    const PopupMenuItem(value: 'upload_folder', child: Text('Upload folder…')),
                ],
                (v) {
                  switch (v) {
                    case 'play':
                      if (singleAudio) {
                        unawaited(controller.previewEntry(selected.first, fromMpc: pane.isMpc));
                      }
                    case 'edit':
                      if (selected.length == 1) unawaited(controller.editEntry(selected.first));
                    case 'process_wav':
                      unawaited(controller.processWavEntries(pane, selected));
                    case 'separate_stems':
                      if (singleAudio) {
                        unawaited(controller.separateStemsEntry(pane, selected.first));
                      }
                    case 'copy':
                      unawaited(controller.moveOrCopyWithPicker(pane, selected, move: false));
                    case 'move':
                      unawaited(controller.moveOrCopyWithPicker(pane, selected, move: true));
                    case 'download':
                      unawaited(controller.downloadSelected(only: selected, isDual: dual));
                    case 'upload':
                      unawaited(controller.uploadFromLocalPane());
                    case 'rename':
                      if (selected.length == 1) {
                        unawaited(controller.renameEntry(pane, selected.first));
                      }
                    case 'delete':
                      unawaited(controller.deleteEntries(pane, selected));
                    case 'new_folder':
                      unawaited(controller.newFolder(pane));
                    case 'upload_files':
                      unawaited(controller.uploadWithPicker(folder: false));
                    case 'upload_folder':
                      unawaited(controller.uploadWithPicker(folder: true));
                  }
                },
              ),
              menuButton(
                'Mark',
                const [
                  PopupMenuItem(value: 'all', child: Text('Select all')),
                  PopupMenuItem(value: 'none', child: Text('Deselect all')),
                  PopupMenuItem(value: 'invert', child: Text('Invert selection')),
                ],
                (v) {
                  switch (v) {
                    case 'all':
                      controller.selectAll(pane);
                    case 'none':
                      controller.clearSelection(pane);
                    case 'invert':
                      controller.invertSelection(pane);
                  }
                },
              ),
              menuButton(
                'View',
                [
                  checkItem(
                    'mode_commander',
                    'Commander table',
                    controller.viewMode == CommanderViewMode.commander,
                  ),
                  checkItem(
                    'mode_list',
                    'Compact list',
                    controller.viewMode == CommanderViewMode.list,
                  ),
                  const PopupMenuDivider(),
                  checkItem('sort_name', 'Sort by Name', controller.sortBy == SortColumn.name),
                  checkItem('sort_ext', 'Sort by Extension', controller.sortBy == SortColumn.ext),
                  checkItem('sort_size', 'Sort by Size', controller.sortBy == SortColumn.size),
                  checkItem(
                    'sort_modified',
                    'Sort by Date',
                    controller.sortBy == SortColumn.modified,
                  ),
                  const PopupMenuDivider(),
                  checkItem('hidden', 'Show hidden files (.* / ._*)', controller.showHidden),
                  checkItem(
                    'drag_move',
                    'Drag & drop moves (instead of copy)',
                    controller.dragMoves,
                  ),
                ],
                (v) {
                  switch (v) {
                    case 'mode_commander':
                      controller.setViewMode(CommanderViewMode.commander);
                    case 'mode_list':
                      controller.setViewMode(CommanderViewMode.list);
                    case 'sort_name':
                      controller.toggleSort(SortColumn.name);
                    case 'sort_ext':
                      controller.toggleSort(SortColumn.ext);
                    case 'sort_size':
                      controller.toggleSort(SortColumn.size);
                    case 'sort_modified':
                      controller.toggleSort(SortColumn.modified);
                    case 'hidden':
                      controller.toggleShowHidden();
                    case 'drag_move':
                      controller.toggleDragMoves();
                  }
                },
              ),
              menuButton(
                'Drives',
                [
                  const PopupMenuItem(value: 'projects', child: Text('User Projects folder')),
                  const PopupMenuItem(value: 'refresh_drives', child: Text('Rescan MPC drives')),
                  if (controller.drives.isNotEmpty) const PopupMenuDivider(),
                  for (final d in controller.drives)
                    checkItem(
                      'drive:${d.path}',
                      controller.driveText(d),
                      controller.activePane.root == d.path,
                    ),
                ],
                (v) {
                  if (v == 'projects') {
                    unawaited(controller.openProjectRoot());
                  } else if (v == 'refresh_drives') {
                    unawaited(controller.loadDrives());
                  } else if (v.startsWith('drive:')) {
                    final path = v.substring('drive:'.length);
                    final target = controller.activePane.isMpc
                        ? controller.activePane
                        : controller.mpc;
                    unawaited(controller.openDir(target, path, root: path));
                  }
                },
              ),
              const SizedBox(width: 6),
            ],
            InkWell(
              borderRadius: BorderRadius.circular(tokens.radiusSm),
              onTap: controller.transferring ? null : controller.toggleDragMoves,
              child: Container(
                padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
                decoration: BoxDecoration(
                  color: (controller.dragMoves ? tokens.warning : tokens.accent)
                      .withValues(alpha: 0.14),
                  borderRadius: BorderRadius.circular(tokens.radiusSm),
                ),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Icon(
                      controller.dragMoves
                          ? Icons.drive_file_move_outlined
                          : Icons.content_copy_outlined,
                      size: 14,
                      color: controller.dragMoves ? tokens.warning : tokens.accent,
                    ),
                    const SizedBox(width: 4),
                    Text(
                      'Drag: ${controller.dragMoves ? 'Move' : 'Copy'}',
                      style: tokens.caption.copyWith(
                        fontWeight: FontWeight.w600,
                        color: controller.dragMoves ? tokens.warning : tokens.accent,
                      ),
                    ),
                  ],
                ),
              ),
            ),
            const SizedBox(width: 6),
            SizedBox(
              width: 140,
              height: 28,
              child: ValueListenableBuilder<TextEditingValue>(
                valueListenable: controller.searchController,
                builder: (_, value, _) => TextField(
                  controller: controller.searchController,
                  style: tokens.body.copyWith(fontSize: 12.5),
                  textInputAction: TextInputAction.search,
                  decoration: InputDecoration(
                    isDense: true,
                    hintText: 'Search…',
                    hintStyle: tokens.caption,
                    prefixIcon: const Icon(Icons.search, size: 15),
                    prefixIconConstraints: const BoxConstraints(minWidth: 26, minHeight: 26),
                    suffixIcon: value.text.isNotEmpty
                        ? IconButton(
                            padding: EdgeInsets.zero,
                            constraints: const BoxConstraints(minWidth: 22, minHeight: 22),
                            icon: const Icon(Icons.close, size: 13),
                            onPressed: () {
                              controller.searchController.clear();
                              final dir = controller.activePane.dir;
                              if (dir != null) unawaited(controller.openDir(controller.activePane, dir));
                            },
                          )
                        : null,
                    border: const OutlineInputBorder(),
                    contentPadding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
                  ),
                  onSubmitted: (q) => unawaited(controller.runRecursiveSearch(controller.activePane, q)),
                ),
              ),
            ),
            IconButton(
              tooltip: 'Advanced search (subfolders, extension, size)',
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints(minWidth: 30, minHeight: 28),
              icon: const Icon(Icons.tune, size: 16),
              onPressed: controller.transferring ? null : onShowSearchPopup,
            ),
          ],
        ),
      ),
    );
  }

  Widget _draggableIcon(
    CommanderPane pane,
    MpcFileEntry entry,
    StudioTokens tokens, {
    double size = 18,
  }) {
    final icon = Icon(
      entry.isDirectory ? Icons.folder : commanderFileIcon(entry.name),
      color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
      size: size,
    );
    if (controller.transferring) return icon;
    final items = pane.selected.contains(entry.remotePath) ? pane.selectedEntries : [entry];
    final label = items.length == 1 ? items.first.name : '${items.length} items';
    return Draggable<DragPayload>(
      data: DragPayload(source: pane, entries: items),
      feedback: Material(
        color: Colors.transparent,
        child: Container(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          decoration: BoxDecoration(
            color: tokens.surface3,
            borderRadius: BorderRadius.circular(tokens.radiusSm),
            border: Border.all(color: controller.dragMoves ? tokens.warning : tokens.accent),
            boxShadow: const [BoxShadow(blurRadius: 10, color: Colors.black38)],
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(
                controller.dragMoves
                    ? Icons.drive_file_move_outlined
                    : Icons.content_copy_outlined,
                size: 16,
                color: controller.dragMoves ? tokens.warning : tokens.accent,
              ),
              const SizedBox(width: 6),
              Text(
                '${controller.dragMoves ? 'Move' : 'Copy'}: $label',
                style: tokens.bodyStrong.copyWith(fontSize: 12.5),
              ),
            ],
          ),
        ),
      ),
      child: icon,
    );
  }

  Widget _buildCommanderTable(
    BuildContext context,
    CommanderPane pane,
    List<MpcFileEntry> visible,
    StudioTokens tokens, {
    required bool dual,
  }) {
    final allSelected =
        visible.isNotEmpty && pane.selected.containsAll(visible.map((e) => e.remotePath));

    Widget sortHeader(String label, SortColumn col, {TextAlign align = TextAlign.left}) {
      final active = controller.sortBy == col;
      final arrow = active ? (controller.sortAsc ? ' ▲' : ' ▼') : '';
      return InkWell(
        onTap: () => controller.toggleSort(col),
        child: Padding(
          padding: const EdgeInsets.symmetric(vertical: 6, horizontal: 4),
          child: Text(
            '$label$arrow',
            textAlign: align,
            maxLines: 1,
            overflow: TextOverflow.ellipsis,
            style: tokens.caption.copyWith(
              fontWeight: active ? FontWeight.w700 : FontWeight.w600,
              color: active ? tokens.accent : tokens.textSecondary,
            ),
          ),
        ),
      );
    }

    return LayoutBuilder(
      builder: (context, bounds) {
        final showExt = bounds.maxWidth >= 460;
        final showDate = bounds.maxWidth >= 620;
        return Column(
          children: [
            Container(
              color: tokens.surface2.withValues(alpha: 0.7),
              padding: const EdgeInsets.symmetric(horizontal: 6),
              child: Row(
                children: [
                  SizedBox(
                    width: 32,
                    child: Checkbox(
                      value: allSelected,
                      visualDensity: VisualDensity.compact,
                      onChanged: controller.transferring ? null : (_) => controller.selectAll(pane),
                    ),
                  ),
                  Expanded(flex: 5, child: sortHeader('Name', SortColumn.name)),
                  if (showExt) SizedBox(width: 56, child: sortHeader('Ext', SortColumn.ext)),
                  SizedBox(
                    width: 78,
                    child: sortHeader('Size', SortColumn.size, align: TextAlign.right),
                  ),
                  if (showDate)
                    SizedBox(
                      width: 118,
                      child: sortHeader('Modified', SortColumn.modified, align: TextAlign.right),
                    ),
                  const SizedBox(width: 68),
                ],
              ),
            ),
            Divider(height: 1, color: tokens.borderSubtle),
            Expanded(
              child: ListView.builder(
                itemCount: visible.length + (controller.canGoUp(pane) && pane.activeSearchLabel == null ? 1 : 0),
                itemBuilder: (_, rawIndex) {
                  final showParent = controller.canGoUp(pane) && pane.activeSearchLabel == null;
                  if (showParent && rawIndex == 0) {
                    final parentDir = pane.dir == null
                        ? null
                        : (pane.isMpc ? p.posix.dirname(pane.dir!) : p.dirname(pane.dir!));
                    Widget parentRow(bool dropHover) => InkWell(
                      onTap: controller.transferring ? null : () => controller.goUp(pane),
                      child: Container(
                        color: dropHover ? tokens.success.withValues(alpha: 0.16) : Colors.transparent,
                        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 5),
                        child: Row(
                          children: [
                            const SizedBox(width: 32),
                            Icon(Icons.drive_folder_upload_outlined, size: 18, color: tokens.accent),
                            const SizedBox(width: 6),
                            Expanded(
                              flex: 5,
                              child: Text('..', style: tokens.bodyStrong.copyWith(fontSize: 13)),
                            ),
                            SizedBox(
                              width: 78,
                              child: Text(
                                '<UP>',
                                textAlign: TextAlign.right,
                                style: tokens.caption.copyWith(
                                  color: tokens.accent,
                                  fontWeight: FontWeight.w600,
                                ),
                              ),
                            ),
                            if (showDate) const SizedBox(width: 118),
                            const SizedBox(width: 68),
                          ],
                        ),
                      ),
                    );
                    if (parentDir == null) return parentRow(false);
                    return DragTarget<DragPayload>(
                      onWillAcceptWithDetails: (_) => !controller.transferring,
                      onAcceptWithDetails: (details) =>
                          unawaited(controller.handleDrop(details.data, pane, parentDir)),
                      builder: (_, candidateData, _) => parentRow(candidateData.isNotEmpty),
                    );
                  }
                  final i = showParent ? rawIndex - 1 : rawIndex;
                  final entry = visible[i];
                  final checked = pane.selected.contains(entry.remotePath);
                  final audio = !entry.isDirectory && isMpcAudioFile(entry.name);
                  final previewing = controller.preview != null &&
                      controller.preview!.sourcePath == entry.remotePath &&
                      controller.preview!.fromMpc == pane.isMpc;
                  final ext = entry.isDirectory
                      ? ''
                      : p.extension(entry.name).replaceFirst('.', '').toUpperCase();
                  final rowBg = checked
                      ? tokens.accent.withValues(alpha: 0.14)
                      : (i.isOdd ? tokens.surface2.withValues(alpha: 0.30) : Colors.transparent);

                  Widget buildRow(bool dropHover) => GestureDetector(
                    onSecondaryTapDown: controller.transferring
                        ? null
                        : (details) => unawaited(
                            _showContextMenu(
                              context,
                              details.globalPosition,
                              pane,
                              entry,
                              tokens,
                              dual: dual,
                            ),
                          ),
                    child: InkWell(
                      onTap: entry.isDirectory && !controller.transferring
                          ? () => unawaited(controller.openDir(pane, entry.remotePath))
                          : (entry.isDirectory
                                ? null
                                : () => controller.toggleSelection(pane, visible, i, !checked)),
                      onLongPress: controller.transferring
                          ? null
                          : () => unawaited(controller.renameEntry(pane, entry)),
                      child: Container(
                        color: dropHover ? tokens.success.withValues(alpha: 0.16) : rowBg,
                        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 3),
                        child: Row(
                          children: [
                            SizedBox(
                              width: 32,
                              child: Checkbox(
                                value: checked,
                                visualDensity: VisualDensity.compact,
                                onChanged: controller.transferring
                                    ? null
                                    : (v) =>
                                          controller.toggleSelection(pane, visible, i, v ?? false),
                              ),
                            ),
                            _draggableIcon(pane, entry, tokens, size: 18),
                            const SizedBox(width: 6),
                            Expanded(
                              flex: 5,
                              child: Text(
                                entry.name,
                                maxLines: 1,
                                overflow: TextOverflow.ellipsis,
                                style: (entry.isDirectory ? tokens.bodyStrong : tokens.body)
                                    .copyWith(fontSize: 13),
                              ),
                            ),
                            if (showExt)
                              SizedBox(
                                width: 56,
                                child: Text(
                                  ext,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: tokens.caption,
                                ),
                              ),
                            SizedBox(
                              width: 78,
                              child: Text(
                                entry.isDirectory ? '<DIR>' : formatBytes(entry.sizeBytes),
                                textAlign: TextAlign.right,
                                maxLines: 1,
                                style: tokens.caption.copyWith(
                                  fontFeatures: const [FontFeature.tabularFigures()],
                                  color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
                                  fontWeight: entry.isDirectory ? FontWeight.w600 : FontWeight.w400,
                                ),
                              ),
                            ),
                            if (showDate)
                              SizedBox(
                                width: 118,
                                child: Text(
                                  controller.formatEpoch(entry.modifiedEpochSec),
                                  textAlign: TextAlign.right,
                                  maxLines: 1,
                                  style: tokens.caption.copyWith(
                                    fontFeatures: const [FontFeature.tabularFigures()],
                                  ),
                                ),
                              ),
                            SizedBox(
                              width: 68,
                              child: Row(
                                mainAxisAlignment: MainAxisAlignment.end,
                                children: [
                                  if (audio)
                                    InkWell(
                                      borderRadius: BorderRadius.circular(14),
                                      onTap: () => unawaited(
                                        controller.previewEntry(entry, fromMpc: pane.isMpc),
                                      ),
                                      child: Padding(
                                        padding: const EdgeInsets.all(4),
                                        child: Icon(
                                          previewing && controller.audio.playing
                                              ? Icons.pause_circle_outline
                                              : Icons.play_circle_outline,
                                          size: 19,
                                          color: previewing ? tokens.accent : tokens.textSecondary,
                                        ),
                                      ),
                                    ),
                                  SizedBox(
                                    width: 32,
                                    height: 32,
                                    child: _rowMenu(pane, entry, tokens, dual: dual),
                                  ),
                                ],
                              ),
                            ),
                          ],
                        ),
                      ),
                    ),
                  );
                  if (!entry.isDirectory) return buildRow(false);
                  return DragTarget<DragPayload>(
                    onWillAcceptWithDetails: (details) =>
                        !controller.transferring &&
                        !details.data.entries.any((e) => e.remotePath == entry.remotePath),
                    onAcceptWithDetails: (details) =>
                        unawaited(controller.handleDrop(details.data, pane, entry.remotePath)),
                    builder: (_, candidateData, _) => buildRow(candidateData.isNotEmpty),
                  );
                },
              ),
            ),
          ],
        );
      },
    );
  }

  Future<void> _showContextMenu(
    BuildContext context,
    Offset globalPosition,
    CommanderPane pane,
    MpcFileEntry entry,
    StudioTokens tokens, {
    required bool dual,
  }) async {
    final overlay = Overlay.of(context).context.findRenderObject() as RenderBox?;
    if (overlay == null) return;
    final action = await showMenu<String>(
      context: context,
      position: RelativeRect.fromRect(
        Rect.fromLTWH(globalPosition.dx, globalPosition.dy, 0, 0),
        Offset.zero & overlay.size,
      ),
      items: _rowMenuItems(pane, entry, tokens),
    );
    if (!context.mounted || action == null) return;
    _handleRowAction(action, pane, entry, dual: dual);
  }

  Widget _buildFunctionBar(StudioTokens tokens, bool dual) {
    final pane = controller.activePane;
    final selected = pane.selectedEntries;
    final hasSel = selected.isNotEmpty;
    final oneFile = selected.length == 1 && !selected.first.isDirectory;
    final oneAudio = oneFile && isMpcAudioFile(selected.first.name);

    Widget fnBtn(
      String fKey,
      String label,
      VoidCallback? onTap, {
      bool danger = false,
    }) {
      final enabled = onTap != null && !controller.transferring;
      return OutlinedButton(
        style: OutlinedButton.styleFrom(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          minimumSize: const Size(0, 32),
          visualDensity: VisualDensity.compact,
          side: BorderSide(
            color: enabled && danger ? tokens.danger.withValues(alpha: 0.6) : tokens.borderSubtle,
          ),
        ),
        onPressed: enabled ? onTap : null,
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Text(
              fKey,
              style: tokens.caption.copyWith(
                fontWeight: FontWeight.w700,
                color: enabled ? (danger ? tokens.danger : tokens.accent) : tokens.textMuted,
              ),
            ),
            const SizedBox(width: 4),
            Text(
              label,
              style: tokens.caption.copyWith(
                color: enabled ? (danger ? tokens.danger : tokens.textPrimary) : tokens.textMuted,
              ),
            ),
          ],
        ),
      );
    }

    return SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      child: Row(
        children: [
          fnBtn(
            'F3',
            'Play',
            oneAudio
                ? () => unawaited(controller.previewEntry(selected.first, fromMpc: pane.isMpc))
                : null,
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F4',
            'Edit',
            pane.isMpc && oneFile ? () => unawaited(controller.editEntry(selected.first)) : null,
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F5',
            dual ? (pane.isMpc ? 'Download' : 'Upload') : 'Download',
            hasSel
                ? () {
                    if (dual) {
                      if (pane.isMpc) {
                        unawaited(controller.downloadSelected(only: selected, isDual: true));
                      } else {
                        unawaited(controller.uploadFromLocalPane());
                      }
                    } else if (pane.isMpc) {
                      unawaited(controller.downloadSelected(only: selected, isDual: false));
                    }
                  }
                : null,
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F6',
            selected.length > 1 && pane.isMpc ? 'Move' : 'Ren',
            selected.length == 1
                ? () => unawaited(controller.renameEntry(pane, selected.first))
                : (selected.length > 1 && pane.isMpc
                      ? () => unawaited(controller.moveOrCopyWithPicker(pane, selected, move: true))
                      : null),
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F7',
            'Mkdir',
            pane.dir != null ? () => unawaited(controller.newFolder(pane)) : null,
          ),
          const SizedBox(width: 6),
          fnBtn(
            'F8',
            'Del',
            hasSel ? () => unawaited(controller.deleteEntries(pane, selected)) : null,
            danger: true,
          ),
        ],
      ),
    );
  }
}

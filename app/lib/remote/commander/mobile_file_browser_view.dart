// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../mpc/mpc_remote_models.dart';
import '../../mpc/mpc_remote_stub.dart'
    if (dart.library.io) '../../mpc/mpc_remote_projects.dart'
    as remote_mpc;
import '../../studio_theme.dart';
import '../commander_widgets.dart';
import '../local_fs.dart' as local_fs;
import '../mpc_edit_sessions.dart' show isMpcAudioFile;
import 'commander_controller.dart';

class MobileFileBrowserView extends StatefulWidget {
  const MobileFileBrowserView({
    super.key,
    required this.controller,
    required this.embedded,
    required this.onShowSearchPopup,
  });

  final CommanderController controller;
  final bool embedded;
  final VoidCallback onShowSearchPopup;

  @override
  State<MobileFileBrowserView> createState() => _MobileFileBrowserViewState();
}

class _MobileFileBrowserViewState extends State<MobileFileBrowserView>
    with SingleTickerProviderStateMixin {
  bool _selectionMode = false;
  late final AnimationController _swipeAnim = AnimationController(
    vsync: this,
    duration: const Duration(milliseconds: 220),
  );
  double _swipeOffset = 0.0;
  bool _swipingBack = false;

  @override
  void dispose() {
    _swipeAnim.dispose();
    super.dispose();
  }

  CommanderController get c => widget.controller;

  bool _isLandscapeDual(BuildContext context) => MediaQuery.sizeOf(context).width >= 680;

  CommanderPane _portraitPane() {
    if (!local_fs.localFsSupported) return c.mpc;
    return c.mpcActive ? c.mpc : c.local;
  }

  bool _inSelectionMode(CommanderPane pane) => _selectionMode || pane.selected.isNotEmpty;

  void _enterSelectionMode(CommanderPane pane, {String? selectPath}) {
    setState(() => _selectionMode = true);
    if (selectPath != null) {
      final visible = c.visible(pane);
      final idx = visible.indexWhere((e) => e.remotePath == selectPath);
      if (idx >= 0) {
        c.toggleSelection(pane, visible, idx, true);
      }
    }
  }

  void _exitSelectionMode(CommanderPane pane) {
    c.clearSelection(pane);
    if (_selectionMode) setState(() => _selectionMode = false);
  }

  String _currentDriveLabel(CommanderPane pane) {
    if (pane.isMpc) {
      if (c.loadingDrives && c.drives.isEmpty) return 'Loading…';
      final root = pane.root;
      final match = root == null ? null : c.drives.where((d) => d.path == root).firstOrNull;
      if (match != null) return match.label;
      return c.drives.isEmpty ? 'No drives' : c.drives.first.label;
    }
    final dir = pane.dir;
    if (dir == null) return 'Phone';
    final quick = c.quickFolders.where((f) => f.path == dir).firstOrNull;
    if (quick != null) return quick.label;
    final name = p.basename(dir);
    return name.isEmpty ? 'Phone' : name;
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final colours = Theme.of(context).colorScheme;
    final dual = _isLandscapeDual(context);
    final activePane = dual ? c.activePane : _portraitPane();
    final anySelecting = _inSelectionMode(activePane);
    final showFab =
        remote_mpc.remoteMpcSupported && !anySelecting && !c.transferring && activePane.dir != null;

    final hideSubAppBar = widget.embedded && dual;

    return Scaffold(
      backgroundColor: colours.surfaceContainerLow,
      appBar: hideSubAppBar
          ? null
          : AppBar(
              automaticallyImplyLeading: !widget.embedded,
              toolbarHeight: widget.embedded ? 36 : tokens.toolbarHeightMobile,
              titleSpacing: widget.embedded ? 8 : 0,
              centerTitle: false,
              title: _buildTopSelector(context, activePane, tokens),
              actions: [
                if (!dual && local_fs.localFsSupported) _buildMpcPhoneToggle(tokens),
                IconButton(
                  tooltip: 'Search in folder & subfolders',
                  visualDensity: VisualDensity.compact,
                  padding: const EdgeInsets.symmetric(horizontal: 4),
                  constraints: const BoxConstraints(minWidth: 32, minHeight: 32),
                  onPressed: c.transferring ? null : widget.onShowSearchPopup,
                  icon: const Icon(Icons.search, size: 19),
                ),
                IconButton(
                  tooltip: 'Refresh',
                  visualDensity: VisualDensity.compact,
                  padding: const EdgeInsets.symmetric(horizontal: 4),
                  constraints: const BoxConstraints(minWidth: 32, minHeight: 32),
                  onPressed: c.transferring
                      ? null
                      : () {
                          unawaited(c.refresh(c.mpc));
                          if (dual) {
                            unawaited(c.refresh(c.leftPane));
                          } else if (!c.mpcActive) {
                            unawaited(c.refresh(c.local));
                          }
                        },
                  icon: const Icon(Icons.refresh, size: 19),
                ),
                _buildOverflowMenu(activePane, tokens, dual: dual),
                const SizedBox(width: 2),
              ],
            ),
      floatingActionButton: showFab
          ? Padding(
              padding: EdgeInsets.only(bottom: c.preview != null ? 58 : 0),
              child: FloatingActionButton.small(
                tooltip: 'Add',
                onPressed: () => unawaited(_showAddSheet(context, activePane)),
                child: const Icon(Icons.add),
              ),
            )
          : null,
      body: SafeArea(
        top: false,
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
            : Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Expanded(
                    child: dual
                        ? Padding(
                            padding: const EdgeInsets.fromLTRB(4, 2, 4, 2),
                            child: Row(
                              crossAxisAlignment: CrossAxisAlignment.stretch,
                              children: [
                                Expanded(
                                  child: _buildDualPaneCard(context, c.leftPane, tokens),
                                ),
                                const SizedBox(width: 6),
                                Expanded(
                                  child: _buildDualPaneCard(context, c.mpc, tokens),
                                ),
                              ],
                            ),
                          )
                        : _buildSinglePaneBody(context, activePane, tokens),
                  ),
                  if (c.preview != null)
                    Padding(
                      padding: const EdgeInsets.fromLTRB(8, 4, 8, 4),
                      child: AudioPreviewBar(
                        name: c.preview!.name,
                        fromMpc: c.preview!.fromMpc,
                        loading: c.preview!.loading,
                        state: c.audio,
                        onToggle: () => unawaited(c.togglePreview()),
                        onStop: () => unawaited(c.stopPreview()),
                        onSeek: (ms) => unawaited(c.seekPreview(ms)),
                      ),
                    ),
                  if (c.transferring)
                    Padding(
                      padding: const EdgeInsets.fromLTRB(8, 4, 8, 4),
                      child: TransferBar(
                        label: c.transferLabel ?? 'Working',
                        progress: c.progress,
                        onCancel: c.cancelTransfer,
                      ),
                    ),
                  if (anySelecting) _buildSelectionActionBar(activePane, tokens, dual: dual),
                ],
              ),
      ),
    );
  }

  // -- Compact Top Bar controls ----------------------------------------------

  Widget _buildTopSelector(BuildContext context, CommanderPane pane, StudioTokens tokens) {
    final label = _currentDriveLabel(pane);
    final connected = pane.isMpc && c.mode != MpcTransportMode.unknown;

    return InkWell(
      borderRadius: BorderRadius.circular(tokens.radiusSm),
      onTap: c.transferring ? null : () => unawaited(_showDriveOrFolderSheet(context, pane)),
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (connected)
              Container(
                width: 7,
                height: 7,
                margin: const EdgeInsets.only(right: 6),
                decoration: BoxDecoration(color: tokens.success, shape: BoxShape.circle),
              ),
            Flexible(
              child: Text(
                label,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: tokens.title.copyWith(fontSize: 15),
              ),
            ),
            const SizedBox(width: 2),
            Icon(Icons.arrow_drop_down, size: 18, color: tokens.textSecondary),
          ],
        ),
      ),
    );
  }

  Widget _buildMpcPhoneToggle(StudioTokens tokens) {
    Widget seg(String label, bool selected, VoidCallback onTap) {
      return GestureDetector(
        onTap: c.transferring ? null : onTap,
        child: Container(
          padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
          decoration: BoxDecoration(
            color: selected ? tokens.accent.withValues(alpha: 0.2) : Colors.transparent,
            borderRadius: BorderRadius.circular(tokens.radiusPill),
          ),
          child: Text(
            label,
            style: tokens.caption.copyWith(
              fontSize: 11,
              fontWeight: selected ? FontWeight.w700 : FontWeight.w500,
              color: selected ? tokens.accent : tokens.textSecondary,
            ),
          ),
        ),
      );
    }

    return Container(
      margin: const EdgeInsets.only(right: 2),
      padding: const EdgeInsets.all(2),
      decoration: BoxDecoration(
        color: tokens.surface2,
        borderRadius: BorderRadius.circular(tokens.radiusPill),
        border: Border.all(color: tokens.borderSubtle),
      ),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          seg('MPC', c.mpcActive, () {
            if (!c.mpcActive) {
              _exitSelectionMode(c.local);
              c.setMpcActive(true);
            }
          }),
          seg('Phone', !c.mpcActive, () {
            if (c.mpcActive) {
              _exitSelectionMode(c.mpc);
              c.setMpcActive(false);
            }
          }),
        ],
      ),
    );
  }

  Widget _buildOverflowMenu(CommanderPane pane, StudioTokens tokens, {required bool dual}) {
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

    final selecting = _inSelectionMode(pane);

    return PopupMenuButton<String>(
      tooltip: 'More options',
      enabled: !c.transferring,
      padding: const EdgeInsets.symmetric(horizontal: 6),
      constraints: const BoxConstraints(minWidth: 36, minHeight: 36),
      icon: const Icon(Icons.more_horiz, size: 20),
      onSelected: (v) {
        switch (v) {
          case 'select_toggle':
            if (selecting) {
              _exitSelectionMode(pane);
            } else {
              _enterSelectionMode(pane);
            }
          case 'all':
            setState(() => _selectionMode = true);
            c.selectAll(pane);
          case 'invert':
            setState(() => _selectionMode = true);
            c.invertSelection(pane);
          case 'sort_name':
            c.toggleSort(SortColumn.name);
          case 'sort_ext':
            c.toggleSort(SortColumn.ext);
          case 'sort_size':
            c.toggleSort(SortColumn.size);
          case 'sort_modified':
            c.toggleSort(SortColumn.modified);
          case 'view_list':
            c.setViewMode(CommanderViewMode.list);
          case 'view_table':
            c.setViewMode(CommanderViewMode.commander);
          case 'hidden':
            c.toggleShowHidden();
          case 'drag_move':
            c.toggleDragMoves();
          case 'switch_source':
            if (dual) {
              c.toggleLeftPaneSource();
            } else {
              _exitSelectionMode(pane);
              c.setMpcActive(!c.mpcActive);
            }
        }
      },
      itemBuilder: (_) => [
        PopupMenuItem(
          value: 'select_toggle',
          child: Text(selecting ? 'Exit selection mode' : 'Select items'),
        ),
        const PopupMenuItem(value: 'all', child: Text('Select all')),
        if (selecting) const PopupMenuItem(value: 'invert', child: Text('Invert selection')),
        const PopupMenuDivider(),
        checkItem(
          'sort_name',
          'Sort by Name${c.sortBy == SortColumn.name ? (c.sortAsc ? ' ↑' : ' ↓') : ''}',
          c.sortBy == SortColumn.name,
        ),
        checkItem(
          'sort_ext',
          'Sort by Extension${c.sortBy == SortColumn.ext ? (c.sortAsc ? ' ↑' : ' ↓') : ''}',
          c.sortBy == SortColumn.ext,
        ),
        checkItem(
          'sort_size',
          'Sort by Size${c.sortBy == SortColumn.size ? (c.sortAsc ? ' ↑' : ' ↓') : ''}',
          c.sortBy == SortColumn.size,
        ),
        checkItem(
          'sort_modified',
          'Sort by Date${c.sortBy == SortColumn.modified ? (c.sortAsc ? ' ↑' : ' ↓') : ''}',
          c.sortBy == SortColumn.modified,
        ),
        const PopupMenuDivider(),
        checkItem('view_list', '2-line list', c.viewMode == CommanderViewMode.list),
        checkItem('view_table', 'Compact table', c.viewMode == CommanderViewMode.commander),
        checkItem('hidden', 'Show hidden files (.*)', c.showHidden),
        if (dual) checkItem('drag_move', 'Drag moves (instead of copy)', c.dragMoves),
        if (local_fs.localFsSupported) ...[
          const PopupMenuDivider(),
          PopupMenuItem(
            value: 'switch_source',
            child: Text(
              dual
                  ? (c.leftIsLocal ? 'Left pane: Switch to MPC' : 'Left pane: Switch to Phone')
                  : (c.mpcActive ? 'Switch to Phone files' : 'Switch to MPC drives'),
            ),
          ),
        ],
      ],
    );
  }

  // -- Pane layouts ----------------------------------------------------------

  Widget _buildSinglePaneBody(BuildContext context, CommanderPane pane, StudioTokens tokens) {
    final colours = Theme.of(context).colorScheme;
    final currentLayer = Material(
      color: colours.surfaceContainerLow,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          _buildBreadcrumbStrip(pane, tokens),
          Divider(height: 1, color: tokens.borderSubtle),
          Expanded(child: _buildEntries(context, pane, tokens, dual: false)),
        ],
      ),
    );

    return LayoutBuilder(
      builder: (context, bounds) {
        final width = bounds.maxWidth <= 0 ? 1.0 : bounds.maxWidth;
        final progress = (_swipeOffset / width).clamp(0.0, 1.0);

        void animateSwipeTo(double target, {required bool completePop}) {
          final start = _swipeOffset;
          void tick() {
            if (!mounted) return;
            setState(() {
              _swipeOffset = start + (target - start) * Curves.easeOutCubic.transform(_swipeAnim.value);
            });
          }

          _swipeAnim
            ..stop()
            ..reset()
            ..addListener(tick);
          unawaited(
            _swipeAnim.forward().whenComplete(() {
              _swipeAnim.removeListener(tick);
              if (!mounted) return;
              if (completePop) {
                c.goUp(pane);
              }
              setState(() {
                _swipeOffset = 0.0;
                _swipingBack = false;
              });
            }),
          );
        }

        return GestureDetector(
          behavior: HitTestBehavior.translucent,
          onHorizontalDragStart: (details) {
            if (details.localPosition.dx <= 44 &&
                c.canGoUp(pane) &&
                !c.transferring &&
                !_inSelectionMode(pane)) {
              _swipeAnim.stop();
              setState(() {
                _swipingBack = true;
                _swipeOffset = 0.0;
              });
            }
          },
          onHorizontalDragUpdate: (details) {
            if (!_swipingBack) return;
            setState(() {
              _swipeOffset = (_swipeOffset + details.delta.dx).clamp(0.0, width);
            });
          },
          onHorizontalDragEnd: (details) {
            if (!_swipingBack) return;
            final velocity = details.primaryVelocity ?? 0.0;
            final shouldPop = _swipeOffset > width * 0.30 || velocity > 420.0;
            animateSwipeTo(shouldPop ? width : 0.0, completePop: shouldPop);
          },
          onHorizontalDragCancel: () {
            if (!_swipingBack) return;
            animateSwipeTo(0.0, completePop: false);
          },
          child: _swipeOffset <= 0.5
              ? currentLayer
              : Stack(
                  fit: StackFit.expand,
                  children: [
                    // Underneath: real parent folder contents with iOS parallax & scrim
                    Transform.translate(
                      offset: Offset(-width * 0.28 * (1.0 - progress), 0),
                      child: Stack(
                        fit: StackFit.expand,
                        children: [
                          _buildParentPreviewUnderlay(pane, tokens),
                          IgnorePointer(
                            child: ColoredBox(
                              color: Colors.black.withValues(alpha: 0.22 * (1.0 - progress)),
                            ),
                          ),
                        ],
                      ),
                    ),
                    // On top: current folder sliding right with edge shadow
                    Transform.translate(
                      offset: Offset(_swipeOffset, 0),
                      child: DecoratedBox(
                        decoration: BoxDecoration(
                          boxShadow: [
                            BoxShadow(
                              color: Colors.black.withValues(alpha: 0.32 * (1.0 - progress * 0.5)),
                              blurRadius: 18,
                              offset: const Offset(-4, 0),
                            ),
                          ],
                        ),
                        child: currentLayer,
                      ),
                    ),
                  ],
                ),
        );
      },
    );
  }

  Widget _buildParentPreviewUnderlay(CommanderPane pane, StudioTokens tokens) {
    final colours = Theme.of(context).colorScheme;
    final parentPath = c.parentDirOf(pane);
    final entries = c.cachedParentEntries(pane);
    final parentName = parentPath == null
        ? 'Parent'
        : (pane.isMpc ? p.posix.basename(parentPath) : p.basename(parentPath));

    return Material(
      color: colours.surfaceContainerLow,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Container(
            height: 24,
            color: tokens.surface1,
            padding: const EdgeInsets.symmetric(horizontal: 10),
            alignment: Alignment.centerLeft,
            child: Row(
              children: [
                Icon(Icons.folder_outlined, size: 14, color: tokens.textSecondary),
                const SizedBox(width: 6),
                Expanded(
                  child: Text(
                    parentName.isEmpty ? _currentDriveLabel(pane) : parentName,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: tokens.caption.copyWith(
                      fontWeight: FontWeight.w600,
                      color: tokens.textPrimary,
                    ),
                  ),
                ),
                if (entries != null)
                  Text(
                    '${entries.length} ${entries.length == 1 ? 'item' : 'items'}',
                    style: tokens.caption.copyWith(fontSize: 11, color: tokens.textMuted),
                  ),
              ],
            ),
          ),
          Divider(height: 1, color: tokens.borderSubtle),
          Expanded(
            child: entries == null
                ? Center(
                    child: Text(
                      'Release to open $parentName',
                      style: tokens.caption.copyWith(color: tokens.textMuted),
                    ),
                  )
                : ListView.separated(
                    physics: const NeverScrollableScrollPhysics(),
                    itemCount: entries.length,
                    separatorBuilder: (_, _) => Divider(
                      height: 1,
                      indent: 44,
                      color: tokens.borderSubtle.withValues(alpha: 0.6),
                    ),
                    itemBuilder: (_, i) {
                      final entry = entries[i];
                      return Container(
                        padding: const EdgeInsets.fromLTRB(8, 5, 8, 5),
                        child: Row(
                          children: [
                            SizedBox(
                              width: 28,
                              height: 28,
                              child: Center(
                                child: Icon(
                                  entry.isDirectory
                                      ? Icons.folder
                                      : (isMpcAudioFile(entry.name)
                                            ? Icons.audio_file_outlined
                                            : Icons.insert_drive_file_outlined),
                                  size: 20,
                                  color: entry.isDirectory
                                      ? tokens.accent
                                      : tokens.textSecondary,
                                ),
                              ),
                            ),
                            const SizedBox(width: 6),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                mainAxisSize: MainAxisSize.min,
                                children: [
                                  Text(
                                    entry.name,
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: (entry.isDirectory ? tokens.bodyStrong : tokens.body)
                                        .copyWith(fontSize: 14),
                                  ),
                                  Text(
                                    _subtitleFor(entry),
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: tokens.caption.copyWith(
                                      fontSize: 11.5,
                                      color: tokens.textMuted,
                                    ),
                                  ),
                                ],
                              ),
                            ),
                          ],
                        ),
                      );
                    },
                  ),
          ),
        ],
      ),
    );
  }

  Widget _buildDualPaneCard(BuildContext context, CommanderPane pane, StudioTokens tokens) {
    final active = pane == c.activePane;
    final isLeft = pane != c.mpc;

    return DragTarget<DragPayload>(
      onWillAcceptWithDetails: (details) =>
          !c.transferring && pane.dir != null && details.data.source != pane,
      onAcceptWithDetails: (details) {
        final dir = pane.dir;
        if (dir != null) unawaited(c.handleDrop(details.data, pane, dir));
      },
      builder: (context, candidateData, _) {
        final hovering = candidateData.isNotEmpty;
        return Listener(
          onPointerDown: (_) {
            if (c.activePane != pane) c.setMpcActive(pane == c.mpc);
          },
          child: Container(
            decoration: BoxDecoration(
              color: hovering ? tokens.accent.withValues(alpha: 0.06) : tokens.surface1,
              borderRadius: BorderRadius.circular(tokens.radiusMd),
              border: Border.all(
                color: hovering
                    ? tokens.success
                    : (active ? tokens.accent.withValues(alpha: 0.55) : tokens.borderSubtle),
                width: hovering ? 1.5 : 1,
              ),
            ),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                _buildDualPaneMiniHeader(context, pane, tokens, active: active, isLeft: isLeft),
                _buildBreadcrumbStrip(pane, tokens),
                Divider(height: 1, color: tokens.borderSubtle),
                Expanded(child: _buildEntries(context, pane, tokens, dual: true)),
              ],
            ),
          ),
        );
      },
    );
  }

  Widget _buildDualPaneMiniHeader(
    BuildContext context,
    CommanderPane pane,
    StudioTokens tokens, {
    required bool active,
    required bool isLeft,
  }) {
    return Container(
      height: 28,
      padding: const EdgeInsets.symmetric(horizontal: 8),
      decoration: BoxDecoration(
        color: tokens.surface2.withValues(alpha: 0.55),
        borderRadius: BorderRadius.vertical(top: Radius.circular(tokens.radiusMd)),
      ),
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
            pane.isMpc ? Icons.storage_outlined : Icons.smartphone_outlined,
            size: 14,
            color: active ? tokens.accent : tokens.textSecondary,
          ),
          const SizedBox(width: 4),
          Expanded(
            child: InkWell(
              onTap: c.transferring
                  ? null
                  : () => unawaited(_showDriveOrFolderSheet(context, pane)),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Flexible(
                    child: Text(
                      '${pane.isMpc ? 'MPC' : 'Phone'} · ${_currentDriveLabel(pane)}',
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                      style: tokens.caption.copyWith(
                        fontWeight: FontWeight.w600,
                        color: active ? tokens.accent : tokens.textPrimary,
                      ),
                    ),
                  ),
                  Icon(Icons.arrow_drop_down, size: 15, color: tokens.textSecondary),
                ],
              ),
            ),
          ),
          if (isLeft)
            InkWell(
              borderRadius: BorderRadius.circular(tokens.radiusPill),
              onTap: c.transferring ? null : c.toggleLeftPaneSource,
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                child: Text(
                  c.leftIsLocal ? 'MPC' : 'Phone',
                  style: tokens.caption.copyWith(
                    fontSize: 10.5,
                    color: tokens.accent,
                    fontWeight: FontWeight.w600,
                  ),
                ),
              ),
            )
          else if (widget.embedded) ...[
            IconButton(
              tooltip: 'Search in folder & subfolders',
              visualDensity: VisualDensity.compact,
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints(minWidth: 26, minHeight: 26),
              onPressed: c.transferring ? null : widget.onShowSearchPopup,
              icon: const Icon(Icons.search, size: 17),
            ),
            IconButton(
              tooltip: 'Refresh',
              visualDensity: VisualDensity.compact,
              padding: EdgeInsets.zero,
              constraints: const BoxConstraints(minWidth: 26, minHeight: 26),
              onPressed: c.transferring
                  ? null
                  : () {
                      unawaited(c.refresh(c.mpc));
                      unawaited(c.refresh(c.leftPane));
                    },
              icon: const Icon(Icons.refresh, size: 17),
            ),
            SizedBox(
              width: 26,
              height: 26,
              child: _buildOverflowMenu(c.activePane, tokens, dual: true),
            ),
          ],
        ],
      ),
    );
  }

  // -- Ultra-thin Breadcrumb Strip (~24px) -----------------------------------

  Widget _buildBreadcrumbStrip(CommanderPane pane, StudioTokens tokens) {
    final visible = c.visible(pane);
    final selCount = pane.selected.length;
    final countText = pane.loading
        ? ''
        : selCount > 0
        ? '$selCount sel'
        : '${visible.length} ${visible.length == 1 ? 'item' : 'items'}';

    return Container(
      height: 24,
      color: tokens.surface1,
      padding: const EdgeInsets.symmetric(horizontal: 2),
      child: Row(
        children: [
          IconButton(
            tooltip: 'Up one folder',
            padding: EdgeInsets.zero,
            constraints: const BoxConstraints(minWidth: 24, minHeight: 24),
            onPressed: c.canGoUp(pane) && !c.transferring ? () => c.goUp(pane) : null,
            icon: const Icon(Icons.arrow_upward, size: 14),
          ),
          Expanded(child: _buildBreadcrumbs(pane, tokens)),
          if (pane.activeSearchLabel != null)
            Padding(
              padding: const EdgeInsets.only(left: 4),
              child: InkWell(
                borderRadius: BorderRadius.circular(tokens.radiusPill),
                onTap: pane.dir == null ? null : () => unawaited(c.openDir(pane, pane.dir!)),
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                  decoration: BoxDecoration(
                    color: tokens.accent.withValues(alpha: 0.14),
                    borderRadius: BorderRadius.circular(tokens.radiusPill),
                  ),
                  child: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      const Icon(Icons.close, size: 12),
                      const SizedBox(width: 2),
                      Text(
                        pane.activeSearchLabel!,
                        style: tokens.caption.copyWith(fontSize: 10.5, color: tokens.accent),
                      ),
                    ],
                  ),
                ),
              ),
            ),
          if (countText.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(left: 6, right: 6),
              child: Text(
                countText,
                style: tokens.caption.copyWith(
                  fontSize: 11,
                  fontFeatures: const [FontFeature.tabularFigures()],
                  color: selCount > 0 ? tokens.accent : tokens.textMuted,
                  fontWeight: selCount > 0 ? FontWeight.w600 : FontWeight.w400,
                ),
              ),
            ),
        ],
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
      final rootLabel = c.drives.where((d) => d.path == root).firstOrNull?.label ?? root;
      final rel = dir == root
          ? ''
          : (dir.startsWith('$root/') ? dir.substring(root.length + 1) : dir);
      final parts = rel.isEmpty ? const <String>[] : rel.split('/');
      crumbs.add((label: rootLabel, path: root));
      for (var i = 0; i < parts.length; i++) {
        crumbs.add((label: parts[i], path: p.posix.joinAll([root, ...parts.take(i + 1)])));
      }
    } else {
      final root = pane.root;
      if (root != null && (dir == root || dir.startsWith('$root/'))) {
        final rootLabel = c.quickFolders.where((f) => f.path == root).firstOrNull?.label ??
            p.basename(root);
        final rel = dir == root ? '' : dir.substring(root.length + 1);
        final parts = rel.isEmpty ? const <String>[] : p.split(rel);
        crumbs.add((label: rootLabel.isEmpty ? 'Phone' : rootLabel, path: root));
        for (var i = 0; i < parts.length; i++) {
          crumbs.add((label: parts[i], path: p.joinAll([root, ...parts.take(i + 1)])));
        }
      } else {
        final parts = p.split(dir);
        for (var i = 0; i < parts.length; i++) {
          crumbs.add((label: parts[i], path: p.joinAll(parts.take(i + 1))));
        }
      }
    }

    return SingleChildScrollView(
      scrollDirection: Axis.horizontal,
      reverse: true,
      child: Row(
        children: [
          for (var i = 0; i < crumbs.length; i++) ...[
            if (i > 0) Icon(Icons.chevron_right, size: 14, color: tokens.textMuted),
            InkWell(
              borderRadius: BorderRadius.circular(4),
              onTap: i == crumbs.length - 1 || c.transferring
                  ? null
                  : () => unawaited(c.openDir(pane, crumbs[i].path)),
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 3),
                child: Text(
                  crumbs[i].label,
                  style: (i == crumbs.length - 1 ? tokens.bodyStrong : tokens.caption).copyWith(
                    fontSize: 12,
                  ),
                ),
              ),
            ),
          ],
        ],
      ),
    );
  }

  // -- File list (2-line adaptive rows & optional compact table) -------------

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
                onPressed: () => unawaited(c.refresh(pane)),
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
    final visible = c.visible(pane);
    final showParentRow = c.canGoUp(pane) && pane.activeSearchLabel == null;
    if (visible.isEmpty && !showParentRow) {
      return Center(
        child: Text(
          pane.entries.isEmpty ? 'This folder is empty.' : 'No matching items.',
          style: tokens.caption,
        ),
      );
    }

    final selecting = _inSelectionMode(pane);
    final totalCount = visible.length + (showParentRow ? 1 : 0);

    return ListView.separated(
      padding: EdgeInsets.only(bottom: selecting ? 8 : 68),
      itemCount: totalCount,
      separatorBuilder: (_, _) => Divider(
        height: 1,
        indent: selecting ? 52 : 44,
        color: tokens.borderSubtle.withValues(alpha: 0.6),
      ),
      itemBuilder: (context, rawIndex) {
        if (showParentRow && rawIndex == 0) {
          return _buildParentRow(pane, tokens, dual: dual);
        }
        final i = showParentRow ? rawIndex - 1 : rawIndex;
        final entry = visible[i];
        final checked = pane.selected.contains(entry.remotePath);
        final audio = !entry.isDirectory && isMpcAudioFile(entry.name);
        final previewing = c.preview != null &&
            c.preview!.sourcePath == entry.remotePath &&
            c.preview!.fromMpc == pane.isMpc;

        Widget buildRow(bool dropHover) {
          final bg = dropHover
              ? tokens.success.withValues(alpha: 0.16)
              : checked
              ? tokens.accent.withValues(alpha: 0.12)
              : Colors.transparent;

          if (c.viewMode == CommanderViewMode.commander) {
            return _buildCompactTableRow(
              context,
              pane: pane,
              visible: visible,
              index: i,
              entry: entry,
              checked: checked,
              selecting: selecting,
              audio: audio,
              previewing: previewing,
              bg: bg,
              tokens: tokens,
              dual: dual,
            );
          }

          return _buildAdaptiveRow(
            context,
            pane: pane,
            visible: visible,
            index: i,
            entry: entry,
            checked: checked,
            selecting: selecting,
            audio: audio,
            previewing: previewing,
            bg: bg,
            tokens: tokens,
            dual: dual,
          );
        }

        if (!dual || !entry.isDirectory) return buildRow(false);
        return DragTarget<DragPayload>(
          onWillAcceptWithDetails: (details) =>
              !c.transferring && !details.data.entries.any((e) => e.remotePath == entry.remotePath),
          onAcceptWithDetails: (details) =>
              unawaited(c.handleDrop(details.data, pane, entry.remotePath)),
          builder: (_, candidateData, _) => buildRow(candidateData.isNotEmpty),
        );
      },
    );
  }

  Widget _buildParentRow(CommanderPane pane, StudioTokens tokens, {required bool dual}) {
    final parentDir = pane.dir == null
        ? null
        : (pane.isMpc ? p.posix.dirname(pane.dir!) : p.dirname(pane.dir!));
    Widget row(bool dropHover) => InkWell(
      onTap: c.transferring ? null : () => c.goUp(pane),
      child: Container(
        color: dropHover ? tokens.success.withValues(alpha: 0.16) : Colors.transparent,
        padding: const EdgeInsets.fromLTRB(8, 6, 8, 6),
        child: Row(
          children: [
            SizedBox(
              width: 28,
              height: 28,
              child: Center(
                child: Icon(Icons.drive_folder_upload_outlined, size: 20, color: tokens.accent),
              ),
            ),
            const SizedBox(width: 6),
            Expanded(
              child: Text(
                '..',
                style: tokens.bodyStrong.copyWith(fontSize: 14, color: tokens.textPrimary),
              ),
            ),
            Text('Up', style: tokens.caption.copyWith(color: tokens.textMuted)),
          ],
        ),
      ),
    );
    if (!dual || parentDir == null) return row(false);
    return DragTarget<DragPayload>(
      onWillAcceptWithDetails: (_) => !c.transferring,
      onAcceptWithDetails: (details) => unawaited(c.handleDrop(details.data, pane, parentDir)),
      builder: (_, candidateData, _) => row(candidateData.isNotEmpty),
    );
  }

  String _subtitleFor(MpcFileEntry entry) {
    final date = c.formatShortDate(entry.modifiedEpochSec);
    if (entry.isDirectory) {
      return date.isEmpty ? 'Folder' : 'Folder · $date';
    }
    final ext = p.extension(entry.name).replaceFirst('.', '').toUpperCase();
    final parts = <String>[
      if (ext.isNotEmpty) ext,
      formatBytes(entry.sizeBytes),
      if (date.isNotEmpty) date,
    ];
    return parts.join(' · ');
  }

  Widget _buildAdaptiveRow(
    BuildContext context, {
    required CommanderPane pane,
    required List<MpcFileEntry> visible,
    required int index,
    required MpcFileEntry entry,
    required bool checked,
    required bool selecting,
    required bool audio,
    required bool previewing,
    required Color bg,
    required StudioTokens tokens,
    required bool dual,
  }) {
    final leadingIcon = audio
        ? InkWell(
            borderRadius: BorderRadius.circular(18),
            onTap: () => unawaited(c.previewEntry(entry, fromMpc: pane.isMpc)),
            child: SizedBox(
              width: 34,
              height: 34,
              child: Icon(
                previewing && c.audio.playing
                    ? Icons.pause_circle_filled
                    : Icons.play_circle_outline,
                size: 24,
                color: previewing ? tokens.accent : tokens.textSecondary,
              ),
            ),
          )
        : SizedBox(
            width: 28,
            height: 28,
            child: Center(
              child: _maybeDraggableIcon(
                pane,
                entry,
                tokens,
                dual: dual,
                size: 20,
              ),
            ),
          );

    return InkWell(
      onTap: c.transferring
          ? null
          : () {
              if (selecting) {
                c.toggleSelection(pane, visible, index, !checked);
                if (pane.selected.isEmpty && _selectionMode) {
                  setState(() => _selectionMode = false);
                }
              } else if (entry.isDirectory) {
                unawaited(c.openDir(pane, entry.remotePath));
              } else if (audio) {
                unawaited(c.previewEntry(entry, fromMpc: pane.isMpc));
              } else {
                unawaited(_showRowActionsSheet(context, pane, entry, dual: dual));
              }
            },
      onLongPress: c.transferring
          ? null
          : () => _enterSelectionMode(pane, selectPath: entry.remotePath),
      child: Container(
        color: bg,
        padding: const EdgeInsets.fromLTRB(8, 5, 2, 5),
        child: Row(
          children: [
            if (selecting)
              SizedBox(
                width: 28,
                height: 28,
                child: Checkbox(
                  value: checked,
                  visualDensity: VisualDensity.compact,
                  onChanged: c.transferring
                      ? null
                      : (v) {
                          c.toggleSelection(pane, visible, index, v ?? false);
                          if (pane.selected.isEmpty && _selectionMode) {
                            setState(() => _selectionMode = false);
                          }
                        },
                ),
              )
            else
              leadingIcon,
            const SizedBox(width: 6),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                mainAxisSize: MainAxisSize.min,
                children: [
                  Text(
                    entry.name,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: (entry.isDirectory ? tokens.bodyStrong : tokens.body).copyWith(
                      fontSize: 13.5,
                    ),
                  ),
                  const SizedBox(height: 1),
                  Text(
                    _subtitleFor(entry),
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: tokens.caption.copyWith(
                      fontSize: 11,
                      fontFeatures: const [FontFeature.tabularFigures()],
                    ),
                  ),
                ],
              ),
            ),
            if (!selecting)
              IconButton(
                tooltip: 'Actions',
                visualDensity: VisualDensity.compact,
                padding: EdgeInsets.zero,
                constraints: const BoxConstraints(minWidth: 34, minHeight: 34),
                onPressed: c.transferring
                    ? null
                    : () => unawaited(_showRowActionsSheet(context, pane, entry, dual: dual)),
                icon: Icon(Icons.more_vert, size: 18, color: tokens.textSecondary),
              ),
          ],
        ),
      ),
    );
  }

  Widget _buildCompactTableRow(
    BuildContext context, {
    required CommanderPane pane,
    required List<MpcFileEntry> visible,
    required int index,
    required MpcFileEntry entry,
    required bool checked,
    required bool selecting,
    required bool audio,
    required bool previewing,
    required Color bg,
    required StudioTokens tokens,
    required bool dual,
  }) {
    return InkWell(
      onTap: c.transferring
          ? null
          : () {
              if (selecting) {
                c.toggleSelection(pane, visible, index, !checked);
                if (pane.selected.isEmpty && _selectionMode) {
                  setState(() => _selectionMode = false);
                }
              } else if (entry.isDirectory) {
                unawaited(c.openDir(pane, entry.remotePath));
              } else if (audio) {
                unawaited(c.previewEntry(entry, fromMpc: pane.isMpc));
              } else {
                unawaited(_showRowActionsSheet(context, pane, entry, dual: dual));
              }
            },
      onLongPress: c.transferring
          ? null
          : () => _enterSelectionMode(pane, selectPath: entry.remotePath),
      child: Container(
        color: bg,
        padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 6),
        child: Row(
          children: [
            if (selecting) ...[
              SizedBox(
                width: 28,
                height: 24,
                child: Checkbox(
                  value: checked,
                  visualDensity: VisualDensity.compact,
                  onChanged: c.transferring
                      ? null
                      : (v) {
                          c.toggleSelection(pane, visible, index, v ?? false);
                          if (pane.selected.isEmpty && _selectionMode) {
                            setState(() => _selectionMode = false);
                          }
                        },
                ),
              ),
              const SizedBox(width: 4),
            ],
            _maybeDraggableIcon(pane, entry, tokens, dual: dual, size: 17),
            const SizedBox(width: 6),
            Expanded(
              child: Text(
                entry.name,
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: (entry.isDirectory ? tokens.bodyStrong : tokens.body).copyWith(fontSize: 13),
              ),
            ),
            const SizedBox(width: 6),
            Text(
              entry.isDirectory ? '<DIR>' : formatBytes(entry.sizeBytes),
              style: tokens.caption.copyWith(
                fontSize: 11,
                fontFeatures: const [FontFeature.tabularFigures()],
                color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
              ),
            ),
            if (!selecting) ...[
              if (audio)
                InkWell(
                  borderRadius: BorderRadius.circular(14),
                  onTap: () => unawaited(c.previewEntry(entry, fromMpc: pane.isMpc)),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 4),
                    child: Icon(
                      previewing && c.audio.playing
                          ? Icons.pause_circle_outline
                          : Icons.play_circle_outline,
                      size: 18,
                      color: previewing ? tokens.accent : tokens.textSecondary,
                    ),
                  ),
                ),
              InkWell(
                borderRadius: BorderRadius.circular(14),
                onTap: c.transferring
                    ? null
                    : () => unawaited(_showRowActionsSheet(context, pane, entry, dual: dual)),
                child: Padding(
                  padding: const EdgeInsets.only(left: 2),
                  child: Icon(Icons.more_vert, size: 17, color: tokens.textSecondary),
                ),
              ),
            ],
          ],
        ),
      ),
    );
  }

  Widget _maybeDraggableIcon(
    CommanderPane pane,
    MpcFileEntry entry,
    StudioTokens tokens, {
    required bool dual,
    required double size,
  }) {
    final icon = Icon(
      entry.isDirectory ? Icons.folder : commanderFileIcon(entry.name),
      color: entry.isDirectory ? tokens.accent : tokens.textSecondary,
      size: size,
    );
    if (!dual || c.transferring) return icon;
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
            border: Border.all(color: c.dragMoves ? tokens.warning : tokens.accent),
            boxShadow: const [BoxShadow(blurRadius: 10, color: Colors.black38)],
          ),
          child: Text(
            '${c.dragMoves ? 'Move' : 'Copy'}: $label',
            style: tokens.bodyStrong.copyWith(fontSize: 12.5),
          ),
        ),
      ),
      child: icon,
    );
  }

  // -- Contextual Bottom Action Bar (Selection Mode only) --------------------

  Widget _buildSelectionActionBar(
    CommanderPane pane,
    StudioTokens tokens, {
    required bool dual,
  }) {
    final selected = pane.selectedEntries;
    final hasSel = selected.isNotEmpty;

    Widget actionBtn(
      IconData icon,
      String label,
      VoidCallback? onTap, {
      bool danger = false,
    }) {
      final enabled = onTap != null && !c.transferring;
      final color = !enabled
          ? tokens.textMuted
          : (danger ? tokens.danger : tokens.textPrimary);
      return InkWell(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        onTap: enabled ? onTap : null,
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(icon, size: 19, color: danger && enabled ? tokens.danger : (enabled ? tokens.accent : tokens.textMuted)),
              const SizedBox(height: 2),
              Text(label, style: tokens.caption.copyWith(fontSize: 10.5, color: color)),
            ],
          ),
        ),
      );
    }

    return Container(
      decoration: BoxDecoration(
        color: tokens.surface2,
        border: Border(top: BorderSide(color: tokens.borderSubtle)),
      ),
      padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 2),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          children: [
            if (pane.isMpc) ...[
              if (selected.any(isWavEntry))
                actionBtn(
                  Icons.tune,
                  'Process',
                  () => unawaited(c.processWavEntries(pane, selected)),
                ),
              actionBtn(
                Icons.download_outlined,
                'Save',
                hasSel
                    ? () => unawaited(c.downloadSelected(only: selected, isDual: dual))
                    : null,
              ),
              actionBtn(
                Icons.drive_file_move_outlined,
                'Move',
                hasSel
                    ? () => unawaited(c.moveOrCopyWithPicker(pane, selected, move: true))
                    : null,
              ),
              actionBtn(
                Icons.content_copy_outlined,
                'Copy',
                hasSel
                    ? () => unawaited(c.moveOrCopyWithPicker(pane, selected, move: false))
                    : null,
              ),
              if (selected.length == 1)
                actionBtn(
                  Icons.drive_file_rename_outline,
                  'Rename',
                  () => unawaited(c.renameEntry(pane, selected.first)),
                ),
              actionBtn(
                Icons.ios_share,
                'Share',
                hasSel
                    ? () => unawaited(c.downloadSelected(only: selected, shareOnly: true))
                    : null,
              ),
            ] else ...[
              actionBtn(
                Icons.upload_outlined,
                'Upload',
                hasSel ? () => unawaited(c.uploadFromLocalPane()) : null,
              ),
              if (selected.length == 1)
                actionBtn(
                  Icons.drive_file_rename_outline,
                  'Rename',
                  () => unawaited(c.renameEntry(pane, selected.first)),
                ),
            ],
            actionBtn(
              Icons.delete_outline,
              'Delete',
              hasSel ? () => unawaited(c.deleteEntries(pane, selected)) : null,
              danger: true,
            ),
            actionBtn(
              Icons.close,
              'Clear',
              () => _exitSelectionMode(pane),
            ),
          ],
        ),
      ),
    );
  }

  // -- Bottom Sheets ---------------------------------------------------------

  Future<void> _showDriveOrFolderSheet(BuildContext context, CommanderPane pane) async {
    final tokens = context.studio;
    await showModalBottomSheet<void>(
      context: context,
      showDragHandle: true,
      builder: (sheetCtx) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            if (pane.isMpc) ...[
              Padding(
                padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceLg, tokens.spaceXs),
                child: Row(
                  children: [
                    if (c.mode != MpcTransportMode.unknown)
                      Container(
                        width: 7,
                        height: 7,
                        margin: const EdgeInsets.only(right: 8),
                        decoration: BoxDecoration(color: tokens.success, shape: BoxShape.circle),
                      ),
                    Text('MPC Drives', style: tokens.title),
                  ],
                ),
              ),
              if (c.drives.isEmpty)
                ListTile(
                  leading: const Icon(Icons.storage_outlined),
                  title: Text(
                    c.loadingDrives ? 'Loading drives…' : 'No mounted drives found',
                    style: tokens.body,
                  ),
                )
              else
                for (final drive in c.drives)
                  ListTile(
                    leading: Icon(
                      Icons.storage_outlined,
                      color: pane.root == drive.path ? tokens.accent : tokens.textSecondary,
                    ),
                    title: Text(drive.label, style: tokens.bodyStrong),
                    subtitle: drive.freeBytes == null
                        ? null
                        : Text('${formatBytes(drive.freeBytes!)} free', style: tokens.caption),
                    trailing: pane.root == drive.path
                        ? Icon(Icons.check, color: tokens.accent)
                        : null,
                    onTap: () {
                      Navigator.pop(sheetCtx);
                      unawaited(c.openDir(pane, drive.path, root: drive.path));
                    },
                  ),
              const Divider(height: 1),
              ListTile(
                leading: const Icon(Icons.folder_special_outlined),
                title: const Text('User Projects folder'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.openProjectRoot());
                },
              ),
              ListTile(
                leading: const Icon(Icons.refresh),
                title: const Text('Rescan MPC drives'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.loadDrives());
                },
              ),
            ] else ...[
              Padding(
                padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceLg, tokens.spaceXs),
                child: Text('Phone Folders', style: tokens.title),
              ),
              for (final folder in c.quickFolders)
                ListTile(
                  leading: Icon(
                    Icons.folder_outlined,
                    color: pane.dir == folder.path ? tokens.accent : tokens.textSecondary,
                  ),
                  title: Text(folder.label, style: tokens.bodyStrong),
                  trailing: pane.dir == folder.path
                      ? Icon(Icons.check, color: tokens.accent)
                      : null,
                  onTap: () {
                    Navigator.pop(sheetCtx);
                    unawaited(c.openDir(c.local, folder.path, root: folder.path));
                  },
                ),
              const Divider(height: 1),
              ListTile(
                leading: const Icon(Icons.file_open_outlined),
                title: const Text('Pick files…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.pickLocalFilesToPhonePane());
                },
              ),
            ],
          ],
        ),
      ),
    );
  }

  Future<void> _showAddSheet(BuildContext context, CommanderPane pane) async {
    await showModalBottomSheet<void>(
      context: context,
      showDragHandle: true,
      builder: (sheetCtx) => SafeArea(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (pane.isMpc)
              ListTile(
                leading: const Icon(Icons.upload_file_outlined),
                title: const Text('Upload files…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.uploadWithPicker(folder: false, targetDir: pane.dir));
                },
              )
            else
              ListTile(
                leading: const Icon(Icons.file_open_outlined),
                title: const Text('Pick files…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.pickLocalFilesToPhonePane());
                },
              ),
            ListTile(
              leading: const Icon(Icons.create_new_folder_outlined),
              title: const Text('New folder'),
              onTap: () {
                Navigator.pop(sheetCtx);
                unawaited(c.newFolder(pane));
              },
            ),
          ],
        ),
      ),
    );
  }

  Future<void> _showRowActionsSheet(
    BuildContext context,
    CommanderPane pane,
    MpcFileEntry entry, {
    required bool dual,
  }) async {
    final tokens = context.studio;
    final audio = !entry.isDirectory && isMpcAudioFile(entry.name);
    await showModalBottomSheet<void>(
      context: context,
      showDragHandle: true,
      builder: (sheetCtx) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            Padding(
              padding: EdgeInsets.fromLTRB(tokens.spaceLg, 0, tokens.spaceLg, tokens.spaceXs),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    entry.name,
                    maxLines: 2,
                    overflow: TextOverflow.ellipsis,
                    style: tokens.title,
                  ),
                  Text(_subtitleFor(entry), style: tokens.caption),
                ],
              ),
            ),
            const Divider(height: 1),
            if (audio) ...[
              ListTile(
                leading: const Icon(Icons.play_arrow_outlined),
                title: const Text('Preview'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.previewEntry(entry, fromMpc: pane.isMpc));
                },
              ),
              ListTile(
                leading: Icon(Icons.graphic_eq, color: tokens.accent),
                title: Text(
                  'Separate Stems',
                  style: tokens.bodyStrong.copyWith(color: tokens.accent),
                ),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.separateStemsEntry(pane, entry));
                },
              ),
            ],
            if (pane.isMpc) ...[
              if (isWavEntry(entry))
                ListTile(
                  leading: Icon(Icons.tune, color: tokens.accent),
                  title: Text(
                    'Process Sample',
                    style: tokens.bodyStrong.copyWith(color: tokens.accent),
                  ),
                  onTap: () {
                    Navigator.pop(sheetCtx);
                    unawaited(c.processWavEntries(pane, [entry]));
                  },
                ),
              ListTile(
                leading: const Icon(Icons.download_outlined),
                title: Text(dual ? 'Download to Phone' : 'Save to Files…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.downloadSelected(only: [entry], isDual: dual));
                },
              ),
              ListTile(
                leading: const Icon(Icons.ios_share),
                title: const Text('Share…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.downloadSelected(only: [entry], shareOnly: true));
                },
              ),
              ListTile(
                leading: const Icon(Icons.content_copy_outlined),
                title: const Text('Copy to…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.moveOrCopyWithPicker(pane, [entry], move: false));
                },
              ),
              ListTile(
                leading: const Icon(Icons.drive_file_move_outlined),
                title: const Text('Move to…'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.moveOrCopyWithPicker(pane, [entry], move: true));
                },
              ),
            ] else
              ListTile(
                leading: const Icon(Icons.upload_outlined),
                title: const Text('Upload to MPC'),
                onTap: () {
                  Navigator.pop(sheetCtx);
                  unawaited(c.uploadPaths([entry.remotePath]));
                },
              ),
            ListTile(
              leading: const Icon(Icons.drive_file_rename_outline),
              title: const Text('Rename'),
              onTap: () {
                Navigator.pop(sheetCtx);
                unawaited(c.renameEntry(pane, entry));
              },
            ),
            ListTile(
              leading: Icon(Icons.delete_outline, color: tokens.danger),
              title: Text('Delete', style: TextStyle(color: tokens.danger)),
              onTap: () {
                Navigator.pop(sheetCtx);
                unawaited(c.deleteEntries(pane, [entry]));
              },
            ),
          ],
        ),
      ),
    );
  }
}

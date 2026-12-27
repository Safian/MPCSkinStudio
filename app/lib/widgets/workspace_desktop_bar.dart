// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../state/document_providers.dart';
import '../state/workspace_layout_cubit.dart';
import '../studio_theme.dart';
import 'workspace_dialogs.dart';
import 'workspace_history_button.dart';
import 'workspace_mpc_badge.dart';

class WorkspaceDesktopBar extends ConsumerWidget {
  const WorkspaceDesktopBar({
    super.key,
    required this.tablet,
    required this.compactActions,
    required this.onCloseEditor,
    required this.onSave,
    required this.onPlay,
    required this.onToggleFullscreen,
    required this.onExport,
    required this.onReport,
    required this.syncControls,
    required this.menu,
  });

  final bool tablet;
  final bool compactActions;
  final VoidCallback onCloseEditor;
  final VoidCallback onSave;
  final VoidCallback onPlay;
  final VoidCallback onToggleFullscreen;
  final VoidCallback onExport;
  final VoidCallback onReport;
  final Widget syncControls;
  final Widget menu;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final doc = ref.read(documentProvider);
    final activeProject = ref.watch(documentActiveProjectProvider);
    final busy = ref.watch(documentBusyProvider);
    final status = ref.watch(documentStatusProvider);
    final projection = ref.watch(documentProjectionProvider);
    final source = ref.watch(documentSourceProvider);
    final generic = ref.watch(documentProvider.select((d) => d.generic));
    final layoutCubit = context.read<WorkspaceLayoutCubit>();
    final layout = context
        .select<WorkspaceLayoutCubit, ({bool sidebarVisible, bool inspectorVisible, String? pane})>(
          (c) => (
            sidebarVisible: c.state.sidebarVisible,
            inspectorVisible: c.state.inspectorVisible,
            pane: c.state.pane,
          ),
        );

    final colours = Theme.of(context).colorScheme;
    Widget icon(String text, IconData shape, VoidCallback? action) => IconButton(
      tooltip: text,
      onPressed: action,
      visualDensity: VisualDensity.compact,
      constraints: const BoxConstraints(minWidth: 30, minHeight: 30),
      padding: const EdgeInsets.all(5),
      icon: Icon(shape, size: 18),
    );
    Widget tab(String id, IconData symbol) => IconButton(
      tooltip: id,
      isSelected: layout.pane == id,
      visualDensity: VisualDensity.compact,
      constraints: const BoxConstraints(minWidth: 30, minHeight: 30),
      padding: const EdgeInsets.all(5),
      onPressed: () => layoutCubit.togglePane(id),
      icon: Icon(symbol, size: 18),
    );
    Widget sep() => Container(
      width: 1,
      height: 18,
      margin: const EdgeInsets.symmetric(horizontal: 6),
      color: colours.outlineVariant,
    );

    final play = busy || projection == null ? null : onPlay;
    final export = busy || source == null ? null : onExport;

    return DecoratedBox(
      decoration: BoxDecoration(
        color: colours.surface,
        border: Border(bottom: BorderSide(color: colours.outlineVariant)),
      ),
      child: SizedBox(
        height: 46,
        child: Row(
          children: [
            const SizedBox(width: 6),
            icon('Projects', Icons.arrow_back, busy ? null : onCloseEditor),
            if (tablet)
              tab('Screens and library', Icons.view_sidebar_outlined)
            else ...[
              if (!layout.sidebarVisible)
                icon(
                  'Show navigation',
                  Icons.view_sidebar_outlined,
                  () => layoutCubit.setSidebarVisible(true),
                ),
              const SizedBox(width: 4),
              const StudioMark(),
              const SizedBox(width: 8),
              const Text(
                'MPC Skin Studio',
                style: TextStyle(fontSize: 13.5, fontWeight: FontWeight.w700),
              ),
              Padding(
                padding: const EdgeInsets.symmetric(horizontal: 8),
                child: Icon(Icons.chevron_right, size: 16, color: colours.onSurfaceVariant),
              ),
            ],
            Expanded(
              child: Text(
                activeProject?['name']?.toString() ?? 'Skin editor',
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: TextStyle(
                  fontSize: 13,
                  fontWeight: FontWeight.w600,
                  color: colours.onSurface,
                ),
              ),
            ),
            if (activeProject != null && (tablet || status.needsSave))
              icon(
                status.needsSave ? 'Retry save' : 'Saved locally',
                status.needsSave ? Icons.save_outlined : Icons.check_circle_outline,
                busy ? null : onSave,
              )
            else if (status.needsSave)
              const Tooltip(
                message: 'Unsaved changes',
                child: Padding(
                  padding: EdgeInsets.symmetric(horizontal: 6),
                  child: Icon(Icons.circle, size: 8, color: studioBlue),
                ),
              ),
            Container(
              padding: const EdgeInsets.symmetric(horizontal: 4, vertical: 2),
              decoration: BoxDecoration(
                color: colours.surfaceContainerLow,
                borderRadius: BorderRadius.circular(8),
                border: Border.all(color: colours.outlineVariant),
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  if (!generic && projection != null)
                    icon(
                      'Place element',
                      Icons.add_box_outlined,
                      () => layoutCubit.togglePlacing(tablet: tablet),
                    ),
                  icon('Undo', Icons.undo, busy || !status.canUndo ? null : doc.undo),
                  icon('Redo', Icons.redo, busy || !status.canRedo ? null : doc.redo),
                  const WorkspaceHistoryButton(),
                ],
              ),
            ),
            if (tablet) ...[
              sep(),
              tab('Properties', Icons.tune),
            ] else if (!layout.inspectorVisible) ...[
              sep(),
              icon('Show properties', Icons.tune, () => layoutCubit.setInspectorVisible(true)),
            ],
            sep(),
            syncControls,
            const SizedBox(width: 4),
            WorkspaceMpcStatusBadge(compact: tablet, phone: false),
            icon('Fullscreen', Icons.fullscreen, onToggleFullscreen),
            icon('Report a problem', Icons.bug_report_outlined, onReport),
            menu,
            const SizedBox(width: 6),
            if (compactActions) ...[
              icon('Play screen', Icons.play_arrow, play),
              icon('Export', Icons.ios_share, export),
            ] else ...[
              OutlinedButton.icon(
                onPressed: play,
                style: OutlinedButton.styleFrom(
                  minimumSize: const Size(0, 30),
                  padding: const EdgeInsets.symmetric(horizontal: 10),
                ),
                icon: const Icon(Icons.play_arrow, size: 16),
                label: const Text('Play screen', style: TextStyle(fontSize: 12.5)),
              ),
              const SizedBox(width: 6),
              FilledButton.icon(
                onPressed: export,
                style: FilledButton.styleFrom(
                  minimumSize: const Size(0, 30),
                  padding: const EdgeInsets.symmetric(horizontal: 10),
                ),
                icon: const Icon(Icons.ios_share, size: 16),
                label: const Text('Export', style: TextStyle(fontSize: 12.5)),
              ),
            ],
            const SizedBox(width: 10),
          ],
        ),
      ),
    );
  }
}

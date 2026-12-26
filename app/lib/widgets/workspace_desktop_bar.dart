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
    required this.onExport,
    required this.onReport,
    required this.menu,
  });

  final bool tablet;
  final bool compactActions;
  final VoidCallback onCloseEditor;
  final VoidCallback onSave;
  final VoidCallback onPlay;
  final VoidCallback onExport;
  final VoidCallback onReport;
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
    final layout = context.select<
      WorkspaceLayoutCubit,
      ({bool sidebarVisible, bool inspectorVisible, String? pane})
    >(
      (c) => (
        sidebarVisible: c.state.sidebarVisible,
        inspectorVisible: c.state.inspectorVisible,
        pane: c.state.pane,
      ),
    );

    Widget icon(String text, IconData shape, VoidCallback? action) =>
        IconButton(tooltip: text, onPressed: action, icon: Icon(shape, size: 21));
    Widget tab(String id, IconData symbol) => IconButton(
      tooltip: id,
      isSelected: layout.pane == id,
      onPressed: () => layoutCubit.togglePane(id),
      icon: Icon(symbol),
    );

    final play = busy || projection == null ? null : onPlay;
    final export = busy || source == null ? null : onExport;

    return Material(
      color: Theme.of(context).colorScheme.surface,
      child: SizedBox(
        height: 62,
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
              const StudioMark(),
              const SizedBox(width: 10),
              const Text(
                'MPC Skin Studio',
                style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700),
              ),
              const Padding(
                padding: EdgeInsets.symmetric(horizontal: 14),
                child: Icon(Icons.chevron_right, size: 18),
              ),
            ],
            Expanded(
              child: Text(
                activeProject?['name']?.toString() ?? 'Skin editor',
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: const TextStyle(fontWeight: FontWeight.w600),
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
                child: Icon(Icons.circle, size: 9, color: studioBlue),
              ),
            if (!generic && projection != null)
              icon(
                'Place element',
                Icons.add_box_outlined,
                () => layoutCubit.togglePlacing(tablet: tablet),
              ),
            icon('Undo', Icons.undo, busy || !status.canUndo ? null : doc.undo),
            icon('Redo', Icons.redo, busy || !status.canRedo ? null : doc.redo),
            const WorkspaceHistoryButton(),
            if (tablet)
              tab('Properties', Icons.tune)
            else if (!layout.inspectorVisible)
              icon(
                'Show properties',
                Icons.tune,
                () => layoutCubit.setInspectorVisible(true),
              ),
            WorkspaceMpcStatusBadge(compact: tablet, phone: false),
            icon('Report a problem', Icons.bug_report_outlined, onReport),
            menu,
            const SizedBox(width: 8),
            if (compactActions) ...[
              icon('Play screen', Icons.play_arrow, play),
              icon('Export', Icons.ios_share, export),
            ] else ...[
              OutlinedButton.icon(
                onPressed: play,
                icon: const Icon(Icons.play_arrow, size: 18),
                label: const Text('Play screen'),
              ),
              const SizedBox(width: 10),
              FilledButton.icon(
                onPressed: export,
                icon: const Icon(Icons.ios_share, size: 18),
                label: const Text('Export'),
              ),
            ],
            const SizedBox(width: 14),
          ],
        ),
      ),
    );
  }
}

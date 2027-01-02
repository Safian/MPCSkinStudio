// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../features/skin_studio/studio_parts.dart';
import '../state/document_providers.dart';
import '../state/workspace_layout_cubit.dart';

import 'workspace_history_button.dart';
import 'workspace_mpc_badge.dart';

/// The classic editor's one bar: back, name, the three ways of working, undo and redo, Versions and Export.
class WorkspaceDesktopBar extends ConsumerWidget {
  const WorkspaceDesktopBar({
    super.key,
    required this.tablet,
    required this.compactActions,
    required this.onCloseEditor,
    required this.onSave,
    required this.onPoint,
    required this.onAdjust,
    required this.onPlay,
    required this.onExport,
    required this.syncControls,
    required this.menu,
  });

  final bool tablet;
  final bool compactActions;
  final VoidCallback onCloseEditor;
  final VoidCallback onSave;

  /// Opens the assistant, which works on what is selected.
  final VoidCallback onPoint;
  final VoidCallback onAdjust;
  final VoidCallback onPlay;
  final VoidCallback onExport;
  final Widget syncControls;

  /// The short overflow, or on macOS the holder of the menu bar entries.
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
        .select<
          WorkspaceLayoutCubit,
          ({bool sidebarVisible, bool inspectorVisible, String? pane, bool asking})
        >(
          (c) => (
            sidebarVisible: c.state.sidebarVisible,
            inspectorVisible: c.state.inspectorVisible,
            pane: c.state.pane,
            asking: c.state.agentDock != AgentDock.hidden,
          ),
        );

    final colours = Theme.of(context).colorScheme;
    final width = MediaQuery.sizeOf(context).width;
    // Below this the three modes are icons and everything sits closer together.
    final small = width < 1000;
    Widget icon(String text, IconData shape, VoidCallback? action, {bool selected = false}) =>
        StudioIconButton(
          tooltip: text,
          icon: shape,
          onPressed: action,
          selected: selected,
          small: small,
        );
    Widget tab(String id, IconData symbol) =>
        icon(id, symbol, () => layoutCubit.togglePane(id), selected: layout.pane == id);
    Widget mode(
      String text,
      String label,
      IconData shape,
      VoidCallback? action, {
      bool selected = false,
    }) {
      if (small) return icon(text, shape, action, selected: selected);
      return selected
          ? FilledButton(onPressed: action, child: Text(label))
          : OutlinedButton(onPressed: action, child: Text(label));
    }

    final play = busy || projection == null ? null : onPlay;
    final export = busy || source == null ? null : onExport;
    final actions = <Widget>[
      if (activeProject != null && (tablet || status.needsSave))
        icon(
          status.needsSave ? 'Retry save' : 'Saved locally',
          status.needsSave ? Icons.save_outlined : Icons.check_circle_outline,
          busy ? null : onSave,
        )
      else if (status.needsSave)
        Tooltip(
          message: 'Unsaved changes',
          child: Icon(Icons.circle, size: 8, color: colours.primary),
        ),
      if (tablet)
        tab('Screens and library', Icons.view_sidebar_outlined)
      else if (!layout.sidebarVisible)
        icon(
          'Show navigation',
          Icons.view_sidebar_outlined,
          () => layoutCubit.setSidebarVisible(true),
        ),
      if (tablet)
        tab('Properties', Icons.tune)
      else if (!layout.inspectorVisible)
        icon('Show properties', Icons.tune, () => layoutCubit.setInspectorVisible(true)),
      if (!generic && projection != null)
        icon(
          'Place element',
          Icons.add_box_outlined,
          () => layoutCubit.togglePlacing(tablet: tablet),
        ),
      icon('Undo', Icons.undo, busy || !status.canUndo ? null : doc.undo),
      icon('Redo', Icons.redo, busy || !status.canRedo ? null : doc.redo),
      WorkspaceHistoryButton(compact: tablet),
      syncControls,
      WorkspaceMpcStatusBadge(compact: tablet, phone: false),
      menu,
      if (compactActions)
        icon('Export', Icons.ios_share, export)
      else
        FilledButton(onPressed: export, child: const Text('Export')),
    ];

    return StudioTopBar(
      title: activeProject?['name']?.toString() ?? 'Skin editor',
      onBack: busy ? null : onCloseEditor,
      center: [
        mode(
          'Point and comment',
          tablet ? 'Point' : 'Point and comment',
          Icons.mode_comment_outlined,
          onPoint,
          selected: layout.asking,
        ),
        mode('Adjust', 'Adjust', Icons.open_with, onAdjust, selected: !layout.asking),
        mode('Play', 'Play', Icons.play_arrow, play),
      ],
      actions: [
        Row(mainAxisSize: MainAxisSize.min, spacing: small ? 0 : 6, children: actions),
      ],
    );
  }
}

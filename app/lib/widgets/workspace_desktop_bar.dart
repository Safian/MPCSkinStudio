// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../document.dart';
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
    // Text buttons need the room of a desktop window.
    final icons = MediaQuery.sizeOf(context).width < 1300;
    Widget icon(String text, IconData shape, VoidCallback? action, {bool selected = false}) =>
        IconButton(
          tooltip: text,
          onPressed: action,
          isSelected: selected,
          visualDensity: VisualDensity.compact,
          constraints: const BoxConstraints(minWidth: 30, minHeight: 30),
          padding: const EdgeInsets.all(5),
          icon: Icon(shape, size: 18),
        );
    Widget tab(String id, IconData symbol) =>
        icon(id, symbol, () => layoutCubit.togglePane(id), selected: layout.pane == id);
    Widget sep() => Container(
      width: 1,
      height: 18,
      margin: const EdgeInsets.symmetric(horizontal: 6),
      color: colours.outlineVariant,
    );
    Widget mode(String text, IconData shape, VoidCallback? action, {bool selected = false}) {
      if (icons) return icon(text, shape, action, selected: selected);
      final style = ButtonStyle(
        minimumSize: const WidgetStatePropertyAll(Size(0, 30)),
        padding: const WidgetStatePropertyAll(EdgeInsets.symmetric(horizontal: 10)),
      );
      return Padding(
        padding: const EdgeInsets.symmetric(horizontal: 2),
        child: selected
            ? FilledButton(onPressed: action, style: style, child: Text(text))
            : TextButton(onPressed: action, style: style, child: Text(text)),
      );
    }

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
            icon('Skins', Icons.arrow_back, busy ? null : onCloseEditor),
            if (tablet)
              tab('Screens and library', Icons.view_sidebar_outlined)
            else ...[
              if (!layout.sidebarVisible)
                icon(
                  'Show navigation',
                  Icons.view_sidebar_outlined,
                  () => layoutCubit.setSidebarVisible(true),
                ),
              const SizedBox(width: 8),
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
              Tooltip(
                message: 'Unsaved changes',
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 6),
                  child: Icon(Icons.circle, size: 8, color: colours.primary),
                ),
              ),
            mode(
              'Point and comment',
              Icons.mode_comment_outlined,
              onPoint,
              selected: layout.asking,
            ),
            mode('Adjust', Icons.open_with, onAdjust, selected: !layout.asking),
            mode('Play', Icons.play_arrow, play),
            sep(),
            if (!generic && projection != null)
              icon(
                'Place element',
                Icons.add_box_outlined,
                () => layoutCubit.togglePlacing(tablet: tablet),
              ),
            icon('Undo', Icons.undo, busy || !status.canUndo ? null : doc.undo),
            icon('Redo', Icons.redo, busy || !status.canRedo ? null : doc.redo),
            WorkspaceHistoryButton(compact: icons),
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
            menu,
            const SizedBox(width: 6),
            if (compactActions)
              icon('Export', Icons.ios_share, export)
            else
              FilledButton.icon(
                onPressed: export,
                style: FilledButton.styleFrom(
                  minimumSize: const Size(0, 30),
                  padding: const EdgeInsets.symmetric(horizontal: 10),
                ),
                icon: const Icon(Icons.ios_share, size: 16),
                label: const Text('Export', style: TextStyle(fontSize: 12.5)),
              ),
            const SizedBox(width: 10),
          ],
        ),
      ),
    );
  }
}

// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../ai_assistant.dart';
import '../ai_connection.dart';
import '../asset_manager.dart';
import '../diagnostic_log_dialog.dart';
import '../document.dart';
import '../generic_dashboard.dart';
import '../issue_report.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' as lan;
import '../mpc/xl_touch_route.dart';
import '../platform/platform_info.dart';
import '../platform/project_share.dart';
import '../project_export_dialog.dart';
import '../qlink_panel.dart';
import '../qlink_selection.dart';
import '../state/document_providers.dart';
import '../state/mpc_session_cubit.dart';
import '../state/workspace_layout_cubit.dart';
import '../studio_theme.dart';
import 'connections_dialog.dart';
import 'studio_settings_dialog.dart';

class WorkspaceMenu extends ConsumerWidget {
  const WorkspaceMenu({
    super.key,
    this.phone = false,
    this.export,
    required this.onOpen,
    required this.onExport,
    required this.onInspectGeneric,
    required this.onOpenSkinZip,
    required this.onWorkspaceFile,
    required this.onSave,
    required this.onConfirmArchiveOpen,
    required this.onStartXlFilterTouch,
  });

  final bool phone;
  final VoidCallback? export;
  final Future<void> Function({bool genericMode}) onOpen;
  final Future<void> Function({bool native}) onExport;
  final VoidCallback onInspectGeneric;
  final VoidCallback onOpenSkinZip;
  final void Function(String action) onWorkspaceFile;
  final VoidCallback onSave;
  final Future<bool> Function() onConfirmArchiveOpen;
  final VoidCallback onStartXlFilterTouch;

  @override
  Widget build(BuildContext context, WidgetRef ref) {
    final doc = ref.read(documentProvider);
    final busy = ref.watch(documentBusyProvider);
    final source = ref.watch(documentSourceProvider);
    final activeProject = ref.watch(documentActiveProjectProvider);
    final screen = ref.watch(documentScreenProvider);
    final projection = ref.watch(documentProjectionProvider);
    final status = ref.watch(documentStatusProvider);
    final previewMode = ref.watch(documentPreviewModeProvider);
    final docFlags = ref.watch(
      documentProvider.select(
        (d) => (
          hasPhysicalLinks: d.physicalLinks != null,
          generic: d.generic,
          isReference: d.binding.reference,
        ),
      ),
    );
    final layoutCubit = context.read<WorkspaceLayoutCubit>();
    final layout = context.select<
      WorkspaceLayoutCubit,
      ({bool sidebarVisible, bool inspectorVisible, bool problemsVisible})
    >(
      (c) => (
        sidebarVisible: c.state.sidebarVisible,
        inspectorVisible: c.state.inspectorVisible,
        problemsVisible: c.state.problemsVisible,
      ),
    );
    final session = context.watch<MpcSessionCubit>().state;

    final width = MediaQuery.sizeOf(context).width;
    final narrow = width < 1160 || MediaQuery.sizeOf(context).height < 530;
    Widget item(String title, VoidCallback? action) =>
        MenuItemButton(onPressed: action, child: Text(title));
    Widget group(String title, List<Widget> items) =>
        SubmenuButton(menuChildren: items, child: Text(title));
    Future<void> review(bool layoutAudit) async {
      if (layoutAudit) {
        await doc.auditLayout();
      } else {
        await doc.validate();
      }
      if (context.mounted) layoutCubit.setProblemsVisible(true);
    }

    return Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        MenuAnchor(
          builder: (_, controller, child) => IconButton(
            tooltip: 'Editor menu',
            onPressed: busy
                ? null
                : () => controller.isOpen ? controller.close() : controller.open(),
            icon: const Icon(Icons.more_horiz),
          ),
          menuChildren: [
            if (activeProject != null && !previewMode.live)
              item('Rand · dummy values', busy ? null : () => doc.randomizeMock()),
            if (previewMode.mock) item('Follow MPC', doc.followPlugin),
            if (phone) item('Export…', export),
            if (phone && activeProject != null && status.needsSave) item('Retry save', onSave),
            if (session.available)
              item(
                session.linked ? 'MPC network session…' : 'Connect to MPC…',
                source == null ? null : () => showMpcSession(context, doc),
              ),
            item(
              'Connections & Sync…',
              source == null || busy ? null : () => showConnectionsDialog(context, doc),
            ),
            if (lan.xlCutoffAvailable && isXlFilterScreen(doc))
              item('Control Filter 1 on XL…', busy ? null : onStartXlFilterTouch),
            if (docFlags.hasPhysicalLinks)
              item(
                'Q-Link assignments…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => QLinkEditor(doc: doc),
                ),
              ),
            if (isDesktop || (activeProject != null && !docFlags.generic && !docFlags.isReference))
              group('File', [
                if (isDesktop) ...[
                  item('Open Studio workspace…', () => onWorkspaceFile('open')),
                  item('Save workspace as…', () => onWorkspaceFile('save')),
                  item('Open skin folder…', () => onOpen()),
                  item('Open other MPC layout…', () => onOpen(genericMode: true)),
                  if (activeProject != null)
                    item('Copy to a new folder…', () => onWorkspaceFile('folder')),
                  item('Save source copy…', () => onExport()),
                  item('Save native skin folder…', () => onExport(native: true)),
                ],
                if (activeProject != null &&
                    !docFlags.generic &&
                    !docFlags.isReference &&
                    projection?['qlinks'] != null)
                  item('Save editable Studio ZIP…', () => onWorkspaceFile('backup')),
                if (supportsProjectSharing &&
                    activeProject != null &&
                    !docFlags.generic &&
                    !docFlags.isReference &&
                    projection?['qlinks'] != null)
                  item('Share editable Studio ZIP…', () => onWorkspaceFile('share')),
              ]),
            if (StudioAppearance.of(context) case final appearance?)
              item(appearance.dark ? 'Light appearance' : 'Dark appearance', appearance.onToggle),
            if (!narrow) ...[
              item(
                layout.sidebarVisible ? 'Hide navigation' : 'Show navigation',
                layoutCubit.toggleSidebar,
              ),
              item(
                layout.inspectorVisible ? 'Hide properties' : 'Show properties',
                layoutCubit.toggleInspector,
              ),
            ],
            item('Settings…', () => showStudioSettings(context)),
            item('AI settings…', () => showAiSettings(context)),
            if (isDesktop)
              item(
                'Advanced AI settings…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => AiAssistant(document: doc, advancedSettings: true),
                ),
              ),
            item('Report a problem…', () => showIssueReporter(context)),
            item('Diagnostic log…', () => showDiagnosticLog(context)),
            if (docFlags.generic) ...[
              item(
                'Images…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => AssetManager(doc: doc),
                ),
              ),
              item(
                'Dashboard…',
                () => showDialog<void>(
                  context: context,
                  builder: (_) => GenericDashboard(doc: doc),
                ),
              ),
            ],
            if (isDesktop)
              group('Skin ZIP', [
                item('New empty skin', () async {
                  if (await onConfirmArchiveOpen() && context.mounted) await doc.newSkin();
                }),
                item('Open ZIP…', onOpenSkinZip),
                item(
                  'Export skin…',
                  source == null ? null : () => showProjectExportDialog(context, doc),
                ),
              ]),
            group('Review', [
              item('Review layout', screen == null ? null : () => review(true)),
              item('Validate skin', source == null ? null : () => review(false)),
              item(
                layout.problemsVisible ? 'Hide issues' : 'Show issues',
                layoutCubit.toggleProblems,
              ),
              if (isDesktop) item('Inspect another skin…', onInspectGeneric),
            ]),
          ],
        ),
      ],
    );
  }
}

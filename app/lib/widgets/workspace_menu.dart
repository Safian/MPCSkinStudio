// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:flutter_riverpod/flutter_riverpod.dart';
import 'package:material_ui/material_ui.dart';

import '../asset_manager.dart';
import '../document.dart';
import '../generic_dashboard.dart';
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
import 'app_menu.dart';
import 'connections_dialog.dart';
import 'studio_settings_dialog.dart';

class WorkspaceMenu extends ConsumerWidget {
  const WorkspaceMenu({
    super.key,
    required this.onToggleFullscreen,
    required this.onOpen,
    required this.onExport,
    required this.onInspectGeneric,
    required this.onOpenSkinZip,
    required this.onWorkspaceFile,
    required this.onSave,
    required this.onConfirmArchiveOpen,
    required this.onStartXlFilterTouch,
  });

  final VoidCallback onToggleFullscreen;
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
    final layout = context
        .select<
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
    Future<void> review(bool layoutAudit) async {
      if (layoutAudit) {
        await doc.auditLayout();
      } else {
        await doc.validate();
      }
      if (context.mounted) layoutCubit.setProblemsVisible(true);
    }

    // Each entry appears in one place: the menu bar on macOS, the short overflow elsewhere.
    final skin = <_Entry>[
      if (activeProject != null && !previewMode.live)
        ('Rand · dummy values', busy ? null : () => doc.randomizeMock()),
      if (previewMode.mock) ('Follow MPC', doc.followPlugin),
      if (session.available)
        (
          session.linked ? 'MPC network session…' : 'Connect to MPC…',
          source == null ? null : () => showMpcSession(context, doc),
        ),
      (
        'Connections & Sync…',
        source == null || busy ? null : () => showConnectionsDialog(context, doc),
      ),
      if (lan.xlCutoffAvailable && isXlFilterScreen(doc))
        ('Control Filter 1 on XL…', busy ? null : onStartXlFilterTouch),
      if (docFlags.hasPhysicalLinks)
        (
          'Q-Link assignments…',
          () => showDialog<void>(
            context: context,
            builder: (_) => QLinkEditor(doc: doc),
          ),
        ),
      if (docFlags.generic) ...[
        (
          'Images…',
          () => showDialog<void>(
            context: context,
            builder: (_) => AssetManager(doc: doc),
          ),
        ),
        (
          'Dashboard…',
          () => showDialog<void>(
            context: context,
            builder: (_) => GenericDashboard(doc: doc),
          ),
        ),
      ],
    ];
    final editable =
        activeProject != null &&
        !docFlags.generic &&
        !docFlags.isReference &&
        projection?['qlinks'] != null;
    final files = <_Entry>[
      if (isDesktop) ...[
        ('Open Studio workspace…', () => onWorkspaceFile('open')),
        ('Save workspace as…', () => onWorkspaceFile('save')),
        ('Open skin folder…', () => onOpen()),
        ('Open other MPC layout…', () => onOpen(genericMode: true)),
        if (activeProject != null) ('Copy to a new folder…', () => onWorkspaceFile('folder')),
        ('Save source copy…', () => onExport()),
        ('Save native skin folder…', () => onExport(native: true)),
      ],
      if (editable) ('Save editable Studio ZIP…', () => onWorkspaceFile('backup')),
      if (supportsProjectSharing && editable)
        ('Share editable Studio ZIP…', () => onWorkspaceFile('share')),
    ];
    final skinZip = <_Entry>[
      if (isDesktop) ...[
        (
          'New empty skin',
          () async {
            if (await onConfirmArchiveOpen() && context.mounted) await doc.newSkin();
          },
        ),
        ('Open ZIP…', onOpenSkinZip),
      ],
    ];
    final view = <_Entry>[
      ('Fullscreen', onToggleFullscreen),
      if (!narrow) ...[
        (layout.sidebarVisible ? 'Hide navigation' : 'Show navigation', layoutCubit.toggleSidebar),
        (
          layout.inspectorVisible ? 'Hide properties' : 'Show properties',
          layoutCubit.toggleInspector,
        ),
      ],
    ];
    final checks = <_Entry>[
      ('Review layout', screen == null ? null : () => review(true)),
      ('Validate skin', source == null ? null : () => review(false)),
      (layout.problemsVisible ? 'Hide issues' : 'Show issues', layoutCubit.toggleProblems),
      if (isDesktop) ('Inspect another skin…', onInspectGeneric),
    ];

    if (isMacOs) {
      PlatformMenuItem native(_Entry entry) =>
          PlatformMenuItem(label: entry.$1, onSelected: busy ? null : entry.$2);
      final appearance = StudioAppearance.of(context);
      return ScreenMenus(
        menus: [
          PlatformMenu(
            label: 'Skin',
            menus: [
              for (final entry in skin) native(entry),
              if (files.isNotEmpty)
                PlatformMenu(label: 'File', menus: [for (final entry in files) native(entry)]),
              if (skinZip.isNotEmpty)
                PlatformMenu(label: 'Skin ZIP', menus: [for (final e in skinZip) native(e)]),
            ],
          ),
          PlatformMenu(
            label: 'View',
            menus: [
              if (appearance != null)
                PlatformMenuItem(
                  label: appearance.dark ? 'Switch to Light Mode' : 'Switch to Dark Mode',
                  onSelected: appearance.onToggle,
                ),
              for (final entry in view) native(entry),
            ],
          ),
          PlatformMenu(label: 'Review', menus: [for (final entry in checks) native(entry)]),
        ],
        child: const SizedBox.shrink(),
      );
    }

    Widget item(_Entry entry) => MenuItemButton(onPressed: entry.$2, child: Text(entry.$1));
    Widget group(String title, List<_Entry> entries) =>
        SubmenuButton(menuChildren: [for (final entry in entries) item(entry)], child: Text(title));
    return MenuAnchor(
      builder: (_, controller, child) => IconButton(
        tooltip: 'Editor menu',
        onPressed: busy ? null : () => controller.isOpen ? controller.close() : controller.open(),
        icon: const Icon(Icons.more_horiz),
      ),
      menuChildren: [
        for (final entry in skin) item(entry),
        if (files.isNotEmpty) group('File', files),
        for (final entry in view) item(entry),
        item(('Settings…', () => showStudioSettings(context))),
        if (skinZip.isNotEmpty) group('Skin ZIP', skinZip),
        group('Review', checks),
      ],
    );
  }
}

typedef _Entry = (String, VoidCallback?);

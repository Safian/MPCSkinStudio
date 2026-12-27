// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async' show unawaited;

import 'package:flutter/foundation.dart' show kIsWeb;
import 'package:material_ui/material_ui.dart';

import '../document.dart';
import '../mpc/lan_stub.dart' if (dart.library.io) '../mpc/lan_dialog.dart' show lanAvailable;
import '../platform/platform_info.dart';
import '../project_export_dialog.dart' show showMpcSession;
import '../studio_theme.dart';
import '../studio_vault.dart';
import 'connections_dialog.dart';
import 'studio_chrome.dart';

enum SyncTargetKind {
  mpc(
    label: 'MPC (LAN)',
    subtitle: 'Connected Akai MPC hardware',
    icon: Icons.router_outlined,
  ),
  github(
    label: 'GitHub',
    subtitle: 'Remote GitHub repo / PR',
    icon: Icons.hub_outlined,
  ),
  folder(
    label: 'Local folder',
    subtitle: 'Folder on this computer',
    icon: Icons.folder_outlined,
  ),
  zip(
    label: 'Skin ZIP',
    subtitle: 'Portable .zip archive',
    icon: Icons.archive_outlined,
  );

  const SyncTargetKind({
    required this.label,
    required this.subtitle,
    required this.icon,
  });

  final String label;
  final String subtitle;
  final IconData icon;

  static SyncTargetKind? fromName(String? raw) {
    if (raw == null || raw.isEmpty) return null;
    for (final v in values) {
      if (v.name == raw) return v;
    }
    return null;
  }
}

class SyncDefaultsStore {
  static String _pullKey(String projectId) => 'studio.sync.pull.$projectId';
  static String _pushKey(String projectId) => 'studio.sync.push.$projectId';

  static Future<SyncTargetKind?> loadPull(String projectId) async =>
      SyncTargetKind.fromName(await StudioVault.read(_pullKey(projectId)));

  static Future<void> savePull(String projectId, SyncTargetKind? kind) async {
    if (kind == null) {
      await StudioVault.delete(_pullKey(projectId));
    } else {
      await StudioVault.write(_pullKey(projectId), kind.name);
    }
  }

  static Future<SyncTargetKind?> loadPush(String projectId) async =>
      SyncTargetKind.fromName(await StudioVault.read(_pushKey(projectId)));

  static Future<void> savePush(String projectId, SyncTargetKind? kind) async {
    if (kind == null) {
      await StudioVault.delete(_pushKey(projectId));
    } else {
      await StudioVault.write(_pushKey(projectId), kind.name);
    }
  }
}

/// Grouped asymmetric Pull (↓) and Push (↑) controls.
/// Pull source and Push destination are configured independently per project
/// and remember optional defaults so repeat syncs take a single tap.
class WorkspaceSyncControls extends StatefulWidget {
  const WorkspaceSyncControls({
    super.key,
    required this.doc,
    this.compact = false,
    required this.onOpenZip,
    required this.onExportZip,
    this.onOpenFolder,
    this.onExportFolder,
  });

  final StudioDocument doc;
  final bool compact;
  final VoidCallback onOpenZip;
  final VoidCallback onExportZip;
  final VoidCallback? onOpenFolder;
  final VoidCallback? onExportFolder;

  @override
  State<WorkspaceSyncControls> createState() => _WorkspaceSyncControlsState();
}

class _WorkspaceSyncControlsState extends State<WorkspaceSyncControls> {
  String? _loadedProjectId;
  SyncTargetKind? _defaultPull;
  SyncTargetKind? _defaultPush;

  String get _projectId =>
      widget.doc.activeProject?['id']?.toString() ??
      widget.doc.source ??
      'default';

  List<SyncTargetKind> get _availableTargets => [
    if (lanAvailable) SyncTargetKind.mpc,
    if (!kIsWeb) SyncTargetKind.github,
    if (isDesktop) SyncTargetKind.folder,
    SyncTargetKind.zip,
  ];

  @override
  void initState() {
    super.initState();
    unawaited(_loadDefaults());
  }

  @override
  void didUpdateWidget(covariant WorkspaceSyncControls oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (_loadedProjectId != _projectId) {
      unawaited(_loadDefaults());
    }
  }

  Future<void> _loadDefaults() async {
    final id = _projectId;
    _loadedProjectId = id;
    final pull = await SyncDefaultsStore.loadPull(id);
    final push = await SyncDefaultsStore.loadPush(id);
    if (!mounted || _loadedProjectId != id) return;
    setState(() {
      _defaultPull = pull;
      _defaultPush = push;
    });
  }

  Future<void> _handleAction({required bool isPull, required bool forcePicker}) async {
    final available = _availableTargets;
    final currentDefault = isPull ? _defaultPull : _defaultPush;
    if (!forcePicker && currentDefault != null && available.contains(currentDefault)) {
      _execute(currentDefault, isPull: isPull);
      return;
    }

    var saveAsDefault = currentDefault != null;
    final picked = await showDialog<SyncTargetKind>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setDialogState) {
          final tokens = ctx.studio;
          return StudioModal(
            title: isPull ? 'Pull — Choose source' : 'Push — Choose target',
            titleIcon: isPull ? Icons.arrow_downward : Icons.arrow_upward,
            width: 400,
            footer: Row(
              mainAxisAlignment: MainAxisAlignment.end,
              children: [
                if (currentDefault != null) ...[
                  TextButton(
                    onPressed: () async {
                      if (isPull) {
                        await SyncDefaultsStore.savePull(_projectId, null);
                        if (mounted) setState(() => _defaultPull = null);
                      } else {
                        await SyncDefaultsStore.savePush(_projectId, null);
                        if (mounted) setState(() => _defaultPush = null);
                      }
                      if (ctx.mounted) Navigator.pop(ctx);
                    },
                    child: const Text('Clear default'),
                  ),
                  SizedBox(width: tokens.spaceSm),
                ],
                TextButton(
                  onPressed: () => Navigator.pop(ctx),
                  child: const Text('Cancel'),
                ),
              ],
            ),
            child: SingleChildScrollView(
              child: Column(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  for (final target in available)
                    ListTile(
                      dense: true,
                      shape: RoundedRectangleBorder(
                        borderRadius: BorderRadius.circular(tokens.radiusSm),
                      ),
                      selected: target == currentDefault,
                      leading: Icon(target.icon, size: 20),
                      title: Text(target.label, style: tokens.bodyStrong),
                      subtitle: Text(target.subtitle, style: tokens.caption),
                      trailing: target == currentDefault
                          ? Icon(
                              Icons.check_circle,
                              size: 18,
                              color: tokens.accent,
                            )
                          : null,
                      onTap: () => Navigator.pop(ctx, target),
                    ),
                  Divider(height: 16, color: tokens.borderSubtle),
                  CheckboxListTile(
                    dense: true,
                    contentPadding: EdgeInsets.zero,
                    value: saveAsDefault,
                    onChanged: (v) => setDialogState(() => saveAsDefault = v ?? false),
                    title: Text(
                      isPull
                          ? 'Set as default Pull source'
                          : 'Set as default Push target',
                      style: tokens.body,
                    ),
                    subtitle: Text(
                      'Long-press anytime to change.',
                      style: tokens.caption,
                    ),
                  ),
                ],
              ),
            ),
          );
        },
      ),
    );

    if (picked == null || !mounted) return;
    if (saveAsDefault) {
      if (isPull) {
        await SyncDefaultsStore.savePull(_projectId, picked);
        if (mounted) setState(() => _defaultPull = picked);
      } else {
        await SyncDefaultsStore.savePush(_projectId, picked);
        if (mounted) setState(() => _defaultPush = picked);
      }
    }
    if (mounted) _execute(picked, isPull: isPull);
  }

  void _execute(SyncTargetKind target, {required bool isPull}) {
    final doc = widget.doc;
    switch (target) {
      case SyncTargetKind.mpc:
        showMpcSession(context, doc);
      case SyncTargetKind.github:
        showConnectionsDialog(context, doc);
      case SyncTargetKind.folder:
        if (isPull) {
          (widget.onOpenFolder ?? () => showConnectionsDialog(context, doc))();
        } else {
          (widget.onExportFolder ?? () => showConnectionsDialog(context, doc))();
        }
      case SyncTargetKind.zip:
        if (isPull) {
          widget.onOpenZip();
        } else {
          widget.onExportZip();
        }
    }
  }

  @override
  Widget build(BuildContext context) {
    final colours = Theme.of(context).colorScheme;
    final busy = widget.doc.busy;

    Widget button({
      required bool isPull,
      required IconData icon,
      required SyncTargetKind? currentDefault,
    }) {
      final dir = isPull ? 'Pull' : 'Push';
      final tip = currentDefault == null
          ? '$dir… (long-press to set default)'
          : '$dir: ${currentDefault.label} (long-press to change)';
      final showLabel = !widget.compact && currentDefault != null;

      return Tooltip(
        message: tip,
        child: GestureDetector(
          onLongPress: busy ? null : () => _handleAction(isPull: isPull, forcePicker: true),
          onSecondaryTap: busy ? null : () => _handleAction(isPull: isPull, forcePicker: true),
          child: InkWell(
            borderRadius: BorderRadius.circular(6),
            onTap: busy ? null : () => _handleAction(isPull: isPull, forcePicker: false),
            child: Padding(
              padding: EdgeInsets.symmetric(
                horizontal: showLabel ? 7 : 6,
                vertical: widget.compact ? 8 : 5,
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  Icon(
                    icon,
                    size: widget.compact ? 19 : 16,
                    color: busy
                        ? colours.onSurface.withValues(alpha: 0.38)
                        : currentDefault != null
                        ? colours.primary
                        : colours.onSurface,
                  ),
                  if (showLabel) ...[
                    const SizedBox(width: 4),
                    Text(
                      currentDefault.label,
                      style: TextStyle(
                        fontSize: 11.5,
                        fontWeight: FontWeight.w500,
                        color: colours.onSurface,
                      ),
                    ),
                  ],
                ],
              ),
            ),
          ),
        ),
      );
    }

    return Container(
      decoration: BoxDecoration(
        color: colours.surfaceContainer,
        borderRadius: BorderRadius.circular(7),
        border: Border.all(color: colours.outlineVariant),
      ),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          button(isPull: true, icon: Icons.arrow_downward, currentDefault: _defaultPull),
          Container(width: 1, height: 16, color: colours.outlineVariant),
          button(isPull: false, icon: Icons.arrow_upward, currentDefault: _defaultPush),
        ],
      ),
    );
  }
}

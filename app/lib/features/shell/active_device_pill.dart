// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../../mpc/mpc_picker_stub.dart'
    if (dart.library.io) '../../mpc/mpc_picker_dialog.dart'
    as mpc_picker;
import '../../studio_theme.dart';
import '../../widgets/studio_chrome.dart';

/// Compact reactive pill showing the currently active connected MPC device, or
/// the switcher at the top of the desktop sidebar ([sidebar]).
///
/// Tapping opens a device switcher (bottom sheet on mobile, modal dialog on
/// desktop/tablet) to switch active MPCs, connect offline saved MPCs,
/// disconnect, or add a new MPC.
class ActiveDevicePill extends StatelessWidget {
  const ActiveDevicePill({
    super.key,
    required this.activeEndpoint,
    required this.activeTitle,
    required this.devices,
    required this.onSelectDevice,
    required this.onDisconnectDevice,
    this.onAddDevice,
    this.onManageDevices,
    this.connecting = false,
    this.compact = false,
    this.sidebar = false,
  });

  final String? activeEndpoint;
  final String? activeTitle;
  final List<mpc_picker.MpcDeviceEntry> devices;
  final Future<void> Function(mpc_picker.MpcDeviceEntry entry) onSelectDevice;
  final Future<void> Function(String endpoint) onDisconnectDevice;
  final Future<void> Function()? onAddDevice;
  final VoidCallback? onManageDevices;
  final bool connecting;
  final bool compact;
  final bool sidebar;

  bool get _connected => activeEndpoint != null;

  Future<void> _openSwitcher(BuildContext context) async {
    final narrow = MediaQuery.sizeOf(context).width < 600;
    if (narrow) {
      await showModalBottomSheet<void>(
        context: context,
        isScrollControlled: true,
        backgroundColor: Colors.transparent,
        builder: (sheetContext) {
          final tokens = sheetContext.studio;
          return SafeArea(
            top: false,
            child: Container(
              margin: const EdgeInsets.fromLTRB(8, 0, 8, 8),
              decoration: BoxDecoration(
                color: tokens.surface1,
                borderRadius: BorderRadius.circular(tokens.radiusSheet),
                border: Border.all(color: tokens.borderSubtle),
              ),
              child: Padding(
                padding: EdgeInsets.fromLTRB(
                  tokens.spaceLg,
                  tokens.spaceSm,
                  tokens.spaceLg,
                  tokens.spaceLg,
                ),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Center(
                      child: Container(
                        width: 36,
                        height: 4,
                        margin: EdgeInsets.only(bottom: tokens.spaceMd),
                        decoration: BoxDecoration(
                          color: tokens.borderStrong,
                          borderRadius: BorderRadius.circular(tokens.radiusPill),
                        ),
                      ),
                    ),
                    Row(
                      children: [
                        Icon(
                          Icons.speaker_group_outlined,
                          size: 18,
                          color: tokens.accent,
                        ),
                        SizedBox(width: tokens.spaceSm),
                        Text('MPC Devices', style: tokens.heading),
                        const Spacer(),
                        IconButton(
                          tooltip: 'Close',
                          visualDensity: VisualDensity.compact,
                          onPressed: () => Navigator.of(sheetContext).pop(),
                          icon: const Icon(Icons.close, size: 18),
                        ),
                      ],
                    ),
                    SizedBox(height: tokens.spaceSm),
                    _DeviceSwitcherBody(
                      activeEndpoint: activeEndpoint,
                      devices: devices,
                      connecting: connecting,
                      onClose: () => Navigator.of(sheetContext).pop(),
                      onSelectDevice: onSelectDevice,
                      onDisconnectDevice: onDisconnectDevice,
                      onAddDevice: onAddDevice,
                      onManageDevices: onManageDevices,
                    ),
                  ],
                ),
              ),
            ),
          );
        },
      );
      return;
    }

    await showDialog<void>(
      context: context,
      builder: (dialogContext) => StudioModal(
        title: 'MPC Devices',
        titleIcon: Icons.speaker_group_outlined,
        width: 440,
        child: _DeviceSwitcherBody(
          activeEndpoint: activeEndpoint,
          devices: devices,
          connecting: connecting,
          onClose: () => Navigator.of(dialogContext).pop(),
          onSelectDevice: onSelectDevice,
          onDisconnectDevice: onDisconnectDevice,
          onAddDevice: onAddDevice,
          onManageDevices: onManageDevices,
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final label = _connected ? (activeTitle ?? activeEndpoint!) : 'No MPC';
    final borderColor = _connected
        ? tokens.success.withValues(alpha: 0.45)
        : tokens.borderSubtle;

    return Tooltip(
      message: _connected
          ? 'Active MPC: $label ($activeEndpoint) · Tap to switch'
          : 'No MPC connected · Tap to connect',
      child: sidebar ? _buildSidebar(context, label) : Material(
        color: Colors.transparent,
        child: InkWell(
          onTap: () => unawaited(_openSwitcher(context)),
          borderRadius: BorderRadius.circular(tokens.radiusPill),
          child: Container(
            height: compact ? 32 : 34,
            padding: EdgeInsets.symmetric(
              horizontal: compact ? 10 : 12,
              vertical: 4,
            ),
            decoration: BoxDecoration(
              color: tokens.surface2,
              borderRadius: BorderRadius.circular(tokens.radiusPill),
              border: Border.all(color: borderColor),
            ),
            child: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                if (connecting)
                  const SizedBox(
                    width: 10,
                    height: 10,
                    child: CircularProgressIndicator(strokeWidth: 1.8),
                  )
                else
                  Container(
                    width: 8,
                    height: 8,
                    decoration: BoxDecoration(
                      color: _connected ? tokens.success : tokens.textMuted,
                      shape: BoxShape.circle,
                    ),
                  ),
                const SizedBox(width: 7),
                ConstrainedBox(
                  constraints: BoxConstraints(maxWidth: compact ? 112 : 180),
                  child: Text(
                    label,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: tokens.bodyStrong.copyWith(
                      fontSize: compact ? 12.5 : 13,
                      color: _connected ? tokens.textPrimary : tokens.textSecondary,
                    ),
                  ),
                ),
                const SizedBox(width: 3),
                Icon(
                  Icons.keyboard_arrow_down,
                  size: 16,
                  color: tokens.textSecondary,
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

extension on ActiveDevicePill {
  Widget _buildSidebar(BuildContext context, String label) {
    final tokens = context.studio;
    return Material(
      color: tokens.surface4,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(tokens.radiusSm),
        side: BorderSide(color: tokens.borderSubtle),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: () => unawaited(_openSwitcher(context)),
        child: Container(
          height: 48,
          padding: const EdgeInsets.symmetric(horizontal: 10),
          child: Row(
            children: [
              if (connecting)
                const SizedBox(
                  width: 10,
                  height: 10,
                  child: CircularProgressIndicator(strokeWidth: 1.8),
                )
              else
                Container(
                  width: 8,
                  height: 8,
                  decoration: BoxDecoration(
                    color: _connected ? tokens.success : tokens.textMuted,
                    shape: BoxShape.circle,
                  ),
                ),
              const SizedBox(width: 8),
              Expanded(
                child: Column(
                  mainAxisAlignment: MainAxisAlignment.center,
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(label, maxLines: 1, overflow: TextOverflow.ellipsis, style: tokens.bodyStrong),
                    if (_connected)
                      Text(
                        activeEndpoint!,
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: tokens.mono.copyWith(fontSize: 11, color: tokens.textMuted),
                      ),
                  ],
                ),
              ),
              Icon(Icons.keyboard_arrow_down, size: 16, color: tokens.textMuted),
            ],
          ),
        ),
      ),
    );
  }
}

class _DeviceSwitcherBody extends StatelessWidget {
  const _DeviceSwitcherBody({
    required this.activeEndpoint,
    required this.devices,
    required this.connecting,
    required this.onClose,
    required this.onSelectDevice,
    required this.onDisconnectDevice,
    required this.onAddDevice,
    required this.onManageDevices,
  });

  final String? activeEndpoint;
  final List<mpc_picker.MpcDeviceEntry> devices;
  final bool connecting;
  final VoidCallback onClose;
  final Future<void> Function(mpc_picker.MpcDeviceEntry entry) onSelectDevice;
  final Future<void> Function(String endpoint) onDisconnectDevice;
  final Future<void> Function()? onAddDevice;
  final VoidCallback? onManageDevices;

  @override
  Widget build(BuildContext context) {
    final tokens = context.studio;
    final sorted = List<mpc_picker.MpcDeviceEntry>.of(devices)
      ..sort((a, b) {
        if (a.connected != b.connected) return a.connected ? -1 : 1;
        return a.displayTitle.toLowerCase().compareTo(b.displayTitle.toLowerCase());
      });

    return Column(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (sorted.isEmpty)
          Padding(
            padding: EdgeInsets.symmetric(vertical: tokens.spaceLg),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                Icon(Icons.cable_outlined, size: 32, color: tokens.textMuted),
                SizedBox(height: tokens.spaceSm),
                Text('No saved MPC devices yet', style: tokens.bodyStrong),
                SizedBox(height: tokens.spaceXs),
                Text(
                  'Add an MPC by IP or scan your LAN from the Devices tab.',
                  textAlign: TextAlign.center,
                  style: tokens.caption,
                ),
              ],
            ),
          )
        else
          ConstrainedBox(
            constraints: const BoxConstraints(maxHeight: 320),
            child: ListView.separated(
              shrinkWrap: true,
              itemCount: sorted.length,
              separatorBuilder: (_, _) => SizedBox(height: tokens.spaceXs),
              itemBuilder: (_, index) {
                final entry = sorted[index];
                final isActive = entry.connected && entry.endpoint == activeEndpoint;
                return Material(
                  color: isActive
                      ? tokens.accent.withValues(alpha: 0.12)
                      : tokens.surface2,
                  shape: RoundedRectangleBorder(
                    borderRadius: BorderRadius.circular(tokens.radiusMd),
                    side: BorderSide(
                      color: isActive ? tokens.accent : tokens.borderSubtle,
                    ),
                  ),
                  clipBehavior: Clip.antiAlias,
                  child: InkWell(
                    onTap: connecting
                        ? null
                        : () {
                            onClose();
                            unawaited(onSelectDevice(entry));
                          },
                    child: Padding(
                      padding: EdgeInsets.symmetric(
                        horizontal: tokens.spaceMd,
                        vertical: tokens.spaceSm + 2,
                      ),
                      child: Row(
                        children: [
                          Container(
                            width: 9,
                            height: 9,
                            decoration: BoxDecoration(
                              color: entry.connected ? tokens.success : tokens.textMuted,
                              shape: BoxShape.circle,
                            ),
                          ),
                          SizedBox(width: tokens.spaceMd),
                          Expanded(
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text(
                                  entry.displayTitle,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: tokens.bodyStrong,
                                ),
                                Text(
                                  entry.endpoint,
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: tokens.mono.copyWith(color: tokens.textSecondary),
                                ),
                              ],
                            ),
                          ),
                          SizedBox(width: tokens.spaceSm),
                          if (isActive)
                            Container(
                              padding: const EdgeInsets.symmetric(
                                horizontal: 8,
                                vertical: 3,
                              ),
                              decoration: BoxDecoration(
                                color: tokens.accent.withValues(alpha: 0.18),
                                borderRadius: BorderRadius.circular(tokens.radiusPill),
                              ),
                              child: Text(
                                'Active',
                                style: tokens.caption.copyWith(
                                  color: tokens.accent,
                                  fontWeight: FontWeight.w600,
                                ),
                              ),
                            )
                          else if (entry.connected)
                            Text(
                              'Switch',
                              style: tokens.caption.copyWith(
                                color: tokens.accent,
                                fontWeight: FontWeight.w600,
                              ),
                            )
                          else
                            Text(
                              'Connect',
                              style: tokens.caption.copyWith(
                                color: tokens.textSecondary,
                                fontWeight: FontWeight.w500,
                              ),
                            ),
                          if (entry.connected) ...[
                            SizedBox(width: tokens.spaceXs),
                            IconButton(
                              tooltip: 'Disconnect ${entry.displayTitle}',
                              visualDensity: VisualDensity.compact,
                              iconSize: 18,
                              color: tokens.danger,
                              onPressed: () {
                                onClose();
                                unawaited(onDisconnectDevice(entry.endpoint));
                              },
                              icon: const Icon(Icons.link_off),
                            ),
                          ],
                        ],
                      ),
                    ),
                  ),
                );
              },
            ),
          ),
        SizedBox(height: tokens.spaceMd),
        Row(
          children: [
            if (onAddDevice != null)
              FilledButton.icon(
                onPressed: connecting
                    ? null
                    : () {
                        onClose();
                        unawaited(onAddDevice!());
                      },
                icon: const Icon(Icons.add, size: 17),
                label: const Text('Add MPC'),
              ),
            const Spacer(),
            if (onManageDevices != null)
              TextButton(
                onPressed: () {
                  onClose();
                  onManageDevices!();
                },
                child: const Text('All Devices'),
              ),
          ],
        ),
      ],
    );
  }
}
